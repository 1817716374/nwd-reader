#include "internal.hpp"
namespace nwd::detail {
namespace {
// Group complete root-to-node identities once. Equal sequences share a
// candidate range, without conflating the occurrences or expanding Cartesian
// products for a repeated subtree.
struct PathSequences {
  std::vector<Id> canonical;
  std::vector<FragmentOrdinal> groups;
  std::unordered_map<uint64_t, Id> sequences;
  static uint64_t key(Id parent, Id object) {
    return (uint64_t(parent) << 32) | object;
  }
  Id find(Id parent, Id object) const {
    auto it = sequences.find(key(parent, object));
    return it == sequences.end() ? none : it->second;
  }
  PathSequences(std::span<const Path> paths, std::vector<Id> &candidates,
                bool reverse = false) {
    canonical.reserve(paths.size());
    for (const auto &path : paths) {
      Id parent = path.parent == none ? none : canonical[path.parent];
      auto [it, inserted] = sequences.emplace(
          key(parent, path.object), static_cast<Id>(groups.size()));
      if (inserted)
        groups.emplace_back();
      canonical.push_back(it->second);
      ++groups[it->second].count;
    }
    uint32_t offset = 0;
    for (auto &group : groups) {
      group.offset = offset;
      offset += group.count;
    }
    candidates.resize(paths.size());
    auto next = groups;
    for (Id i = 0; i < paths.size(); ++i) {
      const auto path = reverse ? static_cast<Id>(paths.size() - 1 - i) : i;
      candidates[next[canonical[path]].offset++] = path;
    }
  }
};
} // namespace

// FindLink resolves an object sequence to its first source-order path.
std::vector<Id> first_source_paths(const Model &model) {
  if (model.fragment_version >= 37) {
    // Source order is parent first. A canonical parent and the actual object
    // are sufficient; no need to materialize every occurrence range.
    const auto n = model.paths.size();
    require(n < none, "source path index limit");
    std::vector<Id> first(n);
    std::unordered_map<uint64_t, Id> seen;
    seen.reserve(n);
    for (Id i = 0; i < n; ++i) {
      const auto &p = model.paths[i];
      require(p.parent == none || p.parent < i, "source path parent");
      const auto key = PathSequences::key(
          p.parent == none ? none : first[p.parent], p.object);
      first[i] = seen.try_emplace(key, i).first->second;
    }
    return first;
  }
  std::vector<Id> candidates;
  PathSequences sequences(model.paths, candidates, true);
  for (auto &group : sequences.canonical)
    group = candidates[sequences.groups[group].offset];
  return std::move(sequences.canonical);
}

namespace {
struct EmbeddedPathResolver {
  const Model &model;
  std::optional<ModelIndex> index;
  std::vector<Id> first_paths;
  uint64_t work = 0;
  const Scene *scene = nullptr;
  Id model_id = none;
  std::optional<NodeGuidIndex> guids;
  explicit EmbeddedPathResolver(const Model &m) : model(m) {}
  using Guid = std::array<uint8_t, 16>;
  // A child occurs under exactly one parent. Index only sibling lists that
  // need lookup by identity, and keep equal keys as distinct candidates.
  template <class Key> struct ChildKeys {
    std::vector<Key> keys;
    std::vector<Id> ids;
  };
  std::unordered_map<Id, ChildKeys<Guid>> by_guid;
  std::unordered_map<Id, ChildKeys<std::string_view>> by_name;

  template <class Key, class Get>
  std::span<const Id> lookup(std::unordered_map<Id, ChildKeys<Key>> &tables,
                             Id parent, const Key &key,
                             std::span<const Id> children, Get get) {
    auto [it, fresh] = tables.try_emplace(parent);
    auto &table = it->second;
    if (fresh) {
      std::vector<std::pair<Key, Id>> entries;
      entries.reserve(children.size());
      for (Id child : children)
        if (auto value = get(child))
          entries.emplace_back(*value, child);
      std::sort(entries.begin(), entries.end());
      table.keys.reserve(entries.size());
      table.ids.reserve(entries.size());
      for (const auto &[value, child] : entries) {
        table.keys.push_back(value);
        table.ids.push_back(child);
      }
    }
    const auto [first, last] =
        std::equal_range(table.keys.begin(), table.keys.end(), key);
    return std::span(table.ids).subspan(first - table.keys.begin(),
                                        last - first);
  }

  std::span<const Id> candidates(Id parent, const NwfPath &p) {
    const auto children = path_children(model, *index, parent, p);
    if (children.empty())
      return {};
    if (p.flags & 512) {
      if (!scene || scene->version < 215)
        return {};
      if (!guids)
        guids.emplace(*scene);
      auto get = [&](Id id) { return guids->resolve(model_id, id).guid; };
      if (children.size() == 1) {
        const auto *id = get(children.front());
        return id && *id == p.guid ? children : std::span<const Id>{};
      }
      return lookup(by_guid, parent, p.guid, children, get);
    }
    if ((p.flags & 4) && children.size() > 1)
      return lookup(by_name, parent, std::string_view(p.name), children,
                    [&](Id id) -> std::optional<std::string_view> {
                      const auto ref = path_reference(model, id);
                      const auto &object = resolve_object(model, ref);
                      return resolve_string(model.graphs[ref.graph],
                                            object.name);
                    });
    return children;
  }
  std::vector<Id> resolve(uint32_t kind, std::span<const NwfPath> paths,
                          Id root = 0) {
    std::vector<Id> targets(paths.size(), none);
    if (paths.empty() || root >= model.paths.size() || !kind)
      return targets;
    targets[0] = root;
    if (targets.size() > 1) {
      if (!index) {
        index.emplace(model);
        first_paths = first_source_paths(model);
        work = model.paths.size();
      }
      // PathMap selects a child slot. ReadPathContents then builds the full
      // node sequence and FindLink picks its first source-order occurrence.
      work += paths.size();
      for (size_t i = 1; i < paths.size(); ++i) {
        const auto &p = paths[i];
        if (p.parent >= i || targets[p.parent] == none)
          continue;
        const auto children = candidates(targets[p.parent], p);
        if (children.size() > work)
          continue; // Later direct slots may still fit the remaining budget.
        work -= children.size();
        Id selected = none;
        for (auto child : children) {
          if (!match_path_fields(p, model, child, *index, false))
            continue;
          const auto first = first_paths[child];
          if (selected != none && selected != first) {
            selected = none;
            break;
          }
          selected = first;
        }
        targets[i] = selected;
      }
    }
    return targets;
  }
};
} // namespace

std::vector<Id> embedded_targets(const Model &model, uint32_t kind,
                                 std::span<const NwfPath> paths) {
  return EmbeddedPathResolver(model).resolve(kind, paths);
}

bool bind_saved_map(SavedItems &saved, const Model &model) {
  const auto &map = *saved.embedded_path_map();
  if (map.paths.empty() || model.paths.empty())
    return false;
  auto &targets = saved.legacy_selection_map ? saved.legacy_selection_targets
                                             : saved.legacy_clash_targets;
  targets = embedded_targets(model, map.kind, map.paths);
  return saved_path_links(saved, [&](Id link) {
    return link > uint32_t(INT32_MAX) || (link == 0 && map.kind == 0) ||
           (link < targets.size() && targets[link] != none);
  });
}

bool bind_override_map(NodeOverrides &overrides, const Model &model) {
  const auto &map = *overrides.embedded_map;
  if (map.links.size() != overrides.paths.size() || map.paths.empty() ||
      model.paths.empty())
    return false;
  const auto targets = embedded_targets(model, map.kind, map.paths);
  bool complete = true;
  for (size_t i = 0; i < map.links.size(); ++i) {
    auto &record = overrides.paths[i];
    const auto link = map.links[i];
    record.path_link = link < targets.size() ? targets[link] : none;
    if (link != none && !(link == 0 && map.kind == 0) &&
        record.path_link == none)
      complete = false;
  }
  return complete;
}

void bind_fragment_ordinals(Model &model, LegacyFragmentTable &table,
                            uint32_t version) {
  const auto &graph = model.graphs.at(model.hierarchy_graph);
  if (table.run_paths_present) {
    // Model.paths uses reverse sibling preorder before v37. Reversing the
    // leaves alone restores the source child order used by the ordinal walk.
    PathSequences sequences(model.paths, table.path_candidates, true);
    if (version == 28) {
      for (size_t i = 1; i < table.node_offsets.size(); ++i) {
        const auto begin = table.node_offsets[i - 1], end = table.node_offsets[i];
        Id group = none;
        for (auto j = begin; j < end; ++j) {
          group = sequences.find(group, table.nodes[j]);
          if (group == none)
            break;
        }
        if (group != none &&
            geometry_node_type(graph.objects[table.nodes[end - 1]].type))
          table.ordinals.push_back(sequences.groups[group]);
        else
          table.ordinals.emplace_back();
      }
    } else {
      for (size_t i = model.paths.size(); i-- > 1;)
        if (geometry_node_type(graph.objects[model.paths[i].object].type))
          table.ordinals.push_back(sequences.groups[sequences.canonical[i]]);
    }
  }
  require(table.instance_ordinals.size() == model.instances.size(),
          "fragment ordinal count mismatch");
  for (size_t i = 0; i < model.instances.size(); ++i) {
    const auto ordinal = table.instance_ordinals[i];
    require(ordinal < table.ordinals.size(), "fragment ordinal outside table");
    const auto &entry = table.ordinals[ordinal];
    require(entry.count, "fragment ordinal has no matching geometry path");
  }
  // Do not rewrite raw ordinals until every binding has been validated.
  for (size_t i = 0; i < model.instances.size(); ++i) {
    const auto &entry = table.ordinals[table.instance_ordinals[i]];
    model.instances[i].path = table.path_candidates[entry.offset];
  }
  table.hierarchy_loaded = true;
}

void bind_inline_partition(Model &model, const Options &options,
                           uint32_t version) {
  require(!model.graphs.empty(), "inline partition graph missing");
  const auto &graph = model.graphs[0];
  require(graph.roots.size() == 1 && graph.roots[0] < graph.objects.size() &&
              graph.objects[graph.roots[0]].type == 32,
          "inline partition root type");
  const auto root = graph.roots[0];
  auto index = std::make_shared<InlinePartitionIndex>();
  std::vector<Path> paths;
  struct Frame {
    Id object, occurrence;
    size_t child = 0;
  };
  std::vector<Frame> stack;
  std::vector<bool> active(graph.objects.size());
  auto append = [&](Id object, Id parent, bool spatial) {
    require(object < graph.objects.size() && !active[object],
            "invalid/cyclic inline hierarchy");
    require(stack.size() < 512, "inline hierarchy depth limit");
    const auto type = graph.objects[object].type;
    require(spatial ? type == 1 || type == 2 || type == 13
                    : logical_node_type(type),
            "inline hierarchy child type");
    auto &out = spatial ? index->spatial_occurrences : paths;
    require(out.size() < options.max_objects && out.size() < none,
            "inline occurrence count limit");
    const auto occurrence = static_cast<Id>(out.size());
    out.push_back({parent, object});
    active[object] = true;
    stack.push_back({object, occurrence});
    return occurrence;
  };
  auto expand = [&](Id object, bool spatial) {
    auto first = append(object, none, spatial);
    while (!stack.empty()) {
      auto &frame = stack.back();
      const auto &node = graph.objects[frame.object];
      if (frame.child == node.children.size()) {
        active[frame.object] = false;
        stack.pop_back();
      } else {
        size_t child_index = frame.child++;
        if (version < 37 && !spatial)
          child_index = node.children.size() - 1 - child_index;
        const auto child = node.children[child_index];
        if (spatial && node.type == 2)
          require(child < graph.objects.size() &&
                      graph.objects[child].type == 13,
                  "inline spatial leaf child type");
        require(node.type != 13 && (spatial || !geometry_node_type(node.type)),
                "inline terminal has children");
        append(child, frame.occurrence, spatial);
      }
    }
    return first;
  };
  expand(root, false);
  // FindLink uses original child order even where the public numeric path
  // IDs follow a reverse sibling walk. Equal sequences have equal depth.
  const PathSequences sequences(paths, index->path_candidates, version < 37);
  std::unordered_map<Id, Id> bindings;
  auto bind_path = [&](Id owner) {
    if (owner == none)
      return none;
    auto found = bindings.find(owner);
    if (found != bindings.end())
      return found->second;
    require(owner < graph.objects.size() && (graph.objects[owner].type == 44 ||
                                             graph.objects[owner].type == 73),
            "inline shape path type");
    const auto &refs = graph.objects[owner].references;
    InlinePathBinding value;
    value.owner = owner;
    Id group = none;
    bool matches = true;
    for (const auto ref : refs) {
      require(ref.graph == 0 && ref.object < graph.objects.size() &&
                  logical_node_type(graph.objects[ref.object].type),
              "inline path node reference");
      if (matches) {
        group = sequences.find(group, ref.object);
        matches = group != none;
      }
    }
    if (group != none) {
      value.offset = sequences.groups[group].offset;
      value.count = sequences.groups[group].count;
      value.status = value.count == 1 ? InlinePathStatus::unique
                                      : InlinePathStatus::ambiguous;
    } else if (!refs.empty())
      value.status = InlinePathStatus::no_exact_match;
    const auto id = static_cast<Id>(index->path_bindings.size());
    index->path_bindings.push_back(value);
    bindings.emplace(owner, id);
    return id;
  };
  std::optional<uint64_t> links_ready;
  for (const auto &partition : graph.legacy_partitions)
    if (partition.owner == root)
      links_ready = partition.path_links_ready_offset;
  if (graph.geometry_arena)
    for (const auto &shape : graph.geometry_arena->shapes) {
      require(shape.owner < graph.objects.size() &&
                  graph.objects[shape.owner].type == 13 &&
                  shape.path_encoding == GeometryShapePath::object,
              "inline shape identity/encoding");
      InlineShapeBinding binding;
      binding.owner = shape.owner;
      binding.path_binding = bind_path(shape.path_object);
      if (binding.path_binding != none) {
        const auto &refs = graph.objects[shape.path_object].references;
        const auto &candidates = index->path_bindings[binding.path_binding];
        if (refs.empty())
          binding.status = InlineShapePathStatus::empty_path;
        else if (refs.front().object != root)
          binding.status = InlineShapePathStatus::different_root;
        else if (!geometry_node_type(graph.objects[refs.back().object].type))
          binding.status = InlineShapePathStatus::non_geometry_terminal;
        else if (!links_ready)
          binding.status = InlineShapePathStatus::context_required;
        else if (graph.objects[shape.owner].stream_offset < *links_ready)
          binding.status = InlineShapePathStatus::links_not_ready;
        else if (!candidates.count)
          binding.status = InlineShapePathStatus::no_link;
        else {
          binding.path = index->path_candidates[candidates.offset];
          binding.status = InlineShapePathStatus::resolved;
        }
      }
      index->shape_bindings.push_back(binding);
    }
  for (const auto &partition : graph.legacy_partitions) {
    require(partition.owner < graph.objects.size() &&
                graph.objects[partition.owner].type == 32,
            "inline spatial partition owner");
    const auto ref = partition.spatial_root;
    Id occurrence = none;
    if (ref.object != none) {
      require(ref.graph == 0 && ref.object < graph.objects.size() &&
                  (graph.objects[ref.object].type == 1 ||
                   graph.objects[ref.object].type == 2),
              "inline spatial root reference");
      occurrence = expand(ref.object, true);
    }
    index->spatial_roots.push_back({partition.owner, occurrence});
  }
  // Keep the two occurrence domains separate. Instance IDs are assigned
  // later by project_inline_model, after shape binding is complete.
  model.paths = std::move(paths);
  model.hierarchy_graph = 0;
  model.inline_partition = std::move(index);
}
} // namespace nwd::detail

namespace nwd {
const LegacyElementCopy *legacy_element_copy(const ObjectGraph &graph,
                                             Id id) noexcept {
  const auto &entries = graph.legacy_element_copies;
  auto it = std::lower_bound(entries.begin(), entries.end(), id,
                             [](const LegacyElementCopy &copy, Id owner) {
                               return copy.owner < owner;
                             });
  return it != entries.end() && it->owner == id ? &*it : nullptr;
}

namespace {
SavedElementTargets saved_targets(detail::EmbeddedPathResolver &resolver,
                                  const SavedItems &saved, Id record) {
  const auto &model = resolver.model;
  const auto *local = legacy_element_copy(saved.objects, record);
  detail::require(local && record < saved.objects.objects.size(),
                  "expected a private element path table");
  SavedElementTargets out;
  const auto &o = saved.objects.objects[record];
  Id root = model.paths.empty() ? none : 0;
  if (resolver.scene && root != none) {
    if (local->partition) {
      const auto &p = *local->partition;
      detail::require(p.inline_size >= 0 &&
                          p.nodes.size() == size_t(p.inline_size),
                      "invalid saved partition descriptor");
      if (p.nodes.empty())
        root = none;
      else if (p.nodes.size() > 1)
        root = resolver.resolve(2, p.nodes).back();
    }
    // A matched group or geometry node cannot own a partition copy.
    if (root != none && path_object(model, root).type != 32)
      root = none;
  }
  out.partition_path = root;
  out.complete = root != none;
  // Reuse the partition lookup's hierarchy and GUID indices for every group.
  auto collect = [&](const auto &map, std::span<const Id> ids,
                     std::vector<Id> &dest) {
    detail::require(!map.paths.empty(), "empty element path table");
    const auto targets = resolver.resolve(map.kind, map.paths, root);
    dest.reserve(ids.size());
    for (Id id : ids) {
      Id target = id < targets.size() ? targets[id] : none;
      if (target == none && id != none && !(id == 0 && map.kind == 0))
        out.complete = false;
      dest.push_back(target);
    }
  };
  if (local->node_map) {
    const auto &map = *local->node_map;
    detail::require(o.type == 89 && o.integers.size() == 2 * map.links.size(),
                    "saved override local path count");
    for (size_t i = 0; i < map.links.size(); ++i)
      detail::require(map.links[i] == o.integers[2 * i + 1],
                      "saved override local link mismatch");
    collect(map, map.links, out.nodes);
  } else {
    auto snapshot = saved_material_snapshot(saved, record, local->version);
    for (const auto &group : snapshot.groups)
      collect(*group.implicit_set, group.local_paths,
              out.materials.emplace_back());
  }
  return out;
}
} // namespace
SavedElementTargets resolve_saved_element_paths(const Model &model,
                                                const SavedItems &saved,
                                                Id record) {
  detail::EmbeddedPathResolver resolver(model);
  return saved_targets(resolver, saved, record);
}
SavedElementTargets resolve_saved_element_paths(const Scene &scene, Id model,
                                                const SavedItems &saved,
                                                Id record) {
  detail::require(model < scene.models.size(), "saved partition model index");
  detail::EmbeddedPathResolver resolver(scene.models[model]);
  resolver.scene = &scene;
  resolver.model_id = model;
  return saved_targets(resolver, saved, record);
}
} // namespace nwd
