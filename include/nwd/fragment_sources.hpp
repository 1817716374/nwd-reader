#pragma once
#include <nwd/geometry_checksums.hpp>
namespace nwd {
// Direct, file-scoped exporter identifiers on one logical path. A type-66
// value is a full 64-bit word, including LcArGUID. It is not a GuidStore ID.
// A property location is relative to the owning attribute. Duplicate
// occurrences are retained in saved order.
struct ExporterId {
  enum class Kind {
    revit,
    revit_geometry,
    dwg_entity,
    ar_guid,
    revit_element,
    ifc_step
  };
  Kind kind;
  uint64_t value;
  Reference attribute;
  Id property = none;
};
std::vector<ExporterId> exporter_ids(const Model &, Id path,
                                     const Options & = {});
// Compose target partition ancestry with the inverse source root base.
// This operates on saved run matrices, without NWF overrides or a second
// unit conversion. Throws on missing or singular placement.
std::array<double, 16>
fragment_partition_placement(const Model &target, Id partition,
                             const Model &source,
                             uint64_t max_paths = 20000000);
// One source model root against one target file partition. Nested file
// partitions are separate scopes. IDs below are Model::instances indices.
struct FragmentSourceCandidate {
  Id instance = none;
  bool direct_match = false;
  bool leaf_guid_match = false;
  Id exporter_id_count =
      0; // compared across the relative path, including ancestors
  unsigned uv_passes = 0;
  double max_matrix_error = 0;
  // Only plain material appearances (flag 1 alone). No asset or override.
  std::optional<bool> same_material;
};
struct FragmentSourceRow {
  enum class Status {
    outside_partition,
    unsupported,
    missing_key,
    no_candidate,
    identity_conflict,
    unique,
    ambiguous
  };
  Status status = Status::outside_partition;
  Id offset = 0, count = 0;
  Id rejected_identity =
      0; // otherwise matching slots with incompatible path IDs
};
struct FragmentSourceMap {
  Id source_model = none, target_model = none, target_partition = none;
  // Source run matrix to target run matrix, in saved numeric frames.
  std::array<double, 16> placement{};
  bool same_model_units = false;
  std::vector<FragmentSourceRow> rows; // parallel to target.instances
  std::vector<FragmentSourceCandidate> candidates;
  // Multiple target occurrences may refer to the same source slot.
  std::vector<Id> source_counts; // parallel to source.instances
  std::span<const FragmentSourceCandidate> find(Id target_instance) const &;
  std::span<const FragmentSourceCandidate> find(Id) const && = delete;
};
struct FragmentSourceOptions {
  Options reader;
  NormalSourcePolicy policy = NormalSourcePolicy::direct_only;
  unsigned max_uv_passes = 4;
  uint64_t max_work = 500000000;
  uint64_t max_candidates = 5000000;
  // Reject unequal or unavailable plain materials. Overrides can change
  // appearance without changing the originating geometry.
  bool require_same_material = false;
  bool exact_matrix =
      false; // otherwise 32 double epsilons scaled per coefficient
};
// Match by partition-relative hierarchy, nonzero saved key, run frame,
// primitive classification and geometry. Resolved nonzero GUID conflicts
// and differing exporter ID lists below the roots disqualify a pair.
// No sibling or fragment ordinals. Unique requires a single candidate
// in both directions.
// Appearance and properties remain local to each occurrence. Requires
// complete property pages. Load products on both scenes for GUID checks.
FragmentSourceMap match_fragment_sources(const Scene &source, Id source_model,
                                         const Scene &target, Id target_model,
                                         Id target_partition,
                                         const FragmentSourceOptions & = {});
} // namespace nwd
