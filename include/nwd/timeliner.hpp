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

enum class TimeLinerAnimationBehavior : uint32_t { scale, start, end };
enum class TimeLinerCsvColumnStatus : uint8_t {
  undefined, invalid_index, no_catalog, out_of_range, resolved
};
struct TimeLinerCsvColumn {
  // fields[label_slot] and fields[id_slot] in the raw TimeLinerCsv record.
  Id label_slot = none, id_slot = none;
  TimeLinerCsvColumnStatus status = TimeLinerCsvColumnStatus::undefined;
  // The stored position can be known even if the catalog is unavailable.
  Id position = none, available = none;
  bool label_differs = false, id_differs = false;
};
struct TimeLinerCsvMapping {
  TimeLinerCsvColumn task_name, display_id;
};
// Interpret CSV positions against the saved catalog. No external file I/O.
std::optional<TimeLinerCsvMapping>
timeliner_csv_mapping(const TimeLinerDataSource &);

struct TimeLinerUserColumn {
  Id row = none; // TimeLinerGui.columns, first record with this user index
  bool duplicate = false;
};
struct TimeLinerUserColumns {
  LegacyTimeLinerLinkStatus status = LegacyTimeLinerLinkStatus::missing;
  Id block = none;
  // User1..User10 also index task.user_data and source.user_fields when present.
  std::array<TimeLinerUserColumn, 10> slots{};
  Id unknown_rows = 0;
};
struct TimeLinerNodeSummary {
  TimeLinerSchedule schedule;
  TimeLinerCosts costs;
  // Absent on generated nodes and older layouts. Unknown codes stay raw.
  std::optional<uint32_t> animation_code;
  std::optional<TimeLinerAnimationBehavior> animation_behavior() const noexcept {
    if (!animation_code || *animation_code > 2)
      return {};
    return static_cast<TimeLinerAnimationBehavior>(*animation_code);
  }
};
struct TimeLinerSourceReport {
  TimeLinerSourceTree tree;
  // One result for every tree.nodes index, including generated roots.
  std::vector<TimeLinerNodeSummary> summaries;
  TimeLinerUserColumns user_columns;
};
// Aggregate after source grouping. The original saved hierarchy is unchanged.
TimeLinerSourceReport timeliner_source_report(const ProductData &, Id task_block,
                                              uint64_t max_items = 20000000);

enum class TimeLinerPlaybackMode : uint8_t {
  detailed, simple_comparison, clash
};
enum class TimeLinerMilestoneKind : uint8_t {
  start, end, extra_start, extra_end
};
enum class TimeLinerEndpoint : uint8_t {
  actual_start, actual_end, planned_start, planned_end
};
struct TimeLinerMilestone {
  Id node = none; // source.tree.nodes index, including generated roots
  TimeLinerMilestoneKind kind{};
  TimeLinerEndpoint endpoint{};
  int64_t time = 0; // original Unix second, before any date override
  int64_t offset_seconds = 0; // from playback start, after clipping
};
struct TimeLinerAnimationWindow {
  Id node = none;
  // Non-null second path components flag candidates. Resolve separately.
  bool planned = false, animation = false, script = false;
  // Signed seconds relative to the simulation origin, before clipping.
  int64_t start_offset = 0, end_offset = 0;
};
enum class TimeLinerPlaybackStatus : uint8_t {
  ready, settings_unavailable, unknown_view, no_dated_tasks,
  inverted_dates, span_overflow
};
struct TimeLinerPlaybackOptions {
  TimeLinerPlaybackMode mode = TimeLinerPlaybackMode::detailed;
  uint64_t max_items = 20000000, max_milestones = 20000000;
};
struct TimeLinerPlayback {
  TimeLinerSourceReport source;
  LegacyTimeLinerLink settings, clock; // block links in the task namespace
  TimeLinerPlaybackStatus status = TimeLinerPlaybackStatus::settings_unavailable;
  std::optional<TimeLinerView> view; // effective view, including mode selection
  bool date_override = false;
  std::optional<int64_t> start, end, span_seconds, step_seconds;
  std::optional<int64_t> saved_time, current_time;
  // Inactive nodes include descendants of disabled tasks.
  Id inactive_nodes = 0, undated_nodes = 0, omitted_after_end = 0;
  Id window_overflows = 0;
  // Task date events only. Equal offsets preserve tree and emission order.
  std::vector<TimeLinerMilestone> milestones;
  // Inputs to the animation and script links, not evaluated keyframes.
  std::vector<TimeLinerAnimationWindow> windows;
};
TimeLinerPlayback timeliner_playback(const ProductData &, Id task_block,
                                     TimeLinerPlaybackOptions = {});
} // namespace nwd
