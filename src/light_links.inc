#include "light_block.hpp"
#include <nwd/light.hpp>

namespace nwd {
namespace {
// The modern duplicate predicate skips the base light's on/off state and
// asset. Never use raw double bits for signed zero, or group NaNs together.
struct LightContent {
  uint32_t type, flags;
  std::array<uint64_t, 21> values{};
  auto operator<=>(const LightContent &) const = default;
};

std::optional<LightContent> light_content(const Object &o) noexcept {
  const auto state = metadata_light_state_fields(o);
  if (!state || o.integers.size() > 2)
    return {};
  const bool early = o.integers.size() == 2;
  const auto count = o.type == 27 ? 12u : (o.type == 28 ? 16u : 21u) - early;
  if (o.numbers.size() != count)
    return {};
  LightContent key{o.type, early ? uint32_t(o.integers[1] != 0) : o.flags & 3u};
  for (unsigned i = 0; i < count; ++i) {
    const auto v = o.numbers[i];
    if (std::isnan(v))
      return {};
    unsigned slot = i;
    // Before v5 the radius is implicitly zero. Spot direction preceded
    // attenuation and the final two scalars immediately followed it.
    if (early && o.type == 29 && i >= 12)
      slot = i < 15 ? i + 4 : i < 18 ? i - 3 : i + 1;
    key.values[slot] = v == 0 ? 0 : std::bit_cast<uint64_t>(v);
  }
  return key;
}

using LightAsset = LightLinkIndex::Asset;
using LightStatus = LightLinkIndex::AssetStatus;
using LightGuid = LightLinkIndex::Guid;

LightAsset json_light_asset(std::string_view text, uint64_t &budget) {
  AssetValues values;
  auto &g = values.graph;
  g.description = describe_json(text, budget, &values);
  link_materials(g);
  if (g.roots.size() > 1)
    return {LightStatus::ambiguous_root, none, {}};
  if (g.roots.empty() || g.roots.front() == none ||
      g.description.nodes[g.roots.front()].definition !=
          "GenericPhotometricLight")
    return {LightStatus::unsupported_root, none, {}};
  const auto id = asset_identifiers(values, g.roots.front()).version;
  using S = AssetIdentifier::Status;
  if (id.guid)
    return {LightStatus::json_version, none, id.guid};
  if (id.status == S::zero)
    return {LightStatus::zero, none, {}};
  if (id.status == S::empty || id.status == S::absent)
    return {LightStatus::missing_version, none, {}};
  return {LightStatus::invalid_version, none, {}};
}

struct LightAssets {
  uint32_t version;
  uint64_t &budget;
  std::map<std::string_view, LightAsset, std::less<>> json;

  // Cache IDs only within one graph. Share the parsed VersionGUID for the
  // same JSON, but never the external files, object ID or occurrence.
  LightAsset read(const ObjectGraph &g, Id gid, const Object &light,
                  std::map<Id, LightAsset> &cache) {
    detail::require(light.references.size() == unsigned(version >= 252),
                    "light asset reference count");
    if (version < 252 || light.references.front().object == none)
      return {};
    const auto r = light.references.front();
    detail::require(r.graph == gid && r.object < g.objects.size() &&
                        g.objects[r.object].type ==
                            detail::protein_asset_wire_type(version),
                    "light asset type or graph");
    auto [it, fresh] = cache.try_emplace(r.object);
    auto &out = it->second;
    if (!fresh)
      return out;
    debit(budget, 1);
    if (version < 443) {
      auto id = protein_asset_fields(g, r.object, version, gid).guid;
      if (!id)
        out.status = LightStatus::legacy_without_guid;
      else if (*id == LightGuid{})
        out.status = LightStatus::zero;
      else
        out = {LightStatus::protein_guid, none, id};
    } else {
      const auto &o = g.objects[r.object];
      detail::require(!o.strings.empty(), "missing light asset JSON slot");
      auto text = resolve_string(g, o.strings.front());
      auto [entry, parse] = json.try_emplace(text);
      if (parse)
        entry->second = json_light_asset(text, budget);
      out = entry->second;
    }
    out.object = r.object;
    return out;
  }
};
} // namespace

bool duplicate_light_contents(const Object &a, const Object &b) noexcept {
  if (a.type != b.type)
    return false;
  const auto x = light_content(a);
  return x && x == light_content(b);
}

LightLinkIndex::LightLinkIndex(const ProductData &data, Id block, uint64_t max) {
  build(data, block, nullptr, max);
}
LightLinkIndex::LightLinkIndex(const Scene &scene, Id block, uint64_t max) {
  detail::require(scene.products && scene.products->version == scene.version,
                  "missing or mismatched light products");
  build(*scene.products, block, &scene, max);
}

void LightLinkIndex::build(const ProductData &data, Id block, const Scene *scene,
                           uint64_t max) {
  using detail::require;
  const auto source = detail::light_block(data, block, scene);
  const auto &saved = source.saved;
  const Id model = source.model;
  model_ = model;
  uint64_t budget = std::min<uint64_t>(max, none - 1);
  LightAssets assets{data.version, budget, {}};
  std::map<Guid, Identity> by_guid;
  std::map<LightContent, Id> by_content;
  auto identity = [&](const Guid &guid) -> Identity & {
    auto [it, fresh] = by_guid.try_emplace(guid);
    if (fresh) {
      debit(budget, 1);
      it->second.guid = guid;
    }
    debit(budget, 1);
    return it->second;
  };

  debit(budget, saved.items.size());
  saved_.resize(saved.items.size());
  std::map<Id, Asset> cache;
  for (Id i = 0; i < saved.items.size(); ++i) {
    const auto &item = saved.items[i];
    if (!item.light)
      continue;
    const auto type = detail::checked_light_type(item);
    if (data.version >= 246 && item.guid != Guid{})
      identity(item.guid).items.push_back(i);
    const auto &light = *item.light;
    if (light.object == none)
      continue;
    require(light.object < saved.objects.objects.size(), "saved light ID");
    const auto &o = saved.objects.objects[light.object];
    require(o.type == type, "inconsistent light object");
    auto &e = saved_[i];
    e.asset = assets.read(saved.objects, 0, o, cache);
    if (e.asset.guid)
      identity(*e.asset.guid).assets.items.push_back(i);
    if (auto key = light_content(o)) {
      auto [it, fresh] =
          by_content.try_emplace(*key, static_cast<Id>(groups_.size()));
      if (fresh) {
        debit(budget, 1);
        groups_.emplace_back();
      }
      debit(budget, 1);
      e.group = it->second;
      groups_[e.group].items.push_back(i);
    }
  }
  if (model != none) {
    const auto &graphs = scene->models[model].graphs;
    require(graphs.size() < none, "light graph limit");
    for (Id g = 0; g < graphs.size(); ++g) {
      cache.clear();
      const auto &graph = graphs[g];
      require(graph.objects.size() < none, "light object limit");
      for (Id i = 0; i < graph.objects.size(); ++i) {
        const auto &o = graph.objects[i];
        if (o.type < 27 || o.type > 29)
          continue;
        debit(budget, 1);
        const Reference r{g, i};
        auto asset = assets.read(graph, g, o, cache);
        lights_.push_back({r, asset});
        if (asset.guid)
          identity(*asset.guid).assets.objects.push_back(r);
        if (auto key = light_content(o)) {
          if (auto it = by_content.find(*key); it != by_content.end()) {
            debit(budget, 1);
            groups_[it->second].objects.push_back(r);
          }
        }
      }
    }
  }
  ids_.reserve(by_guid.size());
  for (auto &x : by_guid)
    ids_.push_back(std::move(x.second));
}

const LightLinkIndex::Asset &LightLinkIndex::saved_asset(Id item) const {
  detail::require(item < saved_.size(), "saved light outside block");
  return saved_[item].asset;
}
const LightLinkIndex::Asset &LightLinkIndex::model_asset(Reference r) const {
  auto it = std::lower_bound(
      lights_.begin(), lights_.end(), std::pair{r.graph, r.object},
      [](const ModelEntry &e, const auto &key) {
        return std::pair{e.light.graph, e.light.object} < key;
      });
  detail::require(it != lights_.end() && it->light.graph == r.graph &&
                      it->light.object == r.object,
                  "unknown model light");
  return it->asset;
}
LightLinkIndex::Links LightLinkIndex::find(const Guid &guid) const noexcept {
  auto it = std::lower_bound(ids_.begin(), ids_.end(), guid,
                             [](const Identity &e, const Guid &key) {
                               return e.guid < key;
                             });
  if (it == ids_.end() || it->guid != guid)
    return {};
  return {it->items, it->assets.items, it->assets.objects};
}
LightLinkIndex::Duplicates LightLinkIndex::duplicates(Id item) const {
  detail::require(item < saved_.size(), "saved light outside block");
  const auto id = saved_[item].group;
  if (id == none)
    return {};
  return {groups_[id].items, groups_[id].objects};
}
} // namespace nwd
