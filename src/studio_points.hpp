#pragma once
#include "matrix4.hpp"
#include "nwd/studio.hpp"

namespace nwd::detail {
// Keep the exact stored points separate from the rounded local palette.
// The geometry projection and derived normals must use identical vertices.
inline std::vector<std::array<float, 3>>
studio_local_points(const StudioMesh &mesh) {
  const auto inv = matrix4::inverse(mesh.frame);
  std::vector<std::array<float, 3>> points;
  points.reserve(mesh.vertices.size());
  for (const auto &p : mesh.vertices) {
    auto &v = points.emplace_back();
    for (unsigned j = 0; j < 3; ++j) {
      v[j] = static_cast<float>(inv[j] * p[0] + inv[4 + j] * p[1] +
                                inv[8 + j] * p[2] + inv[12 + j]);
      require(std::isfinite(v[j]), "3DS local vertex overflow");
    }
  }
  return points;
}
} // namespace nwd::detail
