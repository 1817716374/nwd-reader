#pragma once
#include "nwd/rfa.hpp"

namespace nwd {
// Evidence for one native reference occurrence in a SceneSet PathMap.
// No entry here assigns a converted Model path or changes Project::complete.
struct NwfNativePath {
  enum class Kind { file, group, rfa_entity, rcs_scan, rcs_voxel };
  Id path = none, file_path = none, node = none;
  Kind kind = Kind::group;
  bool file_guid = false; // false for exact file-name fallback
  std::vector<RfaPathCandidate> elements;
  Id voxel = none; // sibling candidate, only when in range
  std::optional<bool> scan_guid_match, bounds_match;
  std::optional<double> max_bounds_error; // metres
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
};
NwfNativePaths nwf_native_paths(const Project &, Id owner,
                                const Options & = {});
} // namespace nwd
