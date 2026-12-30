#include <nwd/grid.hpp>
#include "internal.hpp"
#include "surface_frame.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace nwd {
namespace {
GridLimit grid_limit(uint8_t saved) {
  switch (saved) {
  case 0:
    return GridLimit::closed;
  case 1:
    return GridLimit::open;
  case 2:
    return GridLimit::unbounded;
  default:
    return GridLimit::unknown;
  }
}
Id grid_index(std::optional<int32_t> saved, size_t size) {
  const int32_t index = saved.value_or(0);
  return index >= 0 && size_t(index) < size ? Id(index) : none;
}
template <size_t N> bool finite_point(const std::array<double, N> &p) {
  return std::all_of(p.begin(), p.end(),
                     [](double x) { return std::isfinite(x); });
}
using XY = std::array<double, 2>;
double normalize(XY &d) {
  const double length = std::sqrt(d[0] * d[0] + d[1] * d[1]);
  if (!(length > 0) || !std::isfinite(length))
    return 0;
  d[0] /= length;
  d[1] /= length;
  return length;
}
} // namespace

GridVerticalExtents grid_vertical_extents(const GridLine &line) noexcept {
  return {line.parameters[0], line.parameters[1], grid_limit(line.flags[0]),
          grid_limit(line.flags[1])};
}
std::optional<bool> GridVerticalExtents::contains(double h) const noexcept {
  if (lower == GridLimit::unknown || upper == GridLimit::unknown ||
      !std::isfinite(h) ||
      (lower != GridLimit::unbounded && !std::isfinite(minimum)) ||
      (upper != GridLimit::unbounded && !std::isfinite(maximum)))
    return {};
  return (lower == GridLimit::unbounded ||
          (lower == GridLimit::closed ? h >= minimum : h > minimum)) &&
         (upper == GridLimit::unbounded ||
          (upper == GridLimit::closed ? h <= maximum : h < maximum));
}
std::optional<bool> grid_cuts_level(const GridLine &line,
                                    const GridLevel &level) noexcept {
  return grid_vertical_extents(line).contains(level.elevation);
}
GridRenderMode grid_render_mode(const Grids &grids) noexcept {
  const auto mode = grids.render_mode.value_or(0);
  return mode >= 0 && mode <= 4 ? static_cast<GridRenderMode>(mode)
                                : GridRenderMode::unknown;
}
Id grid_active_system(const Grids &grids) noexcept {
  return grid_index(grids.active_system, grids.systems.size());
}
Id grid_locked_level(const GridSystem &system) noexcept {
  return grid_index(system.locked_level, system.levels.size());
}

GridSystemView::GridSystemView(const GridSystem &system)
    : system_(&system), frame_(detail::loaded_grid_frame(system)) {
  const auto &levels = system.levels;
  detail::require(levels.size() < none, "grid level count limit");
  for (size_t i = 0; i < levels.size(); ++i) {
    detail::require(std::isfinite(levels[i].elevation), "nonfinite grid level");
    if (i && levels[i - 1].elevation > levels[i].elevation)
      sorted_ = false;
  }
}
double GridSystemView::elevation(const std::array<double, 3> &point) const {
  double h = 0;
  for (size_t i = 0; i < 3; ++i)
    h += (point[i] - frame_.location[i]) * frame_.z[i];
  detail::require(std::isfinite(h), "invalid grid elevation");
  return h;
}
GridLevelRange GridSystemView::levels_at(double h) const {
  detail::require(std::isfinite(h), "invalid grid elevation");
  const auto &levels = system_->levels;
  const auto it =
      sorted_
          ? std::upper_bound(
                levels.begin(), levels.end(), h,
                [](double v, const GridLevel &l) { return v < l.elevation; })
          : std::find_if(levels.begin(), levels.end(),
                         [h](const GridLevel &l) { return h < l.elevation; });
  const Id i = static_cast<Id>(it - levels.begin());
  return {i ? i - 1 : none, it == levels.end() ? none : i};
}
std::array<double, 3> GridSystemView::point_at(Id level, const XY &xy) const {
  detail::require(level < system_->levels.size(), "grid level out of range");
  const double height = system_->levels[level].elevation;
  auto point = frame_.location;
  for (size_t i = 0; i < 3; ++i) {
    point[i] += height * frame_.z[i];
    point[i] += xy[0] * frame_.x[i] + xy[1] * frame_.y[i];
  }
  detail::require(finite_point(point), "invalid grid point");
  return point;
}

std::optional<GridCurve> grid_curve(const GridSegment &segment) noexcept {
  const auto &p = segment.points;
  const bool arc = segment.type == 2;
  if ((!arc && segment.type != 5) || p.size() != (arc ? 3u : 2u))
    return {};
  GridCurve out;
  out.origin = p[0];
  const XY delta{p[1][0] - p[0][0], p[1][1] - p[0][1]};
  auto &x = out.direction;
  x = delta;
  const auto length = normalize(x);
  if (!length)
    return {};
  if (!arc) {
    out.last = x[0] * delta[0] + x[1] * delta[1];
    if (!std::isfinite(out.last))
      return {};
    return out;
  }
  out.kind = GridCurve::Kind::arc;
  out.radius = length;
  auto &y = out.perpendicular;
  y = {-x[1], x[0]};
  if (!normalize(y))
    return {};
  constexpr double turn = 2 * std::numbers::pi;
  auto parameter = [&](const XY &v) {
    const double cosine = x[0] * v[0] + x[1] * v[1];
    const double side = y[0] * v[0] + y[1] * v[1];
    double angle = std::acos(std::clamp(cosine, -1., 1.));
    if (side < 0)
      angle = -angle;
    angle = angle < -1e-16 ? turn + angle : std::max(0., angle);
    return angle >= turn ? angle - turn : angle;
  };
  XY end{p[2][0] - p[0][0], p[2][1] - p[0][1]};
  if (!normalize(end))
    return {};
  out.first = parameter(x);
  out.last = parameter(end);
  if (out.first > out.last)
    out.last += turn;
  return out;
}

XY GridCurve::point(double t) const {
  detail::require(std::isfinite(t), "invalid grid parameter");
  const bool arc = kind == Kind::arc;
  const double a = arc ? radius * std::cos(t) : t;
  const double b = arc ? radius * std::sin(t) : 0;
  XY result{origin[0] + a * direction[0] + b * perpendicular[0],
            origin[1] + a * direction[1] + b * perpendicular[1]};
  detail::require(finite_point(result), "invalid grid curve point");
  return result;
}
XY GridCurve::tangent(double t) const {
  detail::require(std::isfinite(t), "invalid grid parameter");
  if (kind == Kind::line)
    return direction;
  const double a = -std::sin(t), b = std::cos(t);
  XY result{a * direction[0] + b * perpendicular[0],
            a * direction[1] + b * perpendicular[1]};
  detail::require(normalize(result) > 0, "invalid grid tangent");
  return result;
}
} // namespace nwd
