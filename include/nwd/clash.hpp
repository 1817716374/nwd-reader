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
} // namespace nwd
