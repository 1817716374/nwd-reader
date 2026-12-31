#pragma once
#include "reader.hpp"

namespace nwd {
// Column-major transforms for RcsRawPoint::position (already scan-local).
// The RCP runtime replaces the RCS header, it does not compose with it.
std::array<double, 16> rcs_scan_matrix(const RcsScanHeader &);
std::array<double, 16> rcp_scan_matrix(const RcpProjectVoxelTreeRuntime &);
std::array<double, 16> rcp_global_matrix(const RcpProjectCoordinates &);
std::array<double, 3> rcp_geo_reference(const RcpProjectCoordinates &);
// Scan-local to RCP metres before any enclosing SceneSet placement.
// Includes the active GeoReference and additional global transform.
std::array<double, 16> rcp_registered_matrix(const RcpProjectReader &, Id runtime);
// Scan-local to project metres. Supply a runtime index only for an RCP.
// Requires matching scan identity, common CRS and valid RCP registration fields.
std::array<double, 16> project_scan_world_matrix(const Project &, Id occurrence,
                                                 Id runtime = none);
// Converted VXL occurrence. file is an index into external_geometry_files.
// Uses the converted instance placement instead of the original registration.
std::array<double, 16> project_vxl_world_matrix(const Project &, Id model_node,
                                                Id instance, Id file);

// Level counts used by the conversion reader. The last active level is
// depth - 1. At each level, active branches and all leaves so far contribute.
struct RcsLodCounts {
  uint32_t depth = 0;
  std::array<uint32_t, 32> points{};
  uint32_t maximum_detail_points() const noexcept {
    return depth && depth <= points.size() ? points[depth - 1] : 0;
  }
};
RcsLodCounts rcs_lod_counts(const RcsVoxelDescriptor &);

// Optional final runtime regions, indexed by original descriptor. An empty
// span means no voxel region exclusions supplied. -1 denotes an unset flag.
struct RcsRegions {
  int scan = -1;
  std::span<const int16_t> voxels;
};
struct RcsVoxelOrder {
  enum class Status {
    included,
    scan_region,
    voxel_region,
    no_points,
    unsupported_lod
  };
  struct Entry {
    Status status = Status::unsupported_lod;
    Id sibling = none;
    uint32_t points = 0;
  };
  bool scan_excluded = false, incomplete = false;
  // Entries after an unsupported descriptor can have unknown sibling IDs.
  std::vector<Entry> entries;
  std::vector<Id> children; // known prefix, in grouped conversion order
};
RcsVoxelOrder rcs_voxel_order(const RcsFileIndex &, RcsRegions regions = {},
                              uint64_t max_voxels = 1000000);

// RCS chunks 6 and 7 describe segmentation, independent of project regions.
struct RcsSegmentInfo {
  static constexpr size_t wire_size = 80;
  uint64_t offset = 0;
  std::array<uint8_t, 8> prefix{};
  std::array<float, 4> bounds_2d{};
  std::array<double, 6> bounds_3d{};
  uint8_t flag = 0;
  std::array<uint8_t, 7> tail{};
};
// A complete table may have trailing bytes. The count in either header
// is the number of segments, not the number of points.
struct RcsSegmentTable {
  Id chunk = none;
  std::optional<int32_t> count;
  uint64_t payload_bytes = 0, expected_bytes = 0;
  bool complete() const noexcept {
    return count && *count >= 0 && payload_bytes >= expected_bytes;
  }
};
class RcsSegments {
  RcsReader reader_;
  RcsSegmentTable info_, ids_;
  std::vector<uint64_t> offsets_;

public:
  // By default select the first occurrence of each chunk. Explicit selectors
  // are chunk table indices. No segment records or point IDs are copied.
  explicit RcsSegments(RcsReader reader, Id info_chunk = none,
                       Id id_chunk = none, uint64_t max_voxels = 1000000);
  const RcsSegmentTable &info_table() const noexcept { return info_; }
  const RcsSegmentTable &id_table() const noexcept { return ids_; }
  bool counts_match() const noexcept;
  RcsSegmentInfo info(Id segment) const;
  std::span<const uint8_t> raw_ids(Id voxel) const;
  uint16_t point_id(Id voxel, Id point) const;
  // Keep out-of-table IDs readable through point_id.
  std::optional<Id> linked_segment(Id voxel, Id point) const;
};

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
