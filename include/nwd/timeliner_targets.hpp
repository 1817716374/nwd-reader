#pragma once
#include <nwd/animator.hpp>

namespace nwd {
struct TimeLinerVisibility {
  NodeOverrideStatus status = NodeOverrideStatus::unavailable;
  Id hidden_by = none; // outermost path whose effective bit 0 is set
  bool operator==(const TimeLinerVisibility &) const = default;
  std::optional<bool> hidden() const noexcept {
    if (status != NodeOverrideStatus::resolved)
      return {};
    return hidden_by != none;
  }
};

// Static selection and appearance relationships, before runtime hide overrides.
// The group IDs index both membership.groups and groups. Repeated tasks
// can use the same group. Selection issues and expansion gaps are independent.
struct TimeLinerTargets {
  Id owner = none, block = none;
  TimeLinerMembership membership;
  SelectionSearchStats stats;
  std::vector<AnimatorGroup> groups;
  std::vector<Id> instances; // model-local IDs in shared target ranges
  // When playback is ready this is the full scope before subtracting
  // selections that have their own initial states.
  AnimatorGroup scope;
  // Optional, parallel to instances when source_overrides is enabled and
  // playback is ready. Source-scene path chain only, excluding NWF overlays,
  // family/cloud conversions and runtime changes.
  std::vector<TimeLinerVisibility> source_visibility;
  bool complete(Id group) const {
    return membership.groups.at(group).complete() &&
           groups.at(group).gaps.empty();
  }
};
TimeLinerTargets timeliner_targets(const Scene &, Id task_block,
                                   const SelectionSearchOptions & = {},
                                   TimeLinerEventOptions = {});
TimeLinerTargets timeliner_targets(const Project &, Id owner, Id task_block,
                                   const SelectionSearchOptions & = {},
                                   TimeLinerEventOptions = {},
                                   std::span<const AnimatorFamily> = {},
                                   std::span<const AnimatorCloud> = {});

enum class TimeLinerDefaultCoverage : uint8_t {
  unavailable,
  excluded,
  included,
  uncertain
};
struct TimeLinerContribution {
  Id group = none,
     target = none; // TimeLinerTargets::groups[group].targets[target]
};
struct TimeLinerSpan {
  Id node = none, model = none, family = none, cloud = none;
  Id first = 0, count = 0; // subrange in TimeLinerTargets::instances
  Id begin = 0, size = 0;  // subrange in contributors()
  Id scope_target = none;  // index in scope.targets
  TimeLinerDefaultCoverage model_default{};
  TimeLinerVisibility source_visibility;
};
struct TimeLinerChange {
  Id event = none; // membership.timeline.events, including mode zero
  Id contributor =
      none; // absolute index in contributors(), none for model default
  int64_t offset_seconds = 0; // exact clipped milestone or initial second
};
struct TimeLinerCoincidence {
  Id first = 0, count = 0; // contiguous changes with the same offset and phase
  bool visibility_conflict = false, palette_conflict = false,
       unresolved = false;
};
struct TimeLinerTrace {
  std::vector<TimeLinerChange> changes;
  // Initial states are a separate phase. Includes only two or more
  // nonzero or unknown writes, before source and runtime visibility filters.
  std::vector<TimeLinerCoincidence> simultaneous;
};
// Borrows one unchanged map. Retains group/event links once, even across
// many spans. Trace a span on demand without expanding events per instance.
class TimeLinerTargetIndex {
  const TimeLinerTargets *map_;
  std::vector<TimeLinerSpan> spans_;
  std::vector<TimeLinerContribution> contributors_;
  std::vector<std::vector<Id>> events_;
  std::vector<Id> incomplete_, unselected_;
  Id model_event_ = none;

public:
  explicit TimeLinerTargetIndex(const TimeLinerTargets &,
                                SelectionMemberLimits = {});
  TimeLinerTargetIndex(const TimeLinerTargets &&,
                       SelectionMemberLimits = {}) = delete;
  std::span<const TimeLinerSpan> spans() const noexcept { return spans_; }
  std::span<const TimeLinerContribution> contributors() const noexcept {
    return contributors_;
  }
  // Group IDs with partial membership or incomplete conversion.
  std::span<const Id> incomplete() const noexcept { return incomplete_; }
  // State events without a task selection. Animator events use separate
  // bindings.
  std::span<const Id> unselected() const noexcept { return unselected_; }
  std::span<const Id> events(Id group) const { return events_.at(group); }
  Id model_event() const noexcept { return model_event_; }
  // Only confirmed contributions. Check the span's model_default and the
  // map's gaps before interpreting the absence of a change.
  TimeLinerTrace trace(Id span, SelectionMemberLimits = {}) const;
};
} // namespace nwd
