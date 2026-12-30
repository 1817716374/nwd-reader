#include <nwd/redline.hpp>
#include "internal.hpp"
#include "rotation.hpp"
#include <cmath>
#include <numbers>

namespace nwd {
namespace {
using detail::require;
using XYZ = std::array<double, 3>;
using XY = RedlineMapping::Point;
template <size_t N> bool finite(const std::array<double, N> &p) {
  for (double v : p)
    if (!std::isfinite(v))
      return false;
  return true;
}
template <size_t N>
double dot(const std::array<double, N> &a, const std::array<double, N> &b) {
  double result = 0;
  for (size_t i = 0; i < N; ++i)
    result += a[i] * b[i];
  require(std::isfinite(result), "redline camera arithmetic overflow");
  return result;
}
XYZ direction(const Camera &camera) {
  const auto m = detail::quaternion_matrix(camera.orientation);
  XYZ d{-m[6], -m[7], -m[8]};
  const double length = std::sqrt(dot(d, d));
  require(length > 0, "degenerate redline camera direction");
  for (auto &v : d)
    v /= length;
  return d;
}
XY checked(XY p) {
  require(finite(p), "invalid redline coordinate");
  return p;
}
} // namespace

Id first_redline_tag(std::span<const Redline> lines, uint64_t id) {
  require(lines.size() < none, "redline count limit");
  for (Id i = 0; i < lines.size(); ++i)
    if (lines[i].type == RedlineType::tag && lines[i].comment_id() == id)
      return i;
  return none;
}

bool redline_cameras_compatible(const Camera &a, const Camera &b,
                                RedlineSpace space, RedlineCameraRule rule) {
  require(a.projection <= 1 && b.projection <= 1,
          "unknown redline camera projection");
  if (a.projection != b.projection)
    return false;
  constexpr double position_tol = 1e-6, direction_tol = 1e-12,
                   rotation_tol = 1e-10;
  if (space != RedlineSpace::sheet) {
    require(finite(a.position) && finite(b.position),
            "invalid redline camera position");
    if (!a.projection) {
      if (a.position != b.position)
        return false;
    } else {
      const XYZ axis = direction(a);
      XYZ delta{};
      for (unsigned i = 0; i < 3; ++i)
        delta[i] = b.position[i] - a.position[i];
      if (rule == RedlineCameraRule::legacy_view_axis) {
        const auto along = dot(delta, axis);
        for (unsigned i = 0; i < 3; ++i)
          delta[i] = b.position[i] - (a.position[i] + along * axis[i]);
        if (std::sqrt(dot(delta, delta)) > position_tol)
          return false;
      } else {
        if (1 - dot(axis, direction(b)) > direction_tol ||
            dot(delta, delta) > position_tol * position_tol)
          return false;
      }
    }
  }
  // Native EqualsNor compares stored components, including the q / -q case.
  return std::abs(std::abs(dot(a.orientation, b.orientation)) - 1) <=
         rotation_tol;
}

RedlineMapping::RedlineMapping(const Camera &camera, RedlineSpace space) {
  const double field = camera.height_field(), aspect = camera.aspect_ratio();
  require(camera.projection <= 1 && std::isfinite(field) && field > 0 &&
              (camera.projection == 1 || field < std::numbers::pi) &&
              std::isfinite(aspect) && aspect > 0,
          "invalid redline camera extents");
  // Both projections use a camera-local plane at depth one. The viewer
  // replaces the near and far distances with 1 and 2 for annotations.
  const auto half = camera.projection == 0 ? std::tan(field * .5) : field * .5;
  const XY radius{aspect * half, half};
  const XY factors{camera.right_offset_factor().value_or(0),
                   camera.up_offset_factor().value_or(0)};
  for (unsigned i = 0; i < 2; ++i) {
    auto shift = (radius[i] + radius[i]) * factors[i];
    lower_[i] = -radius[i] + shift;
    extent_[i] = (radius[i] + shift) - lower_[i];
    if (space == RedlineSpace::sheet)
      offset_[i] = camera.position[i];
    require(extent_[i] > 0, "degenerate redline projection");
  }
  require(finite(lower_) && finite(extent_) && finite(offset_),
          "invalid redline projection");
}
std::optional<RedlineMapping> RedlineMapping::from_item(const SavedItem &item,
                                                        RedlineSpace space) {
  if (!item.view || !(item.view->parts & 1))
    return {};
  return RedlineMapping(item.view->camera, space);
}
XY RedlineMapping::to_window(XY camera) const {
  for (unsigned i = 0; i < 2; ++i)
    camera[i] = ((camera[i] - offset_[i]) - lower_[i]) / extent_[i];
  return checked(camera);
}
XY RedlineMapping::to_camera(XY window) const {
  for (unsigned i = 0; i < 2; ++i)
    window[i] = (lower_[i] + window[i] * extent_[i]) + offset_[i];
  return checked(window);
}
XY RedlineMapping::to_screen(XY camera, uint32_t width, uint32_t height) const {
  require(width && height, "empty redline viewport");
  auto p = to_window(camera);
  return checked({p[0] * width, p[1] * height});
}
XY RedlineMapping::from_screen(XY screen, uint32_t width,
                               uint32_t height) const {
  require(width && height, "empty redline viewport");
  return to_camera({screen[0] / width, screen[1] / height});
}
} // namespace nwd
