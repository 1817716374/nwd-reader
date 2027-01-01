#pragma once
#include "nwd/rfa_assembly.hpp"
#include "nwd/rcs_spatial.hpp"

namespace nwd {
// Borrow the verified scan for a scan or voxel binding in the same
// unchanged project. File targets may contain multiple scans.
const RcsReader &native_cloud_scan(const Project &, NativeCloudTarget);
const RcsReader &native_cloud_scan(Project &&, NativeCloudTarget) = delete;

// Evidence for one native reference occurrence in a SceneSet PathMap.
// No entry here assigns a converted Model path or changes Project::complete.
struct NwfNativePath {
  enum class Kind { file, group, rfa_entity, rcs_scan, rcs_voxel };
  Id path = none, file_path = none, node = none;
  Kind kind = Kind::group;
  bool file_guid = false; // false for exact file-name fallback
  std::vector<RfaPathCandidate> elements;
  Id voxel = none; // original descriptor candidate in grouped conversion
  std::optional<bool> scan_guid_match, bounds_match;
  std::optional<double> max_bounds_error; // metres
  std::optional<RcpScanMatch> rcp_scan;   // RCP scan and voxel paths only
  bool placement_unavailable = false;
  Id saved_sibling = none; // child ordinal before mapping to the descriptor
  bool regions_supplied = false, scan_excluded = false;
  bool order_incomplete = false; // unsupported level before this sibling
  // Optional comparison against a direct RCS 3.2 grouped VXL v1 profile
  // (first schema, scan 0, original NWF reference path). Independent of
  // bounds and scan identity. A mismatch may indicate other export settings.
  std::optional<uint32_t> vxl_checksum;
  std::optional<bool> checksum_match;
  bool corroborated_voxel() const noexcept {
    return kind == Kind::rcs_voxel && file_guid && voxel != none &&
           scan_guid_match == true && bounds_match == true;
  }
};
struct NwfNativeUse {
  // binding indexes the corresponding Project binding vector.
  enum class Kind { saved, product, appearance, transform };
  Kind kind;
  Id binding, slot, path; // slot is none for scalar links
};
struct NwfNativePaths {
  Id owner = none;
  std::vector<NwfNativePath> paths; // sorted by (path,node)
  std::vector<NwfNativeUse> uses;   // implicit map links only
  std::span<const NwfNativePath> find(Id path) const noexcept;
  // Takes SelectionMember::binding from the same unchanged Project.
  // Requires a saved use in this owner and the shared implicit PathMap.
  std::span<const NwfNativePath> find_saved(Id binding) const noexcept;
};
NwfNativePaths nwf_native_paths(const Project &, Id owner,
                                const Options & = {});
// Optional final region assignments scoped to one reference occurrence.
// Use runtime == none for direct RCS, or the RCP runtime index.
struct NwfScanRegions {
  Id node = none, runtime = none;
  RcsRegions regions;
};
NwfNativePaths nwf_native_paths(const Project &, Id owner, const Options &,
                                std::span<const NwfScanRegions>);
// A saved entity path can repeat the same symbol at successive levels.
// Match whole ancestor chains to local placements in one explicit revision.
struct NwfRfaAssembly {
  struct Entity {
    Id path, element; // path map ID and document element index
    std::optional<bool> guid_match;
  };
  struct Target {
    Id frame;                          // index in assembly.frames
    std::optional<RfaMatrix> to_owner; // local feet to owning NWF units
    std::optional<std::array<double, 6>> tight_bounds;
    std::optional<double> max_bounds_error; // owning NWF units, comparison only
  };
  enum class Status {
    matched,
    file_mismatch,
    missing_entity,
    ambiguous_entity,
    guid_mismatch,
    no_frame
  };
  Status status = Status::no_frame;
  Id node = none, owner = none, path = none, partition = none;
  bool file_guid = false;
  std::vector<Entity> entities; // root to leaf including repetitions
  RfaAssembly assembly;
  std::vector<Target> targets; // retain every matching placement
};
// Only an explicit, supported reference base produces owner coordinates.
// Project placement, transform overrides and revision choice remain separate.
NwfRfaAssembly nwf_rfa_assembly(const Project &, Id node, Id path, Id partition,
                                const Options & = {});
// Reopen an entity in any explicit matching partition of the same project.
// File and branch targets have no assembly. The caller owns the result.
NwfRfaAssembly native_rfa_assembly(const Project &, Id rfa_target, Id partition,
                                    const Options & = {});
} // namespace nwd
