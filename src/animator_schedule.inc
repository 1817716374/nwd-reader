// Index group subtrees once. Track spans use the loaded preorder (the
// second list on folders), independent of the key-time sort within tracks.
void AnimatorTimeline::index_groups(
    const std::vector<AnimationItemInfo> &rows) {
  auto &items = saved_->items;
  std::vector<Id> open;
  Id cursor = 0;
  for (Id i = 0; i < items.size(); ++i) {
    if (!rows[i].loaded)
      continue;
    const auto &item = items[i];
    while (!open.empty() && open.back() != item.parent) {
      auto id = open.back();
      open.pop_back();
      groups_[lookup_[id]].end = cursor;
    }
    if (item.parent != none)
      detail::require(!open.empty(), "noncontiguous Animator subtree");
    if (!open.empty()) {
      auto &parent = items[open.back()];
      bool allowed =
          parent.type == 35 ? item.type == 32 || item.type == 35
          : parent.type == 32 || parent.type == 33
              ? item.type == 33 || (item.type >= 36 && item.type <= 38)
              : parent.type >= 36 && parent.type <= 38 &&
                    item.type == parent.type + 3;
      if (!allowed)
        groups_[lookup_[open.back()]].valid = false;
    }
    if (!item.animator_flags())
      continue;
    Id track_index = lookup_[i];
    lookup_[i] = static_cast<Id>(groups_.size());
    auto &g = groups_.emplace_back();
    g.id = i;
    g.scene = rows[i].scene;
    g.begin = cursor;
    g.track_index = track_index;
    g.duration = rows[i].duration;
    g.valid = g.duration && *g.duration >= 0;
    if (track_index != none) {
      ++cursor;
      g.valid &= entries_[track_index].valid;
    }
    open.push_back(i);
  }
  for (auto id : open)
    groups_[lookup_[id]].end = cursor;
  for (auto it = groups_.rbegin(); it != groups_.rend(); ++it) {
    auto &item = items[it->id];
    if (item.parent != none) {
      auto &parent = groups_[lookup_[item.parent]];
      parent.valid &= it->valid;
      // CalcDuration(true,false) returns -1 for an infinite scene.
      // A scene folder takes max(0, children), dropping those sentinels.
      if (items[item.parent].type == 35 && !(item.type == 32 && item.infinite))
        parent.folder_window = std::max(
            parent.folder_window,
            item.type == 35 ? it->folder_window : it->duration.value_or(0));
    }
  }
}

AnimatorSchedule AnimatorTimeline::schedule(Id id) const {
  using detail::require;
  require(id < lookup_.size() && lookup_[id] != none,
          "expected loaded Animator group");
  auto &g = groups_[lookup_[id]];
  auto &items = saved_->items;
  auto &target = items[id];
  require(g.valid, "invalid Animator schedule subtree");
  AnimatorSchedule out;
  out.block = block_;
  out.item = id;
  out.type = target.type;
  out.scene = g.scene;
  out.flags = *target.animator_flags();
  out.duration = target.type == 35 ? g.folder_window : *g.duration;
  out.infinite = target.type == 32 && target.infinite;
  bool direct = g.track_index != none && g.scene != none;
  std::optional<double> window = out.duration;
  if (out.infinite || (direct && out.flags.looped))
    window.reset();
  for (Id j = g.begin; j < g.end; ++j) {
    Id track = tracks_[j];
    if (!direct && !items[track].animator_flags()->active)
      continue;
    auto scene = groups_[lookup_[track]].scene;
    AnimationGroupFlags flags{};
    if (scene != none)
      flags = *items[scene].animator_flags();
    out.tracks.push_back({track, scene, items[track].type, flags, window});
  }
  return out;
}

AnimatorTrackTime AnimatorScheduledTrack::at(double elapsed) const {
  detail::require(std::isfinite(elapsed) && elapsed >= 0 &&
                      (!window || (std::isfinite(*window) && *window >= 0)),
                  "invalid Animator elapsed time or window");
  AnimatorTrackTime out{elapsed, {window, false}};
  if (!window || elapsed <= *window)
    return out;
  double end = *window;
  if (end == 0) {
    out.seconds = 0;
    out.past_end = !scene_flags.looped;
    return out;
  }
  // Exact positive multiples belong to the preceding leg. Preserve the
  // change of direction for track clocks with distinct repeat periods.
  if (scene_flags.looped) {
    double period = scene_flags.ping_pong ? end + end : end;
    detail::require(std::isfinite(period), "Animator scene period overflow");
    out.seconds = std::fmod(elapsed, period);
    if (out.seconds == 0)
      out.seconds = period;
  }
  if (scene_flags.ping_pong && out.seconds > end) {
    out.clock.reverse = true;
    out.seconds -= end;
  }
  out.past_end = out.seconds > end;
  out.seconds = std::min(out.seconds, end);
  return out;
}

std::optional<AnimatorPlay>
AnimatorSchedule::play(const AnimationPlayRecord &a,
                       std::optional<double> current) const {
  AnimatorPlay out;
  out.seek = a.start_type != 2;
  switch (a.start_type) {
  case 0:
    break;
  case 1:
    out.start = duration;
    break;
  case 2:
    if (!current)
      return {};
    out.start = *current;
    break;
  case 3:
    out.start = a.start_time;
    break;
  default:
    return {};
  }
  switch (a.end_type) {
  case 0:
    break;
  case 1:
    out.end = duration;
    break;
  case 2:
    out.end = a.end_time;
    break;
  default:
    return {};
  }
  if (!std::isfinite(out.start) || !std::isfinite(out.end))
    return {};
  out.reverse = out.start > out.end;
  out.pause_at_end = a.finish;
  if (a.end_type == 2 || (!flags.looped && flags.ping_pong))
    out.target = out.end;
  return out;
}

namespace {
struct ScheduledRange {
  Id order, group, target;
  const AnimatorTarget *value;
  auto scope() const {
    return std::tie(value->node, value->model, value->family, value->cloud,
                    value->fbx);
  }
};
void charge_work(SelectionMemberLimits &limits, size_t n) {
  detail::require(n <= limits.max_work, "selection range work limit");
  limits.max_work -= n;
}
void charge_records(SelectionMemberLimits &limits, size_t n = 1) {
  detail::require(n <= limits.max_records, "selection range record limit");
  limits.max_records -= n;
}
void add_ranges(std::vector<ScheduledRange> &ranges,
                const AnimatorGroup &source, Id i, Id group, size_t instances,
                SelectionMemberLimits &limits) {
  using detail::require;
  auto &targets = source.targets;
  charge_work(limits, targets.size());
  require(targets.size() < none, "selection target count");
  for (Id j = 0; j < targets.size(); ++j) {
    auto &t = targets[j];
    if (!t.count)
      continue;
    require(t.count < none - t.first && size_t(t.first) + t.count <= instances,
            "selection target range");
    charge_records(limits);
    ranges.push_back({i, group, j, &t});
  }
}
void sort_ranges(std::vector<ScheduledRange> &ranges) {
  std::sort(ranges.begin(), ranges.end(),
            [](const ScheduledRange &a, const ScheduledRange &b) {
              if (a.scope() != b.scope())
                return a.scope() < b.scope();
              return std::tie(a.value->first, a.order, a.target) <
                     std::tie(b.value->first, b.order, b.target);
            });
}
template <class Emit>
void sweep_ranges(const std::vector<ScheduledRange> &ranges,
                  SelectionMemberLimits &limits, Emit emit) {
  // Sweep one placement at a time. Sort active slots by application order,
  // independent of which selected path starts first.
  std::map<Id, const ScheduledRange *> active;
  std::multimap<Id, Id> stops;
  for (size_t i = 0; i < ranges.size();) {
    const auto &scope = ranges[i];
    Id pos = scope.value->first;
    while (true) {
      while (!stops.empty() && stops.begin()->first == pos) {
        active.erase(stops.begin()->second);
        stops.erase(stops.begin());
      }
      while (i < ranges.size() && ranges[i].scope() == scope.scope() &&
             ranges[i].value->first == pos) {
        auto &r = ranges[i++];
        detail::require(active.emplace(r.order, &r).second,
                        "overlapping targets within selection");
        stops.emplace(pos + r.value->count, r.order);
      }
      if (active.empty())
        break;
      Id next = stops.begin()->first;
      if (i < ranges.size() && ranges[i].scope() == scope.scope())
        next = std::min(next, ranges[i].value->first);
      charge_work(limits, active.size());
      emit(*scope.value, pos, next, active);
      pos = next;
    }
  }
}

std::vector<ScheduledRange> scheduled_ranges(const AnimatorMap &map,
                                             const AnimatorSchedule &schedule,
                                             SelectionMemberLimits &limits,
                                             std::vector<Id> &incomplete) {
  using detail::require;
  require(map.block == schedule.block && map.block != none &&
              map.items.size() < none && map.tracks.size() < none &&
              schedule.tracks.size() < none,
          "Animator map and schedule mismatch");
  std::vector<ScheduledRange> ranges;
  charge_work(limits, map.items.size());
  charge_work(limits, map.tracks.size());
  std::vector<Id> groups(map.items.size(), none);
  for (auto &t : map.tracks) {
    require(t.item < groups.size() && t.use < map.selections.uses.size() &&
                groups[t.item] == none,
            "Animator selection track");
    auto &use = map.selections.uses[t.use];
    require(use.item == t.item && use.group < map.groups.size() &&
                use.group < map.selections.groups.size(),
            "Animator selection group");
    groups[t.item] = use.group;
  }
  charge_work(limits, schedule.tracks.size());
  Id prev = none;
  for (Id i = 0; i < schedule.tracks.size(); ++i) {
    const auto &slot = schedule.tracks[i];
    Id track = slot.track;
    require(track < groups.size() && map.items[track].loaded &&
                map.items[track].track == track &&
                map.items[track].scene == slot.scene &&
                (prev == none || prev < track),
            "Animator selection scheduled track");
    prev = track;
    auto group = groups[track];
    require(slot.type >= 36 && slot.type <= 38 &&
                (slot.type == 37) == (group != none),
            "Animator selection missing or mismatched selection");
    if (group == none)
      continue; // camera and section tracks
    if (!map.complete(group)) {
      charge_records(limits);
      incomplete.push_back(track);
    }
    add_ranges(ranges, map.groups[group], i, group, map.instances.size(),
               limits);
  }
  sort_ranges(ranges);
  return ranges;
}
} // namespace

AnimatorOverlapReport animator_overlaps(const AnimatorMap &map,
                                        const AnimatorSchedule &schedule,
                                        SelectionMemberLimits limits) {
  AnimatorOverlapReport out;
  auto ranges = scheduled_ranges(map, schedule, limits, out.incomplete);
  // Each active range ends after this start. Never expand individual fragments.
  std::multimap<Id, const ScheduledRange *> active;
  for (auto &r : ranges) {
    auto &t = *r.value;
    Id end = t.first + t.count;
    if (!active.empty() && active.begin()->second->scope() != r.scope())
      active.clear();
    while (!active.empty() && active.begin()->first <= t.first)
      active.erase(active.begin());
    charge_work(limits, active.size());
    for (auto &[stop, other] : active) {
      if (other->order == r.order)
        continue;
      const ScheduledRange *a = other, *b = &r;
      if (a->order > b->order)
        std::swap(a, b);
      charge_records(limits);
      out.overlaps.push_back(
          {t.node, t.model, t.family, t.first, std::min(end, stop) - t.first,
           schedule.tracks[a->order].track, schedule.tracks[b->order].track,
           a->target, b->target, t.cloud, t.fbx});
    }
    active.emplace(end, &r);
  }
  return out;
}

AnimatorTransformIndex::AnimatorTransformIndex(const AnimatorMap &map,
                                               const AnimatorSchedule &schedule,
                                               SelectionMemberLimits limits) {
  auto ranges = scheduled_ranges(map, schedule, limits, incomplete_);
  charge_records(limits, schedule.tracks.size());
  schedule_ = schedule;
  sweep_ranges(
      ranges, limits,
      [&](const AnimatorTarget &t, Id pos, Id next, const auto &active) {
        charge_records(limits, 1 + active.size());
        detail::require(active.size() < none - contributors_.size(),
                        "Animator contributor limit");
        spans_.push_back({t.node, t.model, t.family, pos, next - pos,
                          static_cast<Id>(contributors_.size()),
                          static_cast<Id>(active.size()), t.cloud, t.fbx});
        for (auto &[slot, r] : active)
          contributors_.push_back({slot, r->group, r->target});
      });
}

AnimatorTransforms
AnimatorTransformIndex::sample(const AnimatorTimeline &timeline, double elapsed,
                               bool propagate_center) const {
  return sample_impl(timeline, elapsed, propagate_center, nullptr);
}

AnimatorTransforms
AnimatorTransformIndex::sample_impl(const AnimatorTimeline &timeline,
                                    double elapsed, bool propagate_center,
                                    const AnimatorTrackTime *shared) const {
  using namespace detail::matrix4;
  detail::require(timeline.block() == schedule_.block &&
                      std::isfinite(elapsed) && elapsed >= 0,
                  "Animator transform sample input");
  AnimatorTransforms out;
  std::vector<std::optional<Matrix>> values(schedule_.tracks.size());
  std::vector<AnimatorOverride> channels(schedule_.tracks.size());
  auto narrow = [](double v) {
    detail::require(std::isfinite(v) &&
                        std::abs(v) <= std::numeric_limits<float>::max(),
                    "invalid Animator appearance channel");
    return static_cast<float>(v);
  };
  AnimatorSampleOptions options;
  options.propagate_center = propagate_center;
  for (Id i = 0; i < schedule_.tracks.size(); ++i) {
    auto &slot = schedule_.tracks[i];
    if (slot.type != 37)
      continue;
    auto time = shared ? *shared : slot.at(elapsed);
    options.clock = time.clock;
    auto v = timeline.sample(slot.track, time.seconds, options);
    if (v) {
      auto *frame = std::get_if<AnimatorFrame>(&v->value);
      detail::require(frame, "Animator selection track mismatch");
      values[i] = frame->matrix;
      if (frame->color) {
        channels[i].color_track = slot.track;
        for (size_t j = 0; j < 3; ++j)
          channels[i].color[j] = narrow((*frame->color)[j]);
      }
      if (frame->transparency) {
        channels[i].transparency_track = slot.track;
        channels[i].transparency = narrow(*frame->transparency);
      }
    }
    if (!values[i])
      out.unsampled.push_back(slot.track);
  }
  out.matrices.reserve(spans_.size());
  out.overrides.reserve(spans_.size());
  for (auto &span : spans_) {
    auto list = std::span(contributors_).subspan(span.begin, span.size);
    auto m = values[list.front().slot];
    auto layer = channels[list.front().slot];
    for (auto &c : list.subspan(1)) {
      if (!m || !values[c.slot]) {
        m.reset();
        break;
      }
      auto &next = channels[c.slot];
      if (next.color_track != none) {
        layer.color_track = next.color_track;
        layer.color = next.color;
      }
      if (next.transparency_track != none) {
        layer.transparency_track = next.transparency_track;
        layer.transparency = next.transparency;
      }
      // Native MultRight uses row vectors. With column vectors the later
      // track multiplies on the left.
      *m = multiply(*values[c.slot], *m);
      detail::require(std::all_of(m->begin(), m->end(),
                                  [](double x) { return std::isfinite(x); }),
                      "Animator composition overflow");
    }
    out.matrices.push_back(m);
    out.overrides.push_back(m ? layer : AnimatorOverride{});
  }
  return out;
}
