#include "internal.hpp"
#include "shape_fields.hpp"
namespace nwd::detail {
struct Ref {
  uint32_t type = 0;
  Id index = none;
};
static uint64_t transform_hash(const Transform &t) {
  uint64_t h = 1469598103934665603ull;
  h = (h ^ t.type) * 1099511628211ull;
  for (auto value : t.values) {
    uint64_t bits;
    std::memcpy(&bits, &value, 8);
    h = (h ^ bits) * 1099511628211ull;
  }
  return h;
}
class Fragments {
  Cursor r;
  Model &m;
  uint32_t version;
  const Options &options;
  std::vector<Ref> references;
  std::unordered_multimap<uint64_t, Id> transforms;
  std::shared_ptr<ObjectGraph> protein_graph;
  std::unique_ptr<ObjectReader> protein_reader;
  std::unordered_map<Id, Id> protein_assets;
  size_t protein_wire_count = 0;
  uint32_t depth = 0;
  Id protein_asset(Id object) {
    if (object == none)
      return none;
    auto [it, added] =
        protein_assets.try_emplace(object, static_cast<Id>(m.assets.size()));
    if (added) {
      Asset asset;
      asset.protein = ProteinAssetReference{none, object, protein_graph};
      m.assets.push_back(std::move(asset));
    }
    return it->second;
  }
  Ref object(Id *wire = nullptr) {
    require(++depth < 128, "fragment object recursion limit");
    struct Depth {
      uint32_t &d;
      ~Depth() { --d; }
    } depth_guard{depth};
    const auto start = r.pos;
    uint32_t id = r.u32();
    if (!id)
      return {};
    if (id == 1) {
      id = r.u32();
      require(id < references.size() && references[id].type != 0,
              "missing object reference");
      if (wire)
        *wire = id;
      return references[id];
    }
    if (id < 100 || id >= options.max_objects)
      r.fail("object ID limit: " + std::to_string(id));
    if (id >= references.size())
      references.resize(id + 1);
    require(references[id].type == 0, "duplicate object ID");
    uint32_t type = r.u32();
    require(type != 0, "invalid fragment object class");
    if (wire)
      *wire = id;
    Ref ref{type, none};
    if (type != 182)
      references[id] = ref; // reserve before children can redefine this wire ID
    if (type == 13) {
      Instance x;
      x.precision = r.f64();
      x.primitive_count = r.u32();
      x.bits = r.u32();
      x.flags = r.u32();
      x.path = r.u32();
      auto t = object();
      require(!t.type || (t.type >= 14 && t.type <= 17),
              "shape transform type");
      x.transform = t.index;
      auto a = object();
      require(!a.type || a.type == 55, "shape appearance type");
      x.appearance = a.index;
      if (fragment_flags(x.flags, version).has_auxiliary_transform()) {
        auto saved = read_auxiliary_transform_fields(r);
        x.auxiliary_transform = static_cast<Id>(m.auxiliary_transforms.size());
        m.auxiliary_transforms.push_back(saved);
      }
      auto g = object();
      require(g.type == 93, "shape geometry reference type");
      x.geometry_reference = g.index;
      ref.index = static_cast<Id>(m.instances.size());
      m.instances.push_back(x);
    } else if (type >= 14 && type <= 17) {
      auto t = read_run_transform_fields(r, type, version);
      ++m.source_transform_count;
      if (options.intern_transforms) {
        auto h = transform_hash(t);
        auto range = transforms.equal_range(h);
        for (auto i = range.first; i != range.second; ++i) {
          auto &existing = m.transforms[i->second];
          if (existing.type == t.type &&
              std::memcmp(existing.values.data(), t.values.data(),
                          sizeof(t.values)) == 0) {
            ref.index = i->second;
            break;
          }
        }
        if (ref.index == none) {
          ref.index = static_cast<Id>(m.transforms.size());
          m.transforms.push_back(t);
          transforms.emplace(h, ref.index);
        }
      } else {
        ref.index = static_cast<Id>(m.transforms.size());
        m.transforms.push_back(t);
      }
    } else if (type == 54) {
      Material material;
      for (auto &v : material.values)
        v = r.f32();
      ref.index = static_cast<Id>(m.materials.size());
      m.materials.push_back(material);
    } else if (type == 55) {
      auto a = read_appearance(r, version, [&](uint32_t type) {
        auto child = object();
        require(!child.type || child.type == type, "appearance child type");
        return type == 182 ? protein_asset(child.index) : child.index;
      });
      ref.index = static_cast<Id>(m.appearances.size());
      m.appearances.push_back(a);
    } else if (type == 182) {
      if (!protein_reader) {
        protein_graph = std::make_shared<ObjectGraph>();
        protein_reader = std::make_unique<ObjectReader>(
            r.data, *protein_graph, version, options, nullptr, true);
      }
      r.pos = start;
      ref.index = protein_reader->object(r);
      const auto definitions = protein_reader->wire_objects();
      for (; protein_wire_count < definitions.size(); ++protein_wire_count) {
        auto [wire, object] = definitions[protein_wire_count];
        if (wire >= references.size())
          references.resize(wire + 1);
        require(references[wire].type == 0,
                "Protein graph redefines a fragment wire ID");
        references[wire] = {protein_graph->objects[object].type, object};
      }
    } else if (type == 185) {
      Asset a;
      a.json = r.string();
      if (version >= 447)
        a.extra = r.string();
      uint32_t n = r.u32();
      require(n < 1000000, "asset file count");
      for (uint32_t i = 0; i < n; ++i) {
        auto name = r.string();
        auto embedded = r.u32();
        require(embedded <= 1, "invalid asset embedded flag");
        if (embedded)
          a.embedded_files.push_back(
              read_embedded_asset(r, std::move(name), none, i));
        else
          a.files.emplace_back(name, r.string());
      }
      ref.index = static_cast<Id>(m.assets.size());
      m.assets.push_back(std::move(a));
    } else if (type == 93) {
      auto g = read_geometry_reference_user(r, version);
      uint32_t gid = r.u32();
      require(gid >= 1 && gid <= m.geometries.size(),
              "geometry ID outside record table");
      g.geometry = gid - 1;
      ref.index = static_cast<Id>(m.geometry_references.size());
      m.geometry_references.push_back(g);
    } else
      r.fail("unknown fragment object type " + std::to_string(type));
    references[id] = ref;
    return ref;
  }

public:
  Fragments(Model &model, std::span<const uint8_t> bytes, uint32_t v,
            const Options &o)
      : r(bytes, "fragments"), m(model), version(v), options(o) {
    m.fragment_version = v;
  }
  void read_array() {
    const auto count = r.u32();
    const auto start = m.instances.size() + m.null_fragment_positions.size();
    const auto total = start + count;
    require(total <= options.max_objects && total < none,
            "fragment count resource limit");
    require(count <= (r.data.size() - r.pos) / 4, "truncated fragment array");
    // A null header occupies only four bytes. Bound initial allocation by
    // the number of complete shapes or back-references that could fit.
    const auto capacity = std::min<size_t>(count, (r.data.size() - r.pos) / 8);
    m.instances.reserve(m.instances.size() + capacity);
    m.fragment_wire_ids.reserve(m.instances.size() + capacity);
    if (references.empty())
      references.reserve(
          std::min<uint64_t>(options.max_objects, uint64_t(capacity) * 2 + 100));
    for (uint32_t i = 0; i < count; ++i) {
      size_t before = m.instances.size();
      Id wire = none;
      auto ref = object(&wire);
      if (!ref.type) {
        m.null_fragment_positions.push_back(static_cast<Id>(start + i));
        continue;
      }
      require(ref.type == 13 && ref.index < m.instances.size(),
              "expected completed shape object");
      if (before == m.instances.size()) {
        m.fragment_aliases.push_back({static_cast<Id>(before), ref.index});
        m.instances.push_back(m.instances[ref.index]);
      }
      m.fragment_wire_ids.push_back(wire);
    }
    require(m.instances.size() + m.null_fragment_positions.size() == total,
            "fragment output count mismatch");
  }
  std::shared_ptr<LegacyFragmentTable> read() {
    read_array();
    std::shared_ptr<LegacyFragmentTable> table;
    if (version >= 28 && version < 32) {
      table = std::make_shared<LegacyFragmentTable>();
      table->first_array_size = static_cast<uint32_t>(
          m.instances.size() + m.null_fragment_positions.size());
      if (version == 28) {
        table->compact_frags_once_word = r.u32();
        // Both arrays share the wire dictionary. A zero tail word is
        // indistinguishable from four alignment bytes in a single-array file.
        if (r.data.size() - r.pos >= 4) {
          table->has_second_array = true;
          read_array();
        }
      }
      table->instance_ordinals.reserve(m.instances.size());
      for (const auto &instance : m.instances)
        table->instance_ordinals.push_back(instance.path);
    }
    r.exact();
    return table;
  }
  void read_overrides(NwfData &data, uint64_t &remaining) {
    auto n = r.u32();
    const auto first = data.appearance_overrides.size();
    const auto limit = std::min<uint64_t>(none, options.max_objects);
    require(first <= limit && n <= limit - first &&
                data.appearance_snapshots.size() < limit,
            "appearance override count limit");
    NwfAppearanceSnapshot snapshot{none, static_cast<Id>(first), n};
    for (uint32_t i = 0; i < n; ++i) {
      auto a = object();
      require(a.type == 55, "NWF override must be appearance");
      AppearanceSelection s;
      s.appearance = a.index;
      if (version < 34) {
        auto set = std::make_shared<ImplicitPathSet>();
        read_implicit_path_set(r, *set, s.paths, remaining);
        s.implicit_set = std::move(set);
      } else {
        auto count = r.u32();
        require(count <= remaining && count <= (r.data.size() - r.pos) / 4,
                "override path count limit");
        remaining -= count;
        s.paths.reserve(count);
        for (uint32_t j = 0; j < count; ++j)
          s.paths.push_back(r.u32());
      }
      data.appearance_overrides.push_back(std::move(s));
    }
    Id asset = none;
    if (version >= 438) {
      auto a = object();
      snapshot.tail_type = a.type;
      if (a.type == 55)
        snapshot.default_appearance = a.index;
      else if (a.type == protein_asset_wire_type(version)) {
        if (a.type == 182)
          a.index = protein_asset(a.index);
        asset = a.index; // retained for inspection, not a default appearance
      } else
        require(!a.type || a.type == 54, "unsupported NWF appearance tail");
      snapshot.tail_index = a.index;
    }
    r.exact();
    require(m.appearances.size() <= limit && m.materials.size() <= limit &&
                m.assets.size() <= limit, "NWF appearance arena limit");
    data.global_asset = asset;
    data.appearance_snapshots.push_back(snapshot);
  }
};
std::shared_ptr<LegacyFragmentTable>
read_instances(Model &m, std::span<const uint8_t> data, uint32_t version,
               const Options &o) {
  return Fragments(m, data, version, o).read();
}
void read_nwf_appearances(NwfData &n, std::span<const uint8_t> data,
                          uint32_t version, const Options &o, uint64_t *remaining) {
  auto local = o.max_objects;
  Fragments(n.appearance_values, data, version, o)
      .read_overrides(n, remaining ? *remaining : local);
}
} // namespace nwd::detail
namespace nwd {
std::optional<FragmentSource> Model::fragment_source(Id instance) const {
  if (instance >= fragment_wire_ids.size() || instance >= instances.size())
    return std::nullopt;
  FragmentSource out;
  out.wire_id = fragment_wire_ids[instance];
  out.definition = instance;
  if (!fragment_aliases.empty()) {
    auto it = std::lower_bound(
        fragment_aliases.begin(), fragment_aliases.end(), instance,
        [](const FragmentAlias &a, Id i) { return a.instance < i; });
    if (it != fragment_aliases.end() && it->instance == instance)
      out.definition = it->definition;
  }
  // Null at position p with k earlier nulls precedes compact slot i iff
  // p - k <= i. This predicate is monotone even for consecutive nulls.
  size_t lo = 0, hi = null_fragment_positions.size();
  while (lo < hi) {
    const auto mid = lo + (hi - lo) / 2;
    if (null_fragment_positions[mid] <= instance + mid)
      lo = mid + 1;
    else
      hi = mid;
  }
  out.position = out.index = static_cast<Id>(instance + lo);
  if (fragment_version == 28 && legacy_fragments &&
      legacy_fragments->has_second_array &&
      out.position >= legacy_fragments->first_array_size) {
    out.array = 1;
    out.index -= legacy_fragments->first_array_size;
  }
  return out;
}
std::optional<Id> Model::instance_at_fragment_position(Id position) const {
  if (position >= fragment_wire_ids.size() + null_fragment_positions.size())
    return std::nullopt;
  const auto first = null_fragment_positions.begin();
  auto it = std::lower_bound(first, null_fragment_positions.end(), position);
  if (it != null_fragment_positions.end() && *it == position)
    return std::nullopt;
  const auto slot = position - static_cast<Id>(it - first);
  if (slot >= fragment_wire_ids.size() || slot >= instances.size())
    return std::nullopt;
  return slot;
}
std::array<double, 16> detail::run_matrix(const Transform &t) {
  std::array<double, 16> out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  require(t.type >= 14 && t.type <= 17, "unsupported transform type");
  auto &v = t.values;
  if (t.type == 17) {
    for (unsigned i = 0; i < 12; ++i)
      out[i] = v[i];
    for (unsigned i = 0; i < 3; ++i)
      out[12 + i] = v[13 + i];
    out[15] = v[12];
  } else {
    for (unsigned j = 0; j < 3; ++j)
      out[12 + j] = v[j];
    if (t.type >= 15) {
      double x = v[3], y = v[4], z = v[5], w = v[6],
             s = t.type == 16 ? v[7] : 1;
      require(std::abs(x * x + y * y + z * z + w * w - 1) < 1e-5,
              "non-unit rotation quaternion");
      out[0] = (1 - 2 * (y * y + z * z)) * s;
      out[1] = 2 * (x * y + z * w) * s;
      out[2] = 2 * (x * z - y * w) * s;
      out[4] = 2 * (x * y - z * w) * s;
      out[5] = (1 - 2 * (x * x + z * z)) * s;
      out[6] = 2 * (y * z + x * w) * s;
      out[8] = 2 * (x * z + y * w) * s;
      out[9] = 2 * (y * z - x * w) * s;
      out[10] = (1 - 2 * (x * x + y * y)) * s;
    }
  }
  return out;
}
std::array<double, 16> world_matrix(const Model &m, const Instance &instance) {
  using namespace detail;
  std::array<double, 16> out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  if (instance.transform != none) {
    require(instance.transform < m.transforms.size(),
            "invalid transform handle");
    return run_matrix(m.transforms[instance.transform]);
  }
  if (fragment_flags(m, instance).origin_fallback()) {
    require(instance.geometry_reference < m.geometry_references.size(),
            "invalid geometry reference");
    for (unsigned j = 0; j < 3; ++j)
      out[12 + j] =
          m.geometry_references[instance.geometry_reference].origin[j];
  }
  return out;
}
} // namespace nwd
