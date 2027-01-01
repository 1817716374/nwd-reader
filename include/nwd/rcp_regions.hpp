#pragma once
#include "rcp_filters.hpp"
#include "rcs_spatial.hpp"

namespace nwd {
struct RcpRegionOptions {
  // Aggregate limits per compiled tree or region query.
  RcpOctreeOptions octrees{};
  uint64_t max_instructions = 4000000;
  // Enable the extra MultiSelection point membership check. A child leaf
  // always performs its own scan test. Box queries do not use this extra gate.
  bool check_composite_scan = true;
};
struct RcpFilterIssue {
  Id tree = none, node = none, selection = none;
  std::string message;
};

// Compiled operation tree for a region or a deletion. Input coordinates
// must already be in the shared selection frame.
class RcpOperationFilter {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpOperationFilter(const RcpSelectionIndex &, Id tree, Id runtime = none,
                     RcpRegionOptions = {});
  std::span<const RcpFilterIssue> issues() const noexcept;
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};

struct RcpRegionInput {
  // Only supply valid inherited flags for the same scan and voxel. For
  // cached points use RcpPointLayers::layer(original_point_index).
  std::optional<uint8_t> scan, voxel, cached;
};
struct RcpPointRegion {
  enum class Source {
    unknown,
    scan,
    voxel,
    cache,
    deletion_tree,
    layer_tree,
    unassigned
  };
  Source source = Source::unknown;
  std::optional<uint8_t> code;
  RcpLayerLink layer;
  Id tree = none;
  std::optional<bool> deleted() const noexcept {
    if (!code)
      return {};
    return *code == 61;
  }
};

class RcpRegionQuery {
  friend class RcpSavedViewQuery;
  friend class RcpRegionHierarchy;
  friend class RcpRegionVoxel;
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpRegionQuery(const RcpSelectionIndex &, Id runtime = none,
                 RcpRegionOptions = {});
  std::span<const RcpFilterIssue> issues() const noexcept;
  // The default full list visits active user layers in RegionArray order.
  RcpPointRegion point(RcpSelectionPoint, RcpRegionInput = {}) const noexcept;
  // Visibility in the saved region manager only. Independent of deletion,
  // clipping outside the region tree, point caches and saved-view overrides.
  std::optional<bool> hidden(RcpSelectionPoint) const noexcept;
};

// Registered coordinates are in the RCP frame, before any NWF placement.
// Raw deletion bits and region deletion codes are independent observations.
struct RcpRegionPoint {
  RcsRawPoint raw;
  RcpSelectionPoint registered_position;
  RcpPointRegion region;
};
class RcpRegionVoxel;
class RcpRegionScan {
  struct Impl;
  std::shared_ptr<const Impl> impl_;
  friend class RcpRegionVoxel;

public:
  // Require a unique matched runtime and verified common coordinate system.
  RcpRegionScan(const RcpSelectionIndex &, Id runtime, RcpRegionOptions = {});
  // Opt in to a particular VCH by XML node. An empty path searches beside
  // the RCS. Only the requested scan's verified cache is accepted.
  RcpRegionScan(const RcpSelectionIndex &, Id runtime, Id cache_node,
                const std::filesystem::path &file, RcpRegionOptions = {},
                RcpLayerCacheOptions = {});
  Id runtime() const noexcept;
  Id cache_node() const noexcept;
  const RcsReader &reader() const noexcept;
  const RcpRegionQuery &query() const noexcept;
  const std::array<double, 16> &matrix() const noexcept;
  // Use original descriptor indices. Codes must be known valid inherited
  // values from this occurrence. Leave unset for ordinary point queries.
  RcpRegionVoxel voxel(Id index, std::optional<uint8_t> scan_code = {},
                       std::optional<uint8_t> voxel_code = {}) const;
};
class RcpRegionVoxel {
  friend class RcpRegionHierarchy;
  friend class RcpRegionScan;
  RcpRegionScan scan_;
  Id voxel_;
  uint32_t count_;
  RcpRegionInput inherited_;
  std::shared_ptr<const RcpPointLayers> layers_;
  std::shared_ptr<const std::vector<Id>> candidates_;
  RcpRegionVoxel(const RcpRegionScan &, Id, RcpRegionInput);
  RcpPointRegion region_at(Id, RcpSelectionPoint) const;

public:
  Id index() const noexcept { return voxel_; }
  uint32_t size() const noexcept { return count_; }
  const RcpPointLayers *layers() const noexcept { return layers_.get(); }
  RcpRegionPoint point(Id point_index) const;
  // Writes one result per point in the supplied range. Reuse a small buffer
  // for large voxels. Inherited and cached hits skip raw point decoding.
  void regions(Id first, std::span<RcpPointRegion> output) const;
};

// Explicit reconstruction of the scan and voxel passes. The full mode
// revisits all active layers at each level. The refined mode passes only
// partial user layers down to the next level.
enum class RcpRegionMode { full, refined };
struct RcpRegionBounds {
  RcpSelectionPoint minimum{}, maximum{};
};
struct RcpRegionDecision {
  enum class Status { assigned, partial, unknown };
  Status status = Status::unknown;
  RcpRegionBounds bounds{};
  RcpPointRegion region;
  RcpFilterResult deletion = RcpFilterResult::unknown;
  bool intersected = false;
};
class RcpRegionHierarchy {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpRegionHierarchy(const RcpRegionScan &, RcpRegionMode,
                     uint64_t max_voxels = 1000000);
  const RcpRegionScan &scan() const noexcept;
  const RcpRegionDecision &scan_decision() const noexcept;
  // The effective decision includes any scan-wide assignment.
  RcpRegionDecision decision(Id descriptor) const;
  RcpRegionVoxel voxel(Id descriptor) const;
  // Borrowed flags in original descriptor order, for rcs_voxel_order and
  // NwfScanRegions. Unresolved box tests prevent export.
  bool complete() const noexcept;
  RcsRegions regions() const &;
  RcsRegions regions() const && = delete;
};
} // namespace nwd
