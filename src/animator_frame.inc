namespace {
bool complete_transform(const AnimationKeyFrame &k, uint32_t version,
                        uint32_t mask) {
  return !k.ignored_flags(version) &&
         (version < 115 || !(k.flags & 0x67u & ~mask)) &&
         k.scale_size.has_value() == k.scale_orientation.has_value();
}
} // namespace

AnimatorFrame
animator_frame(const AnimationKeyFrame &k, uint32_t version,
               double length_scale,
               std::optional<std::array<double, 3>> fallback_center) {
  using namespace detail::matrix4;
  using Vec = std::array<double, 3>;
  using Quat = std::array<double, 4>;
  detail::require(std::isfinite(length_scale) && length_scale > 0,
                  "invalid Animator length scale");
  AnimatorFrame out;
  auto mask = out.elements = k.elements_used(version);
  out.color = k.color;
  if (mask & 16)
    out.transparency = k.opacity;
  auto finite = [](const auto &a) {
    return std::all_of(a.begin(), a.end(),
                       [](double x) { return std::isfinite(x); });
  };
  auto scaled = [&](Vec v) {
    for (auto &x : v)
      x *= length_scale;
    return v;
  };
  Vec center{}, translation{};
  if ((mask & 32) || fallback_center) {
    out.inherited_center = !(mask & 32);
    center = scaled(out.inherited_center ? *fallback_center : *k.center);
    if (!finite(center))
      return out;
    out.center = center;
  }
  if (k.translation)
    translation = scaled(*k.translation);
  if (!finite(translation) || !complete_transform(k, version, mask))
    return out;
  auto rotate = [](const Quat &q) {
    auto r = detail::quaternion_matrix(q);
    auto m = identity();
    for (unsigned col = 0; col < 3; col++)
      for (unsigned row = 0; row < 3; row++)
        m[4 * col + row] = r[3 * col + row];
    return m;
  };
  auto m = identity();
  if (mask & 4) {
    const auto &size = *k.scale_size;
    auto q = *k.scale_orientation;
    if (!finite(size) || !finite(q))
      return out;
    auto axes = rotate(q);
    for (unsigned i = 0; i < 3; ++i)
      q[i] = -q[i];
    m = rotate(q);
    for (unsigned col = 0; col < 3; ++col)
      for (unsigned row = 0; row < 3; row++)
        m[4 * col + row] *= size[row];
    m = multiply(axes, m);
  }
  if (mask & 2)
    m = multiply(rotate(*k.rotation), m);
  // T(translation) T(center) R Q S Q* T(-center). The tool's
  // orientation belongs to the editing handle, outside this transform.
  for (unsigned row = 0; row < 3; ++row) {
    double v = 0;
    for (unsigned col = 0; col < 3; col++)
      v += m[4 * col + row] * center[col];
    m[12 + row] = (center[row] - v) + translation[row];
  }
  if (finite(m))
    out.matrix = m;
  return out;
}
