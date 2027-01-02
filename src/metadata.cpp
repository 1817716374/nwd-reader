#include "internal.hpp"
#include "inline_shader.hpp"
#include <nwd/attributes.hpp>
#include <charconv>
#include <limits>
#include "xref_string.hpp"
#include <map>
#include "spatial_rules.hpp"
#include "geometry_resources.hpp"
#include "shape_fields.hpp"
#include "legacy_cs.hpp"
namespace nwd::detail {
static bool plot_type(uint32_t);
static bool name_type(uint32_t type) { return type == 52 || type == 82; }
enum NameChange : Id {
  display_from_internal = 1,
  internal_from_display = 2,
  display_replaced = 4,
  internal_replaced = 8
};
class GraphReader {
  Cursor r;
  ObjectGraph &graph;
  Id graph_id;
  uint32_t version;
  const Options &options;
  bool root_partition;
  std::optional<GeometryStreamContext> geometry_context;
  struct ActiveNode {
    Id id;
    ActiveNode *previous;
  };
  ActiveNode *active_node = nullptr;
  std::vector<Id> ids;
  std::vector<std::pair<uint32_t, Id>> *wire_objects = nullptr;
  std::unordered_map<std::string, Id> strings;
  unsigned depth = 0;
  uint64_t url_budget;
  uint64_t name_budget = options.max_decoded_chunk;
  std::optional<std::span<const SchemaDefinition>> schema_table;
  uint64_t schema_budget, plot_budget;
  size_t spatial_nodes = 0;
  GeometryObjectArena &geometry_arena() {
    if (!geometry_context)
      throw UnsupportedLayout(
          "geometry object requires explicit stream context");
    if (!graph.geometry_arena)
      graph.geometry_arena = std::make_shared<GeometryObjectArena>();
    return *graph.geometry_arena;
  }
  template <class T>
  const T &geometry_owner(const std::vector<T> &table, Id id) {
    auto it = std::lower_bound(
        table.begin(), table.end(), id,
        [](const T &value, Id owner) { return value.owner < owner; });
    require(it != table.end() && it->owner == id,
            "geometry object has no completed payload");
    return *it;
  }
  uint32_t count() {
    auto n = r.u32();
    require(n <= options.max_objects, "metadata count resource limit");
    return n;
  }
  void check_geometry(const GeometryObjectArena &arena, Id id) {
    const auto type = graph.objects[id].type;
    if (special_geometry_type(type)) {
      require(geometry_owner(arena.special, id).data.type == type,
              "cyclic or incomplete geometry object");
    } else {
      require(type >= 94 && type <= 96, "expected a geometry object");
      (void)geometry_owner(arena.primitives, id);
    }
  }
  void validate_primitive_attributes(const GeometryPrimitiveObject &value,
                                     bool legacy = false) {
    auto &arena = *graph.geometry_arena;
    for (unsigned slot = 0; slot < 3; ++slot) {
      const auto id = value.attributes[slot];
      if (id == none)
        continue;
      const auto &a = geometry_owner(arena.attributes, id).data;
      require(legacy || graph.objects[id].type == a.type,
              "legacy array in a modern checked geometry reference");
      require(slot == 0   ? a.type == 61
              : slot == 1 ? a.type == 59 || a.type == 100
                          : a.type >= 56 && a.type <= 58,
              "primitive attribute object type");
      require(a.indices.size() >= value.vertex_count,
              "primitive attribute slot mismatch");
    }
  }
  Id str(uint32_t limit = UINT32_MAX) {
    r.align(4);
    require(r.pos + 4 <= r.data.size(), "truncated string length");
    uint32_t n;
    std::memcpy(&n, r.data.data() + r.pos, 4);
    if (n == UINT32_MAX) {
      r.pos += 4;
      return none;
    }
    require(n <= limit, "metadata string length limit");
    return intern(r.string());
  }
  Id intern(std::string s) {
    auto it = strings.find(s);
    if (it != strings.end())
      return it->second;
    require(graph.strings.size() < none, "metadata string ID limit");
    Id i = static_cast<Id>(graph.strings.size());
    graph.strings.push_back(s);
    strings.emplace(std::move(s), i);
    return i;
  }
  // ReadStub is registered under LcOaRefMultiString (52). Retain the
  // original pair even when a converted value is needed for comparisons.
  void read_name(Object &o) {
    constexpr uint32_t name_limit = 0x1000000;
    const Id label = str(name_limit);
    const Id key = version < 3 ? none : str(name_limit);
    o.strings = {label, key};
    Id display = label, internal = key, changes = 0;
    auto convert = [&](Id id, bool narrow, Id flag) {
      auto raw = resolve_string(graph, id);
      if (raw.empty() || (narrow && version >= 407))
        return id;
      if (std::none_of(raw.begin(), raw.end(),
                       [](unsigned char x) { return x >= 128; }))
        return id;
      raw = raw.substr(0, raw.find('\0'));
      auto wide = xref_string(raw);
      // A valid narrow key is never re-encoded, even when it contains
      // a separately encoded surrogate pair.
      if (narrow && wide.valid)
        return id;
      auto utf8 = xref_utf8(wide.value);
      if (utf8 == raw)
        return id;
      if (!wide.valid)
        changes |= flag;
      require(utf8.size() <= name_budget, "converted metadata name byte limit");
      name_budget -= utf8.size();
      return intern(std::move(utf8));
    };
    display = convert(label, false, display_replaced);
    internal = convert(key, true, internal_replaced);
    auto empty = [&](Id id) {
      auto text = resolve_string(graph, id);
      return text.empty() || text.front() == '\0';
    };
    if (display == none && !empty(internal)) {
      display = convert(internal, false, display_replaced);
      changes |= display_from_internal;
    }
    if (empty(internal) && !empty(display)) {
      internal = display;
      changes |= internal_from_display;
    }
    if (display != label || internal != key)
      o.integers = {display, internal, changes};
  }
  Id name_ref() {
    const auto id = object();
    require(id == none || name_type(graph.objects[id].type),
            "metadata name reference type");
    return id;
  }
  Reference ref() { return {graph_id, object()}; }
  Reference legacy_base_ref(bool nullable) {
    const auto result = ref();
    if (result.object == none) {
      require(nullable, "null obsolete BaseVector entry");
      return result;
    }
    for (auto node = active_node; node; node = node->previous)
      if (node->id == result.object)
        return result;
    // Confirmed LcOaBase subclass registrations. Raw GL objects, names and
    // obsolete modification records occupy the same wire table but are not
    // Base objects. Keep unverified/new class registrations explicit.
    switch (graph.objects[result.object].type) {
    case 14:
    case 15:
    case 16:
    case 17:
    case 22:
    case 25:
    case 27:
    case 28:
    case 29:
    case 31:
    case 32:
    case 33:
    case 35:
    case 36:
    case 38:
    case 39:
    case 40:
    case 41:
    case 43:
    case 53:
    case 63:
    case 64:
    case 66:
    case 67:
    case 68:
    case 70:
    case 71:
    case 72:
    case 74:
    case 76:
    case 77:
    case 79:
    case 84:
    case 86:
    case 88:
    case 92:
    case 97:
    case 98:
    case 99:
    case 106:
    case 180:
    case 184:
      return result;
    default:
      throw UnsupportedLayout(
          "unverified obsolete Base reference class " +
          std::to_string(graph.objects[result.object].type));
    }
  }
  void explicit_names(Object &o) {
    o.name = str();
    o.class_name = name_ref();
  }
  void scene_base(Object &o) {
    if (version >= 22)
      explicit_names(o);
  }
  void common(Object &o) {
    scene_base(o);
    o.flags = r.u32();
  }
  void explicit_attribute(Object &o, unsigned obsolete) {
    common(o);
    // Keep the retired prefix separate from the active numeric fields.
    if (version == 0 && obsolete) {
      o.wide.reserve(obsolete);
      for (unsigned i = 0; i < obsolete; ++i)
        o.wide.push_back(std::bit_cast<uint64_t>(r.f64()));
    }
    if (version < 22)
      explicit_names(o);
  }
  void common_light(Object &o) {
    o.integers.push_back(r.u32());
    if (version >= 252)
      o.references.push_back(ref());
    if (version >= 5)
      o.flags = r.u32();
    else {
      // CommonLight used a standalone eye Boolean before the packed word.
      o.integers.push_back(r.u32());
      o.flags = o.integers.back() != 0;
    }
  }
  void doubles(Object &o, unsigned n) {
    for (unsigned j = 0; j < n; ++j)
      o.numbers.push_back(r.f64());
  }
  Shader shader() {
    Shader s;
    s.name = str();
    auto n = count();
    for (uint32_t j = 0; j < n; ++j) {
      ShaderArgument a;
      a.name = str();
      a.value = inline_shader_value(r, [&] { return str(); });
      s.arguments.push_back(std::move(a));
    }
    return s;
  }
  ProteinProperty protein(Id owner) {
    ProteinProperty p;
    p.type = r.u32();
    p.flags = r.u32();
    p.name = str();
    p.count = count();
    p.enabled = r.u32() != 0;
    auto n = version >= 242 ? count() : 1;
    for (uint32_t j = 0; j < n; ++j) {
      const auto connection = ref();
      require(connection.object == none ||
                  graph.objects[connection.object].type == 182,
              "Protein connection asset type");
      p.connections.push_back(connection);
    }
    switch (p.type) {
    case 0:
    case 11:
      break;
    case 1: {
      auto b = r.raw(p.count);
      p.bytes.assign(b.begin(), b.end());
      break;
    }
    case 2:
    case 6:
      p.integers.push_back(r.read<int32_t>());
      break;
    case 7:
      for (uint32_t j = 0; j < p.count; ++j)
        p.integers.push_back(r.read<int32_t>());
      break;
    case 3:
    case 4:
    case 8:
    case 9: {
      uint64_t n = p.type == 8 ? 1
                               : uint64_t(p.count) * (p.type == 3   ? 3
                                                      : p.type == 4 ? 4
                                                                    : 1);
      require(n <= options.max_objects, "protein array limit");
      for (uint64_t j = 0; j < n; ++j)
        p.numbers.push_back(r.f64());
      break;
    }
    case 5:
    case 10:
    case 12:
      p.strings.push_back(str());
      break;
    case 16:
      if (version >= 242)
        p.strings.push_back(str());
      break;
    case 13:
      for (uint32_t j = 0; j < p.count; ++j) {
        auto name = str();
        p.strings.push_back(name);
        auto embedded = r.u32();
        require(embedded <= 1, "invalid protein URI embedded flag");
        if (embedded) {
          auto file = read_embedded_asset(
              r, name == none ? std::string{} : graph.strings[name], owner, j);
          p.embedded_files.push_back(
              static_cast<Id>(graph.embedded_files.size()));
          graph.embedded_files.push_back(std::move(file));
        }
      }
      break;
    case 14: {
      auto file = read_embedded_asset(r, {}, owner, 0);
      p.embedded_files.push_back(static_cast<Id>(graph.embedded_files.size()));
      graph.embedded_files.push_back(std::move(file));
      break;
    }
    case 15:
      if (version < 242)
        break;
      p.integers.push_back(r.read<int32_t>());
      for (uint32_t j = 0; j < p.count; ++j) {
        p.integers.push_back(r.read<int32_t>());
        p.strings.push_back(str());
      }
      break;
    default:
      r.fail("unsupported protein property type " + std::to_string(p.type));
    }
    return p;
  }
  Value value() {
    return read_data_value(r, [&] { return str(); }, [&] { return ref(); });
  }
  void animation(uint32_t type, Id owner) {
    const auto slot = graph.animation_objects.size();
    graph.animation_objects.emplace_back();
    graph.animation_objects[slot].owner = owner;
    graph.animation_objects[slot].kind = static_cast<AnimationObjectKind>(type);
    AnimationObject out;
    out.owner = owner;
    out.kind = static_cast<AnimationObjectKind>(type);
    auto path = [&](std::array<bool, 2> &nulls) {
      auto first = r.string(&nulls[0]);
      auto second = r.string(&nulls[1]);
      return std::pair(std::move(first), std::move(second));
    };
    auto boolean = [&] {
      auto raw = r.u32();
      require(raw <= 1, "animation object boolean");
      return raw != 0;
    };
    auto selection = [&](SavedSelection &v) {
      read_find_selection(r, v, options.max_objects, version);
    };
    switch (type) {
    case 150:
    case 154:
    case 163:
    case 165: {
      auto &v = out.value.emplace<AnimationPathRecord>();
      v.item_path = path(v.item_path_nulls);
      if (type != 150)
        v.mode = r.read<int32_t>();
      break;
    }
    case 151:
    case 162: {
      auto &v = out.value.emplace<AnimationVariableRecord>();
      v.name = r.string();
      if (type == 162)
        v.operation = r.read<int32_t>();
      v.value = value();
      if (type == 151)
        v.operation = r.read<int32_t>();
      break;
    }
    case 152:
    case 164: {
      auto &v = out.value.emplace<AnimationTimeRecord>();
      v.delay = r.f64();
      if (type == 164)
        v.mode = r.read<int32_t>();
      break;
    }
    case 153: {
      auto &v = out.value.emplace<AnimationPlayRecord>();
      v.animation_path = path(v.animation_path_nulls);
      v.finish = boolean();
      v.start_type = r.read<int32_t>();
      v.end_type = r.read<int32_t>();
      v.start_time = r.f64();
      v.end_time = r.f64();
      break;
    }
    case 155:
    case 156:
      out.value.emplace<AnimationTextRecord>().text = r.string();
      break;
    case 157: {
      auto &v = out.value.emplace<AnimationPropertyRecord>();
      selection(v.selection);
      v.variable = r.string();
      v.category = r.string();
      v.property = r.string();
      break;
    }
    case 158: {
      auto &v = out.value.emplace<AnimationKeyRecord>();
      v.key = r.read<uint16_t>();
      v.mode = r.read<int32_t>();
      break;
    }
    case 159: {
      auto &v = out.value.emplace<AnimationSphereRecord>();
      for (auto &x : v.center)
        x = r.f64();
      v.radius = r.f64();
      break;
    }
    case 160: {
      auto &v = out.value.emplace<AnimationSelectionSphereRecord>();
      selection(v.selection);
      v.radius = r.f64();
      break;
    }
    case 161: {
      auto &v = out.value.emplace<AnimationHotspotRecord>();
      v.hotspot = ref();
      if (v.hotspot.object != none) {
        auto target = graph.objects.at(v.hotspot.object).type;
        require(target == 159 || target == 160,
                "animation hotspot reference type");
      }
      v.mode = r.read<int32_t>();
      break;
    }
    case 166: {
      auto &v = out.value.emplace<AnimationCollisionRecord>();
      selection(v.selection);
      v.gravity = boolean();
      break;
    }
    case 167:
      break;
    default:
      r.fail("unsupported animation object type");
    }
    // Reserving the slot before following references keeps owners sorted even
    // when an event contains another animation object (its hotspot).
    graph.animation_objects[slot] = std::move(out);
  }

  // Track identities only while reading an inline object stream. The same
  // subtree may appear on several expanded paths but its body is read once.
  std::vector<Id> spatial_parents;
  void check_inline_parent(Id object, Id owner, Id child, size_t offset) {
    auto &report = *graph.legacy_spatial_attachments;
    if (!report.first_conflict && object < spatial_parents.size() &&
        spatial_parents[object] != none)
      report.first_conflict = LegacySpatialConflict{
          object, spatial_parents[object], owner, child, offset};
  }
  void attach_inline(Id object, Id owner) {
    auto &report = *graph.legacy_spatial_attachments;
    if (report.first_conflict)
      return;
    if (object >= spatial_parents.size())
      spatial_parents.resize(size_t(object) + 1, none);
    auto &first = spatial_parents[object];
    if (first == none) {
      first = owner;
      ++report.distinct_objects;
    } else {
      ++report.delayed_reuses;
    }
  }
  void inline_spatial_children(Object &o, Id owner) {
    if (!graph.legacy_spatial_attachments)
      graph.legacy_spatial_attachments.emplace();
    const auto n = count();
    // A non-null child needs at least a reference token and an object ID.
    require(n <= (r.data.size() - r.pos) / 8, "truncated legacy spatial list");
    o.children.reserve(n);
    for (Id j = 0; j < n; ++j) {
      r.align(4);
      const auto offset = r.pos;
      const auto child = object();
      require(child != none, "null legacy spatial child");
      const auto type = graph.objects[child].type;
      require(o.type == 2 ? type == 13 : type == 1 || type == 2 || type == 13,
              "legacy spatial child type");
      check_inline_parent(child, owner, j, offset);
      // A group constructs a one-shape leaf before reading its next child.
      if (o.type == 1 && type == 13)
        attach_inline(child, owner);
      o.children.push_back(child);
    }
    // SetChildren runs once after the whole list. No second parent check.
    for (const Id child : o.children)
      if (o.type == 2 || graph.objects[child].type != 13)
        attach_inline(child, owner);
  }
  Id spatial_child(Id parent_tag) {
    require(++depth < 512, "spatial child recursion limit");
    struct Guard {
      unsigned &d;
      ~Guard() { --d; }
    } guard{depth};
    require(version >= 28, "tagged spatial children before version28");
    const uint32_t tag = r.u32(); // native ReadEnum
    check_spatial_tag(version, parent_tag, tag);
    require(spatial_nodes < options.max_objects &&
                graph.spatial_children.size() < none,
            "spatial child resource limit");
    const Id id = static_cast<Id>(graph.spatial_children.size());
    graph.spatial_children.push_back({});
    graph.spatial_children[id].tag = tag;
    if (tag == 1 || tag == 4) {
      // Keep the partition fragment slot separate from graph object IDs.
      graph.spatial_children[id].stream_table_index = r.u32();
      ++spatial_nodes;
      return id;
    }
    if (tag == 2 || tag == 3 || tag == 5) {
      const uint32_t n = count();
      if (tag == 5)
        require(n <= 7, "dynamic spatial group child count");
      require(uint64_t(graph.spatial_child_edges.size()) + n <=
                  options.max_objects &&
                  uint64_t(graph.spatial_child_edges.size()) + n <= none,
              "spatial child edge resource limit");
      const auto first = static_cast<uint32_t>(graph.spatial_child_edges.size());
      graph.spatial_child_edges.resize(size_t(first) + n, none);
      graph.spatial_children[id].first_child = first;
      graph.spatial_children[id].child_count = n;
      ++spatial_nodes;
      for (uint32_t i = 0; i < n; ++i) {
        const Id child = spatial_child(tag);
        graph.spatial_child_edges[first + i] = child;
      }
      return id;
    }
    r.fail("invalid tagged spatial child");
  }

  void spatial_child_list(Id owner) {
    const uint32_t n = count(); // native ReadArraySize32
    require(uint64_t(graph.spatial_child_edges.size()) + n <=
                options.max_objects &&
                uint64_t(graph.spatial_child_edges.size()) + n <= none,
            "spatial child edge resource limit");
    const auto first = static_cast<uint32_t>(graph.spatial_child_edges.size());
    graph.spatial_child_edges.resize(size_t(first) + n, none);
    const Id parent_tag = graph.objects[owner].type == 1 ? 3 : 2;
    for (uint32_t i = 0; i < n; ++i) {
      const Id child = spatial_child(parent_tag);
      graph.spatial_child_edges[first + i] = child;
    }
    graph.spatial_child_lists.push_back({owner, first, n});
  }

  uint64_t copy_bytes = options.max_decoded_chunk;
  uint64_t copy_budget = options.max_objects;
  bool private_copy = false;
  void read_copy(Object &o, const std::string &element,
                 LegacyElementCopy *local, uint64_t &budget) {
    if (element == "LcOpShadOverridesElement") {
      std::shared_ptr<OverridePathMap> map;
      if (local) {
        map = std::make_shared<OverridePathMap>();
        require(budget > 0, "saved override map limit");
        read_implicit_path_map(r, map->kind, map->flags, map->paths,
                               budget - 1);
        for (const auto &path : map->paths) {
          require(budget > path.fragment_checksums.size(), "saved path budget");
          budget -= 1 + path.fragment_checksums.size();
        }
        local->node_map = map;
      }
      for (;;) {
        const auto flags = r.u32();
        if (!flags)
          break;
        require(budget != 0, "node override count limit");
        --budget;
        const Id link = r.u32();
        if (local) {
          require(link == none || link < local->node_map->paths.size(),
                  "saved path outside copy map");
          map->links.push_back(link);
        }
        o.integers.push_back(flags);
        o.integers.push_back(link);
      }
    } else if (element == "LcOpShadFragMaterialElement") {
      const auto n = count();
      require(n <= budget, "saved material group limit");
      budget -= n;
      o.integers.push_back(n);
      for (uint32_t j = 0; j < n; ++j) {
        auto appearance = ref();
        require(appearance.object != none &&
                    graph.objects[appearance.object].type == 55,
                "saved material override appearance type");
        o.references.push_back(appearance);
        if (local) {
          auto set = std::make_shared<ImplicitPathSet>();
          std::vector<Id> selected;
          read_implicit_path_set(r, *set, selected, budget);
          local->material_sets.push_back(std::move(set));
          o.integers.push_back(static_cast<Id>(selected.size()));
          o.integers.insert(o.integers.end(), selected.begin(), selected.end());
        } else {
          const auto paths = fragment_link_count(
              r, version, std::min<uint64_t>(options.max_objects, budget));
          budget -= paths;
          o.integers.push_back(paths);
          for (uint32_t k = 0; k < paths; ++k)
            o.integers.push_back(r.u32());
        }
      }
      if (version >= 438)
        o.references.push_back(ref());
    } else {
      throw UnsupportedLayout("element record copy " + element);
    }
  }
  void read_element(Object &o, Id owner) {
    require(!private_copy && version >= 3, "invalid element record context");
    const Id name = str();
    o.strings.push_back(name);
    if (name == none)
      return;
    // Nested appearance reads can reallocate the graph's string table.
    const auto element = graph.strings[name];
    if (version >= 34) {
      read_copy(o, element, nullptr, copy_budget);
      return;
    }
    LegacyElementCopy local;
    local.owner = owner;
    local.version = version;
    if (version == 33) {
      read_copy(o, element, &local, copy_budget);
    } else {
      auto &partition = local.partition.emplace();
      read_inline_path(r, partition, copy_budget);
      require(partition.inline_size >= 0, "invalid element partition size");
      Bytes packed;
      constexpr int32_t page = 4064;
      for (;;) {
        const auto length = r.read<int32_t>();
        require(length >= -1 && length <= page, "invalid element page size");
        if (length <= 0) {
          local.terminator = length;
          break;
        }
        require(local.page_sizes.empty() || local.page_sizes.back() == page,
                "short nonfinal element page");
        require(copy_budget &&
                    packed.size() + length <= options.max_decoded_chunk,
                "element page budget");
        --copy_budget;
        local.page_sizes.push_back(length);
        auto bytes = r.raw(length);
        packed.insert(packed.end(), bytes.begin(), bytes.end());
      }
      require(!packed.empty(), "empty compressed element copy");
      auto plain = inflate_one(packed, copy_bytes);
      require(plain.consumed == packed.size(), "trailing element stream data");
      local.decoded_bytes = plain.bytes.size();
      copy_bytes -= local.decoded_bytes;
      // Begin(false, false): headerless zlib with independent alignment and
      // object numbering. Keep the resulting graph IDs unique in SavedItems.
      GraphReader inner(plain.bytes, graph, graph_id, version, options);
      inner.private_copy = true;
      inner.read_copy(o, element, &local, copy_budget);
      inner.r.exact();
    }
    graph.legacy_element_copies.push_back(std::move(local));
  }
  void plot(Object &, Id);
public:
  GraphReader(std::span<const uint8_t> b, ObjectGraph &g, Id gid, uint32_t ver,
              const Options &op, bool root = false,
              const GeometryStreamContext *context = nullptr,
              std::vector<std::pair<uint32_t, Id>> *wire = nullptr,
              std::optional<std::span<const SchemaDefinition>> schemas = {})
      : r(b, "metadata graph " + std::to_string(gid)), graph(g), graph_id(gid),
        version(ver), options(op), root_partition(root),
        geometry_context(context ? std::optional(*context) : std::nullopt),
        wire_objects(wire), url_budget(op.max_objects),
        schema_table(schemas || !context ? schemas : context->schemas),
        schema_budget(op.max_objects), plot_budget(op.max_decoded_chunk) {
    require(!context || context->version == version,
            "geometry context version mismatch");
  }
  Id object() {
    require(++depth < 512, "metadata recursion limit");
    struct Guard {
      unsigned &d;
      ~Guard() { --d; }
    } guard{depth};
    size_t start = r.pos;
    uint32_t id = r.u32();
    if (id == 0)
      return none;
    if (id == 1) {
      id = r.u32();
      require(id < ids.size() && ids[id] != none,
              "missing metadata object reference");
      return ids[id];
    }
    if (id < 100 || id >= options.max_objects)
      r.fail("metadata ID limit: " + std::to_string(id));
    if (id >= ids.size())
      ids.resize(id + 1, none);
    if (ids[id] != none)
      r.fail("duplicate metadata ID " + std::to_string(id));
    require(graph.objects.size() < std::min<uint64_t>(options.max_objects, none),
            "metadata graph object limit");
    Id index = static_cast<Id>(graph.objects.size());
    ids[id] = index;
    graph.objects.emplace_back();
    Object o;
    o.type = r.u32();
    o.stream_offset = start;
    // Publish the saved class identity before nested fields can refer back to
    // this object. Payload completion is still checked by the sparse arenas.
    graph.objects[index].type = o.type;
    if (wire_objects)
      wire_objects->emplace_back(id, index);
    switch (o.type) {
    case 3: {
      auto &arena = geometry_arena();
      arena.legacy_materials.push_back(read_legacy_material(r, index));
      break;
    }
    case 4: {
      auto &arena = geometry_arena();
      const auto slot = arena.legacy_appearances.size();
      arena.legacy_appearances.emplace_back();
      LegacyAppearanceObject value;
      value.owner = index;
      const uint64_t low = r.u32(), high = r.u32();
      value.excluded_fields = low | (high << 32);
      const auto present = ~value.excluded_fields;
      if (present & ~uint64_t(0x03000600))
        throw UnsupportedLayout("legacy appearance field mask");
      for (unsigned i = 0; i < 2; ++i) {
        if (present & (uint64_t(1) << (24 + i))) {
          const auto material = object();
          require((i == 1 && material == none) ||
                      (material != none && graph.objects[material].type == 3),
                  "legacy appearance material type");
          value.materials[i] = material;
          o.references.push_back({graph_id, material});
        }
      }
      if (present & (1u << 9))
        value.saved_boolean = r.u32();
      if (present & (1u << 10))
        value.saved_enum = r.u32();
      arena.legacy_appearances[slot] = std::move(value);
      break;
    }
    case 5: {
      auto &arena = geometry_arena();
      auto value = read_coordinate_payload(
          r, true,
          std::min<uint64_t>(options.max_objects,
                             options.max_decoded_chunk / (3 * sizeof(float))));
      arena.coordinates.push_back(
          {index, std::move(value.values), std::move(value.indices), {}});
      break;
    }
    case 6:
    case 8:
    case 9:
    case 10: {
      auto &arena = geometry_arena();
      const auto type = o.type == 6   ? 59u
                        : o.type == 8 ? 56u
                        : o.type == 9 ? 57u
                                      : 61u;
      auto value = read_legacy_float_attribute(r, type, options.max_objects);
      arena.attributes.push_back({index, std::move(value)});
      break;
    }
    case 7:
    case 11:
      throw UnsupportedLayout("unresolved legacy cs array type " +
                              std::to_string(o.type));
    case 12: {
      auto &arena = geometry_arena();
      const auto slot = arena.legacy_geometries.size();
      arena.legacy_geometries.emplace_back();
      LegacyGeometryObject value;
      value.owner = index;
      value.enums[0] = r.u32();
      value.saved_integer = r.read<int32_t>();
      for (unsigned i = 1; i < 4; ++i)
        value.enums[i] = r.u32();
      for (auto &ref : value.references) {
        ref = object();
        o.references.push_back({graph_id, ref});
      }
      value.enums[4] = r.u32();
      const auto n = count();
      const auto raw = r.raw(uint64_t(n) * sizeof(int32_t));
      value.saved_lengths.resize(n);
      if (n)
        std::memcpy(value.saved_lengths.data(), raw.data(), raw.size());
      auto &primitive = value.primitive;
      primitive.owner = index;
      primitive.type = 94;
      primitive.strip_encoding.lengths = StripEncoding::Lengths::int32;
      primitive.coordinates = value.references[0];
      primitive.attributes = {value.references[3], value.references[1],
                              value.references[2]};
      uint64_t used = 0;
      primitive.lengths.reserve(n);
      for (auto saved : value.saved_lengths) {
        // Native Arrayus::SetArray(Arrayi) takes each low16 bits. Preserve
        // both.
        const auto length = static_cast<uint16_t>(saved);
        primitive.lengths.push_back(length);
        used += length;
      }
      const auto vertices =
          primitive.coordinates == none
              ? 0
              : geometry_owner(arena.coordinates, primitive.coordinates)
                    .indices.size();
      require(used <= vertices, "legacy strips exceed coordinate slots");
      primitive.vertex_count = static_cast<uint32_t>(used);
      validate_primitive_attributes(primitive, true);
      arena.legacy_geometries[slot] = std::move(value);
      break;
    }
    case 93: {
      auto &arena = geometry_arena();
      const auto slot = arena.references.size();
      arena.references.emplace_back();
      GeometryReferenceObject value;
      value.owner = index;
      value.uses_store = geometry_context->reference_uses_store();
      if (!value.uses_store) {
        value.inline_geometry = object();
        require(value.inline_geometry != none,
                "null inline geometry reference");
        check_geometry(arena, value.inline_geometry);
        o.references.push_back({graph_id, value.inline_geometry});
      }
      value.user_fields_present = version >= 2;
      value.checksum_present = version >= 5;
      value.fields = read_geometry_reference_user(r, version);
      value.data_id = r.u32();
      if (value.uses_store && geometry_context->geometry_record_count) {
        require(value.data_id &&
                    value.data_id <= *geometry_context->geometry_record_count,
                "geometry reference outside source record table");
        value.store_range_checked = true;
      }
      arena.references[slot] = std::move(value);
      break;
    }
    case 14:
    case 15:
    case 16:
    case 17: {
      auto value = read_run_transform_fields(r, o.type, version);
      const auto n = o.type == 14   ? 3u
                     : o.type == 15 ? 7u
                     : o.type == 16 ? 8u
                                    : 16u;
      o.numbers.assign(value.values.begin(), value.values.begin() + n);
      break;
    }
    case 60: {
      auto &arena = geometry_arena();
      auto value = read_coordinate_payload(
          r, !(geometry_context->compression.flags & 1),
          std::min<uint64_t>(options.max_objects,
                             options.max_decoded_chunk / (3 * sizeof(float))));
      arena.coordinates.push_back({index, std::move(value.values),
                                   std::move(value.indices),
                                   std::move(value.quantization)});
      break;
    }
    case 56:
    case 57:
    case 58:
    case 59:
    case 61:
    case 100: {
      auto &arena = geometry_arena();
      const auto start = r.pos;
      if (o.type >= 56 && o.type <= 58)
        (void)r.u32();
      const int64_t slots = r.read<int32_t>();
      r.pos = start;
      const uint64_t n = slots < 0 ? -slots : slots;
      require(n <= options.max_objects && n <= 100000000,
              "geometry attribute slot limit");
      auto value = read_geometry_attribute_payload(
          r, o.type, static_cast<uint32_t>(n), *geometry_context,
          options.max_objects);
      arena.attributes.push_back({index, std::move(value)});
      break;
    }
    case 101: {
      auto &arena = geometry_arena();
      const auto slot = arena.special.size();
      arena.special.emplace_back();
      arena.special[slot].owner = index;
      auto fields = std::make_shared<BillboardFields>();
      fields->child = ref();
      if (fields->child.object != none)
        check_geometry(arena, fields->child.object);
      o.references.push_back(fields->child);
      for (auto &v : fields->up)
        v = r.read<double>();
      for (auto &v : fields->right)
        v = r.read<double>();
      auto &data = arena.special[slot].data;
      data.type = o.type;
      data.billboard = std::move(fields);
      break;
    }
    case 103: {
      auto &arena = geometry_arena();
      const auto slot = arena.special.size();
      arena.special.emplace_back(); // reserve owner order before nested styles
      arena.special[slot].owner = index;
      GeometrySpecialObject value;
      value.owner = index;
      auto &g = value.data;
      g.type = o.type;
      auto fields = read_text_parameters(r, g, version);
      fields->uses_shared_nodes = geometry_context->use_shared_nodes;
      if (fields->uses_shared_nodes) {
        fields->shared_node_index = r.read<int32_t>();
        g.text_style = static_cast<Id>(fields->shared_node_index);
      } else {
        fields->inline_style = ref();
        o.references.push_back(fields->inline_style);
      }
      g.text_fields = std::move(fields);
      arena.special[slot] = std::move(value);
      break;
    }
    case 181: {
      auto &arena = geometry_arena();
      if (version >= 434 && !geometry_context->schemas)
        throw UnsupportedLayout(
            "external geometry requires schema stream context");
      auto external = std::make_shared<ExternalGeometry>();
      read_external_header(r, *external);
      read_external_body(r, *external,
                         geometry_context->schemas.value_or(
                             std::span<const SchemaDefinition>{}),
                         version);
      const auto payload =
          r.data.subspan(external->payload_record_offset,
                         r.pos - external->payload_record_offset);
      external->unparsed_payload.assign(payload.begin(), payload.end());
      GeometrySpecialObject value;
      value.owner = index;
      value.data.type = o.type;
      value.data.external = std::move(external);
      arena.special.push_back(std::move(value));
      break;
    }
    case 104:
    case 105: {
      auto &arena = geometry_arena();
      GeometrySpecialObject value;
      value.owner = index;
      value.data.type = o.type;
      read_analytic_fields(r, value.data);
      arena.special.push_back(std::move(value));
      break;
    }
    case 62:
    case 80:
    case 81:
    case 94:
    case 95:
    case 96: {
      auto &arena = geometry_arena();
      const bool nw3 = o.type == 62 || o.type == 80 || o.type == 81;
      if (nw3) {
        // NW3 stores one GeomRef with an anonymous primitive. Its user
        // fields precede the primitive body. Neither a nested object header
        // nor a trailing data ID belongs to this record.
        GeometryReferenceObject reference;
        reference.owner = index;
        reference.user_fields_present = version >= 2;
        reference.checksum_present = version >= 5;
        reference.fields = read_geometry_reference_user(r, version);
        arena.references.push_back(std::move(reference));
      }
      GeometryPrimitiveObject value;
      value.owner = index;
      value.type = o.type == 62   ? 94
                   : o.type == 80 ? 96
                   : o.type == 81 ? 95
                                  : o.type;
      value.coordinates = object();
      require(value.coordinates == none ||
                  graph.objects[value.coordinates].type == 60,
              "primitive coordinate object type");
      o.references.push_back({graph_id, value.coordinates});
      for (auto &attribute : value.attributes) {
        attribute = object();
        o.references.push_back({graph_id, attribute});
      }
      const auto n = value.coordinates == none
                         ? 0
                         : geometry_owner(arena.coordinates, value.coordinates)
                               .indices.size();
      if (value.type == 96) {
        value.vertex_count = static_cast<uint32_t>(n);
        if (version >= 14)
          value.flags = r.u32();
        require(value.flags <= 1, "point-set boolean field");
      } else {
        auto strips = read_geometry_strips(r, value.type, *geometry_context,
                                           static_cast<uint32_t>(n),
                                           options.max_objects, true);
        value.lengths = std::move(strips.lengths);
        value.indices = std::move(strips.indices);
        value.implicit_indices = strips.implicit_indices;
        value.strip_encoding = strips.encoding;
        uint64_t used = 0;
        for (auto length : value.lengths)
          used += length;
        if (value.implicit_indices)
          value.vertex_count = static_cast<uint32_t>(used);
        else
          for (size_t i = 0; i < used; ++i)
            value.vertex_count =
                std::max(value.vertex_count, value.indices[i] + 1);
      }
      validate_primitive_attributes(value);
      arena.primitives.push_back(std::move(value));
      break;
    }
    case 1:
    case 2: {
      if (version >= 28)
        spatial_child_list(index);
      else
        inline_spatial_children(o, index);
      break;
    }
    case 13: {
      auto &arena = geometry_arena();
      const auto slot = arena.shapes.size();
      arena.shapes.emplace_back();
      GeometryShapeObject value;
      value.owner = index;
      std::optional<GeometryLegacyShapeFields> legacy;
      const auto legacy_slot = arena.legacy_shapes.size();
      if (version == 0) {
        legacy.emplace();
        legacy->owner = index;
        arena.legacy_shapes.emplace_back();
        for (auto &v : legacy->initial_bounds)
          v = r.f64();
      }
      value.precision = r.f64();
      value.primitive_count = r.u32();
      value.bits = r.u32();
      value.flags = r.u32();
      if (version < 28) {
        value.path_object = object();
        require(value.path_object == none ||
                    graph.objects[value.path_object].type ==
                        (version == 0 ? 44u : 73u),
                "core shape path object type");
        o.references.push_back({graph_id, value.path_object});
      } else {
        value.path_encoding =
            version < 32 ? GeometryShapePath::ordinal : GeometryShapePath::link;
        value.path_reference = r.u32();
      }
      if (legacy) {
        for (auto &v : legacy->geometry_bounds)
          v = r.f64();
        legacy->geometry_tolerance = r.f64();
      }
      value.transform = object();
      require(value.transform == none ||
                  (graph.objects[value.transform].type >= 14 &&
                   graph.objects[value.transform].type <= 17),
              "core shape transform type");
      value.appearance = object();
      require(value.appearance == none ||
                  graph.objects[value.appearance].type == 55 ||
                  graph.objects[value.appearance].type == 4,
              "core shape appearance type");
      o.references.push_back({graph_id, value.transform});
      o.references.push_back({graph_id, value.appearance});
      if (fragment_flags(value.flags, version).has_auxiliary_transform()) {
        auto saved = read_auxiliary_transform_fields(r);
        value.auxiliary_transform =
            static_cast<Id>(arena.auxiliary_transforms.size());
        arena.auxiliary_transforms.push_back({index, std::move(saved)});
      }
      if (legacy) {
        legacy->geometry_present_word = r.u32();
        require(legacy->geometry_present_word != 0,
                "version0 shape requires geometry");
      }
      value.geometry_reference = object();
      require(value.geometry_reference != none &&
                  (graph.objects[value.geometry_reference].type == 93 ||
                   graph.objects[value.geometry_reference].type == 62 ||
                   graph.objects[value.geometry_reference].type == 80 ||
                   graph.objects[value.geometry_reference].type == 81 ||
                   (version < 23 &&
                    graph.objects[value.geometry_reference].type == 12)),
              "core shape geometry reference type");
      o.references.push_back({graph_id, value.geometry_reference});
      arena.shapes[slot] = std::move(value);
      if (legacy)
        arena.legacy_shapes[legacy_slot] = std::move(*legacy);
      break;
    }
    case 44:
    case 73: {
      const auto n = count();
      o.references.reserve(n);
      for (uint32_t j = 0; j < n; ++j) {
        const auto node = ref();
        require(node.object != none, "null temporary path node");
        const auto type = graph.objects[node.object].type;
        bool valid = logical_node_type(type);
        // A serialized path can refer back to the partition/node currently
        // being read. Its final Object has not yet been moved into the arena.
        for (auto p = active_node; !valid && p; p = p->previous)
          valid = p->id == node.object;
        require(valid, "temporary path entry is not a logical node");
        o.references.push_back(node);
      }
      break;
    }
    case 150:
    case 151:
    case 152:
    case 153:
    case 154:
    case 155:
    case 156:
    case 157:
    case 158:
    case 159:
    case 160:
    case 161:
    case 162:
    case 163:
    case 164:
    case 165:
    case 166:
    case 167:
      animation(o.type, index);
      break;
    case 89:
      read_element(o, index);
      break;
    case 54:
      for (unsigned i = 0; i < 14; ++i)
        o.numbers.push_back(r.f32());
      break;
    case 55: {
      auto a = read_appearance(r, version, [&](uint32_t type) {
        Id child = object();
        require(child == none || graph.objects[child].type == type,
                "appearance child type");
        return child;
      });
      o.flags = a.flags;
      o.references = {{graph_id, a.material}, {graph_id, a.asset}};
      o.integers.assign(a.overrides.begin(), a.overrides.end());
      if (a.legacy_discarded_enum)
        o.integers.push_back(*a.legacy_discarded_enum);
      break;
    }
    case 52:
    case 82:
      read_name(o);
      break;
    case 18:
      // Obsolete NodeModified keeps two Base object references. Native
      // loading discards their effect; preserve the serialized identities.
      o.references.push_back(legacy_base_ref(true));
      o.references.push_back(legacy_base_ref(true));
      break;
    case 19:
      // Two independent BaseVector payloads; null entries are invalid.
      for (unsigned list = 0; list < 2; ++list) {
        const auto n = count();
        o.integers.push_back(n);
        for (uint32_t j = 0; j < n; ++j)
          o.references.push_back(legacy_base_ref(false));
      }
      break;
    case 53:
    case 25:
    case 22:
    case 99:
    case 32: {
      ActiveNode current{index, active_node};
      active_node = &current;
      struct NodeScope {
        ActiveNode *&head;
        ActiveNode *previous;
        ~NodeScope() { head = previous; }
      } scope{active_node, current.previous};
      if (o.type == 32)
        o.integers.push_back(version >= 203 ? r.u32() : 0);
      common(o);
      o.integers.push_back(version >= 215 ? r.u32() : 0);
      auto n = count();
      o.attributes.reserve(n);
      for (uint32_t j = 0; j < n; ++j)
        o.attributes.push_back(ref());
      std::optional<LegacyNodeRecord> old_node;
      if (version == 0) {
        old_node.emplace();
        old_node->owner = index;
        old_node->modified = ref();
        const auto modified = old_node->modified.object;
        require(modified == none || graph.objects[modified].type == 18,
                "version0 node modified object type");
      }
      if (geometry_node_type(o.type)) {
        if (version < 31) {
          doubles(o, 6);
          o.integers.push_back(r.u32());
        }
        if (version < 22) {
          o.name = str();
          o.class_name = name_ref();
        }
      } else if (!(root_partition && depth == 1 && o.type == 32 &&
                   version >= 28)) {
        // Only the stream root has a separate logical hierarchy. A nested
        // partition still carries children even if its wire ID is 100.
        n = count();
        o.children.reserve(n);
        for (uint32_t j = 0; j < n; ++j)
          o.children.push_back(object());
        if (old_node) {
          old_node->group_modified = ref();
          const auto modified = old_node->group_modified->object;
          require(modified == none || graph.objects[modified].type == 19,
                  "version0 group modified object type");
        }
      }
      if (old_node)
        graph.legacy_nodes.push_back(std::move(*old_node));
      if (o.type == 32) {
        o.integers.push_back(r.u32());
        std::optional<LegacyPartitionRecord> legacy;
        if (version < 28) {
          legacy.emplace();
          legacy->owner = index;
          legacy->path_links_ready_offset = r.pos;
          if (!graph.legacy_spatial_attachments)
            graph.legacy_spatial_attachments.emplace();
          legacy->spatial_root = ref();
          const auto spatial = legacy->spatial_root.object;
          require(spatial == none || graph.objects[spatial].type == 1 ||
                      graph.objects[spatial].type == 2,
                  "legacy partition spatial root type");
          if (spatial != none) {
            check_inline_parent(spatial, index, none,
                                *legacy->path_links_ready_offset);
            attach_inline(spatial, index);
          }
        }
        n = count();
        for (uint32_t j = 0; j < n; ++j)
          o.references.push_back(ref());
        doubles(o, 3);
        o.integers.push_back(r.u32());
        if (legacy && version >= 1) {
          legacy->shapes_present = true;
          n = count();
          legacy->shapes.reserve(n);
          for (uint32_t j = 0; j < n; ++j) {
            const auto shape = ref();
            require(shape.object == none ||
                        graph.objects[shape.object].type == 13,
                    "legacy partition shape type");
            legacy->shapes.push_back(shape);
          }
          legacy->flag = r.u32();
        }
        if (version >= 2 && version < 22) {
          legacy->legacy_names = std::array<Id, 2>{str(), str()};
          o.name = (*legacy->legacy_names)[0];
        }
        if (legacy)
          graph.legacy_partitions.push_back(std::move(*legacy));
        o.strings.push_back(version >= 3 ? str() : none);
        o.integers.push_back(version >= 3 ? r.u32() : 0);
        o.integers.push_back(version >= 5 ? r.u32() : 0);
        o.integers.push_back(version >= 5 ? r.u32() : 0);
        if (version >= 53)
          doubles(o, 6);
        o.integers.push_back(version >= 80 ? r.u32() : 0);
        o.strings.push_back(version >= 80 ? str() : none);
        o.integers.push_back(version >= 45 ? r.u32() : 0);
        o.strings.push_back(version >= 57 ? str() : none);
        if (version >= 109)
          doubles(o, 3);
        if (version >= 230)
          doubles(o, 4);
        if (version >= 421) {
          auto has = r.u32();
          o.integers.push_back(has);
          if (has) {
            auto schemas = count();
            o.integers.push_back(schemas);
            for (uint32_t j = 0; j < schemas; ++j)
              o.integers.push_back(r.u32());
          }
        }
      }
      break;
    }
    case 31:
      explicit_attribute(o, 0);
      doubles(o, 14);
      break;
    case 35:
      explicit_attribute(o, 1);
      doubles(o, 1);
      break;
    case 43: // Sensor inherits SceneBase serialization without attribute flags.
      scene_base(o);
      break;
    case 84:
    case 86: {
      common(o);
      // ExPropertyAttribute writes its old class reference after all
      // properties. A back-reference can reuse one of their names.
      if (version < 22)
        o.name = str();
      uint32_t n = count();
      require(n <= (r.data.size() - r.pos) / 8, "truncated property vector");
      o.properties.reserve(n);
      for (uint32_t j = 0; j < n; ++j) {
        Property p;
        p.name = name_ref();
        p.value = value();
        o.properties.push_back(p);
      }
      if (o.type == 86 && version < 22)
        o.class_name = name_ref();
      break;
    }
    case 38:
    case 39:
    case 40:
    case 41:
      explicit_attribute(o, 12);
      if (o.type == 39) {
        doubles(o, 12);
        o.integers.push_back(r.u32());
      } else if (o.type != 38) {
        doubles(o, o.type == 40 ? 3 : 7);
      }
      break;
    case 71: {
      require(version >= 23, "geometry attribute before version 23");
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid geometry attribute property-vector flag");
      const auto target = ref();
      if (target.object != none) {
        const auto type = graph.objects[target.object].type;
        require(type == 93 || type == 62 || type == 80 || type == 81,
                "geometry attribute requires a GeomRef");
        (void)geometry_owner(geometry_arena().references, target.object);
      }
      o.references.push_back(target);
      doubles(o, 6);
      o.integers.push_back(r.u32()); // primitive count
      o.integers.push_back(r.u32()); // result flags
      if (version < 79)
        o.integers.push_back(r.u32()); // saved checksum presence
      o.integers.push_back(r.u32()); // unshifted primitive types
      break;
    }
    case 68:
    case 70:
      common(o);
      if (version < 22) {
        o.name = str();
        if (o.type == 70)
          o.class_name = name_ref();
      }
      break;
    case 102:
      o.strings.push_back(str());
      o.numbers.push_back(r.read<double>());
      for (unsigned j = 0; j < 4; ++j)
        o.integers.push_back(r.u32());
      break;
    case 74:
    case 76:
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid scalar attribute property-vector flag");
      if (version < 22) {
        o.name = str();
        if (o.type == 76)
          o.class_name = name_ref();
      }
      o.strings.push_back(str());
      break;
    case 64:
    case 66:
    case 67:
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid scalar attribute property-vector flag");
      o.wide.push_back(r.u64());
      // Older explicit subclasses append names after the numeric value.
      // The anonymous form has only the class name.
      if (version < 22 && o.type != 64) {
        if (o.type == 66)
          o.name = str();
        o.class_name = name_ref();
      }
      break;
    case 92: {
      o.integers.push_back(0);
      read_publication(
          r, version, o.flags, o.integers.front(),
          [&] {
            o.name = str();
            o.class_name = name_ref();
          },
          [&](unsigned) { o.strings.push_back(str()); },
          [&](unsigned, int64_t time) {
            o.wide.push_back(static_cast<uint64_t>(time));
          });
      break;
    }
    case 180: {
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid GUID attribute property-vector flag");
      r.align(4);
      const auto bytes = r.raw(16);
      o.bytes.assign(bytes.begin(), bytes.end());
      break;
    }
    case 77:
    case 79: {
      common(o);
      if (o.type == 79 && version < 5) {
        // ExURL stored a single nullable label, class, URL triple.
        const auto label = str();
        o.class_name = name_ref();
        const auto url = str();
        if (label == none && url == none) {
          o.integers.push_back(0);
        } else {
          require(url_budget, "URL list resource limit");
          --url_budget;
          o.integers = {1, 0};
          o.strings = {label, url};
          o.references.push_back({graph_id, none});
        }
        break;
      }
      if (version < 22)
        o.name = str();
      o.integers.push_back(0);
      read_url_list(r, version, url_budget, [&] {
        ++o.integers.front();
        o.strings.push_back(str());
        o.strings.push_back(str());
      }, [&](bool saved) {
        const Reference category = saved ? ref() : Reference{graph_id, none};
        require(category.object == none ||
                    graph.objects.at(category.object).type == 52,
                "URL attribute category type");
        o.references.push_back(category);
      }, [&](uint32_t n) {
        o.integers.push_back(n);
        for (; n; --n)
          doubles(o, 3);
      });
      break;
    }
    case 184: {
      // Earlier writers use a class proxy. Do not assume the modern payload.
      if (version < 410 || !schema_table)
        throw UnsupportedLayout("schema attribute version or missing context");
      const auto slot = graph.schema_attributes.size();
      graph.schema_attributes.push_back({index, {}});
      common(o);
      require(!(o.flags & 0x10000), "invalid schema attribute flags");
      graph.schema_attributes[slot].instance =
          read_schema_instance(r, *schema_table, &schema_budget);
      break;
    }
    case 88: {
      common(o);
      if (version < 22)
        o.class_name = name_ref();
      require(version < 41 || !(o.flags & 0x10000),
              "invalid binary attribute property-vector flag");
      const auto size = r.u32();
      require(size <= 0xa00000 && size <= options.max_decoded_chunk,
              "binary attribute size limit");
      const auto bytes = r.raw(size);
      o.bytes.assign(bytes.begin(), bytes.end());
      break;
    }
    case 200:
      common(o);
      o.references.push_back(ref());
      require(o.references.back().object == none ||
                  graph.objects[o.references.back().object].type ==
                      protein_asset_wire_type(version),
              "Protein material attribute asset type");
      break;
    case 97:
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid Presenter material property-vector flag");
      for (uint32_t j = 0; j < 5; ++j) {
        if (r.u32() != 0) {
          auto s = shader();
          s.slot = j;
          o.shaders.push_back(std::move(s));
        }
      }
      break;
    case 98:
      common(o);
      require(version < 41 || !(o.flags & 0x10000),
              "invalid Presenter texture property-vector flag");
      // Keep the existing mapping in flags and retain the common header.
      o.integers.push_back(o.flags);
      o.flags = r.u32();
      require(o.flags <= 5, "texture space enum");
      if (o.flags >= 1 && o.flags <= 3)
        o.shaders.push_back(shader());
      break;
    case 182: {
      o.strings.push_back(str());
      o.strings.push_back(str());
      auto n = count();
      for (uint32_t j = 0; j < n; ++j)
        o.protein_properties.push_back(protein(index));
      if (version >= 254) {
        o.references.push_back(ref());
        require(o.references.back().object == none ||
                    graph.objects[o.references.back().object].type == 183,
                "Protein asset schema type");
      }
      if (version >= 411) {
        r.align(4);
        auto b = r.raw(16);
        o.bytes.assign(b.begin(), b.end());
      }
      if (version >= 415)
        for (unsigned k = 0; k < 3; ++k) {
          n = count();
          o.integers.push_back(n);
          for (uint32_t j = 0; j < n; ++j)
            o.strings.push_back(str());
        }
      if (version >= 417)
        o.strings.push_back(str());
      if (version >= 429)
        o.strings.push_back(str());
      if (version >= 430)
        o.strings.push_back(str());
      break;
    }
    case 183: {
      o.strings.push_back(str());
      o.strings.push_back(str());
      auto n = count();
      auto b = r.raw(n);
      o.bytes.assign(b.begin(), b.end());
      o.references.push_back(ref());
      require(o.references.back().object == none ||
                  graph.objects[o.references.back().object].type == 183,
              "Protein schema parent type");
      break;
    }
    case 87:
    case 186:
    case 187: {
      // Registered cache nodes inherit empty ReadContents/WriteContents.
      // Keep the ordinary graph identity, never synthesize a primitive.
      const auto registry = options.cache_node_registry;
      const bool known = registry
          ? o.type < metadata_registry(*registry).size()
          : geometry_context && (o.type == 87 || version >= 443);
      if (!known)
        throw UnsupportedLayout("unverified cache-node stream context");
      break;
    }
    case 185: {
      o.strings.push_back(str());
      if (version >= 447)
        o.strings.push_back(str());
      auto n = count();
      o.integers.push_back(n);
      for (uint32_t j = 0; j < n; ++j) {
        o.strings.push_back(str());
        auto embedded = r.u32();
        require(embedded <= 1, "invalid asset embedded flag");
        o.integers.push_back(embedded);
        if (embedded) {
          auto name = o.strings.back();
          graph.embedded_files.push_back(read_embedded_asset(
              r, name == none ? std::string{} : graph.strings[name], index, j));
        } else
          o.strings.push_back(str());
      }
      break;
    }
    case 27:
      common_light(o);
      doubles(o, 12);
      break;
    case 28:
    case 29:
      common_light(o);
      // Position lights gained radius in v5. Spot lights also moved
      // direction after attenuation. Keep the wire order for the accessor.
      doubles(o, (o.type == 28 ? 15u : 20u) + (version >= 5));
      break;
    case 125: {
      // lcplot.dll LcPlPaperStyle::ReadContents (Manage 2017 and 2026):
      // visible, RGBA bytes, units, size[2], clip[4], optional transform[9].
      const auto visible = r.u32();
      require(visible <= 1, "paper style visible flag");
      o.flags = visible;
      const auto color = r.raw(4);
      o.bytes.assign(color.begin(), color.end());
      o.integers.push_back(r.u32()); // LcPlPaperStyle units enum
      doubles(o, 6);                 // size[2], clip[4]
      const auto has_transform = r.u32();
      require(has_transform <= 1, "paper style transform flag");
      o.integers.push_back(has_transform);
      if (has_transform)
        doubles(o, 9);
      break;
    }
    default:
      if (plot_type(o.type)) {
        plot(o, index);
        break;
      }
      throw UnsupportedLayout(r.label + " @ " + std::to_string(r.pos) +
                              ": unsupported metadata type " +
                              std::to_string(o.type));
    }
    if (!o.shaders.empty() &&
        std::any_of(o.shaders.begin(), o.shaders.end(), [&](const Shader &s) {
          return std::any_of(s.arguments.begin(), s.arguments.end(),
                             [&](const ShaderArgument &a) {
                               return a.value.tag == 10 &&
                                      resolve_string(graph, a.name) == "file name";
                             });
        }))
      graph.presenter_file_owners.push_back(index);
    graph.objects[index] = std::move(o);
    return index;
  }
  void partition() {
    graph.roots.push_back(object());
    r.exact();
  }
  Id element_record(Cursor &input) {
    if (version >= 5) {
      r.pos = input.pos;
      const auto id = object();
      require(id == none || graph.objects.at(id).type == 89,
              "saved view element type");
      input.pos = r.pos;
      return id;
    }
    require(graph.objects.size() < std::min<uint64_t>(options.max_objects, none),
            "implicit element limit");
    r.pos = input.pos;
    const Id index = static_cast<Id>(graph.objects.size());
    graph.objects.emplace_back().type = 89;
    Object o;
    o.type = 89;
    o.stream_offset = r.pos;
    read_element(o, index);
    graph.objects[index] = std::move(o);
    input.pos = r.pos;
    return index;
  }
  Id external(Cursor &input, bool is_string) {
    r.pos = input.pos;
    auto id = is_string ? str() : object();
    input.pos = r.pos;
    return id;
  }
  std::vector<uint32_t> hierarchy(LegacyFragmentTable *legacy,
                                  bool &run_paths, PagedMetadata &layout) {
    std::vector<uint32_t> pages;
    if (version >= 43) {
      const auto size = count();
      require(size <= (r.data.size() - r.pos) / 4, "truncated page counts");
      pages.resize(size);
      for (auto &v : pages)
        v = count();
    }
    auto rootid = r.u32();
    require(rootid >= 100 && rootid < options.max_objects,
            "invalid hierarchy root");
    layout.root_wire_id = rootid;
    ids.resize(rootid + 1, none);
    ids[rootid] = 0;
    graph.objects.emplace_back();
    graph.objects[0].type = 32;
    const auto n = count();
    for (uint32_t j = 0; j < n; ++j)
      graph.roots.push_back(object());
    run_paths = true;
    if (version == 28) {
      require(legacy, "missing explicit fragment path table");
      const auto paths = count();
      legacy->node_offsets.push_back(0);
      for (uint32_t i = 0; i < paths; ++i) {
        const auto length = count();
        const auto end = legacy->nodes.size() + length;
        require(end <= options.max_objects && end < none,
                "fragment path node count limit");
        for (uint32_t j = 0; j < length; ++j) {
          const auto node = object();
          require(node != none, "null fragment path node");
          const auto type = graph.objects[node].type;
          require(logical_node_type(type),
                  "fragment path entry is not a logical node");
          legacy->nodes.push_back(node);
        }
        legacy->node_offsets.push_back(static_cast<uint32_t>(end));
      }
    } else if (version >= 30) {
      layout.run_paths_word = r.u32();
      run_paths = *layout.run_paths_word != 0;
    }
    if (legacy)
      legacy->run_paths_present = run_paths;
    r.exact();
    return pages;
  }
  void properties(uint32_t n) {
    graph.roots.reserve(n);
    for (uint32_t j = 0; j < n; ++j)
      graph.roots.push_back(object());
    r.exact();
  }
  void shared(std::vector<SharedNodeSlot> *slots = nullptr) {
    auto n = count();
    require(n < none && n <= (r.data.size() - r.pos) / 4,
            "truncated shared node dictionary");
    if (!slots) {
      properties(n);
      return;
    }
    graph.roots.reserve(n);
    slots->reserve(n);
    for (Id j = 0; j < n; ++j) {
      r.align(4);
      const auto start = r.pos;
      auto owner = object();
      graph.roots.push_back(owner);
      // object() already validated the complete root and any alias target.
      Cursor header(r.data.subspan(start, r.pos - start));
      auto wire = header.u32();
      using Kind = SharedNodeSlot::Kind;
      auto kind = wire == 0   ? Kind::null_value
                  : wire == 1 ? Kind::alias
                              : Kind::definition;
      if (kind == Kind::alias)
        wire = header.u32();
      slots->push_back({start, r.pos, owner, wire, kind});
    }
    r.exact();
  }
};
#include "plot_reader.inc"
struct ObjectReader::Impl {
  Options options;
  std::vector<std::pair<uint32_t, Id>> wire_objects;
  GraphReader reader;
  Impl(std::span<const uint8_t> b, ObjectGraph &g, uint32_t v, Options o,
       const GeometryStreamContext *context, bool track,
       std::optional<std::span<const SchemaDefinition>> schemas)
      : options(std::move(o)), reader(b, g, 0, v, options, false, context,
                                      track ? &wire_objects : nullptr, schemas) {}
};
ObjectReader::ObjectReader(std::span<const uint8_t> b, ObjectGraph &g,
                           uint32_t v, Options options,
                           const GeometryStreamContext *context, bool track,
                           std::optional<std::span<const SchemaDefinition>> schemas)
    : impl(std::make_unique<Impl>(b, g, v, std::move(options), context,
                                  track, schemas)) {}
ObjectReader::~ObjectReader() = default;
Id ObjectReader::object(Cursor &r) { return impl->reader.external(r, false); }
Id ObjectReader::element_record(Cursor &r) {
  return impl->reader.element_record(r);
}
Id ObjectReader::string(Cursor &r) { return impl->reader.external(r, true); }
std::span<const std::pair<uint32_t, Id>> ObjectReader::wire_objects() const {
  return impl->wire_objects;
}
void read_partition(Model &model, std::span<const uint8_t> part,
                    uint32_t version, const Options &options,
                    const GeometryStreamContext *context,
                    std::optional<std::span<const SchemaDefinition>> schemas) {
  model.graphs.resize(2);
  model.schema_references.clear();
  GraphReader(part, model.graphs[0], 0, version, options, true, context,
              nullptr, schemas)
      .partition();
  const auto root = model.graphs[0].roots.at(0);
  require(root < model.graphs[0].objects.size() &&
              model.graphs[0].objects[root].type == 32,
          "invalid partition root");
  auto &partition = model.graphs[0].objects[root];
  require(partition.integers.size() >= 7, "incomplete partition header");
  model.linear_units = static_cast<int>(partition.integers[5]);
  switch (model.linear_units) {
  case 0:
    model.meters_per_unit = 1;
    break;
  case 1:
    model.meters_per_unit = .01;
    break;
  case 2:
    model.meters_per_unit = .001;
    break;
  case 3:
    model.meters_per_unit = .3048;
    break;
  case 4:
    model.meters_per_unit = .0254;
    break;
  case 5:
    model.meters_per_unit = .9144;
    break;
  case 6:
    model.meters_per_unit = 1000;
    break;
  case 7:
    model.meters_per_unit = 1609.344;
    break;
  case 8:
    model.meters_per_unit = .000001;
    break;
  case 9:
    model.meters_per_unit = .0000254;
    break;
  case 10:
    model.meters_per_unit = .0000000254;
    break;
  default:
    break;
  }
  if (version >= 421 && partition.integers.size() > 10 &&
      partition.integers[9]) {
    for (size_t i = 11; i < partition.integers.size(); ++i) {
      auto id = partition.integers[i];
      model.schema_references.push_back(id ? id - 1 : none);
    }
  }
  if (version < 28)
    bind_inline_partition(model, options, version);
}
void read_shared_nodes(Model &model, std::span<const uint8_t> bytes,
                       uint32_t version, const Options &options,
                       const GeometryStreamContext *context) {
  auto local = context ? *context : GeometryStreamContext{};
  local.version = version;
  read_shared_table(model, bytes, options, local, nullptr);
}
void read_shared_table(Model &model, std::span<const uint8_t> bytes,
                       const Options &options, GeometryStreamContext local,
                       std::vector<SharedNodeSlot> *slots) {
  local.use_shared_nodes = false; // dictionary fields use local objects
  GraphReader(bytes, model.shared_nodes, none, local.version, options, false,
              &local)
      .shared(slots);
}
void read_metadata(Model &model, std::span<const uint8_t> file,
                   const std::vector<Chunk> &chunks, uint32_t version,
                   const Options &options, std::vector<bool> &parsed,
                   const GeometryStreamContext *context,
                   std::span<const SchemaDefinition> schemas,
                   LegacyFragmentTable *legacy, bool missing_partition) {
  if (version < 28)
    throw UnsupportedLayout("inline model requires legacy container loading");
  require(chunks.size() == parsed.size() && chunks.size() < none,
          "metadata directory size");
  const auto prefix = model.name.empty() ? std::string{} : model.name + "\\";
  auto find = [&](const std::string &suffix) {
    const auto name = prefix + suffix;
    Id id = none;
    for (Id i = 0; i < chunks.size(); ++i)
      if (chunks[i].name == name) {
        require(id == none, "ambiguous metadata chunk " + suffix);
        id = i;
      }
    require(id != none, "missing metadata chunk " + suffix);
    require(chunks[id].flags == 1, "unsupported metadata encoding");
    return id;
  };
  auto raw_chunk = [&](const Chunk &chunk) {
    auto blocks = chunk_blocks(file, chunk, options);
    if (blocks.size() == 1)
      return std::move(blocks.front());
    Bytes data;
    size_t size = 0;
    for (auto &b : blocks)
      size += b.size();
    data.reserve(size);
    for (auto &b : blocks)
      data.insert(data.end(), b.begin(), b.end());
    return data;
  };
  // The container reads the independent shared table first. Its presence
  // selects shared links even if the table contains zero roots.
  // Attribute GeomRefs use this model's page table. The graph IDs in
  // partition, hierarchy and property pages remain independent.
  auto local = context ? *context : GeometryStreamContext{};
  local.version = version;
  local.paged = true;
  local.schemas = schemas;
  local.geometry_record_count = static_cast<uint32_t>(model.geometries.size());
  model.graphs.resize(2);
  auto layout = std::make_shared<PagedMetadata>();
  layout->missing_partition = missing_partition;
  Id partition_block = none;
  if (!missing_partition) {
    partition_block = find("LcOpNwdPartition");
    auto part = raw_chunk(chunks[partition_block]);
    read_partition(model, part, version, options, &local, schemas);
  }
  layout->hierarchy_block = find("LcOpNwdLogicalHierarchy");
  auto hierarchy = raw_chunk(chunks[layout->hierarchy_block]);
  bool run_paths = false;
  auto counts = GraphReader(hierarchy, model.graphs[1], 1, version, options,
                            false, &local, nullptr, schemas)
                    .hierarchy(legacy, run_paths, *layout);
  // GraphReader::hierarchy reserves slot zero for the partition wire ID.
  model.hierarchy_root_alias = 0;
  require(run_paths || model.instances.empty(),
          "fragments require a populated run path table");
  require(counts.size() <= none - 2 && counts.size() <= options.max_objects &&
              counts.size() <= options.max_decoded_chunk /
                                   (sizeof(ObjectGraph) + sizeof(PropertyPage)),
          "property graph limit");
  uint64_t expected = 0;
  for (auto n : counts) {
    require(n <= options.max_objects - expected, "property slot limit");
    expected += n;
  }
  // Validate the independent index before accepting any page extents.
  const auto properties = prefix + "LcOaPartitionProps";
  auto prepare_pages = [&] {
    layout->pages.resize(counts.size());
    for (size_t i = 0; i < counts.size(); ++i)
      layout->pages[i].count = counts[i];
  };
  auto directory = [&] {
    for (Id i = 0; i < chunks.size(); ++i) {
      if (chunks[i].name != properties)
        continue;
      require(layout->properties_block == none, "ambiguous property directory");
      layout->properties_block = i;
    }
    if (layout->properties_block == none) {
      require(counts.empty(), "missing metadata chunk LcOaPartitionProps");
      return;
    }
    const auto &chunk = chunks[layout->properties_block];
    require(chunk.flags == 1 && chunk.prefix_bytes == 4 && chunk.index_bytes &&
                uint64_t(chunk.prefix_bytes) + chunk.index_bytes <= chunk.size,
            "invalid property page envelope");
    Cursor pre(file.subspan(chunk.offset, chunk.prefix_bytes));
    layout->property_prefix = pre.u32();
    if (counts.empty())
      require(*layout->property_prefix == 0, "empty property page prefix");
    const auto end = chunk.offset + chunk.size - chunk.index_bytes;
    auto index = inflate_one(file.subspan(end, chunk.index_bytes),
                             options.max_decoded_chunk);
    require(index.consumed == chunk.index_bytes, "property index extent");
    Cursor r(index.bytes, "property page index");
    require(r.u32() == counts.size(), "property page count mismatch");
    uint64_t at = chunk.offset + chunk.prefix_bytes;
    for (size_t i = 0; i < counts.size(); ++i) {
      const auto size = r.u32();
      require(size <= end - at, "property page outside chunk");
      at += size;
    }
    r.exact();
    require(at == end, "property compressed lengths mismatch");
    prepare_pages();
    r.pos = 4;
    at = chunk.offset + chunk.prefix_bytes;
    for (auto &page : layout->pages) {
      page.offset = at;
      page.compressed_bytes = r.u32();
      at += page.compressed_bytes;
    }
  };
  try {
    directory();
  } catch (const Error &error) {
    if (!options.recover_property_pages)
      throw;
    prepare_pages();
    layout->property_diagnostic = error.what();
  }
  model.graphs.resize(2 + counts.size());
  if (layout->property_diagnostic.empty()) {
    parallel_for(counts.size(), options.threads, [&](size_t i) {
      auto &page = layout->pages[i];
      auto &g = model.graphs[2 + i];
      try {
        auto block =
            inflate_one(file.subspan(page.offset, page.compressed_bytes),
                        options.max_decoded_chunk);
        page.decoded_bytes = block.bytes.size();
        require(block.consumed == page.compressed_bytes,
                "property block compressed boundary");
        require(page.count <= block.bytes.size() / 4,
                "truncated property roots");
        GraphReader(block.bytes, g, static_cast<Id>(2 + i), version, options,
                    false, &local, nullptr, schemas)
            .properties(page.count);
        page.status = PropertyPage::Status::decoded;
      } catch (const Error &error) {
        if (!options.recover_property_pages)
          throw;
        g = {};
        page.status = dynamic_cast<const UnsupportedLayout *>(&error)
                          ? PropertyPage::Status::unsupported
                          : PropertyPage::Status::failed;
        page.diagnostic = error.what();
      }
    });
  }
  for (const auto &page : layout->pages)
    if (page.status != PropertyPage::Status::decoded) {
      ++layout->failed_pages;
      layout->unavailable_slots += page.count;
    }
  auto &graph = model.graphs[1];
  size_t page = 2, slot = 0;
  // Pages follow the first forward logical occurrence of each node. A
  // reference in another object can define a later node before that visit.
  auto bind = [&](Object &node) {
    for (auto &a : node.attributes) {
      if (a.object != none)
        continue;
      while (page < model.graphs.size() && slot == counts[page - 2]) {
        ++page;
        slot = 0;
      }
      require(page < model.graphs.size(),
              "more attribute placeholders than property records");
      // Advance by the declared count even if this page failed. Later
      // pages keep their original graph IDs and owner positions.
      const auto &roots = model.graphs[page].roots;
      a = {static_cast<Id>(page), roots.empty() ? none : roots[slot]};
      ++slot;
      ++model.property_attribute_count;
    }
  };
  model.paths.push_back({none, 0});
  enum Visit : uint8_t { unseen, visiting, visited };
  std::vector<Visit> state(graph.objects.size(), unseen);
  state[0] = visiting;
  std::function<void(Id, Id, unsigned)> walk = [&](Id id, Id parent,
                                                   unsigned depth) {
    require(depth < 512 && id < graph.objects.size() && state[id] != visiting,
            "invalid/cyclic hierarchy");
    require(model.paths.size() < options.max_objects &&
                model.paths.size() < none,
            "expanded path count limit");
    if (legacy || missing_partition) {
      const auto type = graph.objects[id].type;
      require(logical_node_type(type), "invalid logical child type");
    }
    if (state[id] == unseen)
      bind(graph.objects[id]);
    state[id] = visiting;
    Id path = static_cast<Id>(model.paths.size());
    model.paths.push_back({parent, id});
    const auto &children = graph.objects[id].children;
    if (version < 37) {
      for (auto child = children.rbegin(); child != children.rend(); ++child)
        walk(*child, path, depth + 1);
    } else {
      for (Id child : children)
        walk(child, path, depth + 1);
    }
    state[id] = visited;
  };
  if (version < 37) {
    for (auto id = graph.roots.rbegin(); id != graph.roots.rend(); ++id)
      walk(*id, 0, 0);
  } else {
    for (Id id : graph.roots)
      walk(id, 0, 0);
  }
  require(expected == model.property_attribute_count,
          "unbound property page records");
  for (size_t i = 1; i < state.size(); ++i)
    if (state[i] == unseen && logical_node_type(graph.objects[i].type))
      for (const auto &a : graph.objects[i].attributes)
        require(a.object != none, "unreachable property placeholder");
  if (legacy)
    bind_fragment_ordinals(model, *legacy, version);
  else
    for (const auto &instance : model.instances)
      require(instance.path < model.paths.size(),
              "instance path outside logical hierarchy");
  if (partition_block != none)
    parsed[partition_block] = true;
  parsed[layout->hierarchy_block] = true;
  if (layout->properties_block != none && layout->properties_complete())
    parsed[layout->properties_block] = true;
  model.paged_metadata = std::move(layout);
}
} // namespace nwd::detail

namespace nwd {
std::optional<SemanticPriority> semantic_priority(const Object &o) noexcept {
  if (o.type != 35 || o.numbers.size() != 1 || o.wide.size() > 1)
    return {};
  SemanticPriority result;
  result.priority = o.numbers[0];
  if (!o.wide.empty())
    result.obsolete_priority = std::bit_cast<double>(o.wide[0]);
  return result;
}
std::optional<double>
SemanticPriority::instance_factor(MetadataRegistry profile) const noexcept {
  if (!std::isfinite(priority) || priority == 0)
    return {};
  switch (profile) {
  case MetadataRegistry::freedom_2013:
  case MetadataRegistry::exporter_2017:
    // The first double above 2^-1024 has a finite reciprocal.
    if (std::abs(priority) > 0x1p-1024)
      return 1.0 / priority;
    break;
  case MetadataRegistry::manage_2026:
  case MetadataRegistry::freedom_2027:
    if (std::abs(priority) <= std::numeric_limits<float>::max()) {
      const float value = static_cast<float>(priority);
      if (std::abs(value) > 0x1p-128f)
        return 1.0f / value;
    }
    break;
  }
  return {};
}
std::optional<std::array<double, 12>>
obsolete_transform(const Object &o) noexcept {
  if (o.type < 38 || o.type > 41 || o.wide.size() != 12)
    return {};
  std::array<double, 12> values;
  for (size_t i = 0; i < values.size(); ++i)
    values[i] = std::bit_cast<double>(o.wide[i]);
  return values;
}
MetadataName metadata_name(const ObjectGraph &graph, Id owner) {
  using detail::require;
  require(owner < graph.objects.size(), "metadata name owner");
  const auto &o = graph.objects[owner];
  require(detail::name_type(o.type) && o.strings.size() == 2 &&
              (o.integers.empty() || o.integers.size() == 3),
          "metadata name record");
  auto field = [&](Id id) -> std::optional<std::string_view> {
    if (id == none)
      return {};
    auto text = resolve_string(graph, id);
    return text.substr(0, text.find('\0'));
  };
  const auto &ids = o.integers.empty() ? o.strings : o.integers;
  const auto flags = o.integers.empty() ? 0u : o.integers[2];
  return {owner,
          field(ids[0]),
          field(ids[1]),
          bool(flags & detail::display_from_internal),
          bool(flags & detail::internal_from_display),
          bool(flags & detail::display_replaced),
          bool(flags & detail::internal_replaced)};
}

std::string_view ScalarAttribute::property_key() const noexcept {
  if (field == ScalarField::nat64_value)
    return "LcOaNat64AttributeValue";
  if (field == ScalarField::text)
    return "LcOaTextAttributeText";
  return {};
}
std::optional<std::string_view> ScalarAttribute::text() const & noexcept {
  if (field == ScalarField::nat64_value)
    return std::string_view(digits_.data(), length_);
  return stored_;
}

std::optional<ScalarAttribute> scalar_attribute(const ObjectGraph &g, Id owner,
                                                uint32_t version,
                                                MetadataRegistry profile) {
  using detail::require;
  require(owner < g.objects.size(), "scalar attribute owner");
  const auto &a = g.objects[owner];
  const bool text = a.type == 74 || a.type == 76;
  if (!text && a.type != 64 && a.type != 66 && a.type != 67)
    return {};
  require(!metadata_registry(profile).empty(), "invalid scalar profile");
  ScalarAttribute out;
  out.owner = owner;
  out.class_name = a.class_name;
  out.flags = a.flags;
  const auto cls = a.class_name == none
                       ? std::string_view{}
                       : metadata_name(g, a.class_name).internal.value_or("");
  if (text) {
    if (version < 5 && a.type == 76 &&
        cls.starts_with("LcOaBinaryAttributeProxy__"))
      return {};
    require(a.strings.size() == 1, "invalid text attribute");
    out.field = ScalarField::text;
    if (a.strings[0] != none) {
      const auto s = resolve_string(g, a.strings[0]);
      out.stored_ = s.substr(0, s.find('\0'));
    }
    return out;
  }
  require(a.wide.size() == 1, "invalid Nat64 attribute");
  out.field = ScalarField::nat64_value;
  out.number = a.wide.front();
  if (profile == MetadataRegistry::exporter_2017 ||
      profile == MetadataRegistry::freedom_2013) {
    out.hexadecimal = cls != "LcDgnElementId" && cls != "LcAcRevitElementId" &&
                      cls != "LcRevitId";
  } else {
    // Before 22 the explicit subclass name follows the numeric payload.
    // It was not yet available to the base reader's DWG conversion.
    out.hexadecimal = (a.flags & 0x02000000u) ||
                      (version >= 22 && version < 449 &&
                       cls == "LcOpDwgEntityAttrib");
  }
  auto first = out.digits_.data(), last = first + out.digits_.size();
  const auto r =
      out.hexadecimal
          ? std::to_chars(first, last, out.number, 16)
          : std::to_chars(first, last, std::bit_cast<int64_t>(out.number));
  require(r.ec == std::errc{}, "Nat64 formatting");
  if (out.hexadecimal)
    for (auto p = first; p != r.ptr; ++p)
      if (*p >= 'a' && *p <= 'f')
        *p -= 'a' - 'A';
  out.length_ = static_cast<uint8_t>(r.ptr - first);
  return out;
}

std::optional<BinaryAttribute> binary_attribute(const ObjectGraph &graph,
                                                Id owner, uint32_t version,
                                                uint64_t max_bytes) {
  using detail::require;
  require(owner < graph.objects.size(), "binary attribute owner");
  const auto &o = graph.objects[owner];
  const bool proxy = version < 5 && o.type == 76;
  if (!proxy && o.type != 88)
    return {};
  BinaryAttribute out;
  out.owner = owner;
  out.class_name = o.class_name;
  auto string = [&](Id id) {
    auto s = resolve_string(graph, id);
    return s.substr(0, s.find('\0'));
  };
  if (o.class_name != none) {
    require(o.class_name < graph.objects.size(), "binary attribute name index");
    if (proxy && !detail::name_type(graph.objects[o.class_name].type))
      return {};
    const auto name = metadata_name(graph, o.class_name);
    out.display_name = name.display;
    out.internal_name = name.internal;
    if (!out.internal_name || out.internal_name->empty())
      out.internal_name = out.display_name;
  }
  if (!proxy) {
    require(o.bytes.size() <= max_bytes, "binary attribute byte budget");
    out.stored = o.bytes;
    return out;
  }
  constexpr std::string_view prefix = "LcOaBinaryAttributeProxy__";
  if (!out.internal_name || !out.internal_name->starts_with(prefix))
    return {};
  out.internal_name->remove_prefix(prefix.size());
  out.text_proxy = true;
  require(o.strings.size() == 1, "missing binary attribute proxy text");
  const auto text = string(o.strings.front());
  // Only uppercase hexadecimal digits advance the native nibble cursor.
  auto digit = [](char c) {
    if (c >= '0' && c <= '9')
      return c - '0';
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
  };
  size_t digits = 0;
  for (char c : text)
    digits += digit(c) >= 0;
  require(!(digits & 1), "odd binary attribute proxy digit count");
  require(digits / 2 <= max_bytes, "binary attribute proxy byte budget");
  out.decoded.reserve(digits / 2);
  int high = -1;
  for (char c : text) {
    const int value = digit(c);
    if (value < 0)
      continue;
    if (high < 0)
      high = value;
    else {
      out.decoded.push_back(static_cast<uint8_t>((high << 4) | value));
      high = -1;
    }
  }
  return out;
}

PropertySlotIndex::PropertySlotIndex(const Model &model, uint64_t max_slots) {
  using detail::require;
  require(model.paged_metadata && model.hierarchy_graph == 1 &&
              !model.paths.empty() && model.graphs.size() >= 2,
          "property index requires a separate hierarchy");
  const auto &pages = model.paged_metadata->pages;
  require(pages.size() == model.graphs.size() - 2, "property graph count");
  offsets_.reserve(pages.size() + 1);
  offsets_.push_back(0);
  for (const auto &page : pages) {
    require(page.count <= max_slots - offsets_.back() &&
                page.count <= slots_.max_size() - offsets_.back(),
            "property index slot limit");
    offsets_.push_back(offsets_.back() + page.count);
  }
  require(offsets_.back() == model.property_attribute_count,
          "property index slot count");
  if (!offsets_.back())
    return;
  slots_.reserve(offsets_.back());
  const auto &objects = model.graphs[1].objects;
  std::vector<bool> seen(objects.size());
  size_t page = 0;
  for (size_t i = 1; i < model.paths.size(); ++i) {
    const auto owner = model.paths[i].object;
    require(owner < objects.size(), "property index owner");
    if (seen[owner])
      continue;
    seen[owner] = true;
    const auto &attrs = objects[owner].attributes;
    require(attrs.size() < none, "property index attribute limit");
    for (Id j = 0; j < attrs.size(); ++j) {
      const auto ref = attrs[j];
      if (ref.graph == 1)
        continue;
      while (page < pages.size() && slots_.size() == offsets_[page + 1])
        ++page;
      require(page < pages.size() && ref.graph == page + 2,
              "property index page order");
      const auto &roots = model.graphs[ref.graph].roots;
      if (pages[page].status == PropertyPage::Status::decoded)
        require(roots.size() == pages[page].count &&
                    roots[slots_.size() - offsets_[page]] == ref.object,
                "property index root mismatch");
      else
        require(roots.empty() && ref.object == none,
                "unavailable property root");
      slots_.push_back({owner, j});
    }
  }
  require(slots_.size() == offsets_.back(), "property index incomplete");
}
std::span<const PropertySlot> PropertySlotIndex::slots(Id graph) const & {
  detail::require(graph >= 2 && graph - 1 < offsets_.size(),
                  "property index graph");
  const size_t i = graph - 2;
  return std::span(slots_).subspan(offsets_[i], offsets_[i + 1] - offsets_[i]);
}
PropertyPageStatus property_page_status(const Model &model, Id owner) {
  using detail::require;
  require(!model.inline_partition && model.graphs.size() > 1 &&
              owner < model.graphs[1].objects.size(),
          "property page hierarchy owner");
  PropertyPageStatus result;
  for (const auto &a : model.graphs[1].objects[owner].attributes) {
    if (a.graph == 1)
      continue;
    require(a.graph >= 2 && a.graph < model.graphs.size(),
            "property page graph index");
    if (!result.slots)
      result.first_graph = a.graph;
    ++result.slots;
    result.last_graph = a.graph;
    result.split |= a.graph != result.first_graph;
    if (a.object == none) {
      ++result.missing;
      if (model.paged_metadata && a.graph - 2 < model.paged_metadata->pages.size() &&
          model.paged_metadata->pages[a.graph - 2].status != PropertyPage::Status::decoded)
        ++result.unavailable;
      continue;
    }
    const auto &objects = model.graphs[a.graph].objects;
    require(a.object < objects.size(), "property page object index");
    const auto type = objects[a.object].type;
    switch (type) {
    case 31:
    case 35:
    case 38:
    case 39:
    case 40:
    case 41:
    case 64:
    case 66:
    case 67:
    case 68:
    case 70:
    case 71:
    case 74:
    case 76:
    case 77:
    case 79:
    case 84:
    case 86:
    case 88:
    case 92:
    case 97:
    case 98:
    case 106:
    case 180:
    case 184:
    case 200:
      break;
    case 1:
    case 2:
    case 43:
    case 44:
    case 52:
    case 73:
    case 82:
    case 89:
      ++result.non_attributes;
      break;
    default:
      if (logical_node_type(type))
        ++result.non_attributes;
      else
        ++result.unverified;
    }
  }
  return result;
}

std::array<double, 2>
PlotTransform::vector(std::array<double, 2> v) const noexcept {
  return {v[0] * linear[0] + v[1] * linear[2],
          v[0] * linear[1] + v[1] * linear[3]};
}
std::array<double, 2>
PlotTransform::point(std::array<double, 2> p) const noexcept {
  auto v = vector(p);
  return {v[0] + translation[0], v[1] + translation[1]};
}
std::array<double, 3>
PlotMeasureSpace::homogeneous(std::array<double, 2> p) const noexcept {
  std::array<double, 3> h;
  for (size_t i = 0; i < 3; ++i)
    h[i] = p[0] * matrix[i] + p[1] * matrix[3 + i] + matrix[6 + i];
  return h;
}
std::optional<std::array<double, 2>>
PlotMeasureSpace::project(std::array<double, 2> p) const noexcept {
  const auto h = homogeneous(p);
  if (!std::isfinite(h[2]) || h[2] == 0)
    return std::nullopt;
  std::array<double, 2> xy{h[0] / h[2], h[1] / h[2]};
  if (!std::isfinite(xy[0]) || !std::isfinite(xy[1]))
    return std::nullopt;
  return xy;
}
PlotMeasureSpace plot_measure_space(const ObjectGraph &graph, Id owner) {
  using detail::require;
  const auto *rep = plot_fields<PlotRepresentation>(graph, owner);
  require(rep, "expected drawing representation");
  PlotMeasureSpace result;
  result.appearance = rep->appearance;
  if (result.appearance.object == none)
    return result;
  const auto *a = plot_fields<PlotAppearance>(graph, result.appearance.object);
  require(a, "missing drawing appearance");
  result.viewport = a->viewport;
  if (result.viewport.object == none)
    return result;
  const auto *v = plot_fields<PlotViewport>(graph, result.viewport.object);
  require(v, "missing drawing viewport");
  if (v->transform.present) {
    result.has_matrix = true;
    result.matrix = v->transform.values;
  }
  return result;
}
const PlotRecord *plot_record(const ObjectGraph &graph, Id owner) noexcept {
  const auto &records = graph.plot_records;
  const auto it = std::lower_bound(
      records.begin(), records.end(), owner,
      [](const PlotRecord &p, Id id) { return p.owner < id; });
  return it != records.end() && it->owner == owner ? &*it : nullptr;
}
PlotLinkView resolve_plot_link(const Model &model, const ObjectGraph &source,
                               const PlotLink &link) noexcept {
  const ObjectGraph *graph = &source;
  Id id = link.local.object;
  if (link.shared_index) {
    const auto index = *link.shared_index;
    if (index == -1)
      return {};
    graph = &model.shared_nodes;
    if (index < 0 || size_t(index) >= graph->roots.size())
      return {PlotLinkStatus::unavailable};
    id = graph->roots[index];
  }
  if (id == none)
    return {};
  if (id >= graph->objects.size())
    return {PlotLinkStatus::unavailable};
  if (!detail::plot_target(graph->objects[id].type, link.expected))
    return {PlotLinkStatus::wrong_type, graph, id};
  return {PlotLinkStatus::resolved, graph, id};
}
ObjectGraph decode_plot_record(std::span<const uint8_t> data, uint32_t version,
                               bool shared_nodes, const Options &options,
                               const GeometryCompression &compression,
                               std::span<const SchemaDefinition> schemas) {
  detail::require(data.size() <= options.max_decoded_chunk,
                  "drawing record size limit");
  detail::Cursor r(data, "drawing record");
  detail::require(r.u32() == 100, "drawing root ID must reset to 100");
  const auto type = r.u32();
  detail::require(detail::plot_type(type) || type == 125,
                  "expected a drawing record");
  detail::GeometryStreamContext context;
  context.version = version;
  context.use_shared_nodes = shared_nodes;
  context.compression = compression;
  context.schemas = schemas;
  ObjectGraph graph;
  r.pos = 0;
  detail::ObjectReader reader(data, graph, version, options, &context);
  graph.roots.push_back(reader.object(r));
  r.exact();
  return graph;
}
namespace {
constexpr std::array<std::string_view, 189> registry_names{
      "LcOaBad",
      "LcOa_LcOcStaticGroup",
      "LcOa_LcOcStaticLeaf",
      "LcOa_csMaterial",
      "LcOa_csAppearance",
      "LcOa_csCoordSet3f",
      "LcOa_csNormalSet3f",
      "LcOa_csNormalSet3s",
      "LcOa_csColorSet3f",
      "LcOa_csColorSet4f",
      "LcOa_csTexCoordSet2f",
      "LcOa_csIndexSet",
      "LcOa_csTriStripSet",
      "LcOaCoreShape",
      "LcOaRunTranslation",
      "LcOaRunTransRot",
      "LcOaRunTransRotScale",
      "LcOaRunMatrix",
      "LcOaNodeModified",
      "LcOaGroupModified",
      "LcOaUnknownAttribute",
      "LcOaUnknownNode",
      "LcOaExGeometry",
      "LcOaUnknownGeometry",
      "LcOaUnknownGraph",
      "LcOaGroup",
      "LcOaUnknownLight",
      "LcOaDistantLight",
      "LcOaPointLight",
      "LcOaSpotLight",
      "LcOaUnknownMaterial",
      "LcOaExMaterial",
      "LcOaPartition",
      "LcOaSemanticPriority",
      "LcOaUnknownSemanticPriority",
      "LcOaExSemanticPriority",
      "LcOaTransform",
      "LcOaUnknownTransform",
      "LcOaExBaseTransform",
      "LcOaExTransform",
      "LcOaExTrans",
      "LcOaExTransRot",
      "LcOaUnknownShape",
      "LcOaSensor",
      "LcOaPath",
      "LcOpCsbMaterial",
      "LcOpCsbGeometry",
      "LcOpCsbTransform",
      "LcOlLWGeometry",
      "LcOlLWMaterial",
      "LcOlLWTransform",
      "LcOlLWGraph",
      "LcOaRefMultiString",
      "LcOaExGroup",
      "LcOglMaterial",
      "LcOglAppearance",
      "LcOglColorSet3f",
      "LcOglColorSet4f",
      "LcOglColorSet4ub",
      "LcOglNormalSet3f",
      "LcOglCoordSet3f",
      "LcOglTexCoordSet2f",
      "LcOglTriStripSet",
      "LcOaPassiveAttribute",
      "LcOaNat64Attribute",
      "LcOaUnknownNat64Attribute",
      "LcOaExNat64Attribute",
      "LcOaExAnonNat64Attribute",
      "LcOaNameAttribute",
      "LcOaUnknownNameAttribute",
      "LcOaExNameAttribute",
      "LcOaExGeometryAttribute",
      "LcOaRunDynamicTransform",
      "LcOaRunPath",
      "LcOaTextAttribute",
      "LcOaUnknownTextAttribute",
      "LcOaExTextAttribute",
      "LcOaURLAttribute",
      "LcOaUnknownURLAttribute",
      "LcOaExURLAttribute",
      "LcOglPointSet",
      "LcOglLineStripSet",
      "LcUName",
      "LcUData",
      "LcOaPropertyAttribute",
      "LcOaUnknownPropertyAttribute",
      "LcOaExPropertyAttribute",
      "LcOglCacheNode",
      "LcOaBinaryAttribute",
      "LcOpElementRecord",
      "LcOaPublishAttribute",
      "LcOaUnknownPublishAttribute",
      "LcOaExPublishAttribute",
      "LcOglGeomRef",
      "LcOglTriStripSet4",
      "LcOglLineStripSet4",
      "LcOglPointSet4",
      "LcOaPresenterMaterialAttribute",
      "LcOaPresenterTextureSpaceAttribute",
      "LcOaMultiGeometry",
      "LcOglNormalSet3s",
      "LcOglBillboard",
      "LcOglTextStyle",
      "LcOglTextNode",
      "LcOglParametricCircle",
      "LcOglParametricCylinder",
      "LcOaPlotGeometryAttribute",
      "LcOaPlotPaperAttribute",
      "LcOaPlotEmbeddedFontsAttribute",
      "LcPlTransform",
      "LcPlAppearance",
      "LcPlArcSegment",
      "LcPlCanvas",
      "LcPlCanvasStyle",
      "LcPlCircleSegment",
      "LcPlColor",
      "LcPlEllipseSegment",
      "LcPlEmbeddedFont",
      "LcPlFontStyle",
      "LcPlGeometryBrush",
      "LcPlGeometryStream",
      "LcPlHatchBrush",
      "LcPlImageBrush",
      "LcPlImageHeader",
      "LcPlLinearGradientBrush",
      "LcPlPaperStyle",
      "LcPlPath",
      "LcPlPathFigure",
      "LcPlPathFigureStyle",
      "LcPlPathStreamStyle",
      "LcPlPathStyle",
      "LcPlSegmentOfPoints",
      "LcPlPointListSegment",
      "LcPlPolyBezierSegment",
      "LcPlPolyLineSegment",
      "LcPlPolyQuadraticBezierSegment",
      "LcPlPolyTriangle",
      "LcPlRadialGradientBrush",
      "LcPlResource",
      "LcPlSolidColorBrush",
      "LcPlStream",
      "LcPlStreamEntry",
      "LcPlStreamEntryContainer",
      "LcPlStroke",
      "LcPlText",
      "LcPlTextLine",
      "LcPlTextStyle",
      "LcPlTransform",
      "LcPlVertexColorBrush",
      "LcPlViewport",
      "LcAnActionShowViewpoint",
      "LcAnActionSetVariable",
      "LcAnActionPause",
      "LcAnActionPlayAnimation",
      "LcAnActionStopAnimation",
      "LcAnActionMessage",
      "LcAnActionLoadModel",
      "LcAnActionStoreProperty",
      "LcAnEventOnKeyPress",
      "LcAnHotspotSphere",
      "LcAnHotspotSelectionSphere",
      "LcAnEventOnHotspot",
      "LcAnEventOnVariable",
      "LcAnEventOnScript",
      "LcAnEventOnTimer",
      "LcAnEventOnAnimation",
      "LcAnEventOnCollision",
      "LcAnEventOnStart",
      "LcPlViewportStyle",
      "LcPlCoreShape",
      "LcPlGeomRef",
      "LcPlCoreShapeRepresentation",
      "LcPlCoreShapePathFigure",
      "LcPlPathFigure",
      "LcPlSegment",
      "LcPlCoreShapeText",
      "LcPlPathFigureAppearance",
      "LcPlTextAppearance",
      "LcPlBrush",
      "LcPlHatchPattern",
      "LcOaGuidAttribute",
      "LcOglExternalGeometry",
      "LcOglProteinAsset",
      "LcOglProteinAssetSchema",
      "LcOaSchemaPropertyAttribute",
      "LcOglJsonProteinAsset",
      "LcOglCacheDeviceGeomData",
      "LcOglCacheVertexData",
      "LcSvfTriStripSetWithTopology",
};
} // namespace
std::span<const std::string_view> metadata_registry(MetadataRegistry profile) noexcept {
  auto names = std::span(registry_names);
  switch (profile) {
  case MetadataRegistry::freedom_2013:
    return names.first<184>();
  case MetadataRegistry::exporter_2017:
    return names.first<188>();
  case MetadataRegistry::manage_2026:
  case MetadataRegistry::freedom_2027:
    return names;
  }
  return {};
}
std::string_view default_attribute_category(uint32_t type,
                                            MetadataRegistry profile) noexcept {
  if (profile != MetadataRegistry::manage_2026 &&
      profile != MetadataRegistry::freedom_2027)
    return {};
  switch (type) {
  case 31:
    return "LcOaMaterial";
  case 38:
  case 39:
  case 40:
  case 41:
    return "LcOaTransform";
  case 77:
  case 79:
    return "LcOaURLAttribute";
  case 200:
    return "LcOaProteinMaterialAttribute";
  case 35:
  case 64:
  case 66:
  case 68:
  case 70:
  case 71:
  case 74:
  case 76:
  case 84:
  case 86:
  case 88:
  case 92:
  case 97:
  case 98:
  case 106:
  case 180:
  case 184:
    return registry_names[type];
  default:
    return {};
  }
}
Id metadata_type_id(std::string_view name, MetadataRegistry profile) noexcept {
  const auto names = metadata_registry(profile);
  const auto it = std::find(names.begin(), names.end(), name);
  return it == names.end() ? none : static_cast<Id>(it - names.begin());
}
std::string_view metadata_type_name(uint32_t type,
                                    uint32_t container_version) noexcept {
  // The file version alone does not identify the producing runtime.
  // Limit the common mapping to the prefix shared by all four registries.
  if (container_version == 0 || container_version == 103 ||
      container_version == 431 || container_version == 448) {
    if (type < 184)
      return registry_names[type];
    // JsonProteinAsset is directly identified by the post-442 reader.
    if (container_version == 448 && type == 185)
      return registry_names[type];
  }
  return {};
}

std::optional<MetadataPublishFields>
metadata_publish_fields(const Object &object,
                        uint32_t container_version) noexcept {
  if (object.type != 92 ||
      (container_version >= 41 && (object.flags & 0x10000)) ||
      object.strings.size() != 8 || object.integers.size() != 1 ||
      object.wide.size() != 2)
    return std::nullopt;
  MetadataPublishFields result;
  result.flags = object.integers[0];
  auto has = [&](PublishOption option) {
    return (result.flags & static_cast<uint32_t>(option)) != 0;
  };
  result.title = object.strings[0];
  result.subject = object.strings[1];
  result.author = object.strings[2];
  result.publisher = object.strings[3];
  result.publish_date = object.wide[0];
  result.expiry_date = object.wide[1];
  result.copyright = object.strings[4];
  result.published_for = object.strings[5];
  result.comments = object.strings[6];
  result.keywords = object.strings[7];
  result.unknown_flags = result.flags & ~PublishInformation::known_flags;
  result.has_password = has(PublishOption::has_password);
  result.display_on_open = has(PublishOption::display_on_open);
  result.has_expiry_date = has(PublishOption::has_expiry_date);
  result.has_been_resaved = has(PublishOption::has_been_resaved);
  result.allow_resave = has(PublishOption::allow_resave);
  result.display_at_password = has(PublishOption::display_at_password);
  result.embed_textures = has(PublishOption::embed_textures);
  result.embed_database_properties =
      has(PublishOption::embed_database_properties);
  result.prevent_object_property_export =
      has(PublishOption::prevent_object_property_export);
  return result;
}

std::optional<MetadataDistantLightFields>
metadata_distant_light_fields(const Object &object) noexcept {
  if (object.type != 27 || object.numbers.size() != 12)
    return std::nullopt;
  MetadataDistantLightFields result;
  for (size_t i = 0; i < 3; ++i) {
    result.ambient_color[i] = object.numbers[i];
    result.diffuse_color[i] = object.numbers[i + 3];
    result.specular_color[i] = object.numbers[i + 6];
    result.direction[i] = object.numbers[i + 9];
  }
  return result;
}

std::optional<MetadataLightStateFields>
metadata_light_state_fields(const Object &object) noexcept {
  const bool supported_layout =
      object.type == 27 ||
      (object.type == 28 && (object.numbers.size() == 16 ||
                             (object.numbers.size() == 15 && object.integers.size() == 2))) ||
      (object.type == 29 && (object.numbers.size() == 21 ||
                             (object.numbers.size() == 20 && object.integers.size() == 2)));
  if (!supported_layout || object.integers.empty())
    return std::nullopt;
  MetadataLightStateFields result;
  result.on_value = object.integers.front();
  const uint32_t state = object.flags;
  result.state_word = state;
  result.on = result.on_value != 0;
  result.eye = (state & 1u) != 0;
  result.cast_shadow = (state & 2u) != 0;
  result.unknown_state_bits = state & ~3u;
  return result;
}

std::optional<LegacyGeometryNodeFields>
legacy_geometry_node_fields(const Object &o) noexcept {
  if (!geometry_node_type(o.type) || o.numbers.size() != 6 ||
      o.integers.size() != 2)
    return std::nullopt;
  LegacyGeometryNodeFields result;
  std::copy_n(o.numbers.begin(), 6, result.bounds.begin());
  result.primitive_count = o.integers[1];
  return result;
}
std::optional<MetadataGeometryResult>
metadata_geometry_result(const Object &o) noexcept {
  if (o.type != 71 || o.references.size() != 1 || o.numbers.size() != 6 ||
      (o.integers.size() != 3 && o.integers.size() != 4))
    return std::nullopt;
  MetadataGeometryResult result;
  result.geometry_reference = o.references.front();
  std::copy_n(o.numbers.begin(), 6, result.bounds.begin());
  result.primitive_count = o.integers[0];
  result.flags = o.integers[1];
  if (o.integers.size() == 4)
    result.checksum_present_word = o.integers[2];
  result.primitive_types_word = o.integers.back();
  return result;
}
std::optional<MetadataMaterialFields>
metadata_material_fields(const Object &object) noexcept {
  if (object.type != 31 || object.numbers.size() != 14)
    return std::nullopt;
  MetadataMaterialFields result;
  for (size_t i = 0; i < 3; ++i) {
    result.ambient_color[i] = object.numbers[i];
    result.diffuse_color[i] = object.numbers[i + 3];
    result.specular_color[i] = object.numbers[i + 6];
    result.emissive_color[i] = object.numbers[i + 9];
  }
  result.shininess = object.numbers[12];
  result.transparency = object.numbers[13];
  return result;
}

std::optional<Reference>
metadata_protein_material_asset_reference(const Object &object) noexcept {
  if (object.type != 200 || object.references.size() != 1)
    return std::nullopt;
  return object.references.front();
}

namespace {
using AttributeMap = std::vector<std::unordered_map<Id, size_t>>;
template <class Record, class Charge>
void bind_attribute_owners(const Model &model,
                           const AttributeMap &candidates_by_graph,
                           std::vector<Record> &result, Charge charge) {
  if (result.empty())
    return;
  for (Id graph_id = 0; graph_id < model.graphs.size(); ++graph_id) {
    const auto &graph = model.graphs[graph_id];
    for (Id owner_id = 0; owner_id < graph.objects.size(); ++owner_id) {
      const auto &owner = graph.objects[owner_id];
      for (Id ordinal = 0; ordinal < owner.attributes.size(); ++ordinal) {
        const auto attribute = owner.attributes[ordinal];
        if (attribute.graph >= candidates_by_graph.size())
          continue;
        const auto found =
            candidates_by_graph[attribute.graph].find(attribute.object);
        if (found == candidates_by_graph[attribute.graph].end())
          continue;
        charge();
        typename Record::Owner binding;
        binding.object = {graph_id, owner_id};
        binding.attribute_ordinal = ordinal;
        result[found->second].owners.push_back(std::move(binding));
      }
    }
  }

  if (!model.paths.empty() && model.hierarchy_graph < model.graphs.size()) {
    // The partition owns path zero even when the separate hierarchy uses
    // the same number for its placeholder. Inline layouts share one graph.
    const auto root =
        !model.graphs[0].roots.empty()
            ? path_reference(model, 0)
            : Reference{model.hierarchy_graph, model.paths[0].object};
    std::unordered_map<Id, std::vector<std::pair<size_t, size_t>>> owner_paths;
    for (size_t candidate = 0; candidate < result.size(); ++candidate)
      for (size_t owner = 0; owner < result[candidate].owners.size(); ++owner) {
        auto &binding = result[candidate].owners[owner];
        const auto &ref = binding.object;
        if (ref.graph == root.graph && ref.object == root.object) {
          charge();
          binding.paths.push_back(0);
        }
        if (ref.graph == model.hierarchy_graph)
          owner_paths[ref.object].emplace_back(candidate, owner);
      }
    if (!owner_paths.empty())
      for (Id path = 1; path < model.paths.size(); ++path) {
        const auto found = owner_paths.find(model.paths[path].object);
        if (found == owner_paths.end())
          continue;
        for (const auto &[candidate, owner] : found->second) {
          charge();
          result[candidate].owners[owner].paths.push_back(path);
        }
      }
  }
}

struct PublicationBody {
  uint32_t flags;
  std::array<uint64_t, 2> time;
  std::array<std::optional<std::string_view>, 8> text;
  auto operator<=>(const PublicationBody &) const = default;
};
PublicationBody publication_body(const PublishInformation &v) {
  PublicationBody key{v.flags,
                      {uint64_t(v.published), uint64_t(v.expires)},
                      {v.title, v.subject, v.author, v.publisher, v.copyright,
                       v.published_for, v.comments, v.keywords}};
  for (size_t i = 0; i < key.text.size(); ++i)
    if (v.null_strings[i])
      key.text[i].reset();
  return key;
}
} // namespace

PublicationIndex publication_index(const Scene &scene, Id model_id,
                                   uint64_t max_entries) {
  using detail::require;
  require(model_id < scene.models.size(), "publication model index");
  const auto &model = scene.models[model_id];
  auto charge = [&] {
    require(max_entries > 0, "publication index entry limit");
    --max_entries;
  };
  PublicationIndex out;
  std::map<PublicationBody, std::vector<Id>> bodies;
  if (scene.products) {
    out.products_loaded = true;
    const auto &p = *scene.products;
    require(p.blocks.size() == p.chunks.size() && p.blocks.size() < none,
            "publication directory size");
    constexpr std::string_view leaf = "LcOpNwdPublish";
    const auto scoped = model.name + "\\" + std::string(leaf);
    for (Id i = 0; i < p.blocks.size(); ++i) {
      const auto &name = p.chunks[i].name;
      if (name != leaf && (model.name.empty() || name != scoped))
        continue;
      charge();
      out.blocks.push_back(i);
      const auto &block = p.blocks[i];
      if (block.status != ProductStatus::decoded)
        continue;
      const auto *v = std::get_if<PublishInformation>(&block.value);
      require(v, "decoded publication block type");
      bodies[publication_body(*v)].push_back(i);
    }
  }
  require(model.graphs.size() < none && model.paths.size() < none,
          "publication model size");
  AttributeMap lookup(model.graphs.size());
  for (Id graph = 0; graph < model.graphs.size(); ++graph) {
    const auto &g = model.graphs[graph];
    require(g.objects.size() < none, "publication graph size");
    for (Id id = 0; id < g.objects.size(); ++id) {
      const auto &o = g.objects[id];
      if (o.type != 92)
        continue;
      const auto fields = metadata_publish_fields(o, scene.version);
      require(fields.has_value(), "invalid publication attribute");
      charge();
      lookup[graph].emplace(id, out.records.size());
      auto &record = out.records.emplace_back();
      record.attribute = {graph, id};
      PublicationBody key{fields->flags, {o.wide[0], o.wide[1]}, {}};
      for (size_t j = 0; j < key.text.size(); ++j)
        if (o.strings[j] != none)
          key.text[j] = resolve_string(g, o.strings[j]);
      const auto match = bodies.find(key);
      if (match != bodies.end()) {
        require(match->second.size() <= max_entries,
                "publication index match limit");
        max_entries -= match->second.size();
        record.matching_blocks = match->second;
      }
    }
  }
  bind_attribute_owners(model, lookup, out.records, charge);
  return out;
}

std::vector<MetadataProteinMaterialAssetCandidates>
metadata_protein_material_asset_candidates(const Model &model) {
  std::unordered_map<std::string_view, std::vector<Id>> assets_by_json;
  assets_by_json.reserve(model.assets.size());
  std::vector<std::unordered_map<Id, std::vector<Id>>> assets_by_graph_object(
      model.graphs.size());
  for (Id asset = 0; asset < model.assets.size(); ++asset)
    if (!model.assets[asset].json.empty())
      assets_by_json[model.assets[asset].json].push_back(asset);
    else if (model.assets[asset].protein &&
             model.assets[asset].protein->graph < model.graphs.size() &&
             model.assets[asset].protein->object != none)
      assets_by_graph_object[model.assets[asset].protein->graph]
          [model.assets[asset].protein->object]
              .push_back(asset);

  std::vector<MetadataProteinMaterialAssetCandidates> result;
  AttributeMap candidates_by_graph(model.graphs.size());
  for (Id graph_id = 0; graph_id < model.graphs.size(); ++graph_id) {
    const auto &graph = model.graphs[graph_id];
    for (Id object_id = 0; object_id < graph.objects.size(); ++object_id) {
      const auto &object = graph.objects[object_id];
      const auto reference = metadata_protein_material_asset_reference(object);
      if (!reference || reference->object == none ||
          reference->graph >= model.graphs.size())
        continue;
      const auto &target_graph = model.graphs[reference->graph];
      if (reference->object >= target_graph.objects.size())
        continue;
      const auto &target = target_graph.objects[reference->object];
      MetadataProteinMaterialAssetCandidates candidates;
      candidates.attribute = {graph_id, object_id};
      candidates.serialized_asset = *reference;
      if (target.type == 182) {
        candidates.match_kind =
            MetadataProteinMaterialAssetMatchKind::graph_object_identity;
        const auto &graph_assets = assets_by_graph_object[reference->graph];
        const auto match = graph_assets.find(reference->object);
        if (match != graph_assets.end())
          candidates.assets = match->second;
      } else if (target.type == 185 && !target.strings.empty()) {
        candidates.match_kind =
            MetadataProteinMaterialAssetMatchKind::exact_json_content;
        const auto match = assets_by_json.find(
            resolve_string(target_graph, target.strings.front()));
        if (match != assets_by_json.end())
          candidates.assets = match->second;
      } else {
        continue;
      }
      candidates_by_graph[graph_id].emplace(object_id, result.size());
      result.push_back(std::move(candidates));
    }
  }

  bind_attribute_owners(model, candidates_by_graph, result, [] {});
  return result;
}

std::optional<MetadataPaperStyleFields>
metadata_paper_style_fields(const Object &object) noexcept {
  if (object.type != 125 || object.flags > 1 || object.bytes.size() != 4 ||
      object.integers.size() != 2 || object.integers[1] > 1 ||
      (object.numbers.size() != 6 && object.numbers.size() != 15) ||
      (object.integers[1] != 0) != (object.numbers.size() == 15))
    return std::nullopt;
  MetadataPaperStyleFields result;
  result.visible = object.flags != 0;
  std::copy(object.bytes.begin(), object.bytes.end(), result.color.begin());
  result.units = object.integers[0];
  std::copy_n(object.numbers.begin(), 2, result.size.begin());
  std::copy_n(object.numbers.begin() + 2, 4, result.clip.begin());
  if (object.numbers.size() == 15) {
    std::array<double, 9> matrix{};
    std::copy_n(object.numbers.begin() + 6, matrix.size(), matrix.begin());
    result.transform = matrix;
  }
  return result;
}

std::optional<MetadataLightFields>
metadata_light_fields(const Object &object) noexcept {
  const auto &v = object.numbers;
  if (object.type != 28 && object.type != 29)
    return std::nullopt;
  if (object.type == 28 && v.size() != 15 && v.size() != 16)
    return std::nullopt;
  if (object.type == 29 && v.size() != 20 && v.size() != 21)
    return std::nullopt;

  MetadataLightFields result;
  auto copy3 = [&](size_t at, std::array<double, 3> &out) {
    for (size_t i = 0; i < out.size(); ++i)
      out[i] = v[at + i];
  };
  copy3(0, result.ambient_color);
  copy3(3, result.diffuse_color);
  copy3(6, result.specular_color);
  copy3(9, result.position);
  if (object.type == 28) {
    copy3(12, result.attenuation);
    if (v.size() == 16)
      result.radius_of_influence = v[15];
    return result;
  }

  if (v.size() == 20) {
    copy3(12, result.direction.emplace());
    copy3(15, result.attenuation);
    result.drop_off_rate = v[18];
    result.cutoff_angle = v[19];
  } else {
    copy3(12, result.attenuation);
    result.radius_of_influence = v[15];
    copy3(16, result.direction.emplace());
    result.drop_off_rate = v[19];
    result.cutoff_angle = v[20];
  }
  return result;
}
} // namespace nwd
