#include "saved_binding.hpp"
#include "inline_instances.hpp"
#include "fragment_order.hpp"
#include "logical_box.hpp"
#include "matrix4.hpp"
#include "grid_project.hpp"
#include <nwd/fragment_display.hpp>
#include "fbx_bindings.hpp"
#include "group_class.hpp"
#include <nwd/clash.hpp>
#include <limits>
#include <map>
#include <shared_mutex>

namespace nwd {
namespace {
using detail::require;
using detail::group_class;
using detail::GroupClass;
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
      if (e.outer == none && group_class(object.flags, version) == GroupClass::composite)
        e.outer = i;
      if (geometry_node_type(object.type))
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
    const auto kind = group_class(object.flags, version);
    return kind == GroupClass::composite ||
           (kind == GroupClass::insert && children[path] == 1);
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
  detail::FbxBindings links;
  std::vector<const Scene *> merged;
  Impl(const Scene *s, const Project *p, uint64_t limit,
       std::span<const AnimatorFbx> inputs = {})
      : scene(s), project(p), remaining(limit) {
    if (!inputs.empty()) {
      require(p, "expected clash project");
      links.add(*p, inputs, remaining);
      merged.reserve(inputs.size());
      for (const auto &input : inputs)
        merged.push_back(input.merged);
    }
  }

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
    const detail::SavedPathContext context{scene, project, owner};
    auto lookup = [&](Id link, bool fallback) -> ClashPathTarget {
      Id binding = none;
      auto b = context.bind(block, *saved, link, &binding);
      Id fbx = none;
      if (nwf && b.status == ProductBindingStatus::unresolved &&
          !result->legacy_paths) {
        if (auto hit = links.saved(*project, binding, *saved, *products)) {
          fbx = hit->input;
          b = {ProductBindingStatus::resolved, hit->node, hit->model, hit->path};
        }
      }
      if (b.status == ProductBindingStatus::empty)
        return {ClashPathStatus::empty};
      if (b.status == ProductBindingStatus::native_rfa) {
        if (fallback || project->rfa_targets.at(b.rfa_target).kind !=
                            NativeRfaTarget::Kind::entity)
          return {};
        ClashPathTarget target{ClashPathStatus::native_rfa, b.node};
        target.rfa_target = b.rfa_target;
        return target;
      }
      if (b.status == ProductBindingStatus::native_cloud) {
        // The fallback is a converted composite group. It cannot select
        // the first native voxel of a scan.
        if (fallback)
          return {};
        ClashPathTarget target{ClashPathStatus::native_cloud, b.node};
        target.cloud = b.cloud;
        return target;
      }
      if (b.status != ProductBindingStatus::resolved)
        return {};
      if (b.project_root)
        return {ClashPathStatus::project_root, owner};
      const Id node = b.node, model = b.model;
      Id path = b.path;
      const auto *target =
          fbx == none ? context.target(node) : merged.at(fbx);
      const auto &m = target->models[model];
      const auto &tree = index(m, target->version);
      ClashPathTarget out{ClashPathStatus::primary, node, model};
      if (fbx != none) {
        out.fbx = fbx;
        out.fbx_link = link;
      }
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
            group_class(path_object(m, wrapper).flags, target->version) !=
                GroupClass::insert)
          out.expected_group = outer;
        else if (tree.children[wrapper] == 1)
          out.expected_group = wrapper;
      }
      return out;
    };
    if (result->legacy_paths) {
      const auto *map = saved->embedded_path_map();
      if (!map || saved->legacy_selection_map)
        return {};
      const Id id = result->legacy_paths->sides[side].binding_id();
      if (id > uint32_t(INT32_MAX) || (id == 0 && map->kind == 0))
        return {ClashPathStatus::empty};
      if (nwf)
        return lookup(id, false);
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
ClashPathIndex::ClashPathIndex(const Project &p,
                               std::span<const AnimatorFbx> inputs,
                               uint64_t limit)
    : impl_(std::make_shared<Impl>(nullptr, &p, limit, inputs)) {}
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

namespace {
template <class T>
ClashField<T> common_field(std::optional<T> value) {
  if (!value)
    return {};
  return {ClashFieldState::common, *value};
}
template <class T>
void combine(ClashField<T> &field, const ClashField<T> &next) {
  using S = ClashFieldState;
  if (field.state == S::varies || next.state == S::varies)
    field = {S::varies};
  else if (field.state != next.state)
    field = {S::incomplete};
  else if (field.state == S::common && field.value != next.value)
    field = {S::varies};
}

using ClashBox = std::array<std::array<double, 3>, 2>;
bool valid_box(const ClashBox &box) {
  for (size_t i = 0; i < 3; ++i)
    if (!std::isfinite(box[0][i]) || !std::isfinite(box[1][i]) ||
        box[0][i] > box[1][i])
      return false;
  return true;
}

using ItemList = std::vector<SavedItem>;
const ClashResult &result_at(const ItemList &items, Id id) {
  return std::get<ClashResult>(items[id].clash);
}

template <class Equal>
void combine_source(ClashField<Id> &field, const ClashField<Id> &next,
                    Equal equal) {
  using S = ClashFieldState;
  if (field.state == S::common && next.state == S::common) {
    if (!equal(field.value, next.value))
      field = {S::varies};
  } else {
    combine(field, next);
  }
}

bool equal_assignee(const Assignee &a, const Assignee &b) {
  const bool has_a = a.id && !a.id->empty();
  const bool has_b = b.id && !b.id->empty();
  if (has_a || has_b)
    return has_a && has_b && *a.id == *b.id;
  return a.name == b.name;
}

void append_issue(ClashGroupSummary &group, const ClashGroupSummary &child,
                  const ItemList &items, uint32_t version) {
  if (!group.child_count++) {
    group.status = child.status;
    group.run_test_type = child.run_test_type;
    group.created = child.created;
    group.approved = child.approved;
    group.resolved = child.resolved;
    group.approved_by = child.approved_by;
    group.assigned_to = child.assigned_to;
    group.resolved_by = child.resolved_by;
    group.simulation_type = child.simulation_type;
    group.simulation_name = child.simulation_name;
  } else {
    group.status = std::min(group.status, child.status);
    combine(group.run_test_type, child.run_test_type);
    combine(group.created, child.created);
    combine(group.approved, child.approved);
    combine(group.resolved, child.resolved);
    auto person = [&](ClashField<Id> &field, const ClashField<Id> &next,
                      std::optional<Assignee> ClashResult::*member) {
      combine_source(field, next, [&](Id a, Id b) {
        return equal_assignee(*(result_at(items, a).*member),
                              *(result_at(items, b).*member));
      });
    };
    person(group.approved_by, child.approved_by, &ClashResult::approved_by);
    person(group.assigned_to, child.assigned_to, &ClashResult::assigned_to);
    person(group.resolved_by, child.resolved_by, &ClashResult::resolved_by);
    combine(group.simulation_type, child.simulation_type);
    combine_source(group.simulation_name, child.simulation_name, [&](Id a, Id b) {
      return result_at(items, a).simulation.name ==
             result_at(items, b).simulation.name;
    });
  }
  auto time = [&](Id id, size_t side) {
    return result_at(items, id).simulation.times[side];
  };
  if (child.simulation_start != none &&
      (group.simulation_start == none ||
       time(child.simulation_start, 0) < time(group.simulation_start, 0)))
    group.simulation_start = child.simulation_start;
  if (child.simulation_end != none &&
      (group.simulation_end == none ||
       time(child.simulation_end, 1) > time(group.simulation_end, 1)))
    group.simulation_end = child.simulation_end;
  group.result_count += child.result_count;
  if (child.bounds) {
    if (!group.bounds)
      group.bounds = child.bounds;
    else
      for (size_t i = 0; i < 3; ++i) {
        auto &box = *group.bounds;
        box[0][i] = std::min(box[0][i], (*child.bounds)[0][i]);
        box[1][i] = std::max(box[1][i], (*child.bounds)[1][i]);
      }
  }
  if (child.representative == none)
    return;
  // A child's aggregate status can differ from its representative's.
  auto preferred = [&](Id id) {
    return result_at(items, id).normalized_status(version) <= 2;
  };
  if (group.representative == none ||
      (preferred(child.representative) != preferred(group.representative)
           ? preferred(child.representative)
           : child.distance < group.distance)) {
    group.representative = child.representative;
    group.distance = child.distance;
    group.center = child.center;
  }
}

struct PairKey {
  Id test;
  std::array<Id, 3> a, b; // occurrence, model, composite path
  std::string_view type;
  bool operator==(const PairKey &) const = default;
};
struct PairHash {
  size_t operator()(const PairKey &key) const {
    size_t h = std::hash<std::string_view>{}(key.type);
    for (Id id : {key.test, key.a[0], key.a[1], key.a[2], key.b[0], key.b[1],
                  key.b[2]})
      h ^= size_t(id) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
  }
};
struct PairChoice {
  Id winner;
  uint32_t status = 0;
  Id approval = none, assignment = none, view = none;
};
} // namespace

ClashAnalysis ClashPathIndex::analyze(Id owner, Id block,
                                      ClashAnalysisOptions options) const {
  using P = ClashPairStatus;
  using F = ClashFieldState;
  require(impl_->project || owner == none, "unexpected clash scene owner");
  const auto *products = impl_->project ? impl_->source(owner).products.get()
                                        : impl_->scene->products.get();
  require(products && block < products->blocks.size(), "missing clash block");
  const auto &b = products->blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  require(b.status == ProductStatus::decoded && saved,
          "expected decoded saved items");
  const auto &items = saved->items;
  require(items.size() <= options.max_items && items.size() < none,
          "clash analysis item limit");
  const auto version = products->version;
  ClashAnalysis out;
  struct Frame {
    Id item, test, group;
    bool migration;
  };
  std::vector<Frame> stack;
  auto close = [&] {
    const auto frame = stack.back();
    stack.pop_back();
    if (frame.group != none && !stack.empty() && stack.back().group != none)
      append_issue(out.groups[stack.back().group], out.groups[frame.group],
                   items, version);
  };
  // SavedItems uses preorder. Finalize each group on leaving its subtree.
  for (Id i = 0; i < items.size(); ++i) {
    const auto &item = items[i];
    while (!stack.empty() && stack.back().item != item.parent)
      close();
    require(!stack.empty() || item.parent == none, "invalid clash preorder");
    const Id parent = stack.empty() ? none : stack.back().group;
    Frame frame{i, stack.empty() ? none : stack.back().test, none,
                !stack.empty() && stack.back().migration};
    if (auto test = std::get_if<ClashTest>(&item.clash)) {
      require(parent == none, "unexpected test in result group");
      auto settings = clash_rule_settings(*test, version);
      frame.test = i;
      frame.migration = settings.pair_rule != none && settings.merge_composites;
    } else if (std::holds_alternative<ClashResultGroup>(item.clash)) {
      frame.group = static_cast<Id>(out.groups.size());
      out.groups.emplace_back().item = i;
    } else if (auto result = std::get_if<ClashResult>(&item.clash)) {
      auto &entry = out.results.emplace_back();
      entry.item = i;
      entry.test = frame.test;
      entry.legacy_merge = frame.migration;
      if (parent != none) {
        ClashGroupSummary leaf;
        leaf.representative = i;
        leaf.result_count = 1;
        leaf.status = result->normalized_status(version);
        leaf.distance = result->distance;
        for (size_t axis = 0; axis < 3; ++axis)
          leaf.center[axis] =
              (result->points[0][axis] + result->points[1][axis]) * 0.5;
        if (valid_box(result->bounds))
          leaf.bounds = result->bounds;
        leaf.created = {F::common, result->created_time};
        leaf.approved = common_field(result->approved_time);
        leaf.resolved = common_field(result->resolved_time);
        if (result->approved_by)
          leaf.approved_by = {F::common, i};
        if (result->assigned_to)
          leaf.assigned_to = {F::common, i};
        if (result->resolved_by)
          leaf.resolved_by = {F::common, i};
        leaf.simulation_type = {F::common, result->simulation.type};
        leaf.simulation_name = {F::common, i};
        if (result->simulation.type)
          leaf.simulation_start = leaf.simulation_end = i;
        if (result->run_test_type)
          leaf.run_test_type = common_field(result->run_test_type);
        else if (version >= 68 && options.localized_names)
          leaf.run_test_type = common_field(clash_run_test_type(
              *result, version, *options.localized_names));
        else if (version >= 68)
          leaf.run_test_type.state = F::incomplete;
        append_issue(out.groups[parent], leaf, items, version);
      }
      continue; // results cannot own children
    } else {
      require(parent == none, "unexpected child of clash result group");
      frame.test = none;
      frame.migration = false;
    }
    stack.push_back(frame);
  }
  while (!stack.empty())
    close();

  // Native visitors run through siblings backwards on both passes. Do not
  // use a result group's ID as part of the key: pairs can span groups.
  std::unordered_map<PairKey, Id, PairHash> pairs;
  std::vector<PairChoice> choices;
  auto &rows = out.results;
  for (size_t pos = rows.size(); pos-- > 0;) {
    auto &row = rows[pos];
    if (row.test == none)
      continue;
    auto a = resolve(owner, block, row.item, 0);
    auto bside = resolve(owner, block, row.item, 1);
    if (a.composite_path == none || bside.composite_path == none)
      continue;
    const auto &result = result_at(items, row.item);
    if (result.normalized_status(version) > 4)
      continue;
    PairKey key{row.test, {a.node, a.model, a.composite_path},
                {bside.node, bside.model, bside.composite_path}, {}};
    if (key.a == key.b) {
      row.status = P::same_composite;
      continue;
    }
    if (key.b < key.a)
      std::swap(key.a, key.b);
    if (version >= 412) {
      key.type = result.test_name;
    } else if (version >= 68 && version < 301 && !result.test_name.empty()) {
      if (!options.localized_names) {
        row.status = P::missing_labels;
        continue;
      }
      if (clash_run_test_type(result, version, *options.localized_names) == 4)
        key.type = result.test_name;
    }
    auto [it, inserted] = pairs.try_emplace(key, static_cast<Id>(choices.size()));
    const Id index = it->second;
    row.representative = index; // temporary choice index until second pass
    if (inserted) {
      choices.push_back({static_cast<Id>(pos)});
      row.status = P::unique;
    } else {
      auto &winner = choices[index].winner;
      rows[winner].status = P::duplicate;
      row.status = P::duplicate;
      if (result.distance < result_at(items, rows[winner].item).distance)
        winner = static_cast<Id>(pos);
    }
  }
  for (auto &choice : choices) {
    auto &winner = rows[choice.winner];
    if (winner.status == P::duplicate)
      winner.status = P::representative;
    const auto &source = result_at(items, winner.item);
    choice.status = source.normalized_status(version);
    if (items[winner.item].view)
      choice.view = winner.item;
    if (source.approved_time || source.approved_by)
      choice.approval = winner.item;
    if (source.assigned_to && !source.assigned_to->name.empty())
      choice.assignment = winner.item;
  }
  for (size_t pos = rows.size(); pos-- > 0;) {
    const auto &row = rows[pos];
    if (row.status != P::duplicate)
      continue;
    auto &choice = choices[row.representative];
    auto &status = choice.status;
    const auto &source = result_at(items, row.item);
    // Each duplicate receives the running representative, then the merged
    // duplicate is assigned back to the representative. Operand order matters.
    const auto destination = source.normalized_status(version);
    const bool copy_approval =
        status == 3 &&
        (destination != 3 ||
         (choice.approval != none &&
          result_at(items, choice.approval).approved_time.value_or(0) >
              source.approved_time.value_or(0)));
    if (!copy_approval)
      choice.approval =
          source.approved_time || source.approved_by ? row.item : none;
    if (choice.assignment == none && source.assigned_to &&
        !source.assigned_to->name.empty())
      choice.assignment = row.item;
    if (choice.view == none || !(items[choice.view].view->parts & 1))
      choice.view = items[row.item].view ? row.item : none;
    if (destination != 4 && destination > status)
      status = destination;
  }
  for (auto &row : rows) {
    if (row.representative == none)
      continue;
    const auto &choice = choices[row.representative];
    row.representative = rows[choice.winner].item;
    row.merged_status = choice.status;
    row.approval_source = choice.approval;
    row.assignment_source = choice.assignment;
    row.viewpoint_source = choice.view;
    if (options.include_annotations && row.status == P::duplicate)
      row.annotations = choice.winner; // temporary row index for projection
  }
  if (options.include_annotations)
    detail::clash_annotations(*saved, version, out, options.max_annotations);
  return out;
}
ClashTestTiming clash_test_timing(const ClashTest &test, uint32_t version) noexcept {
  ClashTestTiming out;
  if (test.run_time && *test.run_time != 0)
    out.last_run_unix_seconds = test.run_time;
  if (test.type != 4) {
    if (version >= 94)
      out.stored_step_seconds = test.simulation_step;
    out.effective_step_seconds = out.stored_step_seconds.value_or(0.1);
  }
  return out;
}

ClashIssueDates clash_issue_dates(const ClashResult &result) noexcept {
  auto date = [](std::optional<int64_t> value) {
    return value && *value == 0 ? std::nullopt : value;
  };
  return {date(result.created_time), date(result.approved_time),
          date(result.resolved_time)};
}

std::optional<ClashEventTiming>
clash_event_timing(const ClashSimulationEvent &event) noexcept {
  const auto kind = event.kind();
  if (!kind || *kind == ClashSimulationType::none)
    return {};
  const auto clock = *kind == ClashSimulationType::timeliner
                         ? ClashClock::unix_utc
                         : ClashClock::animation_elapsed;
  return ClashEventTiming{clock, event.times[0], event.times[1],
                          event.minimum_time_offset()};
}

std::optional<ClashInstant> ClashEventTiming::minimum() const noexcept {
  if (!minimum_offset_seconds)
    return {};
  const double delta = *minimum_offset_seconds;
  if (!(delta >= 0 && delta < 0x1p63))
    return {};
  const auto whole = static_cast<int64_t>(delta);
  if (start_seconds > std::numeric_limits<int64_t>::max() - whole)
    return {};
  return ClashInstant{clock, start_seconds + whole, delta - double(whole)};
}

std::vector<ClashTimeline> clash_timelines(const ProductData &data, Id block,
                                           uint64_t max_items) {
  require(block < data.blocks.size(), "missing clash timeline block");
  const auto &b = data.blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  require(b.status == ProductStatus::decoded && saved,
          "expected decoded saved items for clash timelines");
  const auto &items = saved->items;
  require(items.size() <= max_items && items.size() < none,
          "clash timeline item limit");
  std::vector<ClashTimeline> out;
  struct Frame {
    Id item, row;
  };
  std::vector<Frame> stack;
  auto merge = [](ClashTimeRange &to, const ClashTimeRange &from) {
    if (!from.count)
      return;
    if (!to.count || from.start_seconds < to.start_seconds) {
      to.first = from.first;
      to.start_seconds = from.start_seconds;
    }
    if (!to.count || from.end_seconds > to.end_seconds) {
      to.last = from.last;
      to.end_seconds = from.end_seconds;
    }
    to.count += from.count;
  };
  auto close = [&] {
    const Id row = stack.back().row;
    stack.pop_back();
    if (row != none && !stack.empty() && stack.back().row != none) {
      const auto &child = out[row];
      auto &parent = out[stack.back().row];
      merge(parent.timeliner, child.timeliner);
      merge(parent.animator, child.animator);
      parent.no_event += child.no_event;
    }
  };
  for (Id i = 0; i < items.size(); ++i) {
    const auto &item = items[i];
    while (!stack.empty() && stack.back().item != item.parent)
      close();
    require(!stack.empty() || item.parent == none, "invalid clash timeline parent");
    const Id parent = stack.empty() ? none : stack.back().row;
    if (const auto *result = std::get_if<ClashResult>(&item.clash)) {
      require(parent != none, "orphan clash timeline result");
      auto &row = out[parent];
      const auto &e = result->simulation;
      if (const auto time = clash_event_timing(e)) {
        auto &range = time->clock == ClashClock::unix_utc ? row.timeliner
                                                          : row.animator;
        merge(range, {i, i, time->start_seconds, time->end_seconds, 1});
      } else {
        require(e.type == 0, "unknown clash timeline event");
        ++row.no_event;
      }
      continue;
    }
    const bool test = std::holds_alternative<ClashTest>(item.clash);
    if (!test && !std::holds_alternative<ClashResultGroup>(item.clash)) {
      // TestRoot, FieldRoot, StatusRoot and their saved folders.
      require(parent == none && (item.type == 4 || item.type == 53 ||
                                 item.type == 54 || item.type == 55),
              "unexpected clash timeline item");
      stack.push_back({i, none});
      continue;
    }
    require(!test || parent == none, "nested clash timeline test");
    const Id owner = test ? i : parent == none ? none : out[parent].test;
    stack.push_back({i, static_cast<Id>(out.size())});
    auto &row = out.emplace_back();
    row.item = i;
    row.test = owner;
  }
  while (!stack.empty())
    close();
  return out;
}

ClashResultComparison compare_clash_results(const ProductData &a, Id left,
                                            const ProductData &b, Id right,
                                            uint64_t max_items) {
  using Guid = std::array<uint8_t, 16>;
  using Status = ClashResultMatch::Status;
  struct Side {
    const std::vector<SavedItem> &items;
    uint32_t version;
    std::map<Guid, Id> unique;
    Guid guid(Id id) const {
      return id == none || version < 246 ? Guid{} : items[id].guid;
    }
    bool known(Id id) const {
      auto g = guid(id);
      auto it = unique.find(g);
      return it != unique.end() && it->second == id;
    }
  };
  ClashResultComparison out;
  auto index = [&](const ProductData &data, Id block,
                   std::vector<ClashResultMatch> &rows) {
    require(block < data.blocks.size() && block < data.chunks.size(),
            "missing clash comparison block");
    const auto &name = data.chunks[block].name;
    const auto &chunk = data.blocks[block];
    auto saved = std::get_if<SavedItems>(&chunk.value);
    require(std::string_view(name).substr(name.rfind('\\') + 1) ==
                    "LcOpClashElement" &&
                chunk.status == ProductStatus::decoded && saved,
            "expected decoded clash comparison block");
    const auto &items = saved->items;
    require(items.size() < none && items.size() <= max_items,
            "clash comparison item limit");
    max_items -= items.size();
    Side side{items, data.version, {}};
    std::vector<std::pair<Id, Id>> stack;
    for (Id i = 0; i < items.size(); ++i) {
      const auto &item = items[i];
      while (!stack.empty() && stack.back().first != item.parent)
        stack.pop_back();
      require(!stack.empty() || item.parent == none,
              "invalid clash comparison parent");
      Id test = stack.empty() ? none : stack.back().second;
      if (auto g = side.guid(i); g != Guid{}) {
        auto [it, fresh] = side.unique.try_emplace(g, i);
        if (!fresh)
          it->second = none;
      }
      if (std::holds_alternative<ClashResult>(item.clash)) {
        auto &row = rows.emplace_back();
        row.item = i;
        row.test = test;
        continue;
      }
      if (std::holds_alternative<ClashTest>(item.clash)) {
        require(test == none, "nested clash comparison test");
        test = i;
      }
      stack.emplace_back(i, test);
    }
    return side;
  };
  auto x = index(a, left, out.left);
  auto y = index(b, right, out.right);
  auto compare = [](const Side &s, auto &rows, const Side &other,
                    const auto &targets) {
    for (auto &row : rows) {
      auto id = s.guid(row.item);
      if (id == Guid{})
        continue;
      row.status = Status::ambiguous;
      if (!s.known(row.item))
        continue;
      auto it = other.unique.find(id);
      if (it == other.unique.end()) {
        row.status = Status::unmatched;
        continue;
      }
      Id match = it->second;
      if (match == none)
        continue;
      auto dest = std::lower_bound(
          targets.begin(), targets.end(), match,
          [](const auto &r, Id item) { return r.item < item; });
      if (dest == targets.end() || dest->item != match)
        continue; // GUID reused for another saved item type
      if ((s.guid(row.test) != Guid{} && !s.known(row.test)) ||
          (other.guid(dest->test) != Guid{} && !other.known(dest->test)))
        continue;
      row.other = match;
      row.other_test = dest->test;
      if (s.known(row.test) && other.known(dest->test))
        row.same_test = s.guid(row.test) == other.guid(dest->test);
      auto &first = s.items[row.item];
      auto &second = other.items[match];
      if (s.known(first.parent) && other.known(second.parent))
        row.same_parent = s.guid(first.parent) == other.guid(second.parent);
      const auto &v = std::get<ClashResult>(first.clash);
      const auto &w = std::get<ClashResult>(second.clash);
      row.status = row.same_test == false ? Status::test_conflict : Status::unique;
      row.same_distance = v.distance == w.distance;
      row.same_points = v.points == w.points;
      row.same_bounds = v.bounds == w.bounds;
      row.same_status =
          v.normalized_status(s.version) == w.normalized_status(other.version);
    }
  };
  compare(x, out.left, y, out.right);
  compare(y, out.right, x, out.left);
  return out;
}


struct ClashFragmentIndex::Impl {
  struct Range {
    Id start, direct_end, end, leaf = none;
  };
  struct Table {
    std::vector<Range> ranges;
    std::vector<Id> ids;
    bool unbound = false;
    Table(const Model &m, uint32_t version) {
      if (m.inline_partition || m.inline_projection)
        unbound = detail::validate_inline_instances(m) != 0;
      if (m.missing_partition() ||
          std::any_of(m.instances.begin(), m.instances.end(),
                      [](const auto &i) { return i.path == none; }))
        return;
      // A parent precedes its children, but successive sibling subtrees
      // need not occupy disjoint intervals in the original path numbering.
      ModelIndex index(m);
      ranges.resize(m.paths.size());
      ids.reserve(m.instances.size());
      struct Visit {
        Id path, next;
      };
      std::vector<Visit> stack;
      auto enter = [&](Id path) {
        auto &r = ranges[path];
        r.start = static_cast<Id>(ids.size());
        const auto direct = index.instances(path);
        ids.insert(ids.end(), direct.begin(), direct.end());
        r.direct_end = static_cast<Id>(ids.size());
        stack.push_back({path, 0});
      };
      // FindFirstFragPath uses the same geometry-leaf order as fallback.
      for (Id k = static_cast<Id>(ranges.size()); k-- > 0;) {
        auto &r = ranges[k];
        if (index.children(k).empty() && geometry_node_type(path_object(m, k).type))
          r.leaf = k;
        if (k && r.leaf != none) {
          auto &first = ranges[m.paths[k].parent].leaf;
          if (version >= 37 || first == none)
            first = r.leaf;
        }
      }
      enter(0);
      while (!stack.empty()) {
        auto &v = stack.back();
        const auto children = index.children(v.path);
        if (v.next < children.size()) {
          enter(children[v.next++]);
        } else {
          ranges[v.path].end = static_cast<Id>(ids.size());
          stack.pop_back();
        }
      }
    }
    std::span<const Id> get(Id path, bool direct = false) const {
      const auto &r = ranges.at(path);
      return std::span(ids).subspan(r.start, (direct ? r.direct_end : r.end) -
                                                r.start);
    }
  };
  ClashPathIndex paths;
  const Scene *scene;
  const Project *project;
  std::vector<const Scene *> merged;
  std::shared_mutex mutex;
  std::unordered_map<const Model *, Table> tables;
  uint64_t remaining;
  Impl(const Scene &s, uint64_t paths, uint64_t instances)
      : paths(s, paths), scene(&s), project(nullptr), remaining(instances) {}
  Impl(const Project &p, std::span<const AnimatorFbx> inputs, uint64_t paths,
       uint64_t instances)
      : paths(p, inputs, paths), scene(nullptr), project(&p),
        remaining(instances) {
    for (const auto &input : inputs)
      merged.push_back(input.merged);
  }
  const Table &table(const Model &m, uint32_t version) {
    {
      std::shared_lock lock(mutex);
      auto found = tables.find(&m);
      if (found != tables.end())
        return found->second;
    }
    std::unique_lock lock(mutex);
    auto found = tables.find(&m);
    if (found != tables.end())
      return found->second;
    const auto count = m.inline_projection
                           ? std::max(m.instances.size(),
                                      m.inline_projection->instances.size())
                           : m.instances.size();
    require(count < none && count <= remaining, "clash fragment limit");
    const auto &t = tables.try_emplace(&m, m, version).first->second;
    remaining -= count;
    return t;
  }
};

ClashFragmentIndex::ClashFragmentIndex(const Scene &s, uint64_t paths,
                                       uint64_t instances)
    : impl_(std::make_shared<Impl>(s, paths, instances)) {}
ClashFragmentIndex::ClashFragmentIndex(const Project &p, uint64_t paths,
                                       uint64_t instances)
    : ClashFragmentIndex(p, {}, paths, instances) {}
ClashFragmentIndex::ClashFragmentIndex(const Project &p,
                                       std::span<const AnimatorFbx> inputs,
                                       uint64_t paths, uint64_t instances)
    : impl_(std::make_shared<Impl>(p, inputs, paths, instances)) {}
ClashFragments ClashFragmentIndex::resolve(Id owner, Id block, Id item,
                                           size_t side) const & {
  ClashFragments out;
  auto &t = out.target;
  t = impl_->paths.resolve(owner, block, item, side);
  if (t.status != ClashPathStatus::primary &&
      t.status != ClashPathStatus::fallback)
    return out;
  const detail::SavedPathContext context{impl_->scene, impl_->project, owner};
  const auto *s = t.fbx == none ? context.target(t.node) : impl_->merged.at(t.fbx);
  const auto &m = s->models.at(t.model);
  const auto &table = impl_->table(m, s->version);
  out.unbound_inline_shapes = table.unbound;
  if (!table.ranges.empty()) {
    out.model = &m;
    out.first_path = table.ranges[t.path].leaf;
    if (out.first_path != none)
      out.first_fragments = table.get(out.first_path, true);
    out.direct = table.get(t.path, true);
    out.subtree = table.get(t.path);
    out.composite = table.get(t.composite_path);
  }
  return out;
}

namespace {
// Keep the query in the saved result owner's coordinate system. Avoid a
// round trip through metres for identical units at an exact box boundary.
LogicalBox clash_box(const Project *p, Id owner, Id node, const Model &m,
                     Id id, const NwfData *file) {
  using namespace detail;
  const auto &i = m.instances.at(id);
  auto box = reference_box(m, i);
  if (box.status != BoxStatus::available)
    return box;
  auto mat = world_matrix(m, i);
  if (file) {
    const double units = grid_unit_meters(file->linear_units);
    require(m.meters_per_unit > 0 && std::isfinite(m.meters_per_unit),
            "unknown clash source unit");
    auto placement = matrix4::identity();
    for (Id k = node;;) {
      require(k < p->nodes.size(), "clash owner outside ancestry");
      const auto &occ = p->nodes[k];
      const auto key = std::tuple{k, node, id};
      auto it = std::lower_bound(
          p->transform_overrides.begin(), p->transform_overrides.end(), key,
          [](const AppliedTransform &a, const auto &key) {
            return std::tuple{a.owner, a.node, a.instance} < key;
          });
      if (it != p->transform_overrides.end() &&
          std::tuple{it->owner, it->node, it->instance} == key)
        placement = matrix4::multiply(it->matrix, placement);
      if (k == owner)
        break; // exclude the owner's placement in any enclosing NWF
      require(occ.parent < k && occ.placement_supported, "unplaced clash path");
      placement = matrix4::multiply(occ.to_parent, placement);
      k = occ.parent;
    }
    for (unsigned r = 0; r < 3; ++r) {
      for (unsigned c = 0; c < 3; ++c)
        placement[4 * c + r] *= m.meters_per_unit / units;
      placement[12 + r] /= units;
    }
    mat = matrix4::multiply(placement, mat);
  }
  return transform_box(box, mat);
}
} // namespace

ClashForceCandidate ClashFragmentIndex::force_candidate(
    Id owner, Id block, Id item, size_t side) const {
  using S = ClashForceCandidate::Status;
  const auto row = resolve(owner, block, item, side);
  ClashForceCandidate out;
  out.target = row.target;
  const auto &t = row.target;
  if (!row.model || t.fbx != none || row.unbound_inline_shapes)
    return out;
  const auto &m = *row.model;
  out.path = row.first_path;
  if (out.path == none) {
    out.status = S::no_geometry;
    return out;
  }
  const auto ids = row.first_fragments;
  if (ids.empty()) {
    out.status = S::empty_path;
    return out;
  }
  const detail::SavedPathContext context{impl_->scene, impl_->project, owner};
  const auto *source = impl_->project ? &context.source(owner) : nullptr;
  const auto &products = source ? *source->products : *impl_->scene->products;
  const auto &saved = std::get<SavedItems>(products.blocks.at(block).value);
  const auto &point = std::get<ClashResult>(saved.items.at(item).clash).points[side];
  for (double x : point)
    if (!std::isfinite(x)) {
      out.status = S::invalid_point;
      return out;
    }
  Id best = none;
  double distance = 0;
  const bool reverse = m.inline_projection && m.fragment_version < 28;
  const bool uncertain = reverse && m.fragment_version < 5 && ids.size() > 1;
  for (size_t j = 0; j < ids.size(); ++j) {
    const Id id = ids[reverse ? ids.size() - 1 - j : j];
    LogicalBox box;
    try {
      box = clash_box(impl_->project, owner, t.node, m, id,
                      source ? source->nwf.get() : nullptr);
    } catch (const Error &) {
      box.status = LogicalBoxStatus::unavailable;
    }
    if (box.status == LogicalBoxStatus::unavailable) {
      out.status = S::unavailable_box;
      return out;
    }
    if (box.status == LogicalBoxStatus::empty)
      continue;
    const auto &b = box.bounds;
    double d = 0;
    bool inside = true;
    for (unsigned k = 0; k < 3; ++k) {
      inside &= b[k] <= point[k] && point[k] <= b[k + 3];
      const double delta = (b[k] + b[k + 3]) * .5 - point[k];
      d += delta * delta;
    }
    if (!inside)
      continue;
    if (!std::isfinite(d)) {
      out.status = S::unavailable_box;
      return out;
    }
    ++out.containing;
    if (best == none || d < distance) {
      best = id;
      distance = d;
      out.tied = false;
    } else if (d == distance)
      out.tied = true;
  }
  if (best == none) {
    best = detail::first_fragment(m, ids);
    out.status = S::first_fragment;
  } else {
    out.status = S::containing_box;
    out.squared_distance = distance;
  }
  if (best == none || (uncertain && out.tied)) {
    out.status = S::uncertain_order;
    return out;
  }
  out.instance = best;
  out.saved_force_render = fragment_display(m, m.instances[best]).force_render;
  return out;
}
} // namespace nwd
