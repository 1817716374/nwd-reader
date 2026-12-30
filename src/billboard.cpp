#include <nwd/billboard.hpp>
#include "matrix4.hpp"
#include "rotation.hpp"
#include <cmath>

namespace nwd {
namespace {
using Vec = std::array<double, 3>;
using detail::require;
using detail::matrix4::Matrix;
double dot(const Vec &a, const Vec &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec cross(const Vec &a, const Vec &b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
          a[0] * b[1] - a[1] * b[0]};
}
double length(const Vec &v) { return std::sqrt(dot(v, v)); }
Vec unit(Vec v) {
  const double len = length(v);
  require(std::isfinite(len) && len > 0, "invalid billboard direction");
  for (auto &x : v)
    x /= len;
  return v;
}
Vec direction(const Matrix &m, const Vec &v) {
  Vec result;
  for (unsigned i = 0; i < 3; ++i)
    result[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2];
  return unit(result);
}
void check_matrix(const Matrix &m) {
  for (double x : m)
    require(std::isfinite(x), "nonfinite billboard placement");
  require(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1,
          "non-affine billboard placement");
}
} // namespace
BillboardViewAxes billboard_view_axes(const Camera &camera) {
  const auto &q = camera.orientation;
  double norm = 0;
  for (double x : q)
    norm += x * x;
  require(std::isfinite(norm) && norm > 0,
          "invalid billboard camera orientation");
  const auto r = detail::quaternion_matrix(q);
  return {unit({-r[6], -r[7], -r[8]}), unit({r[3], r[4], r[5]})};
}
BillboardPlacement billboard_placement(const BillboardFields &fields,
                                       const BillboardViewAxes &view,
                                       double resolution) {
  require(std::isfinite(resolution) && resolution > 0 && resolution < 1,
          "invalid billboard resolution");
  const auto &up = fields.up, &right = fields.right;
  require(std::abs(length(up) - 1) <= 1e-10 &&
              std::abs(length(right) - 1) <= 1e-10,
          "invalid saved billboard unit vector");
  BillboardPlacement out;
  Vec target = cross(unit(view.direction), up);
  if (length(target) < resolution) {
    target = cross(unit(view.up), up);
    out.used_view_up = true;
  }
  out.facing_right = unit(target);
  out.matrix = detail::matrix4::identity();
  const double d = dot(right, out.facing_right);
  if (1 - d < resolution)
    return out;
  Vec axis;
  double sine = 1, cosine = 0;
  if (1 + d < resolution) {
    out.rotation = BillboardRotation::half_turn;
    axis = cross(right, {1, 0, 0});
    if (length(axis) < resolution)
      axis = cross(right, {0, 1, 0});
  } else {
    out.rotation = BillboardRotation::general;
    axis = cross(right, out.facing_right);
    sine = std::sqrt((1 - d) * .5);
    cosine = std::sqrt((1 + d) * .5);
  }
  axis = unit(axis);
  const auto r = detail::quaternion_matrix(
      {axis[0] * sine, axis[1] * sine, axis[2] * sine, cosine});
  for (unsigned i = 0; i < 3; ++i)
    std::copy_n(r.begin() + 3 * i, 3, out.matrix.begin() + 4 * i);
  return out;
}
std::optional<BillboardOccurrence> project_billboard(const Project &p, Id node,
                                                     Id instance,
                                                     const Camera &camera,
                                                     double resolution) {
  const auto &n = p.nodes.at(node);
  const auto &s = p.sources.at(n.source);
  require(s.scene && n.model != none, "billboard target is not a model");
  const auto &m = s.scene->models.at(n.model);
  Id ref = m.instances.at(instance).geometry_reference;
  if (ref == none)
    return {};
  Id id = m.geometry_references.at(ref).geometry;
  if (id == none)
    return {};
  const auto &g = m.geometries.at(id);
  if (g.type != 101)
    return {};
  BillboardOccurrence out;
  out.node = node;
  out.instance = instance;
  out.geometry = id;
  out.root = &g;
  out.child = out.leaf = billboard_child(m, g);
  out.depth = 1;
  while (out.leaf.special && out.leaf.special->type == 101) {
    require(out.depth <= out.leaf.graph->objects.size(),
            "cyclic billboard child");
    ++out.depth;
    out.leaf = billboard_child(out.leaf);
  }
  const auto world = project_world_matrix(p, node, instance);
  check_matrix(world);
  auto local = detail::matrix4::inverse(world);
  auto axes = billboard_view_axes(camera);
  axes.direction = direction(local, axes.direction);
  axes.up = direction(local, axes.up);
  out.placement = billboard_placement(*g.billboard, axes, resolution);
  out.child_to_world = detail::matrix4::multiply(world, out.placement.matrix);
  check_matrix(out.child_to_world);
  return out;
}
} // namespace nwd
