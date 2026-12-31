#pragma once
#include "reader.hpp"

namespace nwd {
// Derived from the saved SVO and primary bounds by exact subdivision.
// Node numbers belong to this index only, never to chunk 3.
struct RcsSpatialNode {
  std::array<Id, 8> children{none, none, none, none, none, none, none, none};
  Id voxel = none; // original descriptor index at a terminal cell
};
struct RcsSpatialPoint {
  Id voxel = none, point = none;
  RcsRawPoint value;
};
class RcsSpatialIndex {
  RcsReader reader_;
  std::vector<RcsSpatialNode> nodes_;
  std::array<uint32_t, 32> counts_{};
  std::optional<bool> matches_;

public:
  // The mapping is shared. Reject duplicate, overlapping or off-grid cells.
  explicit RcsSpatialIndex(RcsReader reader, uint32_t max_nodes = 4000000);
  const RcsReader &reader() const noexcept { return reader_; }
  std::span<const RcsSpatialNode> nodes() const noexcept { return nodes_; }
  const std::array<uint32_t, 32> &level_counts() const noexcept { return counts_; }
  // Empty when chunk 3 is absent. A match establishes counts only.
  std::optional<bool> matches_umbrella_counts() const noexcept { return matches_; }
  // Closed, scan-local XYZ range. Includes flagged points. Return false to stop.
  // Uses the saved tree to prune cells. Expects spatially consistent input.
  bool visit_points(const std::array<double, 6> &bounds,
                    const std::function<bool(const RcsSpatialPoint &)> &visitor) const;
};
} // namespace nwd
