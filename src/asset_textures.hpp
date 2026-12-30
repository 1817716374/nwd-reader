#pragma once
#include "internal.hpp"
#include <map>

namespace nwd::detail {
// Build all links for one shared asset before resolving any external file.
// Keys borrow from the asset and graph only during this call.
inline void append_asset_textures(Project &out, Id source, Id model, Id asset,
                                  const Asset &a, const AssetGraph &graph,
                                  bool active, uint64_t limit) {
  struct Alias {
    Id embedded = none, request = none;
    bool duplicate = false, external = false;
    bool used = false, preview = false, material = false,
         enabled_material = false;
  };
  std::map<std::string_view, Alias, std::less<>> names;
  const auto &uris = graph.description.uris;
  limit = std::min<uint64_t>(limit, none - 1);
  auto check = [limit](size_t base, size_t add) {
    require(base <= limit && add <= limit - base, "asset texture record limit");
  };
  check(out.texture_uses.size(), uris.size());
  check(out.texture_targets.size(), graph.candidates.size());
  check(out.textures.size(), a.embedded_files.size());
  const size_t external = out.textures.size() + a.embedded_files.size();
  check(external, a.files.size());
  size_t end = external + a.files.size();
  for (Id i = 0; i < a.embedded_files.size(); ++i) {
    const auto &name = a.embedded_files[i].name;
    if (!name.empty()) {
      auto &item = names[name];
      item.duplicate = item.embedded != none;
      item.embedded = i;
    }
  }
  for (const auto &file : a.files)
    if (!file.first.empty())
      names[file.first].external = true;
  std::vector<std::string_view> requests;
  for (const auto &u : uris) {
    if (u.value.empty())
      continue;
    auto &item = names[u.value];
    item.used = true;
    const bool enabled = graph.nodes[u.owner].enabled_path;
    if (u.thumbnail) {
      item.preview |= enabled;
      continue;
    }
    item.material = true;
    item.enabled_material |= enabled;
    if (!item.external && item.request == none) {
      check(end, 1);
      item.request = static_cast<Id>(end++);
      requests.push_back(u.value);
    }
  }
  // If roots are absent or incomplete we cannot rule out file dependencies.
  const bool known = !graph.roots.empty() &&
                     std::find(graph.roots.begin(), graph.roots.end(), none) ==
                         graph.roots.end();
  auto lookup = [&](std::string_view name) -> const Alias * {
    auto it = names.find(name);
    return it == names.end() ? nullptr : &it->second;
  };
  auto add = [&](std::string_view name, std::string_view path, Id file,
                 Id embedded) {
    auto &t = out.textures.emplace_back();
    t.source = source;
    t.model = model;
    t.asset = asset;
    t.alias = name;
    t.asset_file = file;
    t.requested_path = path;
    const auto *item = lookup(name);
    if (item && item->used) {
      t.enabled_path = item->enabled_material || item->preview;
      t.thumbnail = !item->material ||
                    (known && item->preview && !item->enabled_material);
    }
    t.active = active && (!known || t.enabled_path);
    t.embedded_file = embedded;
    if (embedded != none) {
      t.status = "embedded";
      return;
    }
    // Both the saved path and alias can name a payload. Never choose a
    // first match if they disagree, or treat empty names as a match.
    for (auto key : {name, path}) {
      const auto *match = lookup(key);
      if (!match || match->embedded == none)
        continue;
      if (match->duplicate ||
          (t.embedded_file != none && t.embedded_file != match->embedded)) {
        t.status = "ambiguous_embedded";
        t.embedded_file = none;
        return;
      }
      t.embedded_file = match->embedded;
      t.status = "embedded_alias";
    }
  };
  const Id base = static_cast<Id>(out.textures.size());
  for (Id i = 0; i < a.embedded_files.size(); ++i)
    add(a.embedded_files[i].name, {}, none, i);
  for (Id i = 0; i < a.files.size(); ++i)
    add(a.files[i].first, a.files[i].second, i, none);
  for (auto name : requests)
    add(name, name, none, none);
  const Id targets = static_cast<Id>(out.texture_targets.size());
  for (auto i : graph.candidates) {
    const auto &slot = graph.files[i];
    out.texture_targets.push_back(slot.file == none
                                      ? base + slot.embedded
                                      : static_cast<Id>(external + slot.file));
  }
  for (size_t i = 0; i < uris.size(); ++i) {
    const auto &u = uris[i];
    const auto &m = graph.uris[i];
    const auto &node = graph.nodes[u.owner];
    const auto *item = lookup(u.value);
    out.texture_uses.push_back({source, model, asset, u.owner, u.parameter,
                                u.ordinal, targets + m.first, m.count,
                                item && !u.thumbnail ? item->request : none,
                                u.thumbnail, node.reachable,
                                node.enabled_path});
  }
}
} // namespace nwd::detail
