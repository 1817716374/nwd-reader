AnimatorTask AnimatorSchedule::task(const TimeLinerEventReport &report,
                                    Id event) const {
  using detail::require;
  auto &p = report.playback;
  require(event < report.events.size() && p.span_seconds &&
              *p.span_seconds >= 0,
          "invalid TimeLiner event or range");
  auto &e = report.events[event];
  require(e.kind == TimeLinerEventKind::animator && e.action == none &&
              e.binding < report.bindings.size(),
          "expected direct Animator event");
  auto &b = report.bindings[e.binding];
  require(b.status == TimeLinerBindingStatus::animation &&
              b.target.status == SavedItemPathStatus::resolved &&
              b.window < p.windows.size() && b.target.block == block &&
              b.target.item == item && b.scene == scene && scene != none &&
              (type == 32 || type == 36 || type == 37) &&
              b.duration == duration && std::isfinite(duration) &&
              duration >= 0 && b.offset_seconds == e.offset_seconds,
          "Animator task schedule mismatch");
  auto &w = p.windows[b.window];
  require(w.node == e.node && e.node < p.source.tree.nodes.size() &&
              e.node < p.source.summaries.size(),
          "invalid Animator task node");
  auto behavior = p.source.summaries[e.node].animation_behavior();
  double start = static_cast<double>(w.start_offset);
  double end = static_cast<double>(w.end_offset);
  require(behavior && e.offset_seconds >= 0 &&
              e.offset_seconds <= static_cast<double>(*p.span_seconds) &&
              e.offset_seconds == (*behavior == TimeLinerAnimationBehavior::end
                                       ? end - duration
                                       : start),
          "invalid Animator task timing");
  AnimatorTask out;
  out.event = event;
  out.binding = e.binding;
  out.window = b.window;
  out.node = e.node;
  out.task = p.source.tree.nodes[e.node].item;
  out.block = block;
  out.item = item;
  out.scene = scene;
  out.behavior = *behavior;
  out.start_offset = w.start_offset;
  out.end_offset = w.end_offset;
  out.span_seconds = *p.span_seconds;
  out.offset_seconds = e.offset_seconds;
  out.duration = duration;
  out.empty = tracks.empty();
  if (out.empty) {
    out.leg_seconds = 0;
    return out;
  }
  // The event builder supplies CalcDuration(false,false) even on infinite
  // scenes. A directly activated looping track still has no finite window.
  out.scene_flags = tracks.front().scene_flags;
  if (type != 32 && flags.looped)
    return out;
  out.leg_seconds = duration;
  if (*behavior == TimeLinerAnimationBehavior::scale && duration > 0 &&
      end >= start) {
    out.leg_seconds = end - start;
    out.scale = AnimatorTimeScale{duration, *out.leg_seconds};
  }
  return out;
}

std::optional<AnimatorTrackTime> AnimatorTask::at(double t) const {
  detail::require(std::isfinite(t), "invalid TimeLiner simulation offset");
  if (empty || t < offset_seconds || t > static_cast<double>(span_seconds))
    return {};
  AnimatorScheduledTrack slot;
  slot.scene_flags = scene_flags;
  slot.window = leg_seconds;
  auto time = slot.at(t - offset_seconds);
  // TimeLiner removes a completed set instead of holding its last frame.
  if (time.past_end)
    return {};
  time.clock.scale = scale;
  return time;
}

std::optional<AnimatorTransforms>
AnimatorTransformIndex::sample_task(const AnimatorTimeline &timeline,
                                    const AnimatorTask &task, double t,
                                    bool propagate_center) const {
  detail::require(
      timeline.block() == schedule_.block && task.block == schedule_.block &&
          task.scene == schedule_.scene && task.item == schedule_.item &&
          task.duration == schedule_.duration &&
          task.empty == schedule_.tracks.empty(),
      "Animator task index mismatch");
  auto time = task.at(t);
  if (!time)
    return {};
  return sample_impl(timeline, time->seconds, propagate_center, &*time);
}
