#include "internal.hpp"
#include "json.hpp"
#include <map>

namespace nwd {
namespace {
void debit(uint64_t &remaining, size_t count) {
  detail::require(count <= remaining, "asset graph record limit");
  remaining -= count;
}
AssetNode::Labels labels(const nlohmann::json &node, const char *name,
                         uint64_t &remaining) {
  auto it = node.find(name);
  if (it == node.end() || it->is_null())
    return {};
  if (it->is_string()) {
    debit(remaining, 1);
    return it->get<std::string>();
  }
  // Nonstandard metadata remains available through Asset::json.
  if (!it->is_array() ||
      !std::all_of(it->begin(), it->end(),
                   [](const auto &v) { return v.is_string(); }))
    return {};
  debit(remaining, it->size());
  return it->get<std::vector<std::string>>();
}

AssetDescription describe(const Asset &asset, uint64_t &remaining) {
  detail::require(
      !asset.protein,
      "legacy Protein asset retains an object graph, not asset JSON");
  AssetDescription out;
  if (asset.json.empty())
    return out;
  try {
    auto j = nlohmann::json::parse(asset.json);
    detail::require(j.at("version") == 2, "unsupported asset JSON version");
    if (j.contains("userassets")) {
      debit(remaining, j.at("userassets").size());
      out.roots = j.at("userassets").get<std::vector<std::string>>();
    }
    const auto &materials = j.at("materials");
    debit(remaining, materials.size());
    out.nodes.reserve(materials.size());
    for (const auto &[id, v] : materials.items()) {
      Id owner = static_cast<Id>(out.nodes.size());
      auto &node = out.nodes.emplace_back();
      node.id = id;
      node.definition = v.value("definition", std::string{});
      node.name = v.value("tag", std::string{});
      if (v.contains("InstanceIdentifier") &&
          v.at("InstanceIdentifier").is_string())
        node.instance_identifier =
            v.at("InstanceIdentifier").get<std::string>();
      node.keywords = labels(v, "keywords", remaining);
      node.categories = labels(v, "categories", remaining);
      if (!v.contains("properties"))
        continue;
      for (const auto &[cat, props] : v.at("properties").items()) {
        if (!props.is_object()) {
          debit(remaining, 1);
          node.extra.push_back({cat, {}, props.dump()});
          continue;
        }
        for (const auto &[name, p] : props.items()) {
          debit(remaining, 1);
          if (!p.is_object()) {
            node.extra.push_back({cat, name, p.dump()});
            continue;
          }
          Id parameter = static_cast<Id>(node.parameters.size());
          auto &a = node.parameters.emplace_back();
          a.category = cat;
          a.name = name;
          if (p.contains("units") && p.at("units").is_string())
            a.units = p.at("units").get<std::string>();
          if (p.contains("connections")) {
            debit(remaining, p.at("connections").size());
            a.connections = p.at("connections").get<std::vector<std::string>>();
          }
          a.has_connection_flag = p.contains("IsConnectionEnabled");
          a.connections_enabled = p.value("IsConnectionEnabled", true);
          if (!p.contains("values"))
            continue;
          const auto &values = p.at("values");
          a.values_json = values.dump();
          if (cat != "uris")
            continue;
          detail::require(values.size() < none, "asset URI ordinal limit");
          Id ordinal = 0;
          for (const auto &value : values) {
            if (value.is_string()) {
              debit(remaining, 1);
              out.uris.push_back({id, name, value.get<std::string>(),
                                  name == "thumbnail", owner, parameter,
                                  ordinal});
            }
            ++ordinal;
          }
        }
      }
    }
    return out;
  } catch (const nlohmann::json::exception &e) {
    throw Error(std::string("invalid asset JSON: ") + e.what());
  }
}

void link_materials(AssetGraph &g) {
  const auto &nodes = g.description.nodes;
  std::map<std::string_view, Id, std::less<>> ids;
  g.nodes.resize(nodes.size());
  for (Id i = 0; i < nodes.size(); ++i)
    ids.emplace(nodes[i].id, i);
  auto resolve = [&](std::string_view id) {
    auto it = ids.find(id);
    return it == ids.end() ? none : it->second;
  };
  for (auto &id : g.description.roots)
    g.roots.push_back(resolve(id));
  for (Id i = 0; i < nodes.size(); ++i) {
    auto &links = g.nodes[i];
    links.first = static_cast<Id>(g.connections.size());
    const auto &params = nodes[i].parameters;
    for (Id j = 0; j < params.size(); ++j) {
      const auto &p = params[j];
      for (Id k = 0; k < p.connections.size(); ++k)
        g.connections.push_back(
            {i, j, k, resolve(p.connections[k]), p.connections_enabled});
    }
    links.count = static_cast<Id>(g.connections.size() - links.first);
  }
  // A node reached through a disabled edge may also have an enabled path.
  // Each pass visits each node at most once, including cycles.
  std::vector<Id> queue;
  for (bool enabled : {false, true}) {
    queue.clear();
    auto enqueue = [&](Id i) {
      if (i == none)
        return;
      auto &seen = enabled ? g.nodes[i].enabled_path : g.nodes[i].reachable;
      if (!seen) {
        seen = true;
        queue.push_back(i);
      }
    };
    for (auto root : g.roots)
      enqueue(root);
    for (size_t i = 0; i < queue.size(); ++i) {
      const auto &node = g.nodes[queue[i]];
      for (const auto &c :
           std::span(g.connections).subspan(node.first, node.count))
        if (!enabled || c.enabled)
          enqueue(c.target);
    }
  }
}

void link_files(AssetGraph &g, const Asset &asset, uint64_t &remaining) {
  debit(remaining, asset.files.size());
  debit(remaining, asset.embedded_files.size());
  g.files.resize(asset.files.size() + asset.embedded_files.size());
  for (Id i = 0; i < asset.embedded_files.size(); ++i) {
    auto ordinal = asset.embedded_files[i].ordinal;
    detail::require(ordinal < g.files.size() &&
                        g.files[ordinal].embedded == none,
                    "invalid embedded asset ordinal");
    g.files[ordinal].embedded = i;
  }
  // Match only the original alias within this asset. Keep repeated names
  // as a shared candidate slice instead of expanding the Cartesian product.
  using Status = AssetUriMatch::Status;
  std::map<std::string_view, std::vector<Id>, std::less<>> aliases;
  Id file = 0;
  for (Id i = 0; i < g.files.size(); ++i) {
    auto &slot = g.files[i];
    if (slot.embedded == none)
      slot.file = file++;
    std::string_view alias = slot.file == none
                                 ? asset.embedded_files[slot.embedded].name
                                 : asset.files[slot.file].first;
    if (!alias.empty())
      aliases[alias].push_back(i);
  }
  std::map<std::string_view, AssetUriMatch, std::less<>> matches;
  for (const auto &[alias, slots] : aliases) {
    auto &m = matches[alias];
    m.first = static_cast<Id>(g.candidates.size());
    m.count = static_cast<Id>(slots.size());
    m.status = m.count > 1                      ? Status::ambiguous
               : g.files[slots[0]].file == none ? Status::embedded
                                                : Status::external;
    g.candidates.insert(g.candidates.end(), slots.begin(), slots.end());
  }
  g.uris.reserve(g.description.uris.size());
  for (const auto &uri : g.description.uris) {
    auto &m = g.uris.emplace_back();
    if (uri.value.empty())
      continue;
    if (auto it = matches.find(uri.value); it != matches.end())
      m = it->second;
    else
      m.status = Status::missing;
  }
}
} // namespace

AssetDescription describe_asset(const Asset &asset) {
  uint64_t remaining = none - 1;
  return describe(asset, remaining);
}
AssetGraph asset_graph(const Asset &asset, uint64_t max_records) {
  uint64_t remaining = std::min<uint64_t>(max_records, none - 1);
  AssetGraph g;
  g.description = describe(asset, remaining);
  link_materials(g);
  link_files(g, asset, remaining);
  return g;
}
} // namespace nwd
