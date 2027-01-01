#pragma once
#include <nwd/rfa_conversion.hpp>
#include <nwd/search.hpp>

namespace nwd {
// Supply a previously computed conversion (also available on material and
// triangle maps) with the exact same project and unchanged merged scene.
// At most one conversion per direct family occurrence.
struct AnimatorFamily {
  const Scene *merged = nullptr;
  const RfaConversion *conversion = nullptr;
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
  Id first = 0, count = 0;
  // When present, model/path/instances belong to this input's merged scene.
  Id family = none, conversion_group = none;
};
struct AnimatorGap {
  enum class Reason {
    scope,
    unbound,
    native_cloud,
    missing_conversion,
    unverified_path,
    unverified_group,
    unavailable_model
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
                             std::span<const AnimatorFamily> = {});

struct AnimatorClock {
  // Elapsed seconds on one track, before repeat and ping-pong mapping.
  // Set end_time for a finite enclosing playback window. No scene scheduling.
  std::optional<double> end_time;
  bool reverse = false;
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
// Borrow a decoded Animator block. Keep it alive and unchanged. The index
// stores item IDs, not frame payloads. Concurrent const queries are supported.
class AnimatorTimeline {
  struct Entry {
    Id begin = 0, end = 0, center = none;
    bool valid = true;
  };
  const SavedItems *saved_;
  uint32_t version_;
  std::vector<Id> lookup_, order_, tracks_;
  std::vector<Entry> entries_;
  const Entry &entry(Id track) const;

public:
  explicit AnimatorTimeline(const ProductData &, Id block,
                            uint64_t max_items = 20000000);
  AnimatorTimeline(const ProductData &&, Id, uint64_t = 20000000) = delete;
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
} // namespace nwd
