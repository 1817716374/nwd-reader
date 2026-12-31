#include "geometry_stream.hpp"
#include "fragment_order.hpp"
#include "utf8.hpp"
#include <nwd/text.hpp>
#include <zlib.h>
namespace nwd::detail {
template <class T>
static const T &owned(const std::vector<T> &values, Id owner) {
  const auto it =
      std::lower_bound(values.begin(), values.end(), owner,
                       [](const T &value, Id id) { return value.owner < id; });
  require(it != values.end() && it->owner == owner,
          "inline projection missing source payload");
  return *it;
}
static Id mapped(const std::vector<InlineObjectBinding> &values, Id owner) {
  return owner == none ? none : owned(values, owner).value;
}
// Serialize into the checksum sink in bounded batches. Snapshots share the
// coordinates and UV prefix even when both display choices are unknown.
struct GeometryChecksum {
  uint32_t sum = 1;
  size_t bytes = 0;

  void append(const void *data, size_t n) {
    if (n) {
      sum = static_cast<uint32_t>(
          adler32_z(sum, static_cast<const Bytef *>(data), n));
      bytes += n;
    }
  }
  void align(unsigned width) {
    const uint64_t zero = 0;
    append(&zero, (width - bytes % width) % width);
  }
  void word(uint32_t v) {
    align(4);
    append(&v, sizeof(v));
  }
  bool string(std::optional<std::string_view> value) {
    if (!value) {
      word(UINT32_MAX);
      return true;
    }
    // Keep the wire value in the graph. Do not guess a lossy conversion.
    if (value->size() > 0x1000000 || value->find('\0') != value->npos ||
        !is_valid_utf8(*value))
      return false;
    word(static_cast<uint32_t>(value->size()));
    append(value->data(), value->size());
    return true;
  }
  bool text(const TextGeometryView &view, Id style_id) {
    const auto transform = view.effective_transform();
    if (!transform || !string(view.text))
      return false;
    align(4);
    append(transform->scale.data(), 2 * sizeof(float));
    append(&transform->angle_radians, sizeof(float));
    append(transform->axis.data(), 3 * sizeof(float));
    append(view.bounds.data(), 6 * sizeof(float));
    if (view.resolution.status == TextStyleStatus::null_style) {
      word(0);
      return true;
    }
    if (!view.style)
      return false;
    // A fresh runtime archive emits the style object, even for a shared
    // source style. Its ID follows the leaf in the new archive.
    const auto &style = *view.style;
    word(style_id);
    word(102);
    if (!string(style.typeface))
      return false;
    align(8);
    append(&style.font_height, sizeof(double));
    word(static_cast<uint32_t>(style.point_size));
    word(static_cast<uint32_t>(style.weight));
    word(style.style_flags);
    word(style.render_style);
    return true;
  }
  uint32_t finish(std::span<const BillboardFields *const> parents) {
    // The child is written first, followed by the innermost axes.
    align(8);
    for (auto it = parents.rbegin(); it != parents.rend(); ++it) {
      append((*it)->up.data(), 3 * sizeof(double));
      append((*it)->right.data(), 3 * sizeof(double));
    }
    return sum;
  }
  template <typename T>
  bool convert(const AttributeArray &a, unsigned components) {
    std::array<T, 256> buffer;
    size_t used = 0;
    for (size_t i = 0; i < a.indices.size(); ++i) {
      const auto value = attribute_value(a, i);
      for (unsigned j = 0; j < components; ++j) {
        if constexpr (std::is_same_v<T, float>)
          buffer[used++] = value[j];
        else {
          // The reader multiplies in single precision then truncates.
          const float scaled = value[j] * (components == 3 ? 32767.f : 255.f);
          if (!(scaled >= -0x1p31f && scaled < 0x1p31f))
            return false;
          buffer[used++] = static_cast<T>(static_cast<int32_t>(scaled));
        }
        if (used == buffer.size()) {
          append(buffer.data(), used * sizeof(T));
          used = 0;
        }
      }
    }
    append(buffer.data(), used * sizeof(T));
    return true;
  }
  bool attribute(const AttributeArray *a, Id object, bool normal, bool compact,
                 bool legacy_color = false) {
    if (!a) {
      word(0);
      return true;
    }
    // A three-component color uses a different reader and has no proven
    // conversion to the four-component representation.
    if (normal ? (a->type != 59 && a->type != 100)
               : (a->type != 57 && a->type != 58))
      return false;
    const uint32_t type = normal ? (compact ? 100 : 59) : (compact ? 58 : 57);
    const unsigned components = normal ? 3 : 4;
    const unsigned width = a->type == 100 ? 2 : a->type == 58 ? 1 : 4;
    if (!a->raw || a->bits != width * 8 ||
        a->indices.size() != a->palette_count ||
        a->packed_palette.size() != a->indices.size() * components * width)
      return false;
    for (size_t i = 0; i < a->indices.size(); ++i)
      if (a->indices[i] != static_cast<int32_t>(i))
        return false;
    word(object);
    word(type);
    if (!normal)
      // csColorSet4f reads only the array. Its constructor supplies the
      // color mode, so keep the absent raw field untouched.
      word(legacy_color ? VertexColorBinding::legacy_default : a->flag);
    word(a->palette_count);
    if (type == a->type) {
      append(a->packed_palette.data(), a->packed_palette.size());
      return true;
    }
    if (!compact)
      return convert<float>(*a, components);
    return normal ? convert<uint16_t>(*a, components)
                  : convert<uint8_t>(*a, components);
  }
};

// Keep full source arrays, including vertices outside the projected prefix.
static std::optional<uint32_t>
primitive_checksum(const GeometryPrimitiveObject &p,
                   const GeometryCoordinateObject *coords,
                   const GeometryObjectArena &arena, const ObjectGraph &graph,
                   std::optional<InlineDisplayOptions> selected,
                   InlineModelProjection::DisplayKeys *alternatives,
                   GeometryChecksum prefix = {}, Id root = 100,
                   std::span<const BillboardFields *const> parents = {}) {
  if (p.type != 94 && p.type != 95 && p.type != 96)
    return {};
  prefix.word(root);
  prefix.word(p.type);
  Id next = root + 1;
  if (coords) {
    if (coords->quantization ||
        coords->values.size() != coords->indices.size() * 3)
      return {};
    for (size_t i = 0; i < coords->indices.size(); ++i)
      if (coords->indices[i] != i)
        return {};
    prefix.word(next++);
    prefix.word(60);
    prefix.word(static_cast<uint32_t>(coords->indices.size()));
    prefix.append(coords->values.data(), coords->values.size() * sizeof(float));
  } else {
    prefix.word(0);
  }
  if (p.attributes[0] != none) {
    const auto &uv = owned(arena.attributes, p.attributes[0]).data;
    if (uv.type != 61 || !uv.raw || uv.bits != 32 ||
        uv.indices.size() != uv.palette_count ||
        uv.packed_palette.size() != uv.indices.size() * 8)
      return {};
    for (size_t i = 0; i < uv.indices.size(); ++i)
      if (uv.indices[i] != static_cast<int32_t>(i))
        return {};
    prefix.word(next++);
    prefix.word(61);
    prefix.word(uv.palette_count);
    prefix.append(uv.packed_palette.data(), uv.packed_palette.size());
  } else {
    prefix.word(0);
  }
  auto source = [&](Id id) -> const AttributeArray * {
    return id == none ? nullptr : &owned(arena.attributes, id).data;
  };
  const auto *normals = source(p.attributes[1]);
  const auto *colors = source(p.attributes[2]);
  const bool legacy_color =
      colors && graph.objects.at(p.attributes[2]).type == 9;
  auto finish = [&](GeometryChecksum sink) -> std::optional<uint32_t> {
    if (p.type == 96) {
      sink.word(p.flags);
    } else {
      sink.word(static_cast<uint32_t>(p.lengths.size()));
      std::array<uint16_t, 256> lengths;
      size_t used = 0;
      for (auto length : p.lengths) {
        if (length > UINT16_MAX)
          return {};
        lengths[used++] = static_cast<uint16_t>(length);
        if (used == lengths.size()) {
          sink.append(lengths.data(), used * sizeof(uint16_t));
          used = 0;
        }
      }
      sink.append(lengths.data(), used * sizeof(uint16_t));
      if (p.type == 94) {
        if (!p.implicit_indices || !p.indices.empty())
          return {};
        sink.word(0); // no explicit array before stream 20
      }
    }
    return sink.finish(parents);
  };
  if (selected || (!normals && !colors)) {
    const auto mode = selected.value_or(InlineDisplayOptions{});
    if (!prefix.attribute(normals, next, true, mode.short_normals) ||
        !prefix.attribute(colors, next + bool(normals), false, mode.byte_colors,
                          legacy_color))
      return {};
    return finish(prefix);
  }
  require(alternatives != nullptr, "missing inline display key table");
  auto &keys = *alternatives;
  for (unsigned n = 0; n <= unsigned(normals != nullptr); ++n) {
    auto with_normals = prefix;
    if (!with_normals.attribute(normals, next, true, n != 0))
      continue;
    for (unsigned c = 0; c <= unsigned(colors != nullptr); ++c) {
      auto sink = with_normals;
      if (!sink.attribute(colors, next + bool(normals), false, c != 0,
                          legacy_color))
        continue;
      keys[n + 2 * c] = finish(sink);
    }
  }
  if (!normals) {
    keys[1] = keys[0];
    keys[3] = keys[2];
  }
  if (!colors) {
    keys[2] = keys[0];
    keys[3] = keys[1];
  }
  if (std::all_of(keys.begin(), keys.end(),
                  [&](auto k) { return k == keys[0]; }))
    return keys[0];
  return {};
}
// Use graph-owned leaves during parallel projection. Another worker may
// still be building the corresponding Model::geometries entry.
static std::optional<uint32_t>
special_checksum(const Model &model, const ObjectGraph &graph, Id owner,
                 std::optional<InlineDisplayOptions> selected,
                 InlineModelProjection::DisplayKeys *alternatives) {
  GeometryChecksum sink;
  Id next = 100;
  auto view = geometry_object_view(graph, owner);
  std::vector<const BillboardFields *> parents;
  while (view.special && view.special->type == 101) {
    const auto *b = view.special->billboard.get();
    if (!b || parents.size() >= 511 || parents.size() >= graph.objects.size())
      return {};
    parents.push_back(b);
    sink.word(next++);
    sink.word(101);
    if (b->child.object == none) {
      sink.word(0);
      return sink.finish(parents);
    }
    view = billboard_child(view);
  }
  if (view.primitive)
    return primitive_checksum(*view.primitive, view.coordinates,
                              *graph.geometry_arena, graph, selected,
                              alternatives, sink, next, parents);
  if (!view.special)
    return {};
  const auto &g = *view.special;
  sink.word(next++);
  sink.word(g.type);
  if (g.type == 103) {
    const auto text = text_geometry(model, view);
    if (!text || !sink.text(*text, next))
      return {};
  } else if (g.type == 104 || g.type == 105) {
    sink.word(g.flags);
    sink.append(g.parameters.data(), (g.type == 104 ? 10 : 13) * sizeof(float));
  } else {
    return {};
  }
  return sink.finish(parents);
}

void project_inline_model(Model &model, uint32_t version,
                          const Options &options) {
  require(version < 28 && model.inline_partition &&
              model.hierarchy_graph == 0 && !model.graphs.empty(),
          "inline model projection requires decoded old partition");
  require(model.instances.empty() && model.geometry_references.empty() &&
              model.transforms.empty() && model.materials.empty() &&
              model.appearances.empty() && model.assets.empty() &&
              !model.inline_projection,
          "inline model already projected");
  const auto &graph = model.graphs[0];
  auto projection = std::make_shared<InlineModelProjection>();
  const GeometryObjectArena empty;
  const auto &arena = graph.geometry_arena ? *graph.geometry_arena : empty;
  const auto store_count = model.geometries.size();
  auto add = [&](std::vector<InlineObjectBinding> &table, Id owner,
                 size_t base = 0) {
    require(base + table.size() < none && table.size() < options.max_objects,
            "inline projection table limit");
    table.push_back({owner, static_cast<Id>(base + table.size())});
  };
  // Allocate identities before projecting references. Child objects may appear
  // after their owners; equal values from distinct source objects stay
  // distinct.
  for (Id id = 0; id < graph.objects.size(); ++id) {
    switch (graph.objects[id].type) {
    case 12:
    case 62:
    case 80:
    case 81:
      add(projection->geometry_references, id);
      [[fallthrough]];
    case 94:
    case 95:
    case 96:
    case 101:
    case 103:
    case 104:
    case 105:
    case 172:
    case 175:
    case 181:
      add(projection->geometries, id, store_count);
      break;
    case 93:
      add(projection->geometry_references, id);
      break;
    case 14:
    case 15:
    case 16:
    case 17:
      add(projection->transforms, id);
      break;
    case 3:
    case 54:
      add(projection->materials, id);
      break;
    case 4:
    case 55:
      add(projection->appearances, id);
      break;
    case 182:
    case 185:
      add(projection->assets, id);
      break;
    }
  }
  uint64_t remaining = options.max_decoded_chunk;
  auto budget = [&](size_t count, size_t width) {
    require(count <= remaining / width, "inline projection byte limit");
    remaining -= uint64_t(count) * width;
  };
  auto primitive = [&](Id owner) -> const GeometryPrimitiveObject & {
    return graph.objects[owner].type == 12
               ? owned(arena.legacy_geometries, owner).primitive
               : owned(arena.primitives, owner);
  };
  budget(projection->geometries.size(), sizeof(Geometry));
  budget(projection->geometry_references.size(), sizeof(GeometryReference));
  budget(projection->transforms.size(), sizeof(Transform));
  budget(projection->materials.size(), sizeof(Material));
  budget(projection->appearances.size(), sizeof(Appearance));
  budget(projection->assets.size(), sizeof(Asset));
  budget(model.inline_partition->shape_bindings.size(), sizeof(Instance));
  bool display_dependent = false;
  for (const auto &binding : projection->geometries) {
    const auto type = graph.objects[binding.owner].type;
    if (special_geometry_type(type)) {
      budget(owned(arena.special, binding.owner).data.text.size(), 1);
      continue;
    }
    const auto &p = primitive(binding.owner);
    display_dependent |= p.attributes[1] != none || p.attributes[2] != none;
    if (p.coordinates != none)
      budget(owned(arena.coordinates, p.coordinates).values.size(),
             sizeof(float));
    budget(p.vertex_count, sizeof(uint32_t));
    budget(p.lengths.size(), sizeof(uint32_t));
    uint64_t used = 0;
    for (auto count : p.lengths)
      used += count;
    require(used <= options.max_objects, "inline primitive index limit");
    if (!p.implicit_indices || options.expand_implicit_strip_indices)
      budget(static_cast<size_t>(used), sizeof(uint32_t));
    for (Id attribute : p.attributes)
      if (attribute != none) {
        const auto &a = owned(arena.attributes, attribute).data;
        budget(1, sizeof(AttributeArray));
        budget(a.packed_palette.size(), 1);
        budget(p.vertex_count, sizeof(int32_t));
      }
  }
  require(store_count + projection->geometries.size() < none &&
              store_count + projection->geometries.size() <=
                  options.max_objects,
          "inline model geometry count limit");
  if (version < 5) {
    const size_t count = store_count + projection->geometries.size();
    budget(count, sizeof(std::optional<uint32_t>));
    projection->runtime_checksums.resize(count);
    projection->selected_display = options.inline_display;
    if (display_dependent && !options.inline_display) {
      budget(count, sizeof(InlineModelProjection::DisplayKeys));
      projection->display_checksums.resize(count);
    }
  }
  model.geometries.resize(store_count + projection->geometries.size());
  parallel_for(projection->geometries.size(), options.threads, [&](size_t i) {
    const auto binding = projection->geometries[i];
    const auto type = graph.objects[binding.owner].type;
    if (special_geometry_type(type)) {
      const auto &g = owned(arena.special, binding.owner).data;
      model.geometries[binding.value] = g;
      if (version < 5) {
        auto &keys = projection->display_checksums;
        projection->runtime_checksums[binding.value] = special_checksum(
            model, graph, binding.owner, options.inline_display,
            keys.empty() ? nullptr : &keys[binding.value]);
      }
      return;
    }
    const auto &p = primitive(binding.owner);
    Geometry g;
    g.type = p.type;
    g.flags = p.flags;
    const GeometryCoordinateObject *coords = nullptr;
    if (p.coordinates != none) {
      const auto &coordinates = owned(arena.coordinates, p.coordinates);
      coords = &coordinates;
      require(p.vertex_count <= coordinates.indices.size(),
              "inline coordinate prefix");
      g.coordinates = coordinates.values;
      g.coordinate_indices.assign(coordinates.indices.begin(),
                                  coordinates.indices.begin() + p.vertex_count);
      g.coordinate_quantization = coordinates.quantization;
    } else
      require(p.vertex_count == 0, "inline vertices without coordinates");
    g.strip_encoding = p.strip_encoding;
    g.strip_lengths = p.lengths;
    size_t used = 0;
    for (auto length : p.lengths)
      used += length;
    if (p.implicit_indices) {
      if (options.expand_implicit_strip_indices) {
        g.strip_indices.resize(used);
        for (size_t j = 0; j < used; ++j)
          g.strip_indices[j] = static_cast<uint32_t>(j);
      }
    } else {
      require(used <= p.indices.size(), "inline strip index prefix");
      g.strip_indices.assign(p.indices.begin(), p.indices.begin() + used);
    }
    for (Id attribute : p.attributes)
      if (attribute != none) {
        const auto &source = owned(arena.attributes, attribute).data;
        require(p.vertex_count <= source.indices.size(),
                "inline attribute prefix");
        AttributeArray a;
        a.raw = source.raw;
        a.finite = source.finite;
        a.quantization_bounds = source.quantization_bounds;
        a.component_bits = source.component_bits;
        a.type = source.type;
        a.flag = source.flag;
        const auto wire_type = graph.objects.at(attribute).type;
        a.legacy_color_default = source.legacy_color_default ||
                                 wire_type == 8 || wire_type == 9;
        a.bits = source.bits;
        a.palette_count = source.palette_count;
        a.packed_palette = source.packed_palette;
        a.indices.assign(source.indices.begin(),
                         source.indices.begin() + p.vertex_count);
        g.attributes.push_back(std::move(a));
      }
    if (version < 5) {
      auto &keys = projection->display_checksums;
      projection->runtime_checksums[binding.value] = primitive_checksum(
          p, coords, arena, graph, options.inline_display,
          keys.empty() ? nullptr : &keys[binding.value]);
    }
    model.geometries[binding.value] = std::move(g);
  });
  model.geometry_references.resize(projection->geometry_references.size());
  for (const auto &binding : projection->geometry_references) {
    GeometryReference ref;
    if (graph.objects[binding.owner].type == 12)
      ref.geometry = mapped(projection->geometries, binding.owner);
    else {
      const auto &source = owned(arena.references, binding.owner);
      ref = source.fields;
      if (source.uses_store) {
        require(source.data_id && source.data_id <= store_count,
                "inline geometry reference outside source store");
        ref.geometry = source.data_id - 1;
      } else if (graph.objects[binding.owner].type != 93) {
        // Anonymous NW3 primitive and its reference share one wire identity.
        ref.geometry = mapped(projection->geometries, binding.owner);
      } else
        ref.geometry = mapped(projection->geometries, source.inline_geometry);
    }
    model.geometry_references[binding.value] = ref;
  }
  model.transforms.resize(projection->transforms.size());
  for (const auto &binding : projection->transforms) {
    const auto &source = graph.objects[binding.owner];
    Transform t;
    t.type = source.type;
    const size_t count = t.type == 14   ? 3
                         : t.type == 15 ? 7
                         : t.type == 16 ? 8
                                        : 16;
    require(source.numbers.size() == count, "inline transform fields");
    std::copy(source.numbers.begin(), source.numbers.end(), t.values.begin());
    model.transforms[binding.value] = t;
  }
  model.source_transform_count = model.transforms.size();
  model.materials.resize(projection->materials.size());
  for (const auto &binding : projection->materials) {
    if (graph.objects[binding.owner].type == 3)
      model.materials[binding.value] =
          owned(arena.legacy_materials, binding.owner).fields;
    else {
      const auto &source = graph.objects[binding.owner].numbers;
      require(source.size() == 14, "inline material fields");
      for (size_t i = 0; i < 14; ++i)
        model.materials[binding.value].values[i] =
            static_cast<float>(source[i]);
    }
  }
  model.assets.resize(projection->assets.size());
  for (const auto &binding : projection->assets) {
    const auto &source = graph.objects[binding.owner];
    if (source.type == 182) {
      model.assets[binding.value].protein =
          ProteinAssetReference{0, binding.owner, {}};
      continue;
    }
    auto text = [&](size_t at) {
      require(at < source.strings.size(), "inline asset string field");
      const auto value = resolve_string(graph, source.strings[at]);
      budget(value.size(), 1);
      return std::string(value);
    };
    auto &a = model.assets[binding.value];
    size_t string = 0;
    a.json = text(string++);
    if (version >= 447)
      a.extra = text(string++);
    require(!source.integers.empty() &&
                source.integers[0] + 1 == source.integers.size(),
            "inline asset file fields");
    for (size_t i = 1; i < source.integers.size(); ++i) {
      auto name = text(string++);
      if (!source.integers[i])
        a.files.emplace_back(std::move(name), text(string++));
    }
    require(string == source.strings.size(), "inline asset string extent");
    for (const auto &file : graph.embedded_files)
      if (file.owner == binding.owner) {
        budget(file.bytes.size(), 1);
        budget(file.name.size() + file.prefix.size() + file.suffix.size(), 1);
        a.embedded_files.push_back(file);
        a.embedded_files.back().owner = none;
      }
  }
  model.appearances.resize(projection->appearances.size());
  for (const auto &binding : projection->appearances) {
    auto &a = model.appearances[binding.value];
    const auto &source = graph.objects[binding.owner];
    if (source.type == 4) {
      const auto &legacy = owned(arena.legacy_appearances, binding.owner);
      a.material = mapped(projection->materials, legacy.materials[0]);
      a.flags = a.material == none ? 0 : 1;
      if (legacy.saved_boolean || legacy.saved_enum ||
          !(legacy.excluded_fields & (1ull << 25)))
        projection->legacy_appearance_fields.push_back(binding.owner);
    } else {
      a = graph_appearance(source, version);
      a.material = mapped(projection->materials, a.material);
      a.asset = mapped(projection->assets, a.asset);
    }
  }
  for (const auto &binding : model.inline_partition->shape_bindings) {
    InlineObjectBinding source{binding.owner, none};
    if (binding.status == InlineShapePathStatus::resolved) {
      const auto &shape = owned(arena.shapes, binding.owner);
      Instance instance;
      instance.path = binding.path;
      instance.geometry_reference =
          mapped(projection->geometry_references, shape.geometry_reference);
      instance.transform = mapped(projection->transforms, shape.transform);
      instance.appearance = mapped(projection->appearances, shape.appearance);
      instance.flags = shape.flags;
      instance.primitive_count = shape.primitive_count;
      instance.bits = shape.bits;
      instance.precision = shape.precision;
      require(shape.auxiliary_transform == none,
              "unexpected old auxiliary transform");
      source.value = static_cast<Id>(model.instances.size());
      model.instances.push_back(instance);
    }
    projection->instances.push_back(source);
  }
  // The saved compact fragment array and the spatial tree are independent.
  // Both point to shape objects. Neither order is the instance table order.
  budget(graph.legacy_partitions.size() + 1, sizeof(uint32_t));
  projection->fragment_offsets.push_back(0);
  for (const auto &partition : graph.legacy_partitions) {
    for (size_t i = 0; i < partition.shapes.size(); ++i) {
      const auto shape = partition.shapes[i];
      if (shape.object == none)
        continue;
      require(shape.graph == 0 && i < none &&
                  projection->fragment_slots.size() < options.max_objects &&
                  projection->fragment_slots.size() < none - 1,
              "inline compact fragment slot limit or graph");
      budget(1, sizeof(InlineFragmentSlot));
      projection->fragment_slots.push_back(
          {static_cast<Id>(i), mapped(projection->instances, shape.object)});
    }
    projection->fragment_offsets.push_back(
        static_cast<uint32_t>(projection->fragment_slots.size()));
  }
  const auto &spatial = model.inline_partition->spatial_occurrences;
  budget(spatial.size(), sizeof(Id));
  projection->spatial_instances.reserve(spatial.size());
  for (const auto &occurrence : spatial) {
    const auto id = occurrence.object;
    const auto instance = graph.objects[id].type == 13
                              ? mapped(projection->instances, id)
                              : none;
    projection->spatial_instances.push_back(instance);
  }
  if (version < 5) {
    budget(model.paths.size(), sizeof(Id));
    index_early_fragments(model, *projection);
  }
  model.fragment_version = version;
  model.inline_projection = std::move(projection);
}
} // namespace nwd::detail
