#include <nwd/grid.hpp>
#include "internal.hpp"
#include "surface_frame.hpp"
#include "affine_factor.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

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
double circle_parameter(const GridCurve &curve, const XY &v) {
  constexpr double turn = 2 * std::numbers::pi;
  const auto &x = curve.direction, &y = curve.perpendicular;
  const double cosine = x[0] * v[0] + x[1] * v[1];
  const double side = y[0] * v[0] + y[1] * v[1];
  double angle = std::acos(std::clamp(cosine, -1., 1.));
  if (side < 0)
    angle = -angle;
  angle = angle < -1e-16 ? turn + angle : std::max(0., angle);
  return angle >= turn ? angle - turn : angle;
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
    max_height_ = std::max(max_height_, std::abs(levels[i].elevation));
    if (i && levels[i - 1].elevation > levels[i].elevation)
      sorted_ = false;
  }
}

GridSystemView GridSystemView::apply(const std::array<double, 16> &m,
                                     double scale) const {
  GridSystemView out = *this;
  out.frame_ = detail::transformed_surface_frame(frame_, m);
  detail::require(out.frame_.x != std::array<double, 3>{} &&
                      out.frame_.y != std::array<double, 3>{} &&
                      out.frame_.z != std::array<double, 3>{},
                  "degenerate placed grid frame");
  out.scale_ *= scale;
  detail::require(std::isfinite(out.scale_) && out.scale_ > 0,
                  "invalid grid placement scale");
  if (!system_->levels.empty()) {
    // The source extrema bound every level, regardless of saved order.
    detail::require(std::isfinite(max_height_ * out.scale_),
                    "placed grid elevation overflow");
  }
  return out;
}

GridSystemView
GridSystemView::transformed(const std::array<double, 16> &affine) const {
  const auto factors = detail::factor_affine(affine);
  detail::require(factors.value.has_value(), "invalid grid affine transform");
  const auto &s = factors.value->scales;
  return apply(affine, std::abs(((s[0] + s[1]) + s[2]) / 3));
}
double GridSystemView::level_elevation(Id level) const {
  detail::require(level < system_->levels.size(), "grid level out of range");
  return system_->levels[level].elevation * scale_;
}
GridVerticalExtents
GridSystemView::vertical_extents(const GridLine &line) const {
  auto ext = grid_vertical_extents(line);
  if (ext.lower == GridLimit::open || ext.lower == GridLimit::closed)
    ext.minimum *= scale_;
  if (ext.upper == GridLimit::open || ext.upper == GridLimit::closed)
    ext.maximum *= scale_;
  return ext;
}
std::optional<GridCurve>
GridSystemView::curve(const GridSegment &segment) const {
  auto out = grid_curve(segment);
  if (!out || scale_ == 1)
    return out;
  for (auto &v : out->origin)
    v *= scale_;
  if (out->kind == GridCurve::Kind::line) {
    out->first *= scale_;
    out->last *= scale_;
    if (!(out->last > 0) || !std::isfinite(out->last))
      return {};
  } else {
    out->radius *= scale_;
    if (!(out->radius > 0) || !std::isfinite(out->radius))
      return {};
  }
  if (!finite_point(out->origin))
    return {};
  return out;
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
  const auto it = sorted_
                      ? std::upper_bound(levels.begin(), levels.end(), h,
                                         [this](double v, const GridLevel &l) {
                                           return v < l.elevation * scale_;
                                         })
                      : std::find_if(levels.begin(), levels.end(),
                                     [this, h](const GridLevel &l) {
                                       return h < l.elevation * scale_;
                                     });
  const Id i = static_cast<Id>(it - levels.begin());
  return {i ? i - 1 : none, it == levels.end() ? none : i};
}
std::array<double, 3> GridSystemView::point_at(Id level, const XY &xy) const {
  const double height = level_elevation(level);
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
  XY end{p[2][0] - p[0][0], p[2][1] - p[0][1]};
  if (!normalize(end))
    return {};
  out.first = circle_parameter(out, x);
  out.last = circle_parameter(out, end);
  if (out.first > out.last)
    out.last += 2 * std::numbers::pi;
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

namespace {
using XYZ = std::array<double, 3>;
using detail::require;
double checked(double x) {
  require(std::isfinite(x), "nonfinite grid intersection arithmetic");
  return x;
}
XY difference(const XY &a, const XY &b) {
  return {checked(a[0] - b[0]), checked(a[1] - b[1])};
}
double dot2(const XY &a, const XY &b) {
  return checked(a[0] * b[0] + a[1] * b[1]);
}
double cross2(const XY &a, const XY &b) {
  return checked(a[0] * b[1] - a[1] * b[0]);
}
double parameter_at(const GridCurve &curve, const XY &point, bool unwrap) {
  auto d = difference(point, curve.origin);
  if (curve.kind == GridCurve::Kind::line)
    return dot2(d, curve.direction);
  require(normalize(d) > 0, "invalid grid intersection radius");
  const double t = circle_parameter(curve, d);
  constexpr double turn = 2 * std::numbers::pi;
  return unwrap && curve.last >= turn && t < curve.first ? t + turn : t;
}
XYZ grid_direction(const SurfaceFrame &frame, const GridCurve &curve,
                   double t) {
  const auto v = curve.tangent(t);
  XYZ d{};
  for (unsigned i = 0; i < 3; ++i)
    d[i] = v[0] * frame.x[i] + v[1] * frame.y[i];
  const double length =
      checked(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
  require(length > 0, "invalid grid intersection direction");
  for (auto &x : d)
    x /= length;
  return d;
}

// The resolution tests differ between the three curve combinations.
// Reproject each candidate onto both curves before testing their closed
// intervals. Keep the two roots in generation order for distance ties.
template <class Emit>
void intersect(const GridCurve &a, const GridCurve &b,
               const GridIntersectionOptions &opt, Emit emit) {
  const double tol = opt.resolution;
  auto candidate = [&](const XY &p) {
    const auto t = parameter_at(a, p, opt.unwrap_arc_parameters);
    const auto u = parameter_at(b, p, opt.unwrap_arc_parameters);
    if (t >= a.first && t <= a.last && u >= b.first && u <= b.last)
      emit(p, t, u);
  };
  const bool la = a.kind == GridCurve::Kind::line,
             lb = b.kind == GridCurve::Kind::line;
  if (la && lb) {
    const auto det = cross2(a.direction, b.direction);
    if (det * det > tol)
      candidate(
          a.point(cross2(difference(b.origin, a.origin), b.direction) / det));
    return;
  }
  if (la || lb) {
    const auto &line = la ? a : b, &circle = la ? b : a;
    const auto d = difference(line.origin, circle.origin);
    const double x = dot2(line.direction, d),
                 y = dot2(line.direction, line.direction);
    const double discriminant =
        checked(x * x - y * (dot2(d, d) - circle.radius * circle.radius));
    if (discriminant < 0)
      return;
    if (discriminant < tol) {
      candidate(line.point(-x / y));
    } else {
      const double root = std::sqrt(discriminant);
      candidate(line.point((-x - root) / y));
      candidate(line.point((root - x) / y));
    }
    return;
  }
  const auto delta = difference(b.origin, a.origin);
  const double d2 = dot2(delta, delta), d = std::sqrt(d2);
  const double r = a.radius, s = b.radius, sum = checked(r + s), diff = r - s;
  auto along = [&](double k) {
    return XY{a.origin[0] + k * delta[0], a.origin[1] + k * delta[1]};
  };
  if (d == 0)
    return; // Concentric circles have no isolated intersections.
  if (std::abs(d - sum) <= tol) {
    candidate(along(r / sum));
  } else if (std::abs(d - std::abs(diff)) <= tol) {
    if (d <= tol && std::abs(diff) <= tol)
      return;
    candidate(along(r / diff));
  } else if (d > std::abs(diff) && d < sum) {
    const auto center = along(((r * r - s * s) / d2 + 1) * .5);
    const double denom = checked(4 * d2 * d2);
    const double k =
        checked(std::sqrt(-((d2 - sum * sum) * (d2 - diff * diff)) / denom));
    const XY normal{delta[1] * k, -delta[0] * k};
    candidate({center[0] + normal[0], center[1] + normal[1]});
    candidate(difference(center, normal));
  }
}

bool digit(char x) { return x >= '0' && x <= '9'; }
unsigned char fold(unsigned char x) {
  return x >= 'a' && x <= 'z' ? x - 'a' + 'A' : x;
}
std::string_view token(std::string_view &s) {
  const auto start = s.find_first_not_of('.');
  if (start == s.npos) {
    s = {};
    return {};
  }
  s.remove_prefix(start);
  auto t = s.substr(0, s.find('.'));
  s.remove_prefix(t.size());
  return t;
}
int compare_token(std::string_view a, std::string_view b) {
  if (a.empty() || b.empty())
    return int(!a.empty()) - int(!b.empty());
  const bool na = std::all_of(a.begin(), a.end(), digit);
  const bool nb = std::all_of(b.begin(), b.end(), digit);
  if (na != nb)
    return na ? 1 : -1;
  while (!a.empty() && !b.empty()) {
    if (digit(a.front()) && digit(b.front())) {
      size_t i = 1, j = 1;
      while (i < a.size() && digit(a[i]))
        ++i;
      while (j < b.size() && digit(b[j]))
        ++j;
      if (a.front() != '0' && b.front() != '0' && i != j)
        return i < j ? -1 : 1;
      if (int cmp = a.substr(0, i).compare(b.substr(0, j)))
        return cmp;
      a.remove_prefix(i);
      b.remove_prefix(j);
    } else {
      const int x = fold(a.front()), y = fold(b.front());
      if (x != y)
        return x - y;
      a.remove_prefix(1);
      b.remove_prefix(1);
    }
  }
  return int(!a.empty()) - int(!b.empty());
}
bool label_before(std::string_view a, std::string_view b) {
  while (!a.empty() || !b.empty())
    if (int cmp = compare_token(token(a), token(b)))
      return cmp < 0;
  return false;
}

// Stable elevation order shared by intersection membership and bounds.
// Keep the common sorted case allocation-free.
class GridLevelOrder {
  const GridSystemView &view_;
  std::vector<Id> order_;
  Id bound(double h, bool upper) const {
    Id lo = 0, hi = static_cast<Id>(view_.system().levels.size());
    while (lo < hi) {
      Id mid = lo + (hi - lo) / 2;
      double x = view_.level_elevation(at(mid));
      if (x < h || (upper && x == h))
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo;
  }

public:
  explicit GridLevelOrder(const GridSystemView &view) : view_(view) {
    if (view.sorted_levels())
      return;
    const auto &levels = view.system().levels;
    order_.resize(levels.size());
    std::iota(order_.begin(), order_.end(), Id{0});
    std::sort(order_.begin(), order_.end(), [&](Id a, Id b) {
      const double x = levels[a].elevation, y = levels[b].elevation;
      return x == y ? a < b : x < y;
    });
  }
  Id at(Id index) const { return order_.empty() ? index : order_[index]; }
  void ranks(std::vector<Id> &rank) const {
    rank.resize(order_.size());
    for (Id i = 0; i < order_.size(); ++i)
      rank[order_[i]] = i;
  }
  std::pair<Id, Id> range(const GridLine &line) const {
    const auto ext = view_.vertical_extents(line);
    require(ext.contains(0).has_value(),
            "unknown or invalid grid vertical extent");
    return {ext.lower == GridLimit::unbounded
                ? Id{0}
                : bound(ext.minimum, ext.lower == GridLimit::open),
            ext.upper == GridLimit::unbounded
                ? static_cast<Id>(view_.system().levels.size())
                : bound(ext.maximum, ext.upper == GridLimit::closed)};
  }
};

XYZ plane_value(XYZ origin, const SurfaceFrame &frame, const XY &xy) {
  for (unsigned i = 0; i < 3; ++i) {
    origin[i] += xy[0] * frame.x[i];
    origin[i] += xy[1] * frame.y[i];
  }
  require(finite_point(origin), "invalid grid plane point");
  return origin;
}

void extend_grid_box(GridBounds &box, const GridBounds &other) {
  if (other.empty())
    return;
  if (box.empty()) {
    box = other;
    return;
  }
  for (unsigned i = 0; i < 3; ++i) {
    box.minimum[i] = std::min(box.minimum[i], other.minimum[i]);
    box.maximum[i] = std::max(box.maximum[i], other.maximum[i]);
  }
}

template <class Emit>
void grid_bound_points(const GridCurve &curve, const SurfaceFrame &frame,
                       GridBoundsMode mode, Emit emit) {
  emit(curve.point(curve.first));
  emit(curve.midpoint());
  emit(curve.point(curve.last));
  if (mode != GridBoundsMode::analytic || curve.kind != GridCurve::Kind::arc)
    return;
  // For each world axis the variable term is A cos(t) + B sin(t).
  constexpr double pi = std::numbers::pi;
  for (unsigned i = 0; i < 3; ++i) {
    const double a =
        curve.direction[0] * frame.x[i] + curve.direction[1] * frame.y[i];
    const double b = curve.perpendicular[0] * frame.x[i] +
                     curve.perpendicular[1] * frame.y[i];
    require(std::isfinite(a) && std::isfinite(b), "invalid projected grid arc");
    if (a == 0 && b == 0)
      continue;
    const double peak = std::atan2(b, a);
    for (double t : {peak, peak + pi}) {
      if (t < 0)
        t += 2 * pi;
      if (t < curve.first)
        t += 2 * pi;
      if (t >= curve.first && t <= curve.last)
        emit(curve.point(t));
    }
  }
}

GridBounds bounds_for_grid(const GridSystemView &view, Id level,
                           GridBoundsOptions opt) {
  const auto &system = view.system();
  const auto &lines = system.lines;
  const auto count = system.levels.size();
  require(count <= opt.max_levels, "grid level limit");
  require(lines.size() <= opt.max_lines, "grid line limit");
  const bool all = level == none;
  GridBounds box;
  if (!count)
    return box;
  if (lines.empty()) {
    if (opt.no_lines == GridNoLines::empty ||
        opt.mode == GridBoundsMode::analytic)
      return box;
    auto diagonal = [&](Id i) {
      const auto origin = view.point_at(i, {});
      return GridBounds{origin, plane_value(origin, view.frame(), {10, 10})};
    };
    if (!all)
      return diagonal(level);
    for (Id i = 0; i < count; ++i)
      extend_grid_box(box, diagonal(i));
    return box;
  }

  std::optional<GridLevelOrder> order;
  if (all)
    order.emplace(view);
  uint64_t remaining = opt.max_segments;
  for (const auto &line : lines) {
    require(line.segments.size() <= remaining, "grid segment limit");
    remaining -= line.segments.size();
    if (line.segments.empty())
      continue;
    Id first = level, last = level;
    if (all) {
      auto [lo, hi] = order->range(line);
      if (lo >= hi)
        continue;
      // Each coordinate is monotone in elevation for a fixed curve point.
      // Only the extreme participating floors can expand the system box.
      first = order->at(lo);
      last = order->at(hi - 1);
    } else {
      const auto cuts =
          view.vertical_extents(line).contains(view.level_elevation(level));
      require(cuts.has_value(), "unknown or invalid grid vertical extent");
      if (!*cuts)
        continue;
    }
    const auto bottom = view.point_at(first, {});
    const auto top = first == last ? bottom : view.point_at(last, {});
    auto add = [&](const XYZ &origin, const XY &xy) {
      auto p = plane_value(origin, view.frame(), xy);
      extend_grid_box(box, {p, p});
    };
    for (const auto &segment : line.segments) {
      if (opt.skip_null_segments && grid_null_segment(segment))
        continue;
      const auto curve = view.curve(segment);
      require(curve.has_value(), "invalid grid segment in bounds");
      grid_bound_points(*curve, view.frame(), opt.mode, [&](const XY &xy) {
        add(bottom, xy);
        if (first != last)
          add(top, xy);
      });
    }
  }
  return box;
}
} // namespace
GridBounds grid_level_bounds(const GridSystemView &view, Id level,
                             GridBoundsOptions opt) {
  require(level < view.system().levels.size(), "grid level out of range");
  return bounds_for_grid(view, level, opt);
}
GridBounds grid_system_bounds(const GridSystemView &view,
                              GridBoundsOptions opt) {
  return bounds_for_grid(view, none, opt);
}

GridIntersectionIndex::GridIntersectionIndex(const GridSystem &system,
                                             GridIntersectionOptions opt)
    : GridIntersectionIndex(GridSystemView(system), opt) {}
GridIntersectionIndex::GridIntersectionIndex(GridSystemView view,
                                             GridIntersectionOptions opt)
    : view_(view) {
  const auto &system = view_.system();
  require(std::isfinite(opt.resolution) && opt.resolution > 0,
          "invalid grid resolution");
  const auto &lines = system.lines;
  const auto &levels = system.levels;
  require(lines.size() < none && lines.size() <= opt.max_lines,
          "grid line limit");
  require(levels.size() <= opt.max_levels, "grid level limit");
  if (levels.empty())
    return;
  GridLevelOrder order(view_);
  order.ranks(rank_);
  struct Line {
    Id index;
    Range range;
    size_t start, count;
  };
  std::vector<Line> active;
  std::vector<GridCurve> curves;
  std::vector<Id> saved_indices;
  uint64_t segments = 0;
  for (Id i = 0; i < lines.size(); ++i) {
    const auto &line = lines[i];
    require(line.segments.size() < none &&
                line.segments.size() <= opt.max_segments - segments,
            "grid segment limit");
    segments += line.segments.size();
    if (line.segments.empty())
      continue;
    auto [lo, hi] = order.range(line);
    Range range{lo, hi};
    if (range.begin >= range.end)
      continue;
    const auto start = curves.size();
    for (Id j = 0; j < line.segments.size(); ++j) {
      const auto &segment = line.segments[j];
      if (opt.skip_null_segments) {
        if (grid_null_segment(segment))
          continue;
        saved_indices.push_back(j);
      }
      auto curve = view_.curve(segment);
      require(curve.has_value(), "invalid grid segment in intersection index");
      curves.push_back(*curve);
    }
    if (curves.size() != start)
      active.push_back({i, range, start, curves.size() - start});
  }
  auto saved = [&](const Line &line, Id local) {
    return opt.skip_null_segments ? saved_indices[line.start + local] : local;
  };
  uint64_t pairs = 0;
  require(active.empty() || uint64_t(active.size()) * (active.size() - 1) / 2 <=
                                opt.max_line_pairs,
          "grid line pair limit");
  for (size_t i = 0; i < active.size(); ++i) {
    const auto &a = active[i];
    for (size_t j = i + 1; j < active.size(); ++j) {
      const auto &b = active[j];
      Range range{std::max(a.range.begin, b.range.begin),
                  std::min(a.range.end, b.range.end)};
      if (range.begin >= range.end)
        continue;
      const uint64_t cost = uint64_t(a.count) * b.count;
      require(cost <= opt.max_segment_pairs - pairs, "grid segment pair limit");
      pairs += cost;
      for (Id k = 0; k < a.count; ++k)
        for (Id l = 0; l < b.count; ++l) {
          const auto &x = curves[a.start + k], &y = curves[b.start + l];
          intersect(x, y, opt, [&](const XY &p, double t, double u) {
            require(intersections_.size() < opt.max_intersections &&
                        intersections_.size() < none,
                    "grid intersection count limit");
            GridIntersection hit;
            hit.xy = p;
            hit.arms[0] = {a.index, saved(a, k), t,
                           grid_direction(view_.frame(), x, t)};
            hit.arms[1] = {b.index, saved(b, l), u,
                           grid_direction(view_.frame(), y, u)};
            intersections_.push_back(hit);
            ranges_.push_back(range);
          });
        }
    }
  }
}

bool GridIntersectionIndex::on_level(Id index, Id level) const {
  require(index < ranges_.size(), "grid intersection out of range");
  require(level < view_.system().levels.size(), "grid level out of range");
  const auto rank = rank_.empty() ? level : rank_[level];
  return ranges_[index].begin <= rank && rank < ranges_[index].end;
}
XYZ GridIntersectionIndex::legacy_plane_direction(Id index, Id level,
                                                  unsigned arm) const {
  require(arm < 2, "grid intersection arm out of range");
  require(on_level(index, level), "grid intersection absent on level");
  const auto &ref = intersections_[index].arms[arm];
  const auto &source = view_.system().lines[ref.line].segments[ref.segment];
  const auto curve = view_.curve(source);
  require(curve.has_value(), "invalid grid intersection curve");
  const auto xy = curve->tangent(ref.parameter);
  auto v = plane_value(view_.point_at(level, {}), view_.frame(), xy);
  const double length =
      checked(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
  if (length == 0)
    return {};
  for (auto &x : v)
    x /= length;
  return v;
}
std::array<unsigned, 2> GridIntersectionIndex::display_order(Id index) const {
  require(index < intersections_.size(), "grid intersection out of range");
  const auto &lines = view_.system().lines;
  const auto &arms = intersections_[index].arms;
  const bool ordered =
      label_before(lines[arms[0].line].label, lines[arms[1].line].label);
  return ordered ? std::array<unsigned, 2>{0, 1}
                 : std::array<unsigned, 2>{1, 0};
}
std::optional<GridIntersectionMatch>
GridIntersectionIndex::closest_on_level(Id level, const XYZ &point) const {
  const auto origin = view_.point_at(level, {});
  const auto &frame = view_.frame();
  XY xy{};
  for (unsigned i = 0; i < 3; ++i) {
    const double d = point[i] - origin[i];
    xy[0] += d * frame.x[i];
    xy[1] += d * frame.y[i];
  }
  require(finite_point(xy), "invalid grid projection");
  GridIntersectionMatch best;
  const Id rank = rank_.empty() ? level : rank_[level];
  for (Id i = 0; i < ranges_.size(); ++i) {
    if (rank < ranges_[i].begin || rank >= ranges_[i].end)
      continue;
    const auto delta = difference(xy, intersections_[i].xy);
    double distance = std::sqrt(dot2(delta, delta));
    if (best.intersection == none || distance < best.distance) {
      best.intersection = i;
      best.distance = distance;
    }
  }
  if (best.intersection == none)
    return {};
  best.level = level;
  best.point = view_.point_at(level, intersections_[best.intersection].xy);
  return best;
}
std::optional<GridIntersectionMatch>
GridIntersectionIndex::closest(const XYZ &point, GridRenderMode mode) const {
  require(mode >= GridRenderMode::above_and_below &&
              mode <= GridRenderMode::locked,
          "unknown grid render mode");
  const Id level = mode == GridRenderMode::locked
                       ? grid_locked_level(view_.system())
                       : view_.levels_at(point).preferred();
  if (level == none)
    return {};
  return closest_on_level(level, point);
}
} // namespace nwd
