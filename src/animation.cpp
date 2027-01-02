#include "internal.hpp"
#include "nwd/animator.hpp"
#include "nwd/timeliner_targets.hpp"
#include "rotation.hpp"
#include "clip_box.hpp"
#include <limits>
#include <numbers>
#include <map>
#include <tuple>
#include "matrix4.hpp"
#include <algorithm>

namespace nwd {
uint32_t AnimationKeyFrame::elements_used(uint32_t version) const noexcept {
  constexpr std::array<double, 4> identity{0, 0, 0, 1};
  const auto rotation_used = [&](const auto &q) {
    return q && (version >= 115 || *q != identity);
  };
  uint32_t mask = 0;
  if (translation)
    mask |= 1;
  if (rotation_used(rotation))
    mask |= 2;
  if (scale_size && scale_orientation)
    mask |= 4;
  if (color)
    mask |= 8;
  if (opacity && std::isfinite(*opacity))
    mask |= 16;
  if (center && (version >= 115 || *center != std::array<double, 3>{}))
    mask |= 32;
  if (rotation_used(tool_orientation))
    mask |= 64;
  return mask;
}

std::vector<AnimationItemInfo> analyze_animation(const SavedItems &saved,
                                                 uint32_t version,
                                                 uint64_t max_items) {
  const auto &items = saved.items;
  detail::require(items.size() < none && items.size() <= max_items,
                  "animation item limit");
  std::vector<AnimationItemInfo> out(items.size());
  auto time = [&](Id i) { return items[i].keyframe->time; };
  // A track's immediate children are leaves. Track duration needs only the
  // two extrema and whether a second frame exists, regardless of file order.
  struct Range {
    Id first = none, last = none;
    bool multiple = false;
  };
  Range range;
  Id current_track = none;
  auto finish = [&] {
    if (current_track == none || range.first == none)
      return;
    auto &duration = out[current_track].duration;
    if (!duration)
      return;
    double end = time(range.last);
    if (items[current_track].animation_flags & 4) {
      end += end;
      if (range.multiple)
        end -= time(range.first);
    }
    if (std::isfinite(end))
      duration = end;
    else
      duration.reset();
  };
  for (Id i = 0; i < items.size(); ++i) {
    const auto &item = items[i];
    const auto parent = item.parent;
    detail::require(item.complete && (parent == none || parent < i),
                    "incomplete animation item or invalid parent");
    auto &row = out[i];
    if (!saved.in_loaded_list(item) || (parent != none && !out[parent].loaded))
      continue;
    row.loaded = true;
    if (item.type == 32)
      row.scene = i;
    else if (parent != none)
      row.scene = out[parent].scene;
    if (item.animator_flags())
      row.duration = 0;
    if (item.type >= 36 && item.type <= 38) {
      finish();
      current_track = row.track = i;
      range = {};
    }
    if (item.type < 39 || item.type > 41 || !item.keyframe)
      continue;
    if (time(i) > 0)
      row.final_keyframe = i;
    if (item.type == 40 && (item.keyframe->elements_used(version) & 32))
      row.center_source = i;
    if (parent == none || items[parent].type + 3 != item.type)
      continue;
    detail::require(parent == current_track, "noncontiguous animation track");
    auto &track = out[parent];
    row.track = parent;
    if (track.center_source == none)
      track.center_source = row.center_source;
    if (!std::isfinite(time(i)))
      track.duration.reset();
    else if (range.first == none)
      range.first = range.last = i;
    else {
      range.multiple = true;
      if (time(i) < time(range.first))
        range.first = i;
      if (time(i) > time(range.last))
        range.last = i;
    }
  }
  finish();
  for (size_t n = items.size(); n; --n) {
    const Id i = static_cast<Id>(n - 1);
    auto &row = out[i];
    if (!row.loaded)
      continue;
    const auto &item = items[i];
    if (item.type == 32 && item.end_time && std::isfinite(*item.end_time))
      row.duration = item.end_time;
    if (item.type == 40 && row.track != none && row.center_source == none)
      row.center_source = out[row.track].center_source;
    if (item.parent == none)
      continue;
    auto &parent = out[item.parent];
    const auto type = items[item.parent].type;
    // Reverse preorder visits later siblings first. Equal maxima therefore
    // replace the current winner to retain the earliest saved occurrence.
    const Id last = row.final_keyframe;
    if (last != none && (parent.final_keyframe == none ||
                         time(last) >= time(parent.final_keyframe)))
      parent.final_keyframe = last;
    if (type >= 36 && type <= 38) {
      if (row.track != item.parent || !item.keyframe)
        parent.duration.reset();
    } else if (parent.duration) {
      if (!row.duration)
        parent.duration.reset();
      else
        parent.duration = std::max(*parent.duration, *row.duration);
    }
  }
  return out;
}

#include "animator_frame.inc"
#include "animator_timeline.inc"
#include "animator_schedule.inc"
#include "timeliner_index.inc"
#include "animator_timeliner.inc"
} // namespace nwd
