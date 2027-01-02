#pragma once
#include <nwd/timeliner.hpp>

namespace nwd {
// Serialized contributions are retained even when a parent covers a child.
// Node IDs belong to Project.nodes, or are none for a standalone Scene.
enum class SelectionMemberStatus : uint8_t {
  unresolved,
  empty,
  project_root,
  resolved,
  native_cloud,
  native_rfa,
  converted_fbx
};
enum class SelectionMemberKind : uint8_t {
  path,
  nw3_path,
  nw3_node,
  search_hit,
  zone_hit,
  property_hit
};
struct SelectionMember {
  SavedItemLocation source; // contributing saved item
  Id target = none; // original locator target slot, none for direct paths
  Id slot = none,
     link = none; // slot within kind and binding_id(), derived for inline paths
  SelectionMemberKind kind{};
  SelectionMemberStatus status{};
  Id node = none, model = none, path = none;
  Reference object; // path_reference in the target model, including path zero
  Id covered_by = none; // earlier duplicate or outermost ancestor in members
  Id binding =
      none; // Project.saved_path_bindings, including unresolved NWF slots
  NativeCloudTarget cloud{}; // only for status native_cloud
  Id rfa_target = none;      // Project::rfa_targets for status native_rfa
  // converted_fbx only. model/path/object refer to the merged scene.
  Id fbx = none; // index in the supplied AnimatorFbx inputs
};
enum class SelectionIssueKind : uint8_t {
  locator,
  unavailable,
  search,
  zones,
  cache,
  unsupported_item,
  unbound_path,
  search_scope,
  search_context,
  search_cycle
};
struct SelectionIssue {
  SelectionIssueKind kind{};
  SavedItemLocation source;
  Id target = none; // locator target slot, when applicable
  Id member = none; // index in members for unbound_path
  SelectionTargetStatus locator_status = SelectionTargetStatus::missing;
};
struct SelectionMembership {
  // True for the symbolic "/" scope. No traversal of all model objects.
  bool select_all = false;
  std::vector<SelectionMember> members;
  std::vector<SelectionIssue> issues;
  bool complete() const noexcept { return issues.empty(); }
};
struct SelectionMemberLimits {
  // Combined across all groups, including folder visits and ancestor walks.
  uint64_t max_work = 50000000, max_records = 20000000;
};
// Supply a type-5 selection set, a type-4 folder or none for the tree root.
// Scene and Project readers need products enabled.
SelectionMembership selection_members(const Scene &, Id block, Id item,
                                      SelectionMemberLimits = {});
SelectionMembership selection_members(const Project &, Id owner, Id block,
                                      Id item, SelectionMemberLimits = {});
struct AnimatorFbx;
SelectionMembership selection_members(const Project &, Id owner, Id block,
                                      Id item, SelectionMemberLimits,
                                      std::span<const AnimatorFbx>);
struct TimeLinerMembership {
  TimeLinerEventReport timeline;
  // Pre-36 task descriptors use the derived legacy_selection_map.
  // Parallel to timeline.tasks. Absent selections use none. Repeated locator
  // expressions share a group. Search scopes are not final membership.
  std::vector<Id> task_groups;
  std::vector<SelectionMembership> groups;
};
TimeLinerMembership timeliner_members(const Scene &, Id task_block,
                                      TimeLinerEventOptions = {},
                                      SelectionMemberLimits = {});
TimeLinerMembership timeliner_members(const Project &, Id owner, Id task_block,
                                      TimeLinerEventOptions = {},
                                      SelectionMemberLimits = {});
} // namespace nwd
