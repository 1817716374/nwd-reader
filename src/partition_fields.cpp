#include "internal.hpp"
#include <nwd/partition.hpp>
#include <algorithm>
#include <map>
#include <tuple>

namespace nwd {
PartitionOrientation partition_orientation_fields(const Object &object,
                                                  uint32_t version) {
  detail::require(object.type == 32, "orientation fields require a partition");
  detail::require(version >= 53,
                  "partition directions before version53 absent");
  const size_t count = version >= 230 ? 16 : version >= 109 ? 12 : 9;
  detail::require(object.numbers.size() == count,
                  "inconsistent partition orientation payload");
  PartitionOrientation result;
  std::copy_n(object.numbers.begin() + 3, 3, result.up.begin());
  std::copy_n(object.numbers.begin() + 6, 3, result.north.begin());
  if (version >= 109) {
    auto &front = result.front.emplace();
    std::copy_n(object.numbers.begin() + 9, 3, front.begin());
  }
  return result;
}
PartitionFields partition_fields(const Object &o, uint32_t version) {
  using detail::require;
  require(o.type == 32 && o.integers.size() >= 9 && o.strings.size() == 3,
          "incomplete partition fields");
  PartitionFields f;
  const auto &v = o.integers;
  if (version >= 203)
    f.model_type = v[0];
  if (version >= 215)
    f.node_guid_slot = v[1];
  f.usage = v[2];
  f.lights = o.references;
  require(o.numbers.size() >= 3, "missing partition ambient");
  std::copy_n(o.numbers.begin(), 3, f.global_ambient.begin());
  f.reserved_word = v[3];
  if (version >= 3) {
    f.creator = o.strings[0];
    f.file_version = v[4];
  }
  if (version >= 5) {
    f.linear_units = v[5];
    f.angular_units = v[6];
  }
  if (version >= 45)
    f.merged_duplicate_geometry_word = v[8];
  if (version >= 53)
    f.orientation = partition_orientation_fields(o, version);
  else
    require(o.numbers.size() == 3, "unexpected partition vectors");
  if (version >= 57)
    f.source_filename = o.strings[2];
  if (version >= 80) {
    f.sort_status = v[7];
    f.collate_locale = o.strings[1];
  }
  if (version >= 230)
    std::copy_n(o.numbers.begin() + 12, 4,
                f.tessellation_box.emplace().begin());
  if (version >= 421) {
    require(v.size() >= 10, "missing partition schema flag");
    f.schema_flag = v[9];
    if (v[9]) {
      require(v.size() >= 11 && v[10] == v.size() - 11,
              "partition schema count mismatch");
      f.schema_slots = std::span(v).subspan(11);
    } else
      require(v.size() == 10, "unexpected partition schemas");
  } else
    require(v.size() == 9, "unexpected partition words");
  return f;
}

namespace {
void consume_light_records(uint64_t &budget, size_t count) {
  detail::require(count <= budget && count < none, "lighting record limit");
  budget -= count;
}
auto light_key(Reference r) { return std::pair{r.graph, r.object}; }
} // namespace
PartitionLightIndex::PartitionLightIndex(const Model &m, uint64_t max_records) {
  using detail::require;
  max_records = std::min<uint64_t>(max_records, none - 1);
  if (m.graphs.empty() ||
      (m.graphs.front().roots.empty() && !m.missing_partition()))
    return;
  require(m.paths.size() < none, "partition path limit");
  std::map<std::pair<Id, Id>, Id> by_object;
  auto add = [&](Reference ref, Id path) {
    const auto &o = resolve_object(m, ref);
    require(o.type == 32, "expected partition");
    auto [it, fresh] = by_object.try_emplace(
        light_key(ref), static_cast<Id>(partitions_.size()));
    if (fresh) {
      consume_light_records(max_records, 1);
      consume_light_records(max_records, o.references.size());
      partitions_.push_back({ref, {}});
      for (Id j = 0; j < o.references.size(); ++j) {
        auto light = o.references[j];
        if (light.object != none) {
          require(light.graph == ref.graph, "partition light outside graph");
          (void)resolve_object(m, light);
        }
        slots_.push_back({it->second, j, light});
      }
    }
    if (path != none) {
      consume_light_records(max_records, 1);
      partitions_[it->second].paths.push_back(path);
    }
  };
  if (!m.missing_partition())
    add({0, m.graphs.front().roots.front()}, m.paths.empty() ? none : 0);
  for (Id path = 1; path < m.paths.size(); ++path) {
    auto ref = path_reference(m, path);
    if (resolve_object(m, ref).type == 32) {
      require(ref.object != m.hierarchy_root_alias,
              "partition alias beneath root");
      add(ref, path);
    }
  }
  std::sort(slots_.begin(), slots_.end(), [](const Slot &a, const Slot &b) {
    return std::tuple{light_key(a.light), a.partition, a.ordinal} <
           std::tuple{light_key(b.light), b.partition, b.ordinal};
  });
}
std::span<const PartitionLightIndex::Slot>
PartitionLightIndex::find(Reference ref) const noexcept {
  if (ref.object == none)
    return {};
  const auto key = light_key(ref);
  const auto first = std::lower_bound(
      slots_.begin(), slots_.end(), key,
      [](const Slot &s, auto k) { return light_key(s.light) < k; });
  const auto last =
      std::upper_bound(first, slots_.end(), key, [](auto k, const Slot &s) {
        return k < light_key(s.light);
      });
  return {first, last};
}

std::vector<ProjectLightScope> project_light_scopes(const Project &p,
                                                    uint64_t max_records) {
  using detail::require;
  require(p.nodes.size() < none, "project lighting node limit");
  max_records = std::min<uint64_t>(max_records, none - 1);
  std::vector<ProjectLightScope> scopes;
  struct Directory {
    struct Blocks {
      std::vector<Id> lights, headlights;
    };
    std::map<std::string_view, Blocks> by_name;
  };
  std::map<const ProductData *, Directory> directories;
  std::map<const Scene *, std::map<std::string_view, size_t>> model_counts;
  uint64_t scratch = max_records;
  std::map<std::pair<Id, Id>, Id> index;
  for (Id node = 0; node < p.nodes.size(); ++node) {
    const auto &n = p.nodes[node];
    if (n.source == none)
      continue;
    require(n.source < p.sources.size(), "light source outside project");
    const auto &s = p.sources[n.source];
    if (n.model == none && !s.nwf)
      continue;
    const auto key = std::pair{n.source, n.model};
    auto [it, fresh] = index.try_emplace(key, static_cast<Id>(scopes.size()));
    consume_light_records(max_records, 1);
    if (fresh) {
      consume_light_records(max_records, 1);
      auto &scope = scopes.emplace_back();
      scope.source = n.source;
      scope.model = n.model;
      std::string_view ns;
      if (s.nwf) {
        require(n.model == none, "invalid NWF light scope");
        ns = s.nwf->path_map_namespace;
      } else {
        require(s.scene && n.model < s.scene->models.size(),
                "light model outside scene");
        const auto &m = s.scene->models[n.model];
        ns = m.name;
        if (!s.studio && !m.graphs.empty() &&
            (!m.graphs.front().roots.empty() || m.missing_partition())) {
          const auto &parts = scope.partitions.emplace(m, max_records);
          consume_light_records(max_records, parts.partitions().size());
          consume_light_records(max_records, parts.slots().size());
          for (const auto &part : parts.partitions())
            consume_light_records(max_records, part.paths.size());
        }
      }
      scope.products_loaded = bool(s.products);
      if (s.products && s.scene && !s.nwf) {
        auto [counts, inserted] = model_counts.try_emplace(s.scene.get());
        if (inserted) {
          consume_light_records(scratch, s.scene->models.size());
          for (const auto &m : s.scene->models)
            ++counts->second[m.name];
        }
        scope.ambiguous_model = counts->second.at(ns) != 1;
      }
      if (s.products && !scope.ambiguous_model) {
        auto [directory, inserted] = directories.try_emplace(s.products.get());
        auto &by_name = directory->second.by_name;
        if (inserted) {
          const auto &chunks = s.products->chunks;
          require(chunks.size() < none &&
                      chunks.size() == s.products->blocks.size(),
                  "invalid lighting directory");
          for (Id i = 0; i < chunks.size(); ++i) {
            const std::string_view name = chunks[i].name;
            auto sep = name.rfind('\\');
            const auto prefix =
                sep == name.npos ? std::string_view{} : name.substr(0, sep);
            auto kind = name.substr(sep == name.npos ? 0 : sep + 1);
            if (kind == "LcOpLightsElement" || kind == "LcOpHeadlightElement") {
              consume_light_records(scratch, 1);
              auto &b = by_name[prefix];
              (kind == "LcOpLightsElement" ? b.lights : b.headlights)
                  .push_back(i);
            }
          }
        }
        if (auto at = by_name.find(ns); at != by_name.end()) {
          consume_light_records(max_records, at->second.lights.size());
          consume_light_records(max_records, at->second.headlights.size());
          scope.lights = at->second.lights;
          scope.headlights = at->second.headlights;
        }
      }
    }
    scopes[it->second].nodes.push_back(node);
  }
  return scopes;
}
} // namespace nwd
