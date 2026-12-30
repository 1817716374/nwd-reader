#include "studio_points.hpp"

namespace nwd {
namespace {
using Vector = std::array<double, 3>;
using Normal = std::array<float, 3>;
Normal unit(const Vector &v) {
  double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (!length)
    return {};
  return {static_cast<float>(v[0] / length), static_cast<float>(v[1] / length),
          static_cast<float>(v[2] / length)};
}
Vector edge(const Normal &p, const Normal &q) {
  return {double(q[0]) - p[0], double(q[1]) - p[1], double(q[2]) - p[2]};
}
struct Group {
  uint32_t mask;
  Vector sum;
};
} // namespace

std::vector<StudioCornerNormals> studio_corner_normals(const StudioMesh &mesh) {
  using detail::require;
  require(mesh.vertices.size() <= 65535 && mesh.faces.size() <= 65535 &&
              (mesh.smoothing.empty() ||
               mesh.smoothing.size() == mesh.faces.size()),
          "invalid 3DS normal input");
  if (mesh.faces.empty())
    return {};
  auto points = detail::studio_local_points(mesh);
  std::vector<StudioCornerNormals> result(mesh.faces.size());
  std::vector<Vector> areas(mesh.faces.size());
  std::vector<Id> offsets(points.size() + 1);
  for (Id i = 0; i < mesh.faces.size(); ++i) {
    const auto &f = mesh.faces[i];
    for (auto v : f)
      require(v < points.size(), "invalid 3DS normal vertex");
    auto a = edge(points[f[0]], points[f[1]]),
         b = edge(points[f[0]], points[f[2]]);
    auto &area = areas[i];
    area = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]};
    if (mesh.smoothing.empty() || !mesh.smoothing[i]) {
      result[i].fill(unit(area));
      continue;
    }
    if (area != Vector{})
      for (auto v : f)
        ++offsets[v + 1];
  }
  for (size_t i = 1; i < offsets.size(); ++i)
    offsets[i] += offsets[i - 1];
  if (!offsets.back())
    return result;
  // Bucket the original corners by vertex ID across all material parts.
  // Equal coordinates on different IDs may denote a deliberate seam.
  std::vector<Id> corners(offsets.back());
  auto cursor = offsets;
  for (Id i = 0; i < mesh.faces.size(); ++i)
    if (mesh.smoothing[i] && areas[i] != Vector{})
      for (Id k = 0; k < 3; ++k)
        corners[cursor[mesh.faces[i][k]]++] = 3 * i + k;

  // Masks stay disjoint. A face with several bits can join groups that
  // were previously separate. Each area vector contributes exactly once.
  std::array<Group, 32> groups;
  std::array<Normal, 32> normals;
  for (size_t v = 0; v < points.size(); ++v) {
    unsigned count = 0;
    auto range =
        std::span(corners).subspan(offsets[v], offsets[v + 1] - offsets[v]);
    for (auto c : range) {
      Group merged{mesh.smoothing[c / 3], areas[c / 3]};
      for (unsigned i = 0; i < count;) {
        if (!(merged.mask & groups[i].mask)) {
          ++i;
          continue;
        }
        merged.mask |= groups[i].mask;
        for (unsigned k = 0; k < 3; ++k)
          merged.sum[k] += groups[i].sum[k];
        groups[i] = groups[--count];
      }
      groups[count++] = merged;
    }
    for (unsigned i = 0; i < count; ++i)
      normals[i] = unit(groups[i].sum);
    for (auto c : range)
      for (unsigned i = 0; i < count; ++i)
        if (groups[i].mask & mesh.smoothing[c / 3]) {
          result[c / 3][c % 3] = normals[i];
          break;
        }
  }
  return result;
}
} // namespace nwd
