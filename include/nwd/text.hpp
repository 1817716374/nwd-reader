#pragma once
#include <nwd/reader.hpp>
namespace nwd {
// Views borrow the geometry, graph and strings. Keep their owners alive.
struct TextStyleView {
  std::optional<std::string_view> typeface;
  double font_height = 0;
  int32_t point_size = 0, weight = 0;
  uint32_t style_flags = 0, render_style = 0;
  bool italic() const noexcept { return (style_flags & 1) != 0; }
  bool underline() const noexcept { return (style_flags & 2) != 0; }
  bool strikeout() const noexcept { return (style_flags & 4) != 0; }
  bool filled() const noexcept { return render_style == 0; }
};
// Nullopt for a null ID or another class. Invalid indices/layouts throw.
std::optional<TextStyleView> text_style_fields(const ObjectGraph &, Id);
struct TextTransform {
  std::array<float, 2> scale{1, 1};
  float angle_radians = 0;
  std::array<float, 3> axis{0, 0, 1};
};
struct TextGeometryView {
  const Geometry *geometry = nullptr;
  std::optional<std::string_view> text;
  TextStyleResolution resolution;
  std::optional<TextStyleView> style;
  std::optional<TextTransform> transform;          // wire version >= 103
  std::optional<std::array<float, 2>> legacy_pair; // older, uninterpreted
  // Geometry-local min XYZ, max XYZ. Do not apply transform again.
  std::array<float, 6> bounds{};
  bool has_bounds() const noexcept;
};
// Nullopt for non-text geometry. Pass the complete child view for graph-local
// styles.
std::optional<TextGeometryView> text_geometry(const Model &, const Geometry &);
std::optional<TextGeometryView> text_geometry(const Model &,
                                              const GeometryObjectView &);
// Column-major R * diag(sx, sy, 1). Nullopt for absent or invalid placement.
std::optional<std::array<double, 16>>
text_local_matrix(const TextGeometryView &);
// Direct text occurrences only. Includes project_world_matrix (metres) and
// propagates its errors. Does not infer view-dependent billboard placement.
std::optional<std::array<double, 16>> project_text_matrix(const Project &,
                                                          Id node, Id instance);
} // namespace nwd
