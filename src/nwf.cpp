#include "internal.hpp"
#include "json.hpp"
#include "fragment_order.hpp"
namespace nwd {
using namespace detail;
ExternalReferenceTable detail::read_xref_table(Cursor &r,
                                               const Options &options) {
  ExternalReferenceTable out;
  out.json = r.string();
  try {
    auto j = nlohmann::json::parse(out.json);
    require(j.at("Type") == "XRefTable" && j.at("Version") == 1,
            "unsupported XRef table version");
    out.saved_filename = j.value("SavedFilename", std::string{});
    const auto &table = j.at("Table");
    require(table.is_array() && table.size() <= options.max_objects,
            "XRef table array/resource limit");
    for (const auto &x : table)
      out.path_remaps.emplace_back(x.at("OriginalPath").get<std::string>(),
                                   x.at("RemappedPath").get<std::string>());
  } catch (const nlohmann::json::exception &e) {
    throw Error(std::string("invalid XRef table: ") + e.what());
  }
  return out;
}
static std::array<uint8_t, 16> guid(Cursor &r) {
  r.align(4);
  std::array<uint8_t, 16> a;
  auto b = r.raw(16);
  std::copy(b.begin(), b.end(), a.begin());
  return a;
}
static std::array<double, 3> vector3(Cursor &r) {
  return {r.f64(), r.f64(), r.f64()};
}
void detail::read_cache_data(Cursor &r, std::vector<CachePlugin> &cache_plugins,
                             std::vector<CachedReference> &cached_files,
                             std::vector<CacheOption> &cache_options,
                             ObjectReader &object_reader,
                             const Options &options, uint64_t &budget) {
  auto count = [&]() {
    auto n = r.u32();
    require(n <= std::min<uint64_t>(1000000, options.max_objects),
            "NWF count limit");
    return n;
  };
  auto data_value = [&]() {
    return read_data_value(
        r, [&] { return object_reader.string(r); },
        [&] { return Reference{0, object_reader.object(r)}; });
  };
  std::function<void(CacheOption &, unsigned)> option_set =
      [&](CacheOption &set, unsigned depth) {
        require(depth < 128, "cache option nesting limit");
        set.flags = r.u32();
        if (set.flags & 8)
          return;
        auto n = count();
        require(n <= budget, "cache option count limit");
        budget -= n;
        set.children.reserve(n);
        for (uint32_t i = 0; i < n; ++i) {
          CacheOption o;
          o.name = r.string();
          o.value = data_value();
          if (o.value.tag == 0)
            option_set(o, depth + 1);
          set.children.push_back(std::move(o));
        }
      };
  auto plugin = [&]() {
    CachePlugin p;
    p.name = r.string();
    p.version = r.read<int32_t>();
    auto has = r.u32();
    require(has <= 1, "invalid cache option boolean");
    p.has_options = has != 0;
    if (p.has_options)
      option_set(p.options, 0);
    return p;
  };
  cache_plugins.push_back(plugin());
  for (auto c = count(); c; --c)
    cache_plugins.push_back(plugin());
  for (auto c = count(); c; --c) {
    CachedReference f;
    f.name = r.string(&f.name_is_null);
    r.align(4);
    f.path = r.string(&f.path_is_null);
    if (!f.path_is_null) {
      f.timestamp = r.u64();
      f.size = r.u64();
    }
    cached_files.push_back(std::move(f));
  }
  for (auto c = count(); c; --c) {
    CacheOption o;
    o.name = r.string();
    o.value = data_value();
    cache_options.push_back(std::move(o));
  }
}
static void read_legacy_xrefs(Cursor &r,
                              std::vector<CachedReference> &cached_files,
                              uint32_t version, const Options &options,
                              uint64_t &budget, bool skip_null_names) {
  const auto xref_count = r.u32();
  require(xref_count <= std::min<uint64_t>(1000000, options.max_objects),
          "legacy NWF cache count limit");
  require(xref_count <= budget, "legacy NWF cache resource limit");
  require(xref_count <= (r.data.size() - r.pos) / 4,
          "truncated legacy cache references");
  budget -= xref_count;
  cached_files.reserve(cached_files.size() + xref_count);
  for (uint32_t i = 0; i < xref_count; ++i) {
    CachedReference file;
    file.name = r.string(&file.name_is_null);
    // NW5 validation counts null names but does not construct an xref. The
    // preceding xref-only encoding still reads the full xref object.
    if (skip_null_names && file.name_is_null)
      continue;
    file.path = r.string(&file.path_is_null);
    if (version >= 62 && !file.path_is_null) {
      file.timestamp = r.u64();
      file.size = r.u64();
    }
    cached_files.push_back(std::move(file));
  }
}

static void read_legacy_cache_data(Cursor &r, NwfReference &reference,
                                   ObjectReader &object_reader,
                                   uint32_t version, const Options &options,
                                   uint64_t &budget) {
  reference.legacy_cache_encoding = true;
  reference.cache_format = NwfCacheFormat::nw5_validation;
  reference.cache_validation_plugin = r.string();
  reference.cache_validation_version = r.read<int32_t>();
  if (version >= 72)
    reference.collapse_type = r.read<int32_t>();

  read_nw5_cache_tail(r, reference.cached_files,
                      reference.legacy_option_value_count,
                      reference.legacy_option_values, object_reader, version,
                      options, budget);
}

void detail::read_nw5_cache_tail(Cursor &r, std::vector<CachedReference> &files,
                                 int32_t &count, std::vector<Value> &values,
                                 ObjectReader &objects, uint32_t version,
                                 const Options &options, uint64_t &budget) {
  read_legacy_xrefs(r, files, version, options, budget, true);
  count = r.read<int32_t>();
  if (count <= 0)
    return;
  const auto n = static_cast<uint32_t>(count);
  require(n <= std::min<uint64_t>(1000000, options.max_objects),
          "legacy NWF cache option count limit");
  require(n <= budget, "legacy NWF cache option resource limit");
  require(n <= (r.data.size() - r.pos) / 4, "truncated legacy cache options");
  budget -= n;
  values.reserve(n);
  for (uint32_t i = 0; i < n; ++i)
    values.push_back(read_data_value(
        r, [&] { return objects.string(r); },
        [&] { return Reference{0, objects.object(r)}; }));
}
void detail::read_source_references(Cursor &r,
                                    std::vector<NwfReference> &references,
                                    ObjectReader &object_reader,
                                    uint32_t version, const Options &options) {
  require(version <= 450,
          "source-reference version not yet validated");
  auto count = [&]() {
    auto n = r.u32();
    require(n <= std::min<uint64_t>(1000000, options.max_objects),
            "NWF count limit");
    return n;
  };
  uint64_t budget = std::min<uint64_t>(1000000, options.max_objects);
  auto n = count();
  references.reserve(n);
  for (uint32_t i = 0; i < n; ++i) {
    NwfReference x;
    x.name = r.string();
    x.original_path = r.string();
    if (version >= 217)
      x.partition = r.string();
    if (version >= 251) {
      x.source_guid = guid(r);
      x.display_name = r.string();
    }
    x.plugin = r.string();
    if (version < 64) {
      x.legacy_override_patch = NwfLegacyOverridePatch{r.u32(), r.u32()};
    }
    x.flags = r.u32();
    x.load_flags = version >= 244 ? r.u32() : 7;
    for (auto &v : x.affine)
      v = r.f64();
    if (version >= 5) {
      x.linear_units = r.u32();
      x.angular_units = r.u32();
      x.orientation_flag = r.u32();
    } else {
      // Native LcOpSceneRef constructor/read defaults for old streams.
      x.angular_units = 1;
    }
    if (version >= 53) {
      x.up = vector3(r);
      x.north = vector3(r);
    }
    if (version >= 80) {
      x.extra_enum = r.u32();
      x.extra = r.string();
    }
    if (version >= 63 && version < 72) {
      x.legacy_cache_encoding = true;
      x.cache_format = NwfCacheFormat::legacy_xrefs;
      read_legacy_xrefs(r, x.cached_files, version, options, budget, false);
    } else if (version >= 72 && version < 92)
      read_legacy_cache_data(r, x, object_reader, version, options, budget);
    else if (version >= 92) {
      x.cache_format = NwfCacheFormat::plugin_options;
      read_cache_data(r, x.cache_plugins, x.cached_files, x.cache_options,
                      object_reader, options, budget);
    }
    if (version >= 109)
      x.front = vector3(r);
    if (version >= 246)
      x.reference_guid = guid(r);
    references.push_back(std::move(x));
  }
}
NwfData decode_nwf_scene_set(std::span<const uint8_t> bytes, uint32_t version,
                             Options options) {
  require(version <= 448,
          "NWF scene-set version not yet validated");
  Cursor r(bytes, "NWF scene set");
  NwfData out;
  // Native SceneSet reader uses these unit defaults before version5.
  out.angular_units = 1;
  ObjectReader objects(bytes, out.option_values, version, options);
  read_source_references(r, out.references, objects, version, options);
  if (version >= 5) {
    out.linear_units = r.u32();
    out.angular_units = r.u32();
  }
  if (version >= 53) {
    out.up = vector3(r);
    out.north = vector3(r);
  }
  if (version >= 109)
    out.front = vector3(r);
  r.exact();
  return out;
}
std::span<const Id> detail::path_children(const Model &m, const ModelIndex &index,
                                          Id parent, const NwfPath &p) {
  auto children = index.children(parent);
  if (!(p.flags & 64) || p.sibling < 0)
    return children;
  // The saved ordinal indexes the source group child vector. Old models
  // assign path IDs with a reverse sibling walk, independently of NWF age.
  size_t slot = static_cast<size_t>(p.sibling);
  if (slot >= children.size())
    return {};
  if (m.fragment_version < 37)
    slot = children.size() - 1 - slot;
  return children.subspan(slot, 1);
}
bool detail::match_path_fields(const NwfPath &p, const Model &m, Id id,
                               const ModelIndex &model_index,
                               bool legacy_fragments, uint32_t ignore_fields,
                               uint32_t exact_attributes) {
  if (!id && m.missing_partition())
    return false;
  const auto flags = p.flags & ~ignore_fields;
  auto ref = path_reference(m, id);
  const auto &o = resolve_object(m, ref);
  const auto &g = m.graphs[ref.graph];
  if ((flags & 1) && p.type != o.type)
    return false;
  if ((flags & 4) && p.name != resolve_string(g, o.name))
    return false;
  if (flags & 2) {
    if (o.class_name == none || o.class_name >= g.objects.size())
      return false;
    const auto &c = g.objects[o.class_name];
    if (c.strings.empty() || p.class_name != resolve_string(g, c.strings[0]))
      return false;
  }
  if (flags & 256) {
    const auto instances = model_index.instances(id);
    if (instances.size() != p.fragment_checksums.size())
      return false;
    const auto wire = m.fragment_version;
    if (wire < 5) {
      if (!early_sequence(m, instances, p.fragment_checksums))
        return false;
    } else {
      const bool reverse = wire < 28 && m.inline_projection;
      bool ordered = true;
      for (size_t i = 0; i < instances.size(); ++i) {
        const auto instance_id = instances[reverse ? instances.size() - 1 - i : i];
        const auto checksum = fragment_key(m, instance_id);
        if (!checksum)
          return false;
        if (*checksum != p.fragment_checksums[i]) {
          if (!legacy_fragments)
            return false;
          ordered = false;
        }
      }
      if (!ordered) {
        // The old PathMap can enumerate geometry references in table order
        // even when a later scene writer permuted the instance slots.
        std::vector<Id> refs;
        refs.reserve(instances.size());
        for (auto i : instances)
          refs.push_back(m.instances[i].geometry_reference);
        std::sort(refs.begin(), refs.end());
        for (size_t i = 0; i < refs.size(); ++i)
          if (m.geometry_references[refs[i]].checksum != p.fragment_checksums[i])
            return false;
      }
    }
  }
  if ((flags | exact_attributes) & (8 | 128)) {
    // The high byte holds subclass flags. PathMap takes the first stable
    // attribute of each requested kind, in node attribute order.
    auto pending = (flags | exact_attributes) & (8u | 128u);
    for (auto r : o.attributes) {
      if (r.object == none) {
        if (m.paged_metadata && r.graph >= 2 &&
            r.graph - 2 < m.paged_metadata->pages.size() &&
            m.paged_metadata->pages[r.graph - 2].status !=
                PropertyPage::Status::decoded)
          return false;
        continue;
      }
      const auto &a = resolve_object(m, r);
      const auto attributes = a.flags >> 24;
      if ((pending & 8) && (attributes & 1) &&
          (a.type == 64 || a.type == 66 || a.type == 67)) {
        if (!(flags & 8) || a.wide.empty() || a.wide[0] != p.entity)
          return false;
        pending &= ~8u;
      }
      if ((pending & 128) && attributes && (a.type == 68 || a.type == 70)) {
        if (!(flags & 128) || a.name == none ||
            p.source != resolve_string(m.graphs[r.graph], a.name))
          return false;
        pending &= ~128u;
      }
      if (!pending)
        break;
    }
    if (pending & flags)
      return false;
  }
  return true;
}
void detail::read_path_identity(Cursor &r, NwfPath &p, uint32_t flags,
                                uint64_t &remaining) {
  // Only maps with optional identity fields have a per-entry mask.
  // Fixed layouts inherit the header even when the mask is zero.
  const bool entry_mask = (flags & 0x38eu) != 0;
  p.flags = entry_mask ? r.u32() : flags;
  require((p.flags & ~flags) == 0,
          "path fields outside map mask");
  if (p.flags & 64)
    p.sibling = r.read<int32_t>();
  if (p.flags & 1)
    p.type = r.u32();
  if (p.flags & 2)
    p.class_name = r.string();
  if (p.flags & 4)
    p.name = r.string();
  if (p.flags & 512)
    p.guid = guid(r);
  if (p.flags & 8)
    p.entity = r.u64();
  if (p.flags & 128)
    p.source = r.string();
  if (p.flags & 256) {
    auto n = r.u32();
    require(n <= 1000000 && n <= remaining &&
                n <= (r.data.size() - r.pos) / 4,
            "path fragment checksum count");
    remaining -= n;
    for (uint32_t j = 0; j < n; ++j)
      p.fragment_checksums.push_back(r.u32());
  }
}
void detail::read_path_bounds(Cursor &r, NwfPath &p, uint32_t flags) {
  for (unsigned bit : {16u, 32u})
    if (flags & bit) {
      std::array<double, 6> bounds{};
      for (auto &value : bounds) {
        value = r.read<double>();
        p.bounds.push_back(value);
      }
      if (bit == 16)
        p.bounds_bit16 = bounds;
      else
        p.bounds_bit32 = bounds;
    }
}
// PathMap and PathSet share the depth/identity stream. Only PathSet
// derives its selection from the negative-depth records themselves.
static void read_path_tree(Cursor &r, uint32_t &kind, uint32_t &flags,
                           std::vector<NwfPath> &paths, uint64_t &remaining,
                           std::vector<Id> *terminals) {
  kind = r.u32();
  require(kind <= 2, "unknown NWF path map kind");
  // The table has one initial slot. It holds the aggregate root for
  // kinds 1/2, and a null pointer for an explicitly empty kind 0 map.
  flags = 0;
  paths.clear();
  paths.emplace_back();
  if (terminals && kind == 1)
    terminals->push_back(0);
  if (kind < 2)
    return;
  flags = r.u32();
  require((flags & ~0x3ffu) == 0, "unknown path map fields");
  std::vector<Id> stack{0};
  for (;;) {
    auto signed_depth = r.read<int32_t>();
    if (!signed_depth)
      break;
    require(signed_depth != INT32_MIN, "invalid path depth");
    auto depth = uint32_t(std::abs(signed_depth));
    require(depth <= stack.size() && depth < 512, "invalid NWF path depth");
    stack.resize(depth);
    require(remaining != 0 && paths.size() < 1000000,
            "NWF path map resource limit");
    --remaining;
    NwfPath p;
    p.parent = stack.back();
    read_path_identity(r, p, flags, remaining);
    p.terminal = signed_depth < 0;
    if (p.terminal)
      read_path_bounds(r, p, flags);
    auto id = static_cast<Id>(paths.size());
    paths.push_back(std::move(p));
    if (signed_depth > 0)
      stack.push_back(id);
    else if (terminals)
      terminals->push_back(id);
  }
}
void detail::read_implicit_path_map(Cursor &r, uint32_t &kind, uint32_t &flags,
                                    std::vector<NwfPath> &paths, uint64_t limit) {
  read_path_tree(r, kind, flags, paths, limit, nullptr);
}
void detail::read_implicit_path_set(Cursor &r, ImplicitPathSet &set,
                                    std::vector<Id> &ids, uint64_t &remaining) {
  require(remaining > 0, "implicit path set root limit");
  --remaining;
  ids.clear();
  read_path_tree(r, set.kind, set.flags, set.paths, remaining, &ids);
}
void decode_nwf_path_map(NwfData &out, std::span<const uint8_t> bytes) {
  Cursor r(bytes, "NWF path map");
  read_implicit_path_map(r, out.path_map_kind, out.path_map_flags, out.paths,
                         Options{}.max_objects);
  r.exact();
}
void decode_nwf_transforms(NwfData &out, std::span<const uint8_t> bytes) {
  Cursor r(bytes, "NWF fragment transform overrides");
  auto count = r.u32();
  require(count <= 1000000, "NWF transform override count limit");
  std::vector<NwfTransformOverride> records;
  records.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    NwfTransformOverride t;
    t.path = r.u32();
    t.flags = r.u32();
    unsigned size = !t.flags           ? 0
                    : (t.flags & 32)   ? 16
                    : !(t.flags & ~7u) ? 9
                    : t.flags == 16    ? 3
                                       : 12;
    t.values.reserve(size);
    for (unsigned j = 0; j < size; ++j)
      t.values.push_back(r.f64());
    records.push_back(std::move(t));
  }
  r.exact();
  out.transform_overrides = std::move(records);
}
void detail::read_dictionary_map(Cursor &r, LegacyPathDictionary &map,
                                 uint64_t &budget) {
  require(budget > 0, "legacy dictionary root limit");
  --budget;
  read_path_tree(r, map.kind, map.flags, map.paths, budget, nullptr);
}
std::shared_ptr<const LegacyPathDictionary>
detail::read_texture_spaces(Cursor &r, std::vector<NwfTextureSpace> &records,
                            uint32_t version, bool implicit_node_map,
                            const Options &options) {
  uint64_t budget = std::min<uint64_t>(1000000, options.max_objects);
  auto space = [&]() {
    TextureSpace s;
    auto type = r.u32();
    require(type <= 4, "unknown NWF texture mapping");
    s.mapping = static_cast<TextureMapping>(type);
    if (version < 428 || type == 4)
      return s;
    s.parameters_present = true;
    s.vectors.push_back(vector3(r));
    s.vectors.push_back(vector3(r));
    for (auto &v : s.rotation)
      v = r.f64();
    if (type == 2) {
      auto flag = r.u32();
      require(flag <= 1, "invalid texture cylinder boolean");
      s.cylinder_flag = flag != 0;
      s.cylinder_cap_threshold = r.f64();
    }
    if (type <= 2) {
      s.vectors.push_back(vector3(r));
      s.vectors.push_back(vector3(r));
    }
    const unsigned enums = type == 0 ? 12 : type == 2 ? 4 : 0;
    for (unsigned i = 0; i < enums; ++i)
      s.directions.push_back(r.u32());
    return s;
  };
  return read_path_dictionary(r, version, implicit_node_map, budget,
      [&](bool node, std::vector<Id> ids) {
        const auto record = static_cast<Id>(records.size());
        records.push_back({node, std::move(ids), space()});
        return record;
      });
}
static void decode_spaces(NwfData &out, std::span<const uint8_t> bytes,
                          uint32_t version, const Options &options) {
  Cursor r(bytes, "NWF texture spaces");
  std::vector<NwfTextureSpace> records;
  auto map = read_texture_spaces(r, records, version, true, options);
  r.exact();
  out.texture_spaces = std::move(records);
  out.texture_space_map = std::move(map);
}
void decode_nwf_texture_spaces(NwfData &out, std::span<const uint8_t> bytes,
                               uint32_t version) {
  decode_spaces(out, bytes, version, Options{});
}
namespace {
struct NwfSceneContextIndex {
  std::string name_space;
  size_t scene_set = 0;
  std::vector<size_t> duplicate_scene_sets;
};
struct NwfScopedChunkIndexes {
  std::optional<size_t> path_map;
  std::vector<size_t> duplicate_path_maps;
  std::vector<size_t> appearances, transforms, texture_spaces;
};
std::optional<std::string> nwf_chunk_namespace(std::string_view name,
                                              std::string_view leaf) {
  if (name == leaf)
    return std::string{};
  if (name.size() <= leaf.size() ||
      name.substr(name.size() - leaf.size()) != leaf ||
      name[name.size() - leaf.size() - 1] != '\\')
    return std::nullopt;
  return std::string(name.substr(0, name.size() - leaf.size() - 1));
}
NwfContext move_nwf_context(NwfData &&source) {
  NwfContext out;
  out.name_space = std::move(source.path_map_namespace);
  out.scene_set_chunk = source.scene_set_chunk;
  out.path_map_chunk = source.path_map_chunk;
  out.appearance_chunks = std::move(source.appearance_chunks);
  out.transform_chunks = std::move(source.transform_chunks);
  out.texture_space_chunks = std::move(source.texture_space_chunks);
  out.option_values = std::move(source.option_values);
  out.references = std::move(source.references);
  out.linear_units = source.linear_units;
  out.angular_units = source.angular_units;
  out.path_map_kind = source.path_map_kind;
  out.path_map_flags = source.path_map_flags;
  out.up = source.up;
  out.front = source.front;
  out.north = source.north;
  out.paths = std::move(source.paths);
  out.appearance_values = std::move(source.appearance_values);
  out.appearance_overrides = std::move(source.appearance_overrides);
  out.transform_overrides = std::move(source.transform_overrides);
  out.texture_spaces = std::move(source.texture_spaces);
  out.texture_space_map = std::move(source.texture_space_map);
  out.global_asset = source.global_asset;
  out.appearance_snapshots = std::move(source.appearance_snapshots);
  out.unparsed_core = std::move(source.unparsed_core);
  return out;
}
void validate_nwf_context(const NwfData &context) {
  for (const auto &a : context.appearance_overrides)
    for (auto p : a.paths)
      require(p == none || p < (a.implicit_set ? a.implicit_set->paths.size()
                                               : context.paths.size()),
              "appearance override outside its path table");
  for (const auto &t : context.transform_overrides)
    require(t.path == none || t.path < context.paths.size(),
            "transform override outside NWF path map");
}
} // namespace
NwfData Document::read_nwf_context(std::string_view requested_namespace) const {
  return read_nwf_impl(requested_namespace, false);
}
NwfData Document::read_nwf_sheet(std::string_view id) const {
  return read_nwf_impl(id, true);
}
NwfData Document::read_nwf_impl(std::string_view requested_namespace,
                                bool exact) const {
  require(chunks().size() < none, "NWF chunk directory identity limit");
  std::vector<NwfSceneContextIndex> contexts;
  std::unordered_map<std::string, size_t> by_namespace;
  for (size_t i = 0; i < chunks().size(); ++i) {
    const auto name_space =
        nwf_chunk_namespace(chunks()[i].name, "LcOpNwfSceneSet");
    if (!name_space)
      continue;
    const auto [it, inserted] =
        by_namespace.emplace(*name_space, contexts.size());
    if (inserted)
      contexts.push_back({*name_space, i, {}});
    else
      contexts[it->second].duplicate_scene_sets.push_back(i);
  }
  require(!contexts.empty(), "not an NWF scene set");

  std::unordered_map<std::string, NwfScopedChunkIndexes> scoped_chunks;
  for (const auto &context : contexts)
    scoped_chunks.try_emplace(context.name_space);
  for (size_t i = 0; i < chunks().size(); ++i) {
    const auto &name = chunks()[i].name;
    auto add = [&](std::string_view leaf, auto accept) {
      const auto name_space = nwf_chunk_namespace(name, leaf);
      if (!name_space)
        return;
      const auto it = scoped_chunks.find(*name_space);
      if (it != scoped_chunks.end())
        accept(it->second);
    };
    add("LcOpNwfPathMap", [&](auto &index) {
      if (index.path_map)
        index.duplicate_path_maps.push_back(i);
      else
        index.path_map = i;
    });
    add("LcOpShadFragMaterialElement",
        [&](auto &index) { index.appearances.push_back(i); });
    add("LcOpShadFragTransformElement2",
        [&](auto &index) { index.transforms.push_back(i); });
    add("LcOpTextureSpaceElement",
        [&](auto &index) { index.texture_spaces.push_back(i); });
  }

  // The ordinary saved project is the cache namespace. Sheet-scoped contexts
  // remain available separately and keep their selector IDs local.
  size_t primary = 0;
  if (!exact && requested_namespace.empty()) {
    for (size_t i = 0; i < contexts.size(); ++i)
      if (contexts[i].name_space == "cache") {
        primary = i;
        break;
      }
  } else {
    const auto found = std::find_if(
        contexts.begin(), contexts.end(), [&](const auto &context) {
          return context.name_space == requested_namespace;
        });
    require(found != contexts.end(), "NWF context namespace not found: " +
                                         std::string(requested_namespace));
    require(!exact || found->duplicate_scene_sets.empty(),
            "ambiguous NWF sheet namespace");
    primary = static_cast<size_t>(found - contexts.begin());
  }
  auto parse_context = [&](size_t context_index) {
    const auto &index = contexts.at(context_index);
    const auto &scoped = scoped_chunks.at(index.name_space);
    NwfData data = decode_nwf_scene_set(read_chunk(index.scene_set), version(),
                                        options());
    data.path_map_namespace = index.name_space;
    data.scene_set_chunk = static_cast<Id>(index.scene_set);
    for (size_t duplicate : index.duplicate_scene_sets)
      data.unparsed_core.push_back("duplicate SceneSet at chunk " +
                                   std::to_string(duplicate) +
                                   " in namespace '" + index.name_space +
                                   "'; native first-match chunk selected");

    if (!scoped.duplicate_path_maps.empty())
      data.unparsed_core.push_back(
          "duplicate PathMap in namespace '" + index.name_space +
          "'; native first-match chunk selected at chunk " +
          std::to_string(scoped.duplicate_path_maps.front()));
    if (scoped.path_map) {
      data.path_map_chunk = static_cast<Id>(*scoped.path_map);
      auto bytes = read_chunk(*scoped.path_map);
      Cursor paths(bytes, "NWF path map");
      read_implicit_path_map(paths, data.path_map_kind, data.path_map_flags,
                             data.paths, options().max_objects);
      paths.exact();
    }
    auto appearance_budget = options().max_objects;
    for (const auto i : scoped.appearances) {
      read_nwf_appearances(data, read_chunk(i), version(), options(),
                           &appearance_budget);
      data.appearance_snapshots.back().chunk = static_cast<Id>(i);
      data.appearance_chunks.push_back(static_cast<Id>(i));
    }
    for (const auto i : scoped.transforms) {
      NwfData snapshot;
      decode_nwf_transforms(snapshot, read_chunk(i));
      const auto count = snapshot.transform_overrides.size();
      require(count <= options().max_objects &&
                  data.transform_overrides.size() <= options().max_objects - count,
              "NWF transform context resource limit");
      for (auto &t : snapshot.transform_overrides)
        t.chunk = static_cast<Id>(i);
      if (data.transform_chunks.empty())
        data.transform_overrides = std::move(snapshot.transform_overrides);
      else
        for (auto &t : snapshot.transform_overrides)
          data.transform_overrides.push_back(std::move(t));
      data.transform_chunks.push_back(static_cast<Id>(i));
    }
    for (const auto i : scoped.texture_spaces) {
      decode_spaces(data, read_chunk(i), version(), options());
      data.texture_space_chunks.push_back(static_cast<Id>(i));
    }
    validate_nwf_context(data);
    return data;
  };

  NwfData out = parse_context(primary);
  out.parsed_chunks.assign(chunks().size(), false);
  out.parsed_chunks[out.scene_set_chunk] = true;
  if (out.path_map_chunk != none)
    out.parsed_chunks[out.path_map_chunk] = true;
  for (const auto id : out.appearance_chunks)
    out.parsed_chunks[id] = true;
  for (const auto id : out.transform_chunks)
    out.parsed_chunks[id] = true;
  for (const auto id : out.texture_space_chunks)
    out.parsed_chunks[id] = true;
  for (size_t i = 0; i < contexts.size(); ++i) {
    if (i == primary)
      continue;
    if (exact || !requested_namespace.empty())
      continue;
    auto context = parse_context(i);
    out.parsed_chunks[context.scene_set_chunk] = true;
    if (context.path_map_chunk != none)
      out.parsed_chunks[context.path_map_chunk] = true;
    for (const auto id : context.appearance_chunks)
      out.parsed_chunks[id] = true;
    for (const auto id : context.transform_chunks)
      out.parsed_chunks[id] = true;
    for (const auto id : context.texture_space_chunks)
      out.parsed_chunks[id] = true;
    out.additional_contexts.push_back(move_nwf_context(std::move(context)));
  }

  // The file-level XRef table is independent of the sheet namespace. Match
  // native FindChunk's first exact-name lookup and leave duplicates visible.
  bool have_xref = false;
  for (size_t i = 0; i < chunks().size(); ++i)
    if (chunks()[i].name == "LcOpXRefTable") {
      if (have_xref) {
        out.unparsed_core.push_back(
            "duplicate root XRefTable; native first-match chunk selected");
        continue;
      }
      have_xref = true;
      auto b = read_chunk(i);
      Cursor r(b);
      auto table = read_xref_table(r, options());
      r.exact();
      out.xref_json = std::move(table.json);
      out.saved_filename = std::move(table.saved_filename);
      out.path_remaps = std::move(table.path_remaps);
      out.parsed_chunks[i] = true;
    }
  return out;
}
NwfData Document::read_nwf() const { return read_nwf_context({}); }
} // namespace nwd
