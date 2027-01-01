#pragma once
#include "nwd/rfa_assembly.hpp"

namespace nwd {
// One direct group of converted fragments. Face object IDs are scoped
// to the indicated element in the primary document of partition zero.
struct RfaConversionGroup {
  enum class Status {
    unresolved,
    ambiguous,
    revision_conflict,
    identity_conflict,
    material_unresolved,
    bounds_unavailable,
    bounds_differ,
    corroborated
  };
  Status status = Status::unresolved;
  Id path = none, root_path = none, root_entity = none;
  Id entity = none, frame = none, material = none;
  std::vector<Id> instances; // indices into Model::instances
  std::vector<Id> faces;     // material group, no one-to-one fragment mapping
  std::optional<double> edge_error, bounds_error; // metres, maximum component
};
struct RfaConversionLink {
  Id target = none;                   // index in Project::rfa_targets
  Id path = none;                     // merged model path, none on failure
  std::optional<double> bounds_error; // metres, after placement correction
};
struct RfaConversion {
  enum class Status { unavailable, missing_file, ambiguous_file, indexed };
  Status status = Status::unavailable;
  Id node = none, model = none, file_path = none;
  // Valid when indexed. Column-major. Both file matrices take native feet.
  RfaMatrix to_merged{}, to_owner{}, merged_to_owner{}; // outputs in metres
  std::vector<RfaConversionLink> links;
  std::vector<RfaConversionGroup> groups; // sorted by path, including failures
};
// Compare a direct RFA occurrence and a separate merged scene loaded
// with products. Does not modify the project, select a revision, or apply
// outer placements, overrides, animation or view-dependent transforms.
RfaConversion rfa_conversion(const Project &, Id node, const Scene &merged,
                             Id model, const Options & = {});
// Pass the same unchanged scene. Only corroborated groups are accepted.
RfaMatrix rfa_converted_matrix(const RfaConversion &, const Scene &merged,
                               Id instance);
} // namespace nwd
