#include "internal.hpp"
#include "json.hpp"
#include "light_asset.hpp"
#include "nwd/material_sources.hpp"
#include <cmath>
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

AssetValue typed_value(const nlohmann::json &v, bool color) {
  if (v.is_null())
    return nullptr;
  if (v.is_boolean())
    return v.get<bool>();
  if (v.is_number_unsigned())
    return v.get<uint64_t>();
  if (v.is_number_integer())
    return v.get<int64_t>();
  if (v.is_number_float())
    return v.get<double>();
  if (v.is_string())
    return v.get<std::string>();
  if (color && v.is_object() && v.size() == 4) {
    for (const char *key : {"r", "g", "b", "a"}) {
      auto it = v.find(key);
      if (it == v.end() || !it->is_number())
        return {};
      // Do not round large integer components to an inexact double.
      if (it->is_number_integer() && std::abs(it->get<double>()) >= 0x1p53)
        return {};
    }
    return AssetRgba{v.at("r").get<double>(), v.at("g").get<double>(),
                     v.at("b").get<double>(), v.at("a").get<double>()};
  }
  return {};
}
void capture_values(AssetValues &out, const nlohmann::json &p, bool color,
                    uint64_t &remaining) {
  ++out.nodes.back().count;
  auto &range = out.parameters.emplace_back();
  range.first = static_cast<Id>(out.values.size());
  auto it = p.find("values");
  if (it == p.end())
    return;
  const bool array = it->is_array();
  size_t count = array ? it->size() : 1;
  debit(remaining, count);
  range.count = static_cast<Id>(count);
  range.form =
      array ? AssetValueRange::Form::array : AssetValueRange::Form::single;
  if (array) {
    for (const auto &v : *it)
      out.values.push_back(typed_value(v, color));
  } else {
    out.values.push_back(typed_value(*it, color));
  }
}
AssetDescription describe_json(std::string_view text, uint64_t &remaining,
                               AssetValues *typed) {
  AssetDescription out;
  if (text.empty())
    return out;
  try {
    auto j = nlohmann::json::parse(text);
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
      if (typed)
        typed->nodes.push_back({static_cast<Id>(typed->parameters.size()), 0});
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
          if (typed)
            capture_values(*typed, p, cat == "colors", remaining);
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

AssetDescription describe(const Asset &asset, uint64_t &remaining,
                          AssetValues *typed) {
  detail::require(
      !asset.protein,
      "legacy Protein asset retains an object graph, not asset JSON");
  return describe_json(asset.json, remaining, typed);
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

template <class Name> void match_files(AssetGraph &g, Name name) {
  // Match only the original alias within this asset. Keep repeated names
  // as a shared candidate slice instead of expanding the Cartesian product.
  using Status = AssetUriMatch::Status;
  std::map<std::string_view, std::vector<Id>, std::less<>> aliases;
  for (Id i = 0; i < g.files.size(); ++i) {
    auto alias = name(i);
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
void asset_slots(AssetGraph &g, const Asset &asset, uint64_t &remaining) {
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
  Id file = 0;
  for (auto &slot : g.files)
    if (slot.embedded == none)
      slot.file = file++;
}
void link_files(AssetGraph &g, const Asset &asset, uint64_t &remaining) {
  asset_slots(g, asset, remaining);
  match_files(g, [&](Id i) -> std::string_view {
    auto &slot = g.files[i];
    return slot.embedded == none ? asset.files[slot.file].first
                                 : asset.embedded_files[slot.embedded].name;
  });
}
AssetGraph build_graph(const Asset &asset, uint64_t max_records,
                       AssetValues *values) {
  uint64_t remaining = std::min<uint64_t>(max_records, none - 1);
  AssetGraph g;
  g.description = describe(asset, remaining, values);
  link_materials(g);
  link_files(g, asset, remaining);
  return g;
}
} // namespace

AssetDescription describe_asset(const Asset &asset) {
  uint64_t remaining = none - 1;
  return describe(asset, remaining, nullptr);
}
AssetGraph asset_graph(const Asset &asset, uint64_t max_records) {
  return build_graph(asset, max_records, nullptr);
}
AssetValues asset_values(const Asset &asset, uint64_t max_records) {
  AssetValues out;
  out.graph = build_graph(asset, max_records, &out);
  return out;
}
namespace {
MetadataAssetValues metadata_slots(const ObjectGraph &graph, Id owner,
                                   uint32_t version, uint64_t &remaining,
                                   std::optional<std::span<const Id>> owned = {}) {
  using detail::require;
  require(version >= 443 && owner < graph.objects.size() &&
              graph.objects[owner].type == 185,
          "expected metadata JSON asset");
  const auto &a = graph.objects[owner];
  require(!a.integers.empty() && a.integers.front() == a.integers.size() - 1,
          "invalid metadata asset file count");
  MetadataAssetValues out;
  out.owner = owner;
  size_t pos = 0;
  auto string = [&]() {
    require(pos < a.strings.size(), "missing metadata asset string");
    Id id = a.strings[pos++];
    require(id == none || id < graph.strings.size(),
            "metadata asset string outside graph");
    return id;
  };
  out.json = string();
  if (version >= 447)
    out.extra = string();
  const auto n = a.integers[0];
  debit(remaining, n);
  require(n <= a.strings.size() - pos, "missing metadata asset names");
  out.files.resize(n);
  auto &g = out.values.graph;
  g.files.resize(n);
  Id external = 0;
  for (Id i = 0; i < n; ++i) {
    auto &slot = out.files[i];
    slot.name = string();
    require(a.integers[i + 1] <= 1, "invalid metadata asset file tag");
    if (!a.integers[i + 1]) {
      slot.path = string();
      g.files[i].file = external++;
    }
  }
  require(pos == a.strings.size(), "extra metadata asset strings");
  require(graph.embedded_files.size() < none,
          "metadata embedded file index limit");
  // The graph arena can also contain Protein properties belonging to
  // other objects. Use owner and original ordinal, never name alone.
  Id embedded = 0;
  auto bind = [&](Id i) {
    const auto &file = graph.embedded_files.at(i);
    require(file.owner == owner, "metadata embedded owner mismatch");
    require(file.ordinal < n && a.integers[1 + file.ordinal] &&
                out.files[file.ordinal].embedded == none &&
                resolve_string(graph, out.files[file.ordinal].name) ==
                    file.name,
            "invalid metadata embedded file ownership");
    out.files[file.ordinal].embedded = i;
    g.files[file.ordinal].embedded = embedded++;
  };
  if (owned) {
    for (Id i : *owned)
      bind(i);
  } else {
    for (Id i = 0; i < graph.embedded_files.size(); ++i)
      if (graph.embedded_files[i].owner == owner)
        bind(i);
  }
  require(external + embedded == n, "missing metadata embedded file");
  return out;
}
} // namespace
MetadataAssetValues detail::light_asset_files(
    const ObjectGraph &graph, Id owner, uint32_t version, std::span<const Id> files,
    uint64_t &remaining, std::string &error) {
  auto out = metadata_slots(graph, owner, version, remaining, files);
  auto &g = out.values.graph;
  try {
    g.description =
        describe_json(resolve_string(graph, out.json), remaining, nullptr);
  } catch (const Error &e) {
    error = e.what();
    return out;
  }
  link_materials(g);
  match_files(g,
              [&](Id i) { return resolve_string(graph, out.files[i].name); });
  return out;
}
MetadataAssetValues metadata_asset_values(const ObjectGraph &graph, Id owner,
                                          uint32_t version,
                                          uint64_t max_records) {
  uint64_t remaining = std::min<uint64_t>(max_records, none - 1);
  auto out = metadata_slots(graph, owner, version, remaining);
  auto &g = out.values.graph;
  g.description =
      describe_json(resolve_string(graph, out.json), remaining, &out.values);
  link_materials(g);
  match_files(g,
              [&](Id i) { return resolve_string(graph, out.files[i].name); });
  return out;
}
} // namespace nwd
#include "material_sources.inc"
#include "light_links.inc"
