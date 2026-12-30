#pragma once
#include <nwd/reader.hpp>

namespace nwd {
enum class GridLimit { closed, open, unbounded, unknown };
struct GridVerticalExtents {
  double minimum = 0, maximum = 0; // saved values, ignored on unbounded sides
  GridLimit lower = GridLimit::unknown, upper = GridLimit::unknown;
  // Unknown encoding, nonfinite query or nonfinite bounded end -> nullopt.
  std::optional<bool> contains(double elevation) const noexcept;
};
GridVerticalExtents grid_vertical_extents(const GridLine &) noexcept;
std::optional<bool> grid_cuts_level(const GridLine &,
                                    const GridLevel &) noexcept;

enum class GridRenderMode {
  above_and_below,
  above,
  below,
  all,
  locked,
  unknown
};
// Absent fields use the pre-401 defaults. An explicit invalid or negative
// index returns none. Indices are local to their owning block or system.
GridRenderMode grid_render_mode(const Grids &) noexcept;
Id grid_active_system(const Grids &) noexcept;
Id grid_locked_level(const GridSystem &) noexcept;

struct GridLevelRange {
  Id below = none; // last before the first strictly higher level
  Id above = none; // first strictly higher level in saved order
  Id preferred() const noexcept { return below == none ? above : below; }
};

// Borrows one immutable system. Build once per system. The frame and points
// use the source document's coordinates and units, before project placement.
class GridSystemView {
  const GridSystem *system_;
  SurfaceFrame frame_;
  bool sorted_ = true;

public:
  // Throws for nonfinite frame/levels and degenerate fitted axes.
  explicit GridSystemView(const GridSystem &);
  GridSystemView(GridSystem &&) = delete;
  GridSystemView(const GridSystem &&) = delete;
  const GridSystem &system() const noexcept { return *system_; }
  const SurfaceFrame &frame() const noexcept { return frame_; }
  bool sorted_levels() const noexcept { return sorted_; }
  double elevation(const std::array<double, 3> &point) const;
  GridLevelRange levels_at(double elevation) const;
  GridLevelRange levels_at(const std::array<double, 3> &point) const {
    return levels_at(elevation(point));
  }
  std::array<double, 3> point_at(Id level,
                                 const std::array<double, 2> &xy) const;
};

// Straight segment parameters are distances from the start. Circular
// parameters are radians measured counterclockwise from the first radius.
// An arc uses the end point for direction only. Original points stay intact.
struct GridCurve {
  enum class Kind { line, arc };
  Kind kind = Kind::line;
  std::array<double, 2> origin{};    // line start or circle center
  std::array<double, 2> direction{}; // unit line direction or first radius axis
  std::array<double, 2> perpendicular{}; // fitted second axis (arcs only)
  double radius = 0;
  double first = 0, last = 0;
  std::array<double, 2> point(double parameter) const;
  std::array<double, 2> tangent(double parameter) const;
  std::array<double, 2> midpoint() const {
    return point(first + (last - first) * .5);
  }
  // Outward directions point away from the segment interior.
  std::array<double, 2> start_direction() const {
    const auto v = tangent(first);
    return {-v[0], -v[1]};
  }
  std::array<double, 2> end_direction() const { return tangent(last); }
};
// Unknown type, wrong point count, zero direction or invalid arithmetic
// returns nullopt. A coincident pair of arc endpoints does not imply a turn.
std::optional<GridCurve> grid_curve(const GridSegment &) noexcept;
} // namespace nwd
