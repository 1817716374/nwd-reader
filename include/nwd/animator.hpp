#pragma once
#include <nwd/rfa_conversion.hpp>
#include <nwd/cloud_conversion.hpp>
#include <nwd/search.hpp>
#include <nwd/fbx.hpp>
#include <nwd/timeliner.hpp>

namespace nwd {
// Supply a previously computed conversion (also available on material and
// triangle maps) with the exact same project and unchanged merged scene.
// At most one conversion per direct family occurrence.
struct AnimatorFamily {
  const Scene *merged = nullptr;
  const RfaConversion *conversion = nullptr;
};
// One conversion per direct point-cloud occurrence. Keep both projects
// unchanged. The resulting map stores input indices and fragment IDs only.
struct AnimatorCloud {
  const Project *merged = nullptr;
  const CloudConversion *conversion = nullptr;
};
// One static conversion per direct FBX reference. Used for file-wide
// selections and scope only. Keep the original inputs unchanged.
struct AnimatorFbx {
  const Scene *merged = nullptr;
  const FbxConversion *conversion = nullptr;
};
struct AnimatorTrack {
  Id item = none, use = none; // SavedItems and BlockSearchResult::uses
  // Direct type-40 children in file order, even in superseded lists.
  std::vector<Id> frames;
};
struct AnimatorTarget {
  // For a symbolic "/" the member is none. Node is none in standalone scenes.
  Id member = none, node = none, model = none, path = none;
  // Model::instances IDs in AnimatorMap::instances, shared across references.
  // Inline paths list bound shapes in definition order, once per definition.
  // Use InlineFragmentIndex::order for the runtime order on a direct path.
  Id first = 0, count = 0;
  // When present, model/path/instances belong to this input's merged scene.
  Id family = none, conversion_group = none;
  Id cloud = none, cloud_fragment = none; // AnimatorCloud and conversion row
  Id fbx = none, fbx_group = none; // AnimatorFbx and FbxConversion::groups
};
struct AnimatorGap {
  enum class Reason {
    scope,
    unbound,
    native_cloud,
    missing_conversion,
    unverified_path,
    unverified_group,
    unavailable_model,
    incomplete_cloud,
    unbound_inline_shapes // known instances are still returned
  };
  Reason reason{};
  Id member = none, node = none, conversion_group = none;
};
struct AnimatorGroup {
  std::vector<AnimatorTarget> targets;
  std::vector<AnimatorGap> gaps;
};
struct AnimatorFrame {
  uint32_t elements = 0; // loaded channels before optional center propagation
  bool inherited_center = false;
  std::optional<std::array<double, 3>> center;
  std::optional<std::array<double, 16>> matrix; // column-major, in scaled units
  std::optional<std::array<double, 3>> color;
  std::optional<double>
      transparency; // core selection key, unchanged wire value
};
// Type 40 only. Supply an optional fallback center in raw frame units.
// Use 1 for native units or the owning scene's meters per unit for metres.
// A missing matrix denotes invalid or unknown transform data. Omitted
// channels use component defaults, including a zero pivot.
AnimatorFrame
animator_frame(const AnimationKeyFrame &, uint32_t version,
               double length_scale = 1,
               std::optional<std::array<double, 3>> fallback_center = {});

struct AnimatorMap {
  Id owner = none, block = none;
  std::vector<AnimationItemInfo> items; // parallel to SavedItems::items
  BlockSearchResult selections;
  std::vector<AnimatorTrack> tracks; // selection tracks only
  std::vector<AnimatorGroup> groups; // parallel to selections.groups
  std::vector<Id> instances;
  bool complete(Id group) const {
    return selections.groups.at(group).complete() &&
           groups.at(group).gaps.empty();
  }
};
// Decoded LcAnSavedAnimationsElement only. Membership, not playback.
// Inspect loaded state, activation flags, selection issues and expansion gaps.
AnimatorMap animator_targets(const Scene &, Id block,
                             const SelectionSearchOptions & = {});
AnimatorMap animator_targets(const Project &, Id owner, Id block,
                             const SelectionSearchOptions & = {},
                             std::span<const AnimatorFamily> = {},
                             std::span<const AnimatorCloud> = {},
                             std::span<const AnimatorFbx> = {});

struct AnimatorTimeScale {
  double source = 0, target = 0; // positive source, nonnegative target
};
struct AnimatorClock {
  // Elapsed seconds on one track, before repeat and ping-pong mapping.
  // Set end_time for a finite enclosing playback window. No scene scheduling.
  std::optional<double> end_time;
  bool reverse = false;
  // Scale key timestamps before repeat mapping. Queries, end_time and
  // returned local_time are in the destination domain.
  std::optional<AnimatorTimeScale> scale = {};
};
struct AnimatorInterval {
  Id track = none, left = none, right = none; // original SavedItems IDs
  double local_time = 0, fraction = 0;
  bool interpolating = false;
};
struct AnimatorSampleOptions {
  AnimatorClock clock;
  // Opt into the loaded track's first explicit pivot for missing centers.
  bool propagate_center = false;
  ClipLoadProfile clip_profile = ClipLoadProfile::reader_2026;
};
// Native frame units. The selection matrix includes the interpolated pivot.
// elements on an intermediate frame describes the starting key's channels.
// Inspect both source keys for raw fields such as tool pose and focal distance.
struct AnimatorSample {
  AnimatorInterval interval;
  std::variant<AnimatorFrame, Camera, LoadedClipSet> value;
  // An incompatible pair of section keys holds the earlier set.
  bool clip_held = false;
};
// The enclosing scene can repeat independently of a track's own flags.
struct AnimatorTrackTime {
  double seconds = 0;
  AnimatorClock clock;
  bool past_end = false; // strictly beyond the final leg, value held at end
};
struct AnimatorScheduledTrack {
  Id track = none, scene = none;
  uint32_t type = 0; // saved track type 36, 37 or 38
  AnimationGroupFlags scene_flags;
  // Empty for an unbounded window. A zero window is finite.
  std::optional<double> window;
  // Forward elapsed time from rest, before any script seek or time scaling.
  AnimatorTrackTime at(double elapsed) const;
};
struct AnimatorPlay {
  double start = 0, end = 0;
  bool seek = false, reverse = false, pause_at_end = false;
  // Position sent to SetTargetPosition, when the action requests one.
  std::optional<double> target;
};
// A single direct TimeLiner event. IDs refer to the supplied event report
// and its ProductData. No references to the report or track payloads.
struct AnimatorTask {
  Id event = none, binding = none, window = none, node = none, task = none;
  Id block = none, item = none, scene = none;
  TimeLinerAnimationBehavior behavior{};
  int64_t start_offset = 0, end_offset = 0, span_seconds = 0;
  double offset_seconds = 0, duration = 0; // event start and original duration
  AnimationGroupFlags scene_flags;
  bool empty = false;
  std::optional<double> leg_seconds; // adjusted window, absent if unbounded
  std::optional<AnimatorTimeScale> scale; // only if adjustment was applicable
  // Seconds relative to playback.start. No value outside the simulation,
  // before activation, after the final leg or for an empty schedule.
  std::optional<AnimatorTrackTime> at(double simulation_seconds) const;
};
struct AnimatorSchedule {
  Id block = none, item = none;
  AnimationGroupFlags flags;
  double duration = 0; // finite reference for script positions, in seconds
  bool infinite = false;
  std::vector<AnimatorScheduledTrack> tracks;
  Id scene = none;
  uint32_t type = 0;
  // Supply the report from the same unchanged document and an animator
  // event with no script action targeting this scene or track.
  AnimatorTask task(const TimeLinerEventReport &, Id event) const;
  // For a play action already resolved to this item. Supply current position
  // for start mode 2. Unknown modes and missing positions return no command.
  std::optional<AnimatorPlay> play(const AnimationPlayRecord &,
                                   std::optional<double> current = {}) const;
};
// Play uses the animation element in the script's namespace even if the
// stored element label is stale. Retain duplicate and missing path diagnostics.
SavedItemPathResult animator_play_target(
    const SavedItemPathIndex &, std::string_view owner_chunk,
    const AnimationPlayRecord &,
    SavedItemPathSemantics = SavedItemPathSemantics::require_context);

struct AnimatorOverlap {
  Id node = none, model = none, family = none;
  Id first = 0, count = 0;      // intersection in AnimatorMap::instances
  Id left = none, right = none; // SavedItems track IDs, in scheduled order
  Id left_target = none, right_target = none; // within respective groups
  Id cloud = none;                            // AnimatorCloud input
  Id fbx = none;                              // AnimatorFbx input
};
struct AnimatorOverlapReport {
  std::vector<AnimatorOverlap> overlaps;
  std::vector<Id> incomplete; // selection track IDs with gaps or issues
};
// Pass the map for the same source, block and placement. Ranges are compared
// within one occurrence. Overlap denotes shared targets, not override order.
AnimatorOverlapReport animator_overlaps(const AnimatorMap &,
                                        const AnimatorSchedule &,
                                        SelectionMemberLimits = {});

// Borrow a decoded Animator block. Keep it alive and unchanged. The index
// stores item IDs, not frame payloads. Concurrent const queries are supported.
class AnimatorTimeline {
  struct Entry {
    Id begin = 0, end = 0, center = none;
    bool valid = true;
  };
  struct Group {
    Id id = none, scene = none, track_index = none;
    Id begin = 0, end = 0;
    bool valid = false;
    std::optional<double> duration;
    double folder_window = 0;
  };
  std::vector<Group> groups_;
  void index_groups(const std::vector<AnimationItemInfo> &);
  Id block_;
  const SavedItems *saved_;
  uint32_t version_;
  std::vector<Id> lookup_, order_, tracks_;
  std::vector<Entry> entries_;
  const Entry &entry(Id track) const;

public:
  explicit AnimatorTimeline(const ProductData &, Id block,
                            uint64_t max_items = 20000000);
  AnimatorTimeline(const ProductData &&, Id, uint64_t = 20000000) = delete;
  Id block() const noexcept { return block_; }
  // Resolve an explicit scene, folder or track by its loaded item ID.
  AnimatorSchedule schedule(Id item) const;
  // Loaded tracks, including inactive ones. Apply activation separately.
  std::span<const Id> tracks() const noexcept { return tracks_; }
  // Empty and invalid tracks yield no interval. Invalid key times or
  // incompatible children cannot be ordered. Check valid() first.
  bool valid(Id track) const { return entry(track).valid; }
  std::span<const Id> frames(Id track) const;
  std::optional<AnimatorInterval> interval(Id track, double seconds,
                                           AnimatorClock = {}) const;
  std::optional<AnimatorSample> sample(Id track, double seconds,
                                       AnimatorSampleOptions = {}) const;
};
// Disjoint ranges in AnimatorMap::instances. Contributors are in application
// order and refer to slots in the schedule and targets within each group.
struct AnimatorContributor {
  Id slot = none, group = none, target = none;
};
struct AnimatorSpan {
  Id node = none, model = none, family = none;
  Id first = 0, count = 0;
  Id begin = 0, size = 0; // subspan of contributors
  Id cloud = none;        // AnimatorCloud input
  Id fbx = none;          // AnimatorFbx input
};
struct AnimatorOverride {
  // Last scheduled writer per channel. Raw temporary values converted
  // to the state model's float precision. IDs refer to SavedItems.
  Id color_track = none, transparency_track = none;
  std::array<float, 3> color{};
  float transparency = 0;
};
struct AnimatorTransforms {
  // Parallel to spans. An absent value means a contributing sample failed.
  std::vector<std::optional<std::array<double, 16>>> matrices;
  // Parallel to matrices. Ignore this row if its matrix is absent.
  std::vector<AnimatorOverride> overrides;
  std::vector<Id> unsampled; // saved track IDs
};
// Build once per schedule. Retains IDs and timing, no fragment payloads.
// Supply the same timeline to sample(). The map owns the instance IDs.
class AnimatorTransformIndex {
  AnimatorSchedule schedule_;
  std::vector<AnimatorContributor> contributors_;
  std::vector<AnimatorSpan> spans_;
  std::vector<Id> incomplete_;
  AnimatorTransforms sample_impl(const AnimatorTimeline &, double elapsed,
                                 bool propagate_center,
                                 const AnimatorTrackTime *shared) const;

public:
  AnimatorTransformIndex(const AnimatorMap &, const AnimatorSchedule &,
                         SelectionMemberLimits = {});
  const AnimatorSchedule &schedule() const noexcept { return schedule_; }
  std::span<const AnimatorSpan> spans() const noexcept { return spans_; }
  std::span<const AnimatorContributor> contributors() const noexcept {
    return contributors_;
  }
  // If nonempty, only known target contributions are included.
  std::span<const Id> incomplete() const noexcept { return incomplete_; }
  // Temporary state-model changes only. No permanent placement, external
  // appearance layers, simulated rendering or changes to the source.
  // Reuse the target spans across events for this schedule. Each result
  // describes one event in isolation, with no mixing of concurrent events.
  std::optional<AnimatorTransforms>
  sample_task(const AnimatorTimeline &, const AnimatorTask &,
              double simulation_seconds, bool propagate_center = false) const;
  AnimatorTransforms sample(const AnimatorTimeline &, double elapsed,
                            bool propagate_center = false) const;
};
} // namespace nwd
