#include <nwd/text.hpp>
#include "matrix4.hpp"
#include "rotation.hpp"
#include <bit>
#include <cmath>
namespace nwd {
using detail::require;
using detail::matrix4::Matrix;
std::optional<TextStyleView> text_style_fields(const ObjectGraph &graph,
                                               Id id) {
  if (id == none)
    return {};
  const auto &o = graph.objects.at(id);
  if (o.type != 102)
    return {};
  require(o.strings.size() == 1 && o.numbers.size() == 1 &&
              o.integers.size() == 4,
          "invalid text style fields");
  TextStyleView style;
  if (o.strings[0] != none)
    style.typeface = resolve_string(graph, o.strings[0]);
  style.font_height = o.numbers[0];
  style.point_size = std::bit_cast<int32_t>(o.integers[0]);
  style.weight = std::bit_cast<int32_t>(o.integers[1]);
  style.style_flags = o.integers[2];
  style.render_style = o.integers[3];
  return style;
}
bool TextGeometryView::has_bounds() const noexcept {
  for (unsigned i = 0; i < 3; ++i)
    if (!std::isfinite(bounds[i]) || !std::isfinite(bounds[i + 3]) ||
        bounds[i] > bounds[i + 3])
      return false;
  return true;
}
static TextGeometryView describe_text(const Geometry &g,
                                      TextStyleResolution style) {
  const auto *f = g.text_fields.get();
  require(f && (f->parameter_count == 8 || f->parameter_count == 12),
          "invalid text geometry fields");
  TextGeometryView t;
  t.geometry = &g;
  if (!f->text_is_null)
    t.text = g.text;
  t.resolution = style;
  if (style.status == TextStyleStatus::resolved)
    t.style = text_style_fields(*style.graph, style.object);
  const auto &p = g.parameters;
  if (f->parameter_count == 8)
    t.legacy_pair = std::array{p[0], p[1]};
  else
    t.transform = TextTransform{{p[0], p[1]}, p[2], {p[3], p[4], p[5]}};
  std::copy_n(p.begin() + f->parameter_count - 6, 6, t.bounds.begin());
  return t;
}
std::optional<TextGeometryView> text_geometry(const Model &m,
                                              const Geometry &g) {
  if (g.type != 103)
    return {};
  return describe_text(g, resolve_text_style(m, g));
}
std::optional<TextGeometryView> text_geometry(const Model &m,
                                              const GeometryObjectView &v) {
  if (!v.special || v.special->type != 103)
    return {};
  return describe_text(*v.special, resolve_graph_text_style(m, v));
}
std::optional<Matrix> text_local_matrix(const TextGeometryView &t) {
  const auto transform = t.effective_transform();
  if (!transform)
    return {};
  const auto &[scale, angle, axis] = *transform;
  if (!std::isfinite(scale[0]) || !std::isfinite(scale[1]) ||
      !std::isfinite(angle))
    return {};
  auto m = detail::matrix4::identity();
  if (angle != 0) {
    const double x = axis[0], y = axis[1], z = axis[2];
    const double norm = std::sqrt(x * x + y * y + z * z);
    if (!std::isfinite(norm) || norm == 0)
      return {};
    const double k = std::sin(angle * 0.5) / norm;
    const auto r =
        detail::quaternion_matrix({x * k, y * k, z * k, std::cos(angle * 0.5)});
    for (unsigned col = 0; col < 3; ++col)
      std::copy_n(r.begin() + 3 * col, 3, m.begin() + 4 * col);
  }
  for (unsigned col = 0; col < 2; ++col)
    for (unsigned row = 0; row < 3; ++row)
      m[4 * col + row] *= scale[col];
  return m;
}
std::optional<TextLayoutEstimate>
estimate_text_layout(const TextGeometryView &t, double max_relative_error) {
  require(std::isfinite(max_relative_error) && max_relative_error >= 0,
          "invalid text layout tolerance");
  if (!t.has_bounds())
    return {};
  const auto matrix = text_local_matrix(t);
  if (!matrix)
    return {};
  const auto &m = *matrix;
  // A linear transform of a rectangle is centrally symmetric, as is its AABB.
  // Project the centre onto the two orthogonal (possibly mirrored) columns.
  double x = 0, y = 0, xx = 0, yy = 0, largest = 0;
  for (unsigned i = 0; i < 3; ++i) {
    const double a = t.bounds[i], b = t.bounds[i + 3], c = (a + b) * .5;
    x += m[i] * c;
    y += m[4 + i] * c;
    xx += m[i] * m[i];
    yy += m[4 + i] * m[4 + i];
    largest = std::max({largest, std::abs(a), std::abs(b)});
  }
  if (xx == 0 || yy == 0)
    return {};
  TextLayoutEstimate result;
  result.width = 2 * x / xx;
  result.height = (8. / 3.) * y / yy;
  if (result.width < 0 || result.height < 0)
    return {};
  double error = 0;
  for (unsigned i = 0; i < 3; ++i) {
    const double u = m[i] * result.width, v = m[i + 4] * result.height;
    result.baseline_end[i] = u;
    const double lo = std::min(0., u) + std::min(-.25 * v, v);
    const double hi = std::max(0., u) + std::max(-.25 * v, v);
    error = std::max(
        {error, std::abs(t.bounds[i] - lo), std::abs(t.bounds[i + 3] - hi)});
  }
  if (largest > 0)
    result.relative_error = error / largest;
  if (result.relative_error > max_relative_error)
    return {};
  return result;
}
std::optional<Matrix> project_text_matrix(const Project &p, Id node,
                                          Id instance) {
  const auto &n = p.nodes.at(node);
  const auto &s = p.sources.at(n.source);
  require(s.scene && n.model != none, "text target is not a model");
  const auto &m = s.scene->models.at(n.model);
  const Id ref = m.instances.at(instance).geometry_reference;
  if (ref == none)
    return {};
  const Id id = m.geometry_references.at(ref).geometry;
  if (id == none)
    return {};
  const auto t = text_geometry(m, m.geometries.at(id));
  if (!t)
    return {};
  const auto local = text_local_matrix(*t);
  if (!local)
    return {};
  auto world = detail::matrix4::multiply(
      project_world_matrix(p, node, instance), *local);
  for (double value : world)
    if (!std::isfinite(value))
      return {};
  return world;
}
} // namespace nwd
