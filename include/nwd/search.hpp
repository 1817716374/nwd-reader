#pragma once
#include <nwd/selection.hpp>
namespace nwd {
// Serialized-scene state, not a live application State or rendered visibility.
enum class NodeOverrideStatus {
  resolved,
  no_state,
  unavailable,
  ambiguous,
  unverified_node_scope,
  unverified_inline_copy
};
struct NodeOverrideResult {
  NodeOverrideStatus status = NodeOverrideStatus::unavailable;
  uint8_t flags = 0;
  Id block = none;
  const Model *model = nullptr;
  Id path = none;
  Id saved_item = none, record = none; // selected snapshot provenance
};
std::optional<uint8_t> node_original_overrides(const Object &,
                                               uint32_t version);
class NodeOverrideIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  // Scene and its models must outlive this read-only index without mutation.
  // It interprets the saved state. Node-scope/inline-copy lifecycle and NWF
  // project overlays remain explicit unresolved statuses.
  // max_records covers current records and the shared lazy snapshot cache
  // (one unit per compiled copy plus its source pairs). resolve never locks.
  explicit NodeOverrideIndex(const Scene &, uint64_t max_records = 10000000);
  NodeOverrideIndex(Scene &&, uint64_t = 10000000) = delete;
  NodeOverrideResult resolve(Id model, Id path) const;
  // Returns a separate saved-state view after applying the chosen view's
  // ShadOverrides copies in source order. Does not select a camera or mutate
  // Scene. Other element records are preserved in the source, not executed.
  // Compiled copies are shared by exact (block, object) identity. Source data
  // must remain immutable; the thread-safe cache is shared by derived views.
  NodeOverrideIndex with_saved_overrides(Id block, Id item,
                                         uint64_t max_records = 10000000) const;
};
// The normal selection-tree icon, before runtime state overlays.
enum class NodeIcon : uint8_t {
  other,
  partition,
  layer,
  collection,
  group,
  composite,
  insert,
  single_geometry_insert,
  geometry
};
std::optional<NodeIcon> node_icon(const Model &, Id path,
                                  uint32_t source_version);
std::string_view node_icon_key(NodeIcon);
enum class NodeMatch {
  match,
  no_match,
  name_context,
  property_context,
  text_context,
  numeric_context,
  unsupported_condition,
  unsupported_value
};
struct NodeMatchResult {
  NodeMatch status = NodeMatch::no_match;
  Id condition = none;
  std::optional<PropertyReference> source;
  // Same as source->schema_ordinal when the match identifies a schema leaf.
  Id schema_ordinal = none;
};
enum class NodeNameProfile { require_context, legacy_2017, modern_2026 };
struct NodeNameView {
  std::optional<std::string_view> display, internal;
  // Runtime Name flags, not Object.flags or inferred string-presence bits.
  std::optional<uint32_t> flags;
};
struct NodeFilePartitionView {
  // Identity of this path in the application's file list, not merely type32.
  bool is_file_partition = false;
  // A known null filename is distinct from missing loading context.
  bool filename_known = false;
  std::optional<std::string_view> filename;
  // Effective units after loading/placement, not necessarily serialized units.
  std::optional<uint32_t> linear_units;
};
struct NodeSearchOptions {
  // Opt-in view of serialized direct attributes, not a claim that plugins
  // cannot inject or replace application properties.
  bool serialized_properties = false;
  // Restrict the serialized view to ordinary property vectors (84/86)
  // and schema instances (184). Excludes plugin and generated categories.
  bool stored_fields_only = false;
  NodeNameProfile name_profile = NodeNameProfile::require_context;
  // Includes standard property keys and optional LcOaNodeIcon:0 through
  // LcOaNodeIcon:8 labels. No locale is inferred from a saved predicate.
  std::vector<std::pair<std::string, std::string>> standard_display_names;
  // Optional runtime resource/alias normalization. Returned string views must
  // outlive this query. nullopt means unresolved context, not a null name.
  // Raw source names are used when absent; no runtime flags are then invented.
  // Also resolves tag-8 value labels for SearchValueProfile::modern_2026,
  // including the saved target. Null references bypass resource resolution.
  std::function<std::optional<NodeNameView>(NodeNameView)> resolve_name;
  // Effective visibility of internal Item fields (class internal name and
  // creator): constructor flag OR WhichProps bit1. Unknown by default.
  std::optional<bool> include_internal_item;
  // Source Scene.version, not the application/name comparison profile.
  std::optional<uint32_t> source_version;
  // Pure, thread-safe context for this exact path occurrence. nullopt means
  // unknown identity. Views need only survive the current match call.
  std::function<std::optional<NodeFilePartitionView>(const Model &, Id)>
      file_partition;
  // UnitFormatToStr uses localized display names. Explicit null text still
  // creates a string property; missing entries require name context.
  std::vector<std::pair<uint32_t, std::optional<std::string>>>
      linear_unit_display_names;
  // Native path trimming calls the runtime's iswspace. Without a predicate,
  // only ASCII classifications are known; an examined non-ASCII boundary
  // returns text_context. Supply a pure, thread-safe predicate for the locale.
  std::function<std::optional<bool>(char16_t)> path_space;
  SearchValueOptions values;
  uint64_t max_conditions = 100000;
  uint64_t max_parent_steps = 1000000;
  // Borrowed from the same source file as the model, valid for this query.
  std::optional<std::span<const SchemaDefinition>> schemas;
  // Value formatting is independent of the name comparison profile.
  // Without a profile, only unambiguous scalar results are used.
  std::optional<MetadataRegistry> scalar_profile;
  // Optional resource table used before resolve_name. Explicit standard and
  // unit labels take precedence. Missing keys do not imply runtime flags.
  std::optional<NameResources> resources;
};
struct NodePathText {
  NodeMatch status = NodeMatch::match;
  std::string_view text;
};
// Borrowed filename after the 2017/2026 RemovePathname rules. No file access.
NodePathText node_source_basename(std::string_view, const NodeSearchOptions &);
class NodeQuery {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  // The source graph and any borrowed metadata must outlive this query.
  NodeQuery(const ObjectGraph &conditions, std::span<const SearchCondition>,
            NodeSearchOptions = {});
  NodeQuery(ObjectGraph &&, std::span<const SearchCondition>,
            NodeSearchOptions = {}) = delete;
  bool uses_guid() const noexcept;
  bool uses_overrides() const noexcept;
  // Optional result must be from NodeGuidIndex for this exact model/path.
  // Lookup once and reuse across conditions. Missing stores remain unknown.
  // overrides likewise belongs to this exact Model/path. Omitting it leaves
  // State presence unknown; no_state explicitly models an absent State.
  NodeMatchResult match(const Model &, Id path,
                        std::optional<NodeGuidResult> guid = {},
                        std::optional<NodeOverrideResult> overrides = {}) const;
};

// Opt-in search over source-model paths. Project placements remain distinct.
// Diagnostic samples keep the first uncertain occurrence for each reason.
struct SelectionSearchDiagnostic {
  SavedItemLocation source;
  Id node = none, model = none, path = none;
  NodeMatchResult result;
  uint64_t count = 0;
};
// Evaluate the serialized cuboid against stored triangle/line strips and
// points. Choose a frame explicitly. Project meters use project_world_matrix,
// including placement. Source units use world_matrix on the owning NWD/NWC.
enum class ZoneSpace { disabled, source_model, project_meters };
struct ZoneEvaluation {
  SavedItemLocation source;
  ZoneSelectionResult selection; // one slot for every saved zone path
  uint64_t paths = 0, unknown = 0, fragments = 0;
};
struct SelectionSearchOptions {
  NodeSearchOptions query; // schemas and source_version come from each Scene
  // Opt into property-tree scopes. Model indexes share the entry and byte
  // limits across the search. Repeated placements reuse their source index.
  // Cross-model collisions prevent evaluation of the affected scope.
  std::optional<PropertyIndexOptions> property_tree;
  SelectionMemberLimits limits;
  uint64_t max_override_records = 10000000;
  uint32_t max_depth = 64;       // nested selection locators
  bool source_overrides = false; // source scene only, excludes project overlays
  // Optional per-occurrence context. Called once per target before compilation.
  std::function<void(NodeSearchOptions &, const Scene &, Id node, Id model)>
      configure;
  ZoneSpace zone_space = ZoneSpace::disabled;
  // Prefer saved project state for Item Hidden/Required by occurrence.
  // With a standalone Scene, this requests source state. In a Project,
  // source_overrides can still request a separate source visibility trace.
  bool project_overrides = false;
  // Optional for project searches. Pass the same inputs as animator_targets
  // or timeliner_targets, or supply them only through those functions.
  std::span<const AnimatorFbx> fbxs{};
};
struct PropertyScopeDiagnostic {
  SavedItemLocation source;
  Id part = none, node = none, model = none;
  PropertyLocatorStatus status = PropertyLocatorStatus::missing;
  // A local miss can coexist with a resolved scope on another source.
  PropertyLocatorStatus combined = PropertyLocatorStatus::missing;
  // Counts in one placement and across all placements for counted values.
  std::optional<uint64_t> occurrences, combined_occurrences;
};
struct SelectionSearchStats {
  std::vector<PropertyScopeDiagnostic> property_scopes;
  uint64_t evaluated = 0, uncertain = 0, pruned = 0, dependent = 0;
  std::vector<SelectionSearchDiagnostic> diagnostics;
  std::vector<SavedItemLocation> empty_searches; // no conditions after loading
  std::vector<ZoneEvaluation> zones;
};
struct SelectionSearchResult {
  SelectionMembership membership;
  SelectionSearchStats stats;
};
struct TimeLinerSearchResult {
  TimeLinerMembership membership;
  SelectionSearchStats stats;
};
// Evaluate saved searches and retain explicit members. The ordinary
// selection_members / timeliner_members interfaces never execute searches.
// A search_hit has no serialized link. Its slot is the hit ordinal in that
// search. Inspect group issues even if some paths were resolved.
SelectionSearchResult search_members(const Scene &, Id block, Id item,
                                     const SelectionSearchOptions & = {});
SelectionSearchResult search_members(const Project &, Id owner, Id block,
                                     Id item,
                                     const SelectionSearchOptions & = {});
TimeLinerSearchResult
search_timeliner_members(const Scene &, Id task_block,
                         const SelectionSearchOptions & = {},
                         TimeLinerEventOptions = {});
TimeLinerSearchResult
search_timeliner_members(const Project &, Id owner, Id task_block,
                         const SelectionSearchOptions & = {},
                         TimeLinerEventOptions = {});
// One row per serialized use. Two sides, repeated script slots, or distinct
// placements never lose their identities. Groups can share a resolved locator
// or a script object. IDs refer to the supplied block, except for member.source
// which identifies the contributing selection when a locator is expanded.
enum class SelectionUseKind {
  clash_side,
  validation,
  animation_track,
  script_condition,
  script_action
};
struct SelectionUse {
  SelectionUseKind kind{};
  Id item = none, slot = none, group = none;
  Id object = none;           // script event or action
  Id selection_object = none; // owner of selection, e.g. sphere via hotspot
  bool loaded = true;         // includes ancestor child-list replacement
};
struct BlockSearchResult {
  std::vector<SelectionUse> uses;
  std::vector<SelectionMembership> groups;
  SelectionSearchStats stats;
};
// Enumerate clash tests (except custom tests), validation items, Animator
// selection tracks and selection-bearing Scripter events/actions. Other item
// types are skipped. Requires a decoded SavedItems block. No script execution.
BlockSearchResult search_block_members(const Scene &, Id block,
                                       const SelectionSearchOptions & = {});
BlockSearchResult search_block_members(const Project &, Id owner, Id block,
                                       const SelectionSearchOptions & = {});
} // namespace nwd
