#pragma once
#include "rcp_octree.hpp"

namespace nwd {
struct RcpSelectionPlane {
  RcpSelectionPoint normal{};
  double d = 0;
  Id xml_node = none;
  bool default_plane = false; // zero source normal selects the XY plane
  // Unit normal. The plane equation is normal dot p + d = 0.
  double signed_distance(RcpSelectionPoint p) const noexcept;
};
struct RcpSelectionCylinder {
  RcpSelectionPoint center{}, axis{};
  double radius = 0;
  Id xml_node = none;
};
struct RcpSelectionVolume {
  enum class VertexSource { stored, derived, degenerate };
  Id xml_node = none;
  std::array<RcpSelectionPlane, 5> planes{};
  VertexSource source = VertexSource::degenerate;
  // Each triplet is one end of the selection volume. No coordinates for a
  // singular reconstruction.
  std::optional<std::array<RcpSelectionPoint, 6>> vertices;
};
// Compiles one leaf in shape coordinates. Composite operations, limits,
// scan placement and inversion remain separate. Owns the geometry.
class RcpSelectionGeometry {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpSelectionGeometry(const RcpSelectionIndex &, Id selection,
                       RcpOctreeOptions = {});
  RcpSelection::Kind kind() const noexcept;
  Id xml_node() const noexcept;
  const RcpSelectionOctree *octree() const noexcept;
  const RcpSelectionSpheres *spheres() const noexcept;
  const RcpSelectionCylinder *cylinder() const noexcept;
  // For a single plane or a multi-plane selection. Volume faces live in
  // volumes().
  std::span<const RcpSelectionPlane> planes() const noexcept;
  std::optional<double> plane_distance_limit() const noexcept;
  std::span<const RcpSelectionVolume> volumes() const noexcept;
  RcpFilterResult point(RcpSelectionPoint p) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};
// Decode an individual group, including clip and CommonProperties limits.
std::vector<RcpSelectionPlane> rcp_selection_planes(const RcpSelectionIndex &,
                                                    Id plane_group);
} // namespace nwd
