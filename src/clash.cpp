#include "internal.hpp"
#include <shared_mutex>

namespace nwd {
namespace {
using detail::require;
enum class NodeKind { other, single, composite };
NodeKind classify(uint32_t flags, uint32_t version) {
  if (version < 249) {
    if (flags & 0x80000)
      return NodeKind::other;
    if (flags & 0x200000)
      return version >= 5 ? NodeKind::composite : NodeKind::other;
    return flags & 0x40000 ? NodeKind::single : NodeKind::other;
  }
  switch (flags & 0x2c0000) {
  case 0x40000:
    return NodeKind::single;
  case 0x200000:
    return NodeKind::composite;
  default:
    return NodeKind::other;
  }
}
struct Entry {
  Id first = none, outer = none;
};
struct Hierarchy {
  std::vector<Entry> entries;
  std::vector<uint8_t> children;
  Hierarchy(const Model &model, uint32_t version)
      : entries(model.paths.size()), children(entries.size()) {
    const auto &paths = model.paths;
    require(paths.front().parent == none, "invalid clash partition");
    for (Id i = 0; i < paths.size(); ++i) {
      const auto &object = path_object(model, i);
      auto &e = entries[i];
      if (i) {
        const Id parent = paths[i].parent;
        require(parent < i, "invalid clash hierarchy");
        e.outer = entries[parent].outer;
        if (entries[parent].first == parent)
          entries[parent].first = none; // only geometry leaves qualify
        if (children[parent] < 2)
          ++children[parent];
      }
      if (e.outer == none && classify(object.flags, version) == NodeKind::composite)
        e.outer = i;
      if (object.type == 22)
        e.first = i;
    }
    // Siblings were numbered in reverse before v37. Select a geometry
    // leaf by tree order, independent of visibility or fragment count.
    for (Id i = static_cast<Id>(paths.size()); i-- > 1;) {
      auto &first = entries[paths[i].parent].first;
      if (entries[i].first != none && (version >= 37 || first == none))
        first = entries[i].first;
    }
  }
  bool eligible(const Model &model, uint32_t version, Id path) const {
    const auto &object = path_object(model, path);
    if (object.type != 25 && object.type != 32 && object.type != 53)
      return false;
    const auto kind = classify(object.flags, version);
    return kind == NodeKind::composite ||
           (kind == NodeKind::single && children[path] == 1);
  }
};
} // namespace

struct ClashPathIndex::Impl {
  const Scene *scene;
  const Project *project;
  std::shared_mutex mutex;
  std::unordered_map<const Model *, Hierarchy> models;
  std::unordered_map<const ClashTest *, bool> legacy_merge;
  uint64_t remaining;
  Impl(const Scene *s, const Project *p, uint64_t limit)
      : scene(s), project(p), remaining(limit) {}

  const Hierarchy &index(const Model &m, uint32_t version) {
    {
      std::shared_lock lock(mutex);
      auto it = models.find(&m);
      if (it != models.end())
        return it->second;
    }
    std::unique_lock lock(mutex);
    auto found = models.find(&m);
    if (found != models.end())
      return found->second;
    require(m.paths.size() <= remaining && m.paths.size() < none,
            "clash path index resource limit");
    const auto &value = models.try_emplace(&m, m, version).first->second;
    remaining -= m.paths.size();
    return value;
  }
  bool merge(const ClashTest &test, uint32_t version) {
    if (version >= 427 || test.rules.empty())
      return test.merge_composites.value_or(false);
    {
      std::shared_lock lock(mutex);
      auto it = legacy_merge.find(&test);
      if (it != legacy_merge.end())
        return it->second;
    }
    std::unique_lock lock(mutex);
    auto found = legacy_merge.find(&test);
    if (found != legacy_merge.end())
      return found->second;
    bool value = clash_rule_settings(test, version).merge_composites;
    legacy_merge.emplace(&test, value);
    return value;
  }
  const ProjectSource &source(Id node) const {
    require(node < project->nodes.size(), "invalid clash occurrence");
    Id id = project->nodes[node].source;
    require(id < project->sources.size(), "missing clash source");
    return project->sources[id];
  }

  ClashPathTarget resolve(Id owner, Id block, Id item, size_t side) {
    require(side < 2, "invalid clash side");
    require(project || owner == none, "unexpected clash scene owner");
    const auto *src = project ? &source(owner) : nullptr;
    const auto *products = src ? src->products.get() : scene->products.get();
    require(products && block < products->blocks.size(), "missing clash block");
    const auto &b = products->blocks[block];
    if (b.status != ProductStatus::decoded)
      return {};
    const auto *saved = std::get_if<SavedItems>(&b.value);
    require(saved && item < saved->items.size(), "invalid clash item");
    const auto *result = std::get_if<ClashResult>(&saved->items[item].clash);
    require(result, "expected a clash result");
    const bool nwf = src && src->nwf;
    if (nwf && (!saved->implicit_node_map || project->nodes[owner].model != none))
      return {};
    auto lookup = [&](Id link, bool fallback) -> ClashPathTarget {
      if (link == none)
        return {ClashPathStatus::empty};
      Id node = owner, model = saved->model, path = link;
      const Scene *target = src ? src->scene.get() : scene;
      if (nwf) {
        const auto *binding = saved_path_binding(*project, owner, block, link);
        if (!binding || binding->status == ProductBindingStatus::unresolved)
          return {};
        if (binding->status == ProductBindingStatus::empty)
          return {ClashPathStatus::empty};
        if (binding->project_root)
          return {ClashPathStatus::project_root, owner};
        node = binding->node;
        path = binding->path;
        target = source(node).scene.get();
        model = project->nodes[node].model;
      } else if (!saved->associations_verified || saved->implicit_node_map ||
                 (project && project->nodes[owner].model != model)) {
        return {};
      }
      if (!target || model >= target->models.size())
        return {};
      const auto &m = target->models[model];
      if (path >= m.paths.size())
        return {};
      const auto &tree = index(m, target->version);
      ClashPathTarget out{ClashPathStatus::primary, node, model};
      if (fallback) {
        out.fallback_group = path;
        if (!tree.eligible(m, target->version, path)) {
          out.status = ClashPathStatus::ineligible_group;
          return out;
        }
        path = tree.entries[path].first;
        if (path == none) {
          out.status = ClashPathStatus::no_geometry;
          return out;
        }
        out.status = ClashPathStatus::fallback;
      }
      out.path = path;
      const Id outer = tree.entries[path].outer;
      out.composite_path = outer == none ? path : outer;
      // The v423+ writer checks for a containing test either directly or
      // through a result group. An absent test does not veto the backup.
      if (!fallback && result->fallback_path_links && outer != none &&
          outer != path) {
        Id parent = saved->items[item].parent;
        for (int depth = 0; depth < 2 && parent != none; ++depth) {
          require(parent < saved->items.size(), "invalid clash result parent");
          const auto &ancestor = saved->items[parent];
          if (auto test = std::get_if<ClashTest>(&ancestor.clash)) {
            if (!merge(*test, products->version))
              return out;
            break;
          }
          parent = ancestor.parent;
        }
        const Id wrapper = m.paths[outer].parent;
        if (wrapper == none ||
            classify(path_object(m, wrapper).flags, target->version) !=
                NodeKind::single)
          out.expected_group = outer;
        else if (tree.children[wrapper] == 1)
          out.expected_group = wrapper;
      }
      return out;
    };
    if (result->legacy_paths) {
      const auto &map = saved->legacy_clash_map;
      if (!map || nwf)
        return {};
      const Id id = result->legacy_paths->sides[side].map_id;
      if (id > uint32_t(INT32_MAX) || (id == 0 && map->kind == 0))
        return {ClashPathStatus::empty};
      if (id >= saved->legacy_clash_targets.size() ||
          saved->legacy_clash_targets[id] == none)
        return {};
      return lookup(saved->legacy_clash_targets[id], false);
    }
    auto primary = lookup(result->path_links[side], false);
    if (primary.status == ClashPathStatus::empty && result->fallback_path_links)
      return lookup((*result->fallback_path_links)[side], true);
    return primary;
  }
};

ClashPathIndex::ClashPathIndex(const Scene &s, uint64_t limit)
    : impl_(std::make_shared<Impl>(&s, nullptr, limit)) {}
ClashPathIndex::ClashPathIndex(const Project &p, uint64_t limit)
    : impl_(std::make_shared<Impl>(nullptr, &p, limit)) {}
ClashPathTarget ClashPathIndex::resolve(Id owner, Id block, Id item,
                                        size_t side) const {
  return impl_->resolve(owner, block, item, side);
}

ClashRuleSettings clash_rule_settings(const ClashTest &test, uint32_t version) {
  ClashRuleSettings out{test.merge_composites.value_or(false)};
  if (version >= 427)
    return out;
  // The "adapator" spelling is part of the saved plug-in identifier.
  constexpr std::string_view same =
      "lcop_clash_adapator_for_lcodpclash_ignore_same_composite";
  constexpr std::string_view pair =
      "lcop_clash_adapator_for_lcodpclash_ignore_same_composite_pair";
  require(test.rules.size() < none, "too many clash rules");
  for (Id i = 0; i < test.rules.size(); ++i) {
    const auto &rule = test.rules[i];
    if (out.pair_rule == none && rule.plugin == pair) {
      out.pair_rule = i;
      out.merge_composites = rule.enabled;
    } else if (out.same_rule == none && rule.plugin == same) {
      out.same_rule = i;
    }
  }
  return out;
}

std::optional<uint32_t>
clash_run_test_type(const ClashResult &result, uint32_t version,
                    std::span<const std::string_view, 5> names) {
  if (result.run_test_type)
    return result.run_test_type;
  if (version < 68)
    return std::nullopt;
  for (uint32_t i = 0; i < names.size(); ++i)
    if (names[i] == result.test_name)
      return i;
  return 4;
}
} // namespace nwd
