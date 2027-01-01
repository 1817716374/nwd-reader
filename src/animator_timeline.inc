// An Animator block can store keys out of time order. Only sort IDs,
// retaining insertion order among equal times and the original pivot source.
AnimatorTimeline::AnimatorTimeline(const ProductData &data, Id block,
                                   uint64_t limit)
    : block_(block), saved_(nullptr), version_(data.version) {
  using detail::require;
  require(block < data.blocks.size() &&
              data.blocks.size() == data.chunks.size(),
          "Animator timeline block");
  std::string_view name = data.chunks[block].name;
  auto &b = data.blocks[block];
  saved_ = std::get_if<SavedItems>(&b.value);
  require(name.substr(name.rfind('\\') + 1) == "LcAnSavedAnimationsElement" &&
              b.status == ProductStatus::decoded && saved_,
          "expected decoded Animator timeline");
  auto &items = saved_->items;
  auto rows = analyze_animation(*saved_, version_, limit);
  lookup_.resize(items.size(), none);
  for (Id i = 0; i < items.size(); ++i) {
    if (!rows[i].loaded)
      continue;
    auto &item = items[i];
    if (item.type >= 36 && item.type <= 38) {
      lookup_[i] = static_cast<Id>(entries_.size());
      tracks_.push_back(i);
      entries_.push_back({0, 0, rows[i].center_source});
    }
    if (item.parent == none || lookup_[item.parent] == none)
      continue;
    auto &e = entries_[lookup_[item.parent]];
    if (rows[i].track != item.parent || !item.keyframe ||
        !std::isfinite(item.keyframe->time) || item.keyframe->time < 0 ||
        (item.type == 39 && !item.keyframe->camera) ||
        (item.type == 41 && item.keyframe->clip_planes.empty())) {
      e.valid = false;
      continue;
    }
    ++e.end;
  }
  Id count = 0;
  for (auto &e : entries_) {
    Id n = e.valid ? e.end : 0;
    e.begin = e.end = count;
    count += n;
  }
  order_.resize(count);
  for (Id i = 0; i < items.size(); ++i) {
    Id parent = items[i].parent;
    if (!rows[i].loaded || parent == none || lookup_[parent] == none)
      continue;
    auto &e = entries_[lookup_[parent]];
    if (e.valid)
      order_[e.end++] = i;
  }
  auto earlier = [&](Id a, Id b) {
    return items[a].keyframe->time < items[b].keyframe->time;
  };
  for (auto &e : entries_) {
    auto start = order_.begin() + e.begin, end = order_.begin() + e.end;
    if (!std::is_sorted(start, end, earlier))
      std::stable_sort(start, end, earlier);
  }
  index_groups(rows);
}
const AnimatorTimeline::Entry &AnimatorTimeline::entry(Id id) const {
  detail::require(id < lookup_.size() && lookup_[id] != none &&
                      groups_[lookup_[id]].track_index != none,
                  "expected loaded Animator track");
  return entries_[groups_[lookup_[id]].track_index];
}
std::span<const Id> AnimatorTimeline::frames(Id track) const {
  auto &e = entry(track);
  return std::span<const Id>(order_).subspan(e.begin, e.end - e.begin);
}
std::optional<AnimatorInterval>
AnimatorTimeline::interval(Id track, double seconds,
                           AnimatorClock clock) const {
  auto keys = frames(track);
  if (keys.empty())
    return {};
  detail::require(std::isfinite(seconds) &&
                      (!clock.end_time || (std::isfinite(*clock.end_time) &&
                                           *clock.end_time >= 0)),
                  "invalid Animator time");
  auto &items = saved_->items;
  double factor = 1;
  if (clock.scale) {
    auto [source, target] = *clock.scale;
    detail::require(std::isfinite(source) && source > 0 &&
                        std::isfinite(target) && target >= 0,
                    "invalid Animator time scale");
    factor = target / source;
    detail::require(std::isfinite(factor) && (target == 0 || factor > 0),
                    "Animator scale out of range");
  }
  // AdjustDuration assigns the endpoint exactly. Transform the searched
  // keys, not the query, to preserve ties and positive repeat boundaries.
  auto time = [&](Id i) {
    double t = items[i].keyframe->time;
    if (!clock.scale)
      return t;
    return t == clock.scale->source ? clock.scale->target : t * factor;
  };
  auto flags = *items[track].animator_flags();
  auto last = time(keys.back());
  detail::require(std::isfinite(last), "Animator timestamp overflow");
  AnimatorInterval out{track, keys.front(), keys.front()};
  // SetCurrentTime selects slot zero when the last timestamp is zero,
  // including a list of coincident zero-time keys.
  if (last == 0)
    return out;
  auto period = flags.ping_pong ? last + last : last;
  detail::require(std::isfinite(period), "Animator period overflow");
  bool reverse = clock.reverse;
  double t = seconds;
  if (clock.end_time)
    t = std::clamp(t, 0., *clock.end_time);
  else if (t < 0) {
    t = -t;
    reverse = !reverse;
  } else if (t == 0)
    reverse = false;
  if (reverse && clock.end_time && *clock.end_time > 0) {
    t = *clock.end_time - t;
    reverse = false;
  }
  if (flags.looped) {
    double rem = std::fmod(t, period);
    t = (rem == 0 && t > 0) ? period : rem;
  } else
    t = std::min(t, period);
  if (reverse)
    t = period - t;
  if (t > last)
    t = period - t;
  out.local_time = t;
  auto upper = std::upper_bound(keys.begin(), keys.end(), t,
                                [&](double t, Id id) { return t < time(id); });
  if (upper == keys.begin())
    return out;
  out.left = out.right = upper[-1];
  if (upper == keys.end() || (upper == keys.begin() + 1 && t == time(out.left)))
    return out;
  out.right = *upper;
  out.fraction = (t - time(out.left)) / (time(out.right) - time(out.left));
  out.interpolating = items[out.left].keyframe->interpolate &&
                      out.fraction > 0 && out.fraction < 1;
  return out;
}

namespace {
namespace sampling {
using Vec = std::array<double, 3>;
using Quat = std::array<double, 4>;
double checked(double v) {
  detail::require(std::isfinite(v), "nonfinite Animator interpolation");
  return v;
}
double mix(double a, double b, double f) { return checked(a + (b - a) * f); }
Vec mix(Vec a, const Vec &b, double f) {
  for (int i = 0; i < 3; i++)
    a[i] = mix(a[i], b[i], f);
  return a;
}
double dot(const Vec &a, const Vec &b) {
  return checked((a[0] * b[0] + a[1] * b[1]) + a[2] * b[2]);
}
Quat rotation(const Quat &a, const Quat &b, double f) {
  // Native composition normalizes the product. Its column convention
  // gives delta = b * conjugate(a), then step * a. Keep the exact pi tie.
  auto delta =
      detail::composed_clip_orientation({-a[0], -a[1], -a[2], a[3]}, b);
  Vec axis{delta[0], delta[1], delta[2]};
  double length = std::sqrt(dot(axis, axis));
  Quat step{0, 0, 0, 1};
  if (length > 1e-10) {
    double angle = 2 * std::acos(std::clamp(delta[3], -1., 1.));
    constexpr double pi = std::numbers::pi;
    if (angle > pi)
      angle -= 2 * pi;
    double half = angle * f * .5;
    auto sine = std::sin(half);
    for (int i = 0; i < 3; ++i)
      step[i] = (axis[i] * (1 / length)) * sine;
    step[3] = std::cos(half);
  }
  return detail::composed_clip_orientation(a, step);
}
AnimatorFrame selection(const AnimationKeyFrame &a, const AnimationKeyFrame &b,
                        uint32_t version, double f, std::optional<Vec> pivot) {
  const auto left = a.elements_used(version), right = b.elements_used(version);
  if (!complete_transform(a, version, left) ||
      !complete_transform(b, version, right))
    return {};
  auto center = [&](const AnimationKeyFrame &k, uint32_t mask) {
    return mask & 32 ? *k.center : pivot.value_or(Vec{});
  };
  // A core selection key stores one affine component set. Missing saved
  // components have identity defaults, even on keys carrying color only.
  constexpr Quat identity{0, 0, 0, 1};
  constexpr Vec one{1, 1, 1};
  AnimationKeyFrame k;
  k.translation =
      mix(a.translation.value_or(Vec{}), b.translation.value_or(Vec{}), f);
  k.rotation =
      rotation(a.rotation.value_or(identity), b.rotation.value_or(identity), f);
  k.scale_size = mix(a.scale_size.value_or(one), b.scale_size.value_or(one), f);
  k.scale_orientation = rotation(a.scale_orientation.value_or(identity),
                                 b.scale_orientation.value_or(identity), f);
  k.center = mix(center(a, left), center(b, right), f);
  if (left & 8)
    k.color = (right & 8) ? mix(*a.color, *b.color, f) : *a.color;
  if (left & 16)
    k.opacity = (right & 16) ? mix(*a.opacity, *b.opacity, f) : *a.opacity;
  auto out = animator_frame(k, version);
  out.elements = left;
  out.inherited_center = pivot && (!(left & 32) || !(right & 32));
  if (!pivot && !((left | right) & 32))
    out.center.reset();
  return out;
}
bool compatible(const LoadedClipSet &a, const LoadedClipSet &b) {
  if (a.mode != b.mode)
    return false;
  if (a.mode == 1) {
    auto valid = [](auto &v) {
      return v.enabled && v.bounds.box.min[0] <= v.bounds.box.max[0];
    };
    return valid(a) && valid(b);
  }
  if (a.mode != 0)
    return false;
  for (size_t i = 0; i < a.planes.size(); ++i) {
    auto &p = a.planes[i];
    auto &q = b.planes[i];
    if (p.state != q.state)
      return false;
    if (p.state &&
        (p.alignment != q.alignment || 1 - dot(p.frame.z, q.frame.z) > 1e-12))
      return false;
  }
  return true;
}
void move(LoadedClipSet &a, const LoadedClipSet &b, double f) {
  if (a.mode == 1) {
    // SetBox changes only the two corners. The first key's orientation,
    // range and cached transform survive the operation.
    a.bounds.box.min = mix(a.bounds.box.min, b.bounds.box.min, f);
    a.bounds.box.max = mix(a.bounds.box.max, b.bounds.box.max, f);
    return;
  }
  for (size_t i = 0; i < a.planes.size(); ++i) {
    auto &p = a.planes[i];
    auto &q = b.planes[i];
    if (p.state != 1)
      continue;
    double d = checked(
        (dot(q.frame.z, q.frame.location) - dot(p.frame.z, p.frame.location)) *
        f);
    for (int j = 0; j < 3; ++j)
      p.frame.location[j] = checked(p.frame.location[j] + p.frame.z[j] * d);
  }
}
} // namespace sampling
} // namespace

std::optional<AnimatorSample>
AnimatorTimeline::sample(Id track, double seconds,
                         AnimatorSampleOptions options) const {
  auto pos = interval(track, seconds, options.clock);
  if (!pos)
    return {};
  auto &items = saved_->items;
  auto &a = *items[pos->fraction == 1 ? pos->right : pos->left].keyframe;
  auto &b = *items[pos->right].keyframe;
  AnimatorSample out;
  out.interval = *pos;
  auto f = pos->fraction;
  if (items[track].type == 36) {
    auto &v = out.value.emplace<Camera>(*a.camera);
    if (pos->interpolating) {
      v.position = sampling::mix(v.position, b.camera->position, f);
      v.orientation =
          sampling::rotation(v.orientation, b.camera->orientation, f);
      v.parameters[1] =
          sampling::mix(v.height_field(), b.camera->height_field(), f);
    }
  } else if (items[track].type == 37) {
    std::optional<sampling::Vec> pivot;
    auto id = entry(track).center;
    if (options.propagate_center && id != none)
      pivot = items[id].keyframe->center;
    auto v = pos->interpolating ? sampling::selection(a, b, version_, f, pivot)
                                : animator_frame(a, version_, 1, pivot);
    if (!v.matrix)
      return {};
    out.value = v;
  } else {
    auto planes = a.loaded_clipping(version_, options.clip_profile);
    if (!planes)
      return {};
    if (pos->interpolating) {
      auto next = b.loaded_clipping(version_, options.clip_profile);
      if (!next)
        return {};
      if (sampling::compatible(*planes, *next))
        sampling::move(*planes, *next, f);
      else
        out.clip_held = true;
    }
    out.value = *planes;
  }
  return out;
}
