#include "guid_text.hpp"
#include <set>
namespace nwd {
MaterialProjection project_material_attribute(const Object &o) {
  detail::require(o.type == 31 && o.numbers.size() == 14,
                  "expected explicit material attribute");
  MaterialProjection out;
  for (size_t i = 0; i < 14; ++i) {
    double x = o.numbers[i];
    detail::require(std::isfinite(x) &&
                        std::abs(x) <= std::numeric_limits<float>::max(),
                    "invalid material attribute component");
    out.raw.values[i] = static_cast<float>(x);
  }
  out.converted = out.raw;
  out.converted.values[12] = std::clamp(out.raw.shininess(), 1e-5f, 1.f);
  if (o.numbers[13] <= 0.1)
    out.converted.values[13] = 0;
  return out;
}
namespace detail {
struct MaterialAssetKey {
  Id json = none, extra = none, files = none;
};
} // namespace detail
namespace {
using AssetKey = detail::MaterialAssetKey;
using detail::require;
uint64_t material_ref(Reference r) {
  return (uint64_t(r.graph) << 32) | r.object;
}

// Intern exact strings and file lists. The string views borrow original
// buffers only during construction. Equal content never replaces slot IDs.
struct MaterialTables {
  uint64_t bytes, work, limit;
  std::unordered_map<std::string_view, Id> strings;
  std::map<std::vector<Id>, Id> lists;
  void take(size_t n, size_t width) {
    require(n <= limit && n <= bytes / width, "material index table limit");
    bytes -= n * width;
  }
  void charge(size_t n) {
    require(n <= work, "material index work limit");
    work -= n;
  }
  Id intern(std::string_view text) {
    if (text.empty())
      return none;
    auto [it, added] =
        strings.try_emplace(text, static_cast<Id>(strings.size()));
    if (added) {
      require(strings.size() <= limit, "material string count");
      take(1, 80);
    }
    return it->second;
  }
  void embedded(std::vector<Id> &keys, const EmbeddedAssetFile &f) {
    keys.push_back(1);
    keys.push_back(intern(f.name));
    keys.push_back(intern(f.prefix));
    keys.push_back(intern(f.suffix));
    keys.push_back(f.bytes.empty()
                       ? none
                       : intern(std::string_view(
                             reinterpret_cast<const char *>(f.bytes.data()),
                             f.bytes.size())));
  }
  void external(std::vector<Id> &keys, std::string_view name,
                std::string_view path) {
    keys.push_back(0);
    keys.push_back(intern(name));
    keys.push_back(intern(path));
  }
  Id list(std::vector<Id> &keys) {
    if (keys.empty())
      return none;
    auto [it, added] =
        lists.try_emplace(std::move(keys), static_cast<Id>(lists.size()));
    if (added) {
      require(lists.size() <= limit, "material file list count");
      take(1, 80);
    }
    return it->second;
  }
  void files(size_t n) {
    charge(n);
    take(n, sizeof(AssetFileSlot) + sizeof(MetadataAssetValues::File) +
                5 * sizeof(Id));
  }
  AssetKey key(const Asset &a) {
    auto n = a.files.size() + a.embedded_files.size();
    files(n);
    AssetGraph slots;
    uint64_t remaining = n;
    asset_slots(slots, a, remaining);
    std::vector<Id> keys;
    keys.reserve(5 * n);
    for (auto &slot : slots.files)
      if (slot.embedded != none)
        embedded(keys, a.embedded_files[slot.embedded]);
      else {
        auto &file = a.files[slot.file];
        external(keys, file.first, file.second);
      }
    return {intern(a.json), intern(a.extra), list(keys)};
  }
  AssetKey key(const ObjectGraph &g, Id owner, uint32_t version) {
    auto &o = g.objects.at(owner);
    require(!o.integers.empty(), "missing material file count");
    auto n = o.integers.front();
    files(n);
    charge(g.embedded_files.size());
    uint64_t remaining = n;
    auto slots = metadata_slots(g, owner, version, remaining);
    std::vector<Id> keys;
    keys.reserve(5ull * n);
    for (auto &slot : slots.files)
      if (slot.embedded != none)
        embedded(keys, g.embedded_files[slot.embedded]);
      else
        external(keys, resolve_string(g, slot.name),
                 resolve_string(g, slot.path));
    return {intern(resolve_string(g, slots.json)),
            intern(resolve_string(g, slots.extra)), list(keys)};
  }
};
using RevisionGuid = std::array<uint8_t, 16>;
using Json = nlohmann::json;
struct RevisionFields {
  std::map<std::string, RevisionGuid> nodes;
  std::map<RevisionGuid, Id> occurrences;
};
RevisionFields revision_fields(std::string_view text, uint64_t &remaining) {
  RevisionFields out;
  std::vector<std::set<std::string>> keys;
  auto check = [&](int depth, Json::parse_event_t event, Json &value) {
    using Event = Json::parse_event_t;
    require(depth >= 0 && depth < 128, "material JSON depth");
    debit(remaining, 1);
    if (event == Event::object_start)
      keys.emplace_back();
    if (event == Event::object_end) {
      require(!keys.empty(), "material JSON object stack");
      keys.pop_back();
    }
    if (event == Event::key || (event == Event::value && value.is_string())) {
      auto &s = value.get_ref<const std::string &>();
      if (event == Event::key)
        require(!keys.empty() && keys.back().insert(s).second,
                "duplicate material JSON key");
      if (auto guid = detail::read_guid_text(s))
        ++out.occurrences[*guid];
    }
    return true;
  };
  try {
    auto j = Json::parse(text, check);
    require(j.at("version") == 2 && j.at("materials").is_object(),
            "material revision JSON version");
    auto child = [](const Json &value, const char *key) -> const Json & {
      static const Json empty;
      auto it = value.find(key);
      return it == value.end() ? empty : *it;
    };
    for (auto &[node, v] : j.at("materials").items()) {
      auto &id = child(v, "InstanceIdentifier");
      auto &values =
          child(child(child(child(v, "properties"), "uuids"), "VersionGUID"),
                "values");
      if (!id.is_string() || !values.is_array() || values.size() != 1 ||
          values[0] != id)
        continue;
      auto guid = detail::read_guid_text(id.get_ref<const std::string &>());
      if (guid && *guid != RevisionGuid{} && out.occurrences.at(*guid) == 2)
        out.nodes.emplace(node, *guid);
    }
  } catch (const Json::exception &e) {
    throw Error(std::string("invalid material revision JSON: ") + e.what());
  }
  return out;
}
// Compare original text, including unknown fields, number spelling and
// property order. Only unescaped, standalone paired GUID strings may differ.
bool revision_bytes(std::string_view a, std::string_view b,
                    const std::vector<AssetRevision::Change> &changes) {
  if (a.size() != b.size() || changes.empty())
    return false;
  std::map<RevisionGuid, std::pair<RevisionGuid, unsigned>> replacements;
  for (auto &c : changes)
    replacements.emplace(c.before, std::pair{c.after, 0u});
  for (size_t i = 0; i < a.size();) {
    if (a[i] != b[i])
      return false;
    if (a[i++] != '"')
      continue;
    auto begin = i;
    while (i < a.size() && a[i] != '"') {
      if (a[i] == '\\')
        ++i;
      ++i;
    }
    if (i >= a.size() || b[i] != '"')
      return false;
    auto x = a.substr(begin, i - begin), y = b.substr(begin, i - begin);
    ++i;
    if (x == y)
      continue;
    auto l = detail::read_guid_text(x), r = detail::read_guid_text(y);
    if (!l || !r)
      return false;
    auto it = replacements.find(*l);
    if (it == replacements.end() || it->second.first != *r)
      return false;
    ++it->second.second;
  }
  return std::all_of(replacements.begin(), replacements.end(),
                     [](auto &r) { return r.second.second == 2; });
}
} // namespace
AssetRevision compare_asset_revisions(const Asset &a, const Asset &b,
                                      const Options &o) {
  using Status = AssetRevision::Status;
  AssetRevision result;
  if (a.protein || b.protein)
    return result;
  auto limit = std::min<uint64_t>(none - 1, o.max_objects);
  MaterialTables t{o.max_decoded_chunk, limit, limit, {}, {}};
  require(a.json.size() <= t.bytes && b.json.size() <= t.bytes - a.json.size(),
          "material JSON byte limit");
  auto x = t.key(a), y = t.key(b);
  result.same_extra = x.extra == y.extra;
  result.same_files = x.files == y.files;
  if (a.json.empty() || b.json.empty())
    return result;
  if (x.json == y.json) {
    result.status = Status::identical_json;
    return result;
  }
  result.status = Status::different_json;
  if (a.json.size() != b.json.size())
    return result;
  auto before = revision_fields(a.json, t.work);
  auto after = revision_fields(b.json, t.work);
  std::vector<AssetRevision::Change> changes;
  for (auto &[name, id] : before.nodes) {
    auto it = after.nodes.find(name);
    if (it == after.nodes.end() || it->second == id)
      continue;
    if (after.occurrences.contains(id) ||
        before.occurrences.contains(it->second))
      return result;
    changes.push_back({name, id, it->second});
  }
  if (revision_bytes(a.json, b.json, changes)) {
    result.status = Status::paired_revision;
    result.changes = std::move(changes);
  }
  return result;
}
struct MaterialSourceIndex::Impl {
  const Model *model;
  std::vector<MaterialPath> paths;
  std::vector<MaterialLayer> layers;
  std::vector<MaterialProjection> projections;
  std::vector<AssetKey> assets;
  std::unordered_map<Id, Id> counts;
  std::unordered_map<uint64_t, AssetKey> metadata;
};
MaterialSourceIndex::MaterialSourceIndex(const Model &m, uint32_t version,
                                         const Options &o) {
  require(!m.paths.empty() && !m.missing_partition() &&
              (!m.paged_metadata || m.paged_metadata->properties_complete()),
          "material index needs complete hierarchy and properties");
  auto limit = std::min<uint64_t>(none - 1, o.max_objects);
  MaterialTables t{o.max_decoded_chunk, limit, limit, {}, {}};
  t.take(m.paths.size(), sizeof(MaterialPath));
  t.take(m.assets.size(), sizeof(AssetKey) + 64);
  auto out = std::make_unique<Impl>();
  out->model = &m;
  out->assets.reserve(m.assets.size());
  for (auto &a : m.assets) {
    auto key = a.protein ? AssetKey{} : t.key(a);
    if (key.json != none)
      ++out->counts[key.json];
    out->assets.push_back(key);
  }
  out->paths.resize(m.paths.size());
  std::unordered_map<uint64_t, Id> materials;
  for (Id p = 0; p < m.paths.size(); ++p) {
    auto parent = m.paths[p].parent;
    require(p ? parent < p : parent == none, "invalid material path parent");
    auto &row = out->paths[p];
    if (p)
      row = out->paths[parent];
    const auto &node = path_object(m, p);
    t.charge(node.attributes.size());
    for (Id j = 0; j < node.attributes.size(); ++j) {
      auto r = node.attributes[j];
      if (r.object == none)
        continue;
      auto &a = resolve_object(m, r);
      if (a.type != 31 && a.type != 200)
        continue;
      require(out->layers.size() < limit, "material layer count");
      t.take(1, 2 * sizeof(MaterialLayer));
      MaterialLayer layer;
      layer.path = p;
      layer.ordinal = j;
      layer.attribute = r;
      Id &head = a.type == 31 ? row.material : row.protein;
      layer.previous = head;
      head = static_cast<Id>(out->layers.size());
      if (a.type == 31) {
        auto [it, added] = materials.try_emplace(
            material_ref(r), static_cast<Id>(out->projections.size()));
        if (added) {
          t.take(1, 64 + 2 * sizeof(MaterialProjection));
          out->projections.push_back(project_material_attribute(a));
        }
        layer.projection = it->second;
      } else {
        auto target = metadata_protein_material_asset_reference(a);
        require(target.has_value(), "invalid Protein material attribute");
        layer.asset = *target;
        if (target->object != none) {
          auto &asset = resolve_object(m, *target);
          require(asset.type == detail::protein_asset_wire_type(version),
                  "material asset version");
          if (asset.type == 185) {
            auto [it, added] = out->metadata.try_emplace(material_ref(*target));
            if (added) {
              t.take(1, 80);
              it->second =
                  t.key(m.graphs.at(target->graph), target->object, version);
            }
          }
        }
      }
      out->layers.push_back(layer);
    }
  }
  impl_ = std::move(out);
}
MaterialPath MaterialSourceIndex::path(Id id) const {
  return impl_->paths.at(id);
}
std::span<const MaterialLayer> MaterialSourceIndex::layers() const & {
  return impl_->layers;
}
std::span<const MaterialProjection> MaterialSourceIndex::projections() const & {
  return impl_->projections;
}
MaterialComparison MaterialSourceIndex::compare(Id id) const {
  using Status = MaterialComparison::AssetStatus;
  auto &d = *impl_;
  auto &m = *d.model;
  const auto &v = m.instances.at(id);
  MaterialComparison result;
  if (v.path != none)
    result.layers = path(v.path);
  result.appearance = v.appearance;
  if (v.appearance != none) {
    auto &a = m.appearances.at(v.appearance);
    result.material = a.material;
    result.asset = a.asset;
  }
  if (result.material != none) {
    auto &actual = m.materials.at(result.material);
    if (result.layers.material != none) {
      auto &layer = d.layers[result.layers.material];
      auto &expected = d.projections[layer.projection];
      auto changes = [&](const Material &x) {
        uint16_t mask = 0;
        for (unsigned i = 0; i < 14; ++i)
          if (actual.values[i] != x.values[i])
            mask |= uint16_t(1u << i);
        return mask;
      };
      result.raw_differences = changes(expected.raw);
      result.converted_differences = changes(expected.converted);
    }
  }
  auto &status = result.asset_status;
  const auto *asset =
      result.asset == none ? nullptr : &m.assets.at(result.asset);
  if (result.layers.protein == none) {
    if (asset)
      status = Status::fragment_only;
    return result;
  }
  auto target = d.layers[result.layers.protein].asset;
  if (target.object == none) {
    status = asset ? Status::null_conflict : Status::null_reference;
    return result;
  }
  auto it = d.metadata.find(material_ref(target));
  if (it != d.metadata.end())
    if (auto c = d.counts.find(it->second.json); c != d.counts.end())
      result.json_candidates = c->second;
  if (!asset) {
    status = Status::metadata_only;
  } else if (it == d.metadata.end() || asset->protein) {
    auto &p = asset->protein;
    status = it == d.metadata.end() && p && !p->record_graph &&
                     p->graph == target.graph && p->object == target.object
                 ? Status::graph_identity
                 : Status::unverified_graph;
  } else {
    auto &x = it->second, &y = d.assets[result.asset];
    result.same_extra = x.extra == y.extra;
    result.same_files = x.files == y.files;
    status = x.json != y.json ? Status::different_json
             : x.json == none ? Status::empty_json
                              : (*result.same_extra && *result.same_files
                                     ? Status::same_payload
                                     : Status::same_json);
  }
  return result;
}
} // namespace nwd
