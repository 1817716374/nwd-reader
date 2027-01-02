#pragma once
#include <nwd/reader.hpp>

namespace nwd {
enum class LegacyTaskLayout { with_planned, without_planned };
// Only for a partial LcTlTasksElement with two complete interpretations.
// The indices returned refer to the selected interpretation's row order.
std::vector<LegacyTimeLinerTaskLinks>
legacy_timeliner_candidate_links(const ProductData &, Id task_block,
                                 LegacyTaskLayout, uint64_t max_tasks = 20000000);

// Aggregate dates only across strict parent links within that interpretation.
std::vector<TimeLinerTaskSummary>
legacy_timeliner_candidate_summaries(const ProductData &, Id task_block,
                                     LegacyTaskLayout,
                                     uint64_t max_tasks = 20000000);

struct LegacyTaskOutlineRow {
  // Generated for pre-84 tables. Neither ID was stored in the file.
  Id id = none, parent = none, depth = none;
  // Zero when no outline was written. A negative level stops assignment
  // for this and all subsequent rows. Inspect id before using parent.
  int32_t level = 0;
  bool stored = false;
  bool regular() const noexcept {
    return id != none && level >= 0 && depth == static_cast<Id>(level);
  }
};
// Loader projection of a complete pre-84 table, including skipped levels.
// Strict saved hierarchy checks in legacy_timeliner_links stay independent.
std::vector<LegacyTaskOutlineRow>
legacy_timeliner_outline(const SavedItems &, uint64_t max_tasks = 20000000);

// Compare the saved legacy word with the two unadjusted actual endpoints.
// A value of -1 also occurs in uninitialized rows. It can be a real delta.
struct LegacyTaskTiming {
  int64_t saved_seconds = 0;
  std::optional<int64_t> endpoint_difference; // empty on signed overflow
  bool both_present = false, matches_word = false;
  bool narrow = false; // signed 32-bit seconds before wire version 90
  // Require a full-width match. A matching low word alone is insufficient.
  std::optional<int64_t> duration_seconds() const noexcept {
    if (both_present && matches_word && endpoint_difference &&
        *endpoint_difference == saved_seconds && saved_seconds >= 0)
      return endpoint_difference;
    return {};
  }
};
LegacyTaskTiming legacy_timeliner_timing(const SavedItems &, Id item,
                                        uint32_t wire_version);

// Names are compared within one direct-child list. Preserve the first slot
// on duplicates, as well as the fact that the label was not unique.
struct TimeLinerDefinitionSlot {
  Id slot = none, item = none;
  bool duplicate = false;
};
struct LegacyTaskProjection {
  Id item = none; // modern SavedItems.items index
  int32_t id = -1, parent_id = -1, level = 0; // generated before serialization
  TimeLinerDefinitionSlot task_type, data_source;
  // Zero for disabled, missing or non-positive endpoints. Values below
  // include signed narrowing for the specified destination wire version.
  std::array<int64_t, 2> actual{};
  std::optional<std::array<int64_t, 2>> planned;
  int64_t seconds = 0; // end minus start, computed before date narrowing
  bool dates_narrowed = false, seconds_narrowed = false;
  // A source root writes LcTlLinkRoot for name and sync ID. Its display
  // field, like every other row's, comes from the original sync ID.
  bool source_root = false, flag = false;
  // True for an ordinary row that would be read back as a root marker.
  bool marker_collision = false;
  bool implicit_selection = false, find_selection = false;
  // Before 81, only a single selection-set name survives a find locator.
  std::optional<std::string> selection_set;
};
struct LegacyTimeLinerProjection {
  Id type_folder = none, source_folder = none, task_folder = none;
  std::vector<LegacyTaskProjection> tasks; // preorder, ID starts at one
  // Indexed by direct-child slot of source_folder. The conversion writes
  // the same time into both legacy fields for each source.
  struct Source {
    Id item = none;
    int64_t sync_time = 0;
    bool narrowed = false;
  };
  std::vector<Source> sources;
};
// Project the modern task and source folders to legacy module 8 fields.
// The wire version selects widths and presence, not the input version.
// Requires complete, ordered folders. Does not modify or serialize a file.
LegacyTimeLinerProjection timeliner_legacy_projection(
    const ProductData &, Id block, uint32_t target_wire_version,
    uint64_t max_items = 20000000, uint64_t max_locator_parts = 20000000);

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
  bool show_tasks_in_interval = false; // absent in older streams
};
TimeLinerPlayback timeliner_playback(const ProductData &, Id task_block,
                                     TimeLinerPlaybackOptions = {});

// Event projection is opt-in. All IDs belong to this report or its ProductData.
enum class TimeLinerStateSlot : uint8_t {
  start, end, underrun, overrun, simulation_start, model_default
};
struct TimeLinerPaletteEntry {
  LegacyTimeLinerLink source; // raw definition, including duplicate names
  TimeLinerAppearance value;
  Id first = none; // first raw name match, if known
  bool duplicate_name = false;
  std::array<double, 3> emissive() const noexcept {
    return {value.color[0] * 0.25, value.color[1] * 0.25, value.color[2] * 0.25};
  }
};
struct TimeLinerEventState {
  TimeLinerStateSlot requested{}, effective{};
  // Unset for missing definitions and unknown legacy encodings.
  std::optional<uint32_t> mode;
  LegacyTimeLinerLink appearance;
  bool default_type = false; // no task type assigned or found
  // One-based palette slot, zero clears the override. Unset means no
  // assignment or insufficient information. Check mode and appearance.
  std::optional<Id> viewer_index;
  std::optional<bool> hide_render() const noexcept {
    if (mode == 2)
      return true;
    if (mode == 1 || mode == 3)
      return false;
    return {};
  }
};
enum class TimeLinerSelectionKind : uint8_t {
  absent, implicit, find, legacy_name
};
enum class TimeLinerSelectionForm : uint8_t {
  absent, explicit_paths, search, zones, locator, nw3, legacy_cache
};
struct TimeLinerEventTask {
  // Modern links index SavedItems.items. Legacy links index definition arrays.
  LegacyTimeLinerLink task_type;
  TimeLinerSelectionKind selection{};
  bool active = false, duplicate_type = false;
  TimeLinerSelectionForm form{};
  Id locator = none; // report.selections, also used for search scopes
  // Exclusion from the model default is computed before date clipping.
  // Missing if the task's simulation-start state could not be read.
  std::optional<bool> initial_selection;
};
enum class TimeLinerBindingStatus : uint8_t {
  unresolved, unsupported_target, missing_scene, unknown_behavior,
  missing_duration, invalid_time, animation, script
};
struct TimeLinerEventBinding {
  Id window = none; // playback.windows
  SavedReferenceRole role{}; // serialized path slot, independent of target type
  SavedItemPathResult target;
  TimeLinerBindingStatus status{};
  Id scene = none; // item in target.block
  std::optional<double> duration; // source seconds before any scale adjustment
  std::optional<double> offset_seconds; // animation start before clipping
};
enum class TimeLinerActionStatus : uint8_t {
  event, pause, no_event, missing_target, invalid_time, unavailable
};
struct TimeLinerEventAction {
  Id binding = none, slot = none, object = none; // script action slot and graph ID
  TimeLinerActionStatus status = TimeLinerActionStatus::unavailable;
  SavedItemPathResult target; // secondary play, stop or viewpoint path
  std::optional<double> offset_seconds; // before applying a pause
};
enum class TimeLinerEventKind : uint8_t {
  start, end, extra_start, extra_end, initial, animator
};
struct TimeLinerEvent {
  TimeLinerEventKind kind{};
  Id node = none; // none for the model default, otherwise playback.source.tree
  double offset_seconds = 0;
  Id milestone = none, binding = none, action = none;
  // Initial and task date events only. A task initial is selection-dependent.
  std::optional<TimeLinerEventState> state;
};
struct TimeLinerEventOptions {
  TimeLinerPlaybackOptions playback;
  SavedItemPathSemantics paths = SavedItemPathSemantics::require_context;
  // Combined budget for events, bindings, actions, palette rows and locator parts.
  uint64_t max_records = 20000000;
};
struct TimeLinerEventReport {
  TimeLinerPlayback playback;
  LegacyTimeLinerLink model_default;
  std::vector<TimeLinerEventTask> tasks; // one per projected node
  std::vector<TimeLinerEventBinding> bindings;
  std::vector<TimeLinerEventAction> actions;
  std::vector<TimeLinerEvent> events;
  uint64_t outside_range = 0; // animator events outside the closed range
  bool initial_only_range = false; // no dated tasks, selection defaults present
  std::vector<TimeLinerPaletteEntry> palette;
  std::vector<SelectionLocatorResult> selections; // shared within the task block
};
TimeLinerEventReport timeliner_events(const ProductData &, Id task_block,
                                      TimeLinerEventOptions = {});

// Explicit layout is required for every query on an ambiguous block.
// All item indices refer only to the selected table. No model binding.
TimeLinerSourceReport legacy_timeliner_candidate_report(
    const ProductData &, Id task_block, LegacyTaskLayout,
    uint64_t max_items = 20000000);
TimeLinerPlayback legacy_timeliner_candidate_playback(
    const ProductData &, Id task_block, LegacyTaskLayout,
    TimeLinerPlaybackOptions = {});
TimeLinerEventReport legacy_timeliner_candidate_events(
    const ProductData &, Id task_block, LegacyTaskLayout,
    TimeLinerEventOptions = {});
} // namespace nwd
