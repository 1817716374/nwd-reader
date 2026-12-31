#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Explicit conversion target. An archive version does not select a provider
// registry. Only the legacy external links table uses these aliases.
enum class TimeLinerProviderProfile : uint8_t { freedom_2013, manage_2026 };
enum class TimeLinerFieldRole : uint8_t {
  task_type, synchronization_id, planned_start, planned_end, actual_start,
  actual_end, material_cost, labor_cost, equipment_cost, subcontractor_cost, user
};
enum class TimeLinerFieldStatus : uint8_t {
  absent, undefined, no_catalog, missing, ambiguous, resolved
};
struct TimeLinerFieldLink {
  TimeLinerFieldRole role = TimeLinerFieldRole::task_type;
  // Index in field_mappings or, for role user, in user_fields.
  Id slot = none, available = none;
  TimeLinerFieldStatus status = TimeLinerFieldStatus::absent;
  bool name_differs = false; // only for a unique ID match in available_fields
};
struct TimeLinerSourceInfo {
  std::string provider_id, provider_name;
  std::optional<double> provider_version;
  bool migrated_project = false, mapped_alias = false;
  // Ten standard roles (including absent slots), followed by user mappings.
  std::vector<TimeLinerFieldLink> fields;
};
TimeLinerSourceInfo timeliner_source_info(const ProductData &, Id block, Id item,
                                         TimeLinerProviderProfile,
                                         uint64_t max_fields = 20000000);

struct TimeLinerSourceNode {
  Id item = none; // SavedItems.items index. Generated roots have no saved item.
  // All four links below index TimeLinerSourceTree.nodes.
  Id parent = none, first_child = none, next_sibling = none, source_root = none;
  LegacyTimeLinerLinkStatus stored_parent = LegacyTimeLinerLinkStatus::absent;
  // Original source before cleanup. Legacy slots are explicit. Modern names
  // yield only block-local candidates, even for a unique match.
  LegacyTimeLinerLink source;
  bool linked = false; // legacy source assigned before cleanup
  bool name_candidate = false, duplicate_root = false, unlinked_root = false;
  bool clears_sync = false, clears_name = false, clears_source = false;
};
struct TimeLinerSourceTree {
  Id first_root = none;
  std::vector<TimeLinerSourceNode> nodes;
};
// Non-mutating projection. Saved tasks precede generated roots in the array.
// Follow first_root/first_child/next_sibling for the projected tree order.
// max_items limits both the input table and the resulting node count.
TimeLinerSourceTree timeliner_source_tree(const ProductData &, Id task_block,
                                          uint64_t max_items = 20000000);
} // namespace nwd
