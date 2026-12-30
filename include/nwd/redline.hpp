#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Local list lookup compares the comment ID, including zero. A result is a
// redline index, not proof of a unique comment or tag across saved items.
Id first_redline_tag(std::span<const Redline> lines, uint64_t comment_id);

enum class RedlineSpace { model, sheet };
enum class RedlineCameraRule { matching_pose, legacy_view_axis };
// Compare in the same coordinate units. The legacy orthographic check
// measures the target position against the source camera's viewing line.
bool redline_cameras_compatible(
    const Camera &source, const Camera &target,
    RedlineSpace space = RedlineSpace::model,
    RedlineCameraRule rule = RedlineCameraRule::matching_pose);

// Maps saved 2D annotation points. Camera height and aspect must describe
// the intended viewport. No clipping, raster rounding or Y flip.
class RedlineMapping {
public:
  using Point = std::array<double, 2>;

private:
  Point lower_{}, extent_{}, offset_{};

public:
  explicit RedlineMapping(const Camera &, RedlineSpace = RedlineSpace::model);
  static std::optional<RedlineMapping>
  from_item(const SavedItem &, RedlineSpace = RedlineSpace::model);
  Point to_window(Point camera) const;
  Point to_camera(Point window) const;
  Point to_screen(Point camera, uint32_t width, uint32_t height) const;
  Point from_screen(Point screen, uint32_t width, uint32_t height) const;
};
} // namespace nwd
