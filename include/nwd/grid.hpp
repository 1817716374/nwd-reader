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

// Only for fully decoded grids. Native enum-only entries retain a slot.
inline bool grid_null_segment(const GridSegment &s) noexcept {
  return s.type != 2 && s.type != 5 && s.points.empty();
}

// Borrows one immutable source system. The default view uses source units.
// A transformed view keeps the same raw system and uses placed coordinates.
class GridSystemView {
  const GridSystem *system_;
  SurfaceFrame frame_;
  bool sorted_ = true;
  double scale_ = 1, max_height_ = 0;
  friend class ProjectGridPlacement;
  GridSystemView apply(const std::array<double, 16> &, double scale) const;

public:
  // Throws for nonfinite frame/levels and degenerate fitted axes.
  explicit GridSystemView(const GridSystem &);
  GridSystemView(GridSystem &&) = delete;
  GridSystemView(const GridSystem &&) = delete;
  const GridSystem &system() const noexcept { return *system_; }
  const SurfaceFrame &frame() const noexcept { return frame_; }
  // Column-major affine. Refit the frame and apply a uniform local
  // dimension scale, including for anisotropic model changes.
  GridSystemView transformed(const std::array<double, 16> &affine) const;
  double dimension_scale() const noexcept { return scale_; }
  double level_elevation(Id level) const;
  GridVerticalExtents vertical_extents(const GridLine &) const;
  std::optional<GridCurve> curve(const GridSegment &) const;
  bool sorted_levels() const noexcept { return sorted_; }
  double elevation(const std::array<double, 3> &point) const;
  GridLevelRange levels_at(double elevation) const;
  GridLevelRange levels_at(const std::array<double, 3> &point) const {
    return levels_at(elevation(point));
  }
  std::array<double, 3> point_at(Id level,
                                 const std::array<double, 2> &xy) const;
};

// Reader samples cover the two ends and parameter midpoint of each segment.
// Analytic bounds additionally include projected arc extrema.
enum class GridBoundsMode { reader_samples, analytic };
enum class GridNoLines { plane_diagonal, empty };
struct GridBoundsOptions {
  GridBoundsMode mode = GridBoundsMode::reader_samples;
  GridNoLines no_lines = GridNoLines::plane_diagonal;
  bool skip_null_segments = false;
  uint64_t max_levels = 1'000'000, max_lines = 1'000'000,
           max_segments = 1'000'000;
};
struct GridBounds {
  std::array<double, 3> minimum{1, 1, 1}, maximum{};
  // The reader uses only X for the empty test. With no lines the modern
  // fallback assigns the two plane points directly, even on rotated planes.
  bool empty() const noexcept { return minimum[0] > maximum[0]; }
};
GridBounds grid_level_bounds(const GridSystemView &, Id level,
                             GridBoundsOptions = {});
GridBounds grid_system_bounds(const GridSystemView &, GridBoundsOptions = {});

// One entry per matching project node and product block. A SceneSet may
// already contain systems also present in referenced files. Keep both.
enum class GridBindingStatus {
  bound,
  unmatched_namespace,
  ambiguous_namespace,
  outside_selection,
  incomplete_block,
  unplaced
};
struct ProjectGridBlock {
  Id source = none, block = none,
     node = none; // NWF node or individual model node
  GridBindingStatus status = GridBindingStatus::unmatched_namespace;
};
std::vector<ProjectGridBlock>
project_grid_blocks(const Project &, uint64_t max_entries = 1'000'000);

struct GridPlacementStep {
  Id reference_node = none; // occurrence carrying the NWF reference
  uint32_t flags = 0;       // evaluated model base change, zero for no update
  uint32_t input_units = 0, output_units = 0;
  std::array<double, 16> affine{};
  double scale = 1; // absolute mean of signed principal scales
};

// Borrows a decoded block in an immutable Project. Steps are applied from
// the inner reference outward. Root coordinates use root units, not meters.
class ProjectGridPlacement {
  const Grids *grids_ = nullptr;
  std::vector<GridPlacementStep> steps_;
  uint32_t root_units_ = 0;
  double meters_per_unit_ = 1;

public:
  ProjectGridPlacement(const Project &, Id node, Id block);
  ProjectGridPlacement(Project &&, Id, Id) = delete;
  ProjectGridPlacement(const Project &&, Id, Id) = delete;
  const Grids &grids() const noexcept { return *grids_; }
  std::span<const GridPlacementStep> steps() const noexcept { return steps_; }
  uint32_t root_units() const noexcept { return root_units_; }
  double meters_per_unit() const noexcept { return meters_per_unit_; }
  GridSystemView view(Id system) const;
};

// Limits apply to the complete system. A budget or arithmetic failure
// throws Error before an index can be returned.
struct GridIntersectionOptions {
  double resolution = 1e-10;
  uint64_t max_levels = 1'000'000;
  uint64_t max_lines = 1'000'000, max_segments = 1'000'000;
  uint64_t max_line_pairs = 16'000'000, max_segment_pairs = 16'000'000;
  uint64_t max_intersections = 1'000'000;
  // Also test t + 2*pi if a normalized angle precedes a wrapped arc.
  // Off by default to preserve the saved reader's direct interval test.
  bool unwrap_arc_parameters = false;
  bool skip_null_segments = false; // preserve original segment indices
};
struct GridIntersectionArm {
  Id line = none, segment = none; // segment index within this line
  double parameter = 0;
  std::array<double, 3> direction{}; // view coordinates, increasing parameter
};
struct GridIntersection {
  std::array<double, 2> xy{};
  std::array<GridIntersectionArm, 2> arms{}; // saved line order
};
struct GridIntersectionMatch {
  Id level = none, intersection = none;
  std::array<double, 3> point{}; // view coordinates
  double distance = 0;           // in the selected level's local XY plane
};

// Borrows one immutable system. Each segment-pair solution is stored once,
// even when it lies on multiple levels. Equal positions are not identities.
class GridIntersectionIndex {
  GridSystemView view_;
  struct Range {
    Id begin, end;
  };
  std::vector<Id> rank_;
  std::vector<GridIntersection> intersections_;
  std::vector<Range> ranges_;

public:
  explicit GridIntersectionIndex(GridSystemView, GridIntersectionOptions = {});
  explicit GridIntersectionIndex(const GridSystem &,
                                 GridIntersectionOptions = {});
  GridIntersectionIndex(GridSystem &&, GridIntersectionOptions = {}) = delete;
  GridIntersectionIndex(const GridSystem &&,
                        GridIntersectionOptions = {}) = delete;
  const GridSystemView &view() const noexcept { return view_; }
  std::span<const GridIntersection> intersections() const noexcept {
    return intersections_;
  }
  bool on_level(Id intersection, Id level) const;
  // Compatibility with readers that evaluated a plane point for a direction.
  // Includes the level origin. Use arm.direction for geometric tangents.
  std::array<double, 3> legacy_plane_direction(Id intersection, Id level,
                                               unsigned arm) const;
  // Arm indices for display. ASCII natural ordering by dot-separated token,
  // UTF-8 byte order for non-ASCII. Does not change source order.
  std::array<unsigned, 2> display_order(Id intersection) const;
  std::optional<GridIntersectionMatch>
  closest_on_level(Id level, const std::array<double, 3> &point) const;
  // Uses the preferred level unless locked. Invalid lock or no hits -> nullopt.
  std::optional<GridIntersectionMatch>
  closest(const std::array<double, 3> &point,
          GridRenderMode mode = GridRenderMode::above_and_below) const;
};
} // namespace nwd
