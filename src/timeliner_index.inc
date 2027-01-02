TimeLinerTargetIndex::TimeLinerTargetIndex(const TimeLinerTargets &map,
                                           SelectionMemberLimits limits)
    : map_(&map) {
  using detail::require;
  using Coverage = TimeLinerDefaultCoverage;
  const auto &membership = map.membership;
  const auto &timeline = membership.timeline;
  auto n = map.groups.size();
  require(n < none && membership.groups.size() == n &&
              timeline.tasks.size() == membership.task_groups.size() &&
              timeline.events.size() < none && map.instances.size() < none,
          "TimeLiner target map shape");
  require(map.source_visibility.empty() ||
              map.source_visibility.size() == map.instances.size(),
          "TimeLiner visibility size");
  const auto &runs = map.project_visibility;
  std::vector<size_t> cursors;
  if (!runs.empty()) {
    charge_records(limits, map.scope.targets.size());
    charge_work(limits, map.scope.targets.size());
    charge_work(limits, runs.size());
    cursors.resize(map.scope.targets.size());
    size_t cursor = 0;
    for (size_t i = 0; i < cursors.size(); ++i) {
      const auto &t = map.scope.targets[i];
      cursors[i] = cursor;
      uint64_t pos = t.first, end = pos + t.count;
      while (cursor < runs.size() && runs[cursor].scope_target == i) {
        const auto &r = runs[cursor++];
        require(r.count && r.first == pos && r.count <= end - pos,
                "TimeLiner invalid visibility range");
        pos += r.count;
      }
      require(pos == end, "TimeLiner incomplete visibility range");
    }
    require(cursor == runs.size(), "TimeLiner unexpected visibility range");
  }
  charge_records(limits, n);
  events_.resize(n);
  // A task can lose its initial event to clipping after the selection
  // has already been subtracted from the default. Keep the two independent.
  std::vector<Coverage> initial(n, Coverage::included);
  charge_work(limits, timeline.tasks.size());
  for (size_t i = 0; i < timeline.tasks.size(); ++i) {
    auto group = membership.task_groups[i];
    if (group == none)
      continue;
    require(group < n, "TimeLiner task group");
    auto &task = timeline.tasks[i];
    if (!task.active)
      continue;
    if (task.initial_selection.value_or(false))
      initial[group] = Coverage::excluded;
    else if (!task.initial_selection && initial[group] != Coverage::excluded)
      initial[group] = Coverage::uncertain;
  }
  charge_work(limits, timeline.events.size());
  for (Id i = 0; i < timeline.events.size(); ++i) {
    const auto &e = timeline.events[i];
    if (e.kind == TimeLinerEventKind::animator)
      continue;
    require(e.state.has_value(), "missing TimeLiner event state");
    if (e.node == none) {
      require(e.kind == TimeLinerEventKind::initial && model_event_ == none,
              "invalid TimeLiner default");
      model_event_ = i;
      continue;
    }
    require(e.node < membership.task_groups.size(), "TimeLiner event task");
    auto group = membership.task_groups[e.node];
    charge_records(limits);
    if (group == none)
      unselected_.push_back(i);
    else
      events_[group].push_back(i);
  }
  std::vector<ScheduledRange> ranges;
  bool uncertain = false;
  charge_work(limits, n);
  for (Id i = 0; i < n; ++i) {
    if (!map.complete(i)) {
      charge_records(limits);
      incomplete_.push_back(i);
      if (initial[i] != Coverage::included)
        uncertain = true;
    }
    add_ranges(ranges, map.groups[i], i, i, map.instances.size(), limits);
  }
  add_ranges(ranges, map.scope, none, none, map.instances.size(), limits);
  sort_ranges(ranges);
  sweep_ranges(
      ranges, limits,
      [&](const AnimatorTarget &t, Id pos, Id next, const auto &active) {
        charge_records(limits, 1 + active.size());
        require(spans_.size() < none - 1 &&
                    active.size() < none - contributors_.size(),
                "TimeLiner span limit");
        auto &s = spans_.emplace_back();
        s.node = t.node;
        s.model = t.model;
        s.family = t.family;
        s.cloud = t.cloud;
        s.fbx = t.fbx;
        s.first = pos;
        s.count = next - pos;
        s.begin = static_cast<Id>(contributors_.size());
        auto coverage = uncertain ? Coverage::uncertain : Coverage::included;
        for (auto &[id, r] : active) {
          if (id == none) {
            s.scope_target = r->target;
            continue;
          }
          contributors_.push_back({id, r->target});
          if (initial[id] == Coverage::excluded)
            coverage = Coverage::excluded;
          else if (initial[id] == Coverage::uncertain &&
                   coverage != Coverage::excluded)
            coverage = Coverage::uncertain;
        }
        s.size = static_cast<Id>(contributors_.size()) - s.begin;
        if (s.scope_target != none && model_event_ != none)
          s.model_default = coverage;
        const Id scope = s.scope_target;
        // Contributors belong to the original interval. Visibility cuts
        // share that list even when several paths cross the same interval.
        auto split = [&](Id j) {
          charge_records(limits);
          require(spans_.size() < none - 1, "TimeLiner visibility span limit");
          auto part = spans_.back();
          spans_.back().count = j - part.first;
          part.first = j;
          part.count = next - j;
          spans_.push_back(part);
        };
        if (!map.source_visibility.empty())
          charge_work(limits, next - pos);
        while (pos < next) {
          Id stop = next;
          if (!runs.empty() && scope != none) {
            auto &cursor = cursors[scope];
            require(cursor < runs.size(), "TimeLiner visibility cursor");
            if (runs[cursor].first + runs[cursor].count == pos)
              ++cursor;
            require(cursor < runs.size() && runs[cursor].scope_target == scope,
                    "TimeLiner project visibility cursor");
            auto &r = runs[cursor];
            require(pos >= r.first && pos < r.first + r.count,
                    "TimeLiner project visibility coverage");
            spans_.back().project_visibility = r.visibility;
            stop = std::min(next, r.first + r.count);
          }
          if (!map.source_visibility.empty()) {
            spans_.back().source_visibility = map.source_visibility[pos];
            for (Id j = pos + 1; j < stop; ++j) {
              if (map.source_visibility[j] == spans_.back().source_visibility)
                continue;
              split(j);
              spans_.back().source_visibility = map.source_visibility[j];
            }
          }
          pos = stop;
          if (pos < next)
            split(pos);
        }
      });
}

TimeLinerTrace TimeLinerTargetIndex::trace(Id id,
                                           SelectionMemberLimits limits) const {
  return build_trace(id, limits);
}
TimeLinerTrace
TimeLinerTargetIndex::build_trace(Id id, SelectionMemberLimits &limits) const {
  using detail::require;
  using Kind = TimeLinerEventKind;
  const auto &run = map_->membership.timeline;
  const auto &events = run.events;
  require(id < spans_.size(), "TimeLiner span ID");
  const auto &s = spans_[id];
  TimeLinerTrace out;
  auto &changes = out.changes;
  auto append = [&](Id event, Id contributor) {
    charge_records(limits);
    require(changes.size() < none - 1, "TimeLiner change limit");
    auto &e = events.at(event);
    int64_t offset = 0;
    if (e.kind == Kind::initial) {
      if (e.node != none) {
        require(run.playback.start.has_value() &&
                    *run.playback.start != std::numeric_limits<int64_t>::min(),
                "invalid TimeLiner initial offset");
        if (*run.playback.start < 0)
          offset = -*run.playback.start;
      }
    } else {
      require(e.milestone < run.playback.milestones.size(),
              "TimeLiner milestone index");
      const auto &m = run.playback.milestones[e.milestone];
      require(m.node == e.node, "TimeLiner milestone task");
      offset = m.offset_seconds;
    }
    using Write = TimeLinerWriteStatus;
    auto write = Write::unknown;
    if (e.state && e.state->mode == 0)
      write = Write::no_operation;
    else if (e.state && e.state->hide_render().has_value()) {
      if (auto hidden = s.hidden())
        write = *hidden ? Write::skipped_hidden : Write::eligible;
    }
    changes.push_back({event, contributor, offset, write});
  };
  if (s.model_default == TimeLinerDefaultCoverage::included)
    append(model_event_, none);
  charge_work(limits, s.size);
  for (Id i = s.begin; i < s.begin + s.size; ++i) {
    auto &list = events_[contributors_[i].group];
    charge_work(limits, list.size());
    for (Id event : list)
      append(event, i);
  }
  // Initial events form a separate phase. In the dated phase retain exact
  // int64 offsets even if neighboring seconds round to the same double.
  auto key = [&](const TimeLinerChange &c) {
    return std::pair{events[c.event].kind != Kind::initial, c.offset_seconds};
  };
  std::sort(changes.begin(), changes.end(), [&](const auto &a, const auto &b) {
    if (key(a) != key(b))
      return key(a) < key(b);
    return a.event < b.event;
  });
  for (size_t i = 0; i < changes.size();) {
    auto first = i;
    TimeLinerCoincidence c;
    c.first = static_cast<Id>(first);
    std::optional<bool> hide;
    std::optional<Id> palette;
    size_t writes = 0;
    do {
      const auto &state = *events[changes[i++].event].state;
      if (state.mode == 0)
        continue;
      ++writes;
      if (auto h = state.hide_render()) {
        if (hide && *hide != *h)
          c.visibility_conflict = true;
        hide = h;
      } else
        c.unresolved = true;
      if (auto p = state.viewer_index) {
        if (palette && *palette != *p)
          c.palette_conflict = true;
        palette = p;
      }
      if (state.mode == 3 &&
          (!state.viewer_index ||
           state.appearance.status != LegacyTimeLinerLinkStatus::resolved))
        c.unresolved = true;
    } while (i < changes.size() && key(changes[i]) == key(changes[first]));
    if (writes >= 2) {
      charge_records(limits);
      c.count = static_cast<Id>(i - first);
      out.simultaneous.push_back(c);
    }
  }
  return out;
}

TimeLinerTransition
TimeLinerTargetIndex::transition(Id id, std::optional<int64_t> from, int64_t to,
                                 SelectionMemberLimits limits) const {
  using detail::require;
  using Phase = TimeLinerTransitionPhase;
  using Status = TimeLinerTransitionStatus;
  using Kind = TimeLinerEventKind;
  const auto &timeline = map_->membership.timeline;
  const auto &run = timeline.playback;
  require(id < spans_.size(), "TimeLiner transition span");
  TimeLinerTransition out;
  if (run.status != TimeLinerPlaybackStatus::ready || !run.span_seconds)
    return out;
  auto span = *run.span_seconds;
  require(to >= 0 && to <= span && (!from || (*from >= 0 && *from <= span)),
          "TimeLiner transition offset");
  if (!span || from == to) {
    out.status = Status::unchanged;
    return out;
  }
  if (run.show_tasks_in_interval &&
      (!run.step_seconds || *run.step_seconds < 0)) {
    out.status = Status::unknown_interval;
    return out;
  }
  auto width = run.show_tasks_in_interval ? *run.step_seconds : 0;
  out.status = Status::ready;
  // Charge trace construction and the subsequent bounded scans to the
  // same budgets. Its coincidence groups refer to the unchanged trace.
  out.trace = build_trace(id, limits);
  const auto &changes = out.trace.changes;
  auto emit = [&](size_t i, Phase phase) {
    charge_records(limits);
    require(out.operations.size() < none - 1, "TimeLiner transition limit");
    out.operations.push_back({static_cast<Id>(i), phase});
  };
  auto preview = [&](int64_t anchor, bool undo) {
    if (width <= 1)
      return;
    charge_work(limits, changes.size());
    for (size_t j = 0; j < changes.size(); ++j) {
      size_t i = undo ? changes.size() - 1 - j : j;
      auto &c = changes[i];
      // Compare differences to avoid overflow near the end of a long span.
      if (c.offset_seconds > anchor && c.offset_seconds - anchor < width &&
          timeline.events[c.event].kind == Kind::start)
        emit(i, undo ? Phase::undo_preview : Phase::preview);
    }
  };
  if (from)
    preview(*from, true);
  auto prev = from.value_or(-1);
  bool forward = to > prev;
  charge_work(limits, changes.size());
  for (size_t j = 0; j < changes.size(); ++j) {
    const size_t i = forward ? j : changes.size() - 1 - j;
    auto time = changes[i].offset_seconds;
    if (time > std::min(prev, to) && time <= std::max(prev, to))
      emit(i, forward ? Phase::apply : Phase::undo);
  }
  preview(to, false);
  return out;
}
