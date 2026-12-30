#pragma once
#include <nwd/reader.hpp>
namespace nwd {
enum class TextGlyphMode { polygons, lines, unknown };
// Views borrow the geometry, graph and strings. Keep their owners alive.
struct TextStyleView {
  std::optional<std::string_view> typeface;
  double font_height = 0;
  int32_t point_size = 0, weight = 0;
  uint32_t style_flags = 0, render_style = 0;
  bool italic() const noexcept { return (style_flags & 1) != 0; }
  bool underline() const noexcept { return (style_flags & 2) != 0; }
  bool strikeout() const noexcept { return (style_flags & 4) != 0; }
  TextGlyphMode glyph_mode() const noexcept {
    if (render_style == 0)
      return TextGlyphMode::polygons;
    if (render_style == 1)
      return TextGlyphMode::lines;
    return TextGlyphMode::unknown;
  }
  bool filled() const noexcept {
    return glyph_mode() == TextGlyphMode::polygons;
  }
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
  // Pre-103 readers discard the saved pair, retaining the constructor's
  // unit scale and zero rotation. Keep the saved transform separate.
  std::optional<TextTransform> effective_transform() const noexcept {
    if (!transform && legacy_pair)
      return TextTransform{};
    return transform;
  }
};
// Nullopt for non-text geometry. Pass the complete child view for graph-local
// styles.
std::optional<TextGeometryView> text_geometry(const Model &, const Geometry &);
std::optional<TextGeometryView> text_geometry(const Model &,
                                              const GeometryObjectView &);
// Column-major R * diag(sx, sy, 1). Identity for the legacy pair.
// Nullopt for absent or invalid placement.
std::optional<std::array<double, 16>>
text_local_matrix(const TextGeometryView &);
// Estimate the pre-transform layout rectangle [0,width] x [-height/4,height]
// from a saved box. This is not the font height or a glyph outline.
struct TextLayoutEstimate {
  double width = 0, height = 0;
  std::array<double, 3> baseline_end{}; // geometry-local, measured from (0,0,0)
  double relative_error =
      0; // max box discrepancy / max absolute saved coordinate
};
// Nullopt for missing, singular or inconsistent data. The fit tests only the
// effective scale/rotation model. An original shear is not generally recoverable.
std::optional<TextLayoutEstimate>
estimate_text_layout(const TextGeometryView &,
                     double max_relative_error = 1e-5);
// Direct text occurrences only. Includes project_world_matrix (metres) and
// propagates its errors. Does not infer view-dependent billboard placement.
std::optional<std::array<double, 16>> project_text_matrix(const Project &,
                                                          Id node, Id instance);
} // namespace nwd
