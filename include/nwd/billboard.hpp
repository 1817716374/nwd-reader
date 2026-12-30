#pragma once
#include <nwd/reader.hpp>

namespace nwd {
struct BillboardViewAxes {
  std::array<double, 3> direction, up;
};
// Camera -Z and +Y in the camera's parent frame. Position and lens are unused.
BillboardViewAxes billboard_view_axes(const Camera &);
enum class BillboardRotation { identity, general, half_turn };
struct BillboardPlacement {
  std::array<double, 3> facing_right{};
  std::array<double, 16> matrix{}; // child to billboard, column-major
  BillboardRotation rotation = BillboardRotation::identity;
  bool used_view_up = false;
};
// Both inputs are in geometry coordinates. The saved unit vectors must be
// finite and unit length. The fallback up direction is only read when needed.
BillboardPlacement billboard_placement(const BillboardFields &,
                                       const BillboardViewAxes &,
                                       double resolution = 1e-10);

struct BillboardOccurrence {
  Id node = none, instance = none, geometry = none;
  const Geometry *root = nullptr;
  GeometryObjectView child, leaf; // borrowed, possibly null
  size_t depth = 0;
  BillboardPlacement placement;
  std::array<double, 16>
      child_to_world{}; // metres, before any text-local matrix
};
// Simple primitive traversal applies the outer view once. Nested wrappers
// retain their graph identities and forward their child without a second view.
// Pass a camera already expressed in project coordinates. Nullopt for non-
// billboard instances. Invalid axes, transforms and graph references throw.
std::optional<BillboardOccurrence> project_billboard(const Project &, Id node,
                                                     Id instance,
                                                     const Camera &,
                                                     double resolution = 1e-10);
} // namespace nwd
