#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// A standard test may store a step even when simulation is switched off.
// Custom tests have no step. A stored zero never selects the legacy default.
struct ClashTestTiming {
  std::optional<int64_t> last_run_unix_seconds;
  std::optional<double> stored_step_seconds, effective_step_seconds;
};
ClashTestTiming clash_test_timing(const ClashTest &, uint32_t version) noexcept;

enum class ClashClock : uint8_t { unix_utc, animation_elapsed };
struct ClashInstant {
  ClashClock clock;
  int64_t seconds;
  double fraction; // [0, 1), kept separate to preserve subsecond precision
};
struct ClashEventTiming {
  ClashClock clock;
  int64_t start_seconds, end_seconds;
  std::optional<double> minimum_offset_seconds;
  // The sample with minimum distance. Absent for a missing, negative,
  // non-finite or unrepresentable offset. Never clamp to the saved end.
  std::optional<ClashInstant> minimum() const noexcept;
};
std::optional<ClashEventTiming>
clash_event_timing(const ClashSimulationEvent &) noexcept;

// These are the date fields visible on an individual issue. The saved
// epoch sentinel is absent here. Zero remains meaningful in event times.
struct ClashIssueDates {
  std::optional<int64_t> created, approved, resolved; // Unix seconds
};
ClashIssueDates clash_issue_dates(const ClashResult &) noexcept;

struct ClashTimeRange {
  Id first = none, last = none; // saved result IDs, first in preorder on ties
  int64_t start_seconds = 0, end_seconds = 0; // valid when count != 0
  uint32_t count = 0;
};
struct ClashTimeline {
  Id item = none, test = none; // one test or result group, owning test if any
  ClashTimeRange timeliner, animator;
  uint32_t no_event = 0;
};
// Read only decoded blocks. Keep the two clocks separate even for stale
// results whose simulation kind differs from the owning test's setting.
// A range summarizes numeric bounds, not the identity of an animation.
std::vector<ClashTimeline> clash_timelines(const ProductData &, Id block,
                                           uint64_t max_items = 20000000);
// Compare two caller-selected clash blocks. IDs refer to SavedItems::items.
// A unique result GUID is evidence of saved record identity, not geometry
// equivalence. Optional comparisons are absent when evidence is insufficient.
struct ClashResultMatch {
  enum class Status { missing_guid, unmatched, ambiguous, test_conflict, unique };
  Id item = none, test = none;
  Id other = none, other_test = none; // unique GUID candidate, even on conflict
  Status status = Status::missing_guid;
  std::optional<bool> same_parent, same_test;
  // Exact comparisons in the documents' stored coordinate frames and units.
  std::optional<bool> same_distance, same_points, same_bounds, same_status;
};
struct ClashResultComparison {
  std::vector<ClashResultMatch> left, right; // saved result order on each side
};
ClashResultComparison compare_clash_results(const ProductData &, Id left_block,
                                            const ProductData &, Id right_block,
                                            uint64_t max_items = 20000000);

// Candidate occurrences on one resolved side. Neither an exact primitive
// hit nor evidence that the result was selected in a viewer. Spans borrow
// the index and contain Model::instances IDs (including repeated slots).
struct ClashFragments {
  ClashPathTarget target;
  const Model *model = nullptr;
  std::span<const Id> direct, subtree, composite;
  bool unbound_inline_shapes = false;
  Id first_path = none; // first geometry leaf under target.path
  std::span<const Id> first_fragments; // direct instances at first_path
};
// Preview the fragment chosen for forced display by the clash highlighter.
// This choice uses the saved point and boxes, without running a clash test.
struct ClashForceCandidate {
  enum class Status {
    unavailable, no_geometry, empty_path, invalid_point, unavailable_box,
    uncertain_order, containing_box, first_fragment
  };
  Status status = Status::unavailable;
  ClashPathTarget target;
  Id path = none, instance = none; // first geometry leaf, selected occurrence
  uint32_t containing = 0; // valid on a completed scan
  bool tied = false;
  std::optional<double> squared_distance; // point to center, owner units
  std::optional<bool> saved_force_render;
};

class ClashFragmentIndex {
  struct Impl;
  std::shared_ptr<Impl> impl_;

public:
  // Keep source objects alive and unchanged. Both budgets are cumulative
  // over distinct models. Queries on the immutable sources can run concurrently.
  explicit ClashFragmentIndex(const Scene &, uint64_t max_paths = 20000000,
                              uint64_t max_instances = 20000000);
  explicit ClashFragmentIndex(const Project &, uint64_t max_paths = 20000000,
                              uint64_t max_instances = 20000000);
  ClashFragmentIndex(const Project &, std::span<const AnimatorFbx>,
                     uint64_t max_paths, uint64_t max_instances);
  ClashFragmentIndex(const Scene &&, uint64_t = 0, uint64_t = 0) = delete;
  ClashFragmentIndex(const Project &&, uint64_t = 0, uint64_t = 0) = delete;
  ClashFragmentIndex(const Project &&, std::span<const AnimatorFbx>, uint64_t,
                     uint64_t) = delete;
  // Same identity and status rules as ClashPathIndex::resolve. A null
  // model means no source instance ranges are available for this target.
  ClashFragments resolve(Id owner, Id block, Id item, size_t side) const &;
  ClashFragments resolve(Id, Id, Id, size_t) const && = delete;
  // Saved scene or NWF owner coordinates, before any outer references.
  ClashForceCandidate force_candidate(Id owner, Id block, Id item,
                                      size_t side) const;
};
} // namespace nwd
