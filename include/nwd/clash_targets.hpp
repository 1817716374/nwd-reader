#pragma once
#include <nwd/animator.hpp>

namespace nwd {
// Source identity is preserved even for missing or ambiguous conversions.
// A group is shared by all result sides with the same occurrence and path.
struct ClashResultTargets {
  Id item = none;
  std::array<ClashPathTarget, 2> sides;
  std::array<Id, 2> groups{none, none};
};
struct ClashTargetMap {
  Id owner = none, block = none;
  std::vector<ClashResultTargets> results; // saved item order
  std::vector<AnimatorGroup> groups;
  std::vector<Id> instances; // Model::instances IDs in each target's model
};
// Expand the saved result sides, not the test's input selections. Target
// member is none. Check both path status and group gaps. No new collision
// test is performed, and no individual contact triangle is inferred.
ClashTargetMap clash_targets(const Scene &, Id block,
                             SelectionMemberLimits = {});
ClashTargetMap clash_targets(const Project &, Id owner, Id block,
                             SelectionMemberLimits = {},
                             std::span<const AnimatorFamily> = {},
                             std::span<const AnimatorCloud> = {},
                             std::span<const AnimatorFbx> = {});
} // namespace nwd
