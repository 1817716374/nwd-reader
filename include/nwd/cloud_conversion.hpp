#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Cross-document correspondence for a direct NWF point cloud and a separately
// loaded merged model. A match identifies a descriptor, not a byte-equivalent
// conversion. Project placements and saved fragment checksums stay independent.
struct CloudFragment {
  Id runtime = none, voxel = none; // direct RCS uses runtime == none
  Id scan_path = none, path = none, instance = none; // merged model
  Id file = none;                    // merged Project::external_geometry_files
  uint32_t points = 0, checksum = 0; // merged instance and geometry reference
  // Re-serialized with the merged VXL path, independent of the NWF path.
  std::optional<uint32_t> computed_checksum = {};
  std::optional<bool> checksum_match() const noexcept {
    if (!computed_checksum)
      return {};
    return *computed_checksum == checksum;
  }
};
struct CloudIssue {
  enum class Reason {
    missing_scan,
    ambiguous_scan,
    unsupported_tree,
    missing_fragment,
    ambiguous_fragment,
    missing_resource,
    different_resource,
    descriptor_mismatch,
    fragment_mismatch
  };
  Reason reason{};
  Id path = none, runtime = none, voxel = none;
};
struct CloudConversion {
  enum class Status { unavailable, missing_file, ambiguous_file, indexed };
  Status status = Status::unavailable;
  Id node = none; // native Project occurrence
  Id model_node = none, model = none, file_path = none; // merged Project
  std::vector<CloudFragment> fragments; // sorted by (runtime,voxel)
  std::vector<CloudIssue> issues;
  bool complete() const noexcept {
    return status == Status::indexed && issues.empty();
  }
  // File, scan or voxel within this occurrence. Partial results are useful
  // for individual voxels even when the conversion has issues.
  std::span<const CloudFragment> find(NativeCloudTarget) const noexcept;
  bool refers_to(const Project &native, const Project &merged) const noexcept;

private:
  const ProjectNode *native_ = nullptr, *merged_ = nullptr;
  const RcsReader *rcs_ = nullptr;
  const RcpProjectReader *rcp_ = nullptr;
  const Model *model_ = nullptr;
  friend CloudConversion cloud_conversion(const Project &, Id, const Project &,
                                          Id, const Options &);
};
// Enable products and external geometry on the merged project. Scope the
// comparison to a single merged model occurrence. No point payload copies.
CloudConversion cloud_conversion(const Project &native, Id node,
                                 const Project &merged, Id model_node,
                                 const Options & = {});
} // namespace nwd
