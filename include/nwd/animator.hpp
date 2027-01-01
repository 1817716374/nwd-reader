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
} // namespace nwd
