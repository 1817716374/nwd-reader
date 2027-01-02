#pragma once
#include <nwd/animator.hpp>
#include <nwd/project_overrides.hpp>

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

struct TimeLinerVisibilityRange {
  Id scope_target = none, first = 0, count = 0;
  ProjectVisibility visibility;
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
  // Occurrence-specific runs in scope target order. Each range indexes
  // instances. Shared source ranges may have different project visibility.
  std::vector<TimeLinerVisibilityRange> project_visibility;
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
                                   std::span<const AnimatorCloud> = {},
                                   std::span<const AnimatorFbx> = {});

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
  std::optional<ProjectVisibility> project_visibility;
  Id fbx = none; // AnimatorFbx input
  // Project visibility takes precedence when requested. Unknown state
  // never implies that a write will be applied.
  std::optional<bool> hidden() const noexcept {
    return project_visibility ? project_visibility->hidden()
                              : source_visibility.hidden();
  }
};
enum class TimeLinerWriteStatus : uint8_t {
  unknown,
  no_operation,
  skipped_hidden,
  eligible
};
struct TimeLinerChange {
  Id event = none; // membership.timeline.events, including mode zero
  Id contributor =
      none; // absolute index in contributors(), none for model default
  int64_t offset_seconds = 0; // exact clipped milestone or initial second
  // Saved-state gate only. The change remains in the trace in every case.
  TimeLinerWriteStatus write = TimeLinerWriteStatus::unknown;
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
enum class TimeLinerTransitionStatus : uint8_t {
  unavailable,
  unchanged,
  unknown_interval,
  ready
};
enum class TimeLinerTransitionPhase : uint8_t {
  undo_preview,
  apply,
  undo,
  preview
};
struct TimeLinerOperation {
  Id change = none; // index in TimeLinerTransition::trace.changes
  TimeLinerTransitionPhase phase{};
};
struct TimeLinerTransition {
  TimeLinerTransitionStatus status = TimeLinerTransitionStatus::unavailable;
  TimeLinerTrace trace;
  // Preserves skipped and uncertain operations. Inspect change.write.
  // An undo identifies the original event without guessing cached values.
  std::vector<TimeLinerOperation> operations;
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
  TimeLinerTrace build_trace(Id, SelectionMemberLimits &) const;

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
  // Exact whole seconds relative to playback.start. Use nullopt before
  // the first step. Repeated and zero-duration steps are unchanged.
  // Equal-time operations follow trace order (reverse for undo).
  TimeLinerTransition transition(Id span, std::optional<int64_t> from,
                                 int64_t to, SelectionMemberLimits = {}) const;
};
} // namespace nwd
