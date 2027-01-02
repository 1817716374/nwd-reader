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
namespace detail { struct RfaConversionSource; }
struct RfaConversion {
  enum class Status { unavailable, missing_file, ambiguous_file, indexed };
  Status status = Status::unavailable;
  Id node = none, model = none, file_path = none;
  // Valid when indexed. Column-major. Both file matrices take native feet.
  RfaMatrix to_merged{}, to_owner{}, merged_to_owner{}; // outputs in metres
  std::vector<RfaConversionLink> links;
  std::vector<RfaConversionGroup> groups; // sorted by path, including failures
  // Identity of the original occurrence and merged model, not just their IDs.
  bool refers_to(const Project &, const Scene &) const noexcept;

private:
  friend struct detail::RfaConversionSource;
  const ProjectNode *occurrence_ = nullptr;
  const RfaData *source_ = nullptr;
  const Model *merged_ = nullptr;
};
// Compare a direct RFA occurrence and a separate merged scene loaded
// with products. Does not modify the project, select a revision, or apply
// outer placements, overrides, animation or view-dependent transforms.
RfaConversion rfa_conversion(const Project &, Id node, const Scene &merged,
                             Id model, const Options & = {});
// Pass the same unchanged scene. Only corroborated groups are accepted.
RfaMatrix rfa_converted_matrix(const RfaConversion &, const Scene &merged,
                               Id instance);
// Triangle attribution is geometric evidence, not a serialized face key.
// The face and body are topology object IDs in the group's definition.
struct RfaTriangleCandidate {
  Id face = none, body = none;   // none for no unique body
  uint8_t boundary_vertices = 0; // tested when choosing among several faces
  uint8_t chord_vertices =
      0; // used a recorded edge chord instead of the analytic surface
};
struct RfaTriangleMatch {
  // 'boundary' prefers a single candidate with all three vertices on
  // recorded chords. Retain the other candidates for independent review.
  // 'planar' uses shared native samples and a connected planar mesh
  // with a unique seed. All candidates remain accessible.
  enum class Status {
    unmatched,
    unique,
    boundary,
    ambiguous,
    degenerate,
    planar
  };
  Status status = Status::unmatched;
  Id face = none;          // unique, boundary or planar
  Id first = 0, count = 0; // range in RfaFragmentFaces::candidates
};
struct RfaFragmentFaces {
  enum class Status { unavailable, unsupported, missing_normals, evaluated };
  Status status = Status::unavailable;
  Id instance = none, group = none; // merged instance, conversion group
  bool partial = false;             // at least one unsupported native face
  // Same order as triples from triangle_indices(), including distinct
  // slots whose positions collapse. No triangle reorder or vertex welding.
  std::vector<RfaTriangleMatch> triangles;
  std::vector<RfaTriangleCandidate> candidates;
};
struct RfaTriangleMap {
  RfaConversion conversion;
  std::vector<RfaFragmentFaces> fragments; // corroborated groups only
};
// Optional comparison for loaded type 94 strips with normal slots.
// Uses the same revision checks, assemblies and budgets as rfa_conversion.
RfaTriangleMap rfa_triangle_map(const Project &, Id node, const Scene &merged,
                                Id model, const Options & = {});
} // namespace nwd
