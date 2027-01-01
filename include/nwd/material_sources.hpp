#pragma once
#include <nwd/reader.hpp>
namespace nwd {
// Type 31 (LcOaExMaterial). raw is the float projection. converted applies
// the native shininess clamp and the original double transparency threshold.
// Neither replaces the serialized doubles or the saved type 54 material.
struct MaterialProjection {
  Material raw, converted;
};
MaterialProjection project_material_attribute(const Object &);

// Compare a pair of type 185 assets once, independently of their local IDs.
// A paired revision requires the same nonzero GUID in InstanceIdentifier
// and the sole uuids.VersionGUID value per changed node on each side.
// All other JSON bytes must match. Files and extra are separate evidence.
struct AssetRevision {
  enum class Status {
    unavailable,
    identical_json,
    paired_revision,
    different_json
  };
  struct Change {
    std::string node;
    std::array<uint8_t, 16> before, after; // Windows GUID byte order
  };
  Status status = Status::unavailable;
  bool same_files = false, same_extra = false;
  std::vector<Change> changes;
};
AssetRevision compare_asset_revisions(const Asset &before, const Asset &after,
                                      const Options & = {});

struct MaterialLayer {
  Id path = none, ordinal = none;
  Reference attribute;  // path_object(model, path).attributes[ordinal]
  Id previous = none;   // previous layer of the same kind
  Id projection = none; // type 31, index into projections()
  Reference asset;      // type 200 target, including a saved null
};
struct MaterialPath {
  Id material = none, protein = none; // last layers in root-to-leaf order
};
struct MaterialComparison {
  enum class AssetStatus {
    absent,
    fragment_only,
    null_reference,
    null_conflict,
    metadata_only,
    graph_identity,
    unverified_graph,
    different_json,
    empty_json,
    same_json,
    same_payload
  };
  MaterialPath layers;
  Id appearance = none, material = none, asset = none; // saved fragment slots
  // One bit per Material::values entry. Empty if either side is absent.
  std::optional<uint16_t> raw_differences, converted_differences;
  AssetStatus asset_status = AssetStatus::absent;
  Id json_candidates = 0; // all nonempty matching JSON slots in the model
  // Present for comparable type 185 assets. Compares saved file records,
  // including ordinals and embedded bytes, without reading external paths.
  std::optional<bool> same_extra, same_files;
};
// Borrow an unchanged model. No scene, NWF or viewpoint overrides applied.
// Repeated edges have separate layer IDs. Shared type 31 records use one
// projection. Construction requires complete hierarchy and property pages.
// Queries do not scan ancestors, reparse JSON or copy image data. An
// unbound instance (path == none) has no hierarchy layers. max_objects
// also limits total visited attribute and file slots during construction.
class MaterialSourceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit MaterialSourceIndex(const Model &, uint32_t version,
                               const Options & = {});
  MaterialSourceIndex(const Model &&, uint32_t, const Options & = {}) = delete;
  MaterialPath path(Id path) const;
  std::span<const MaterialLayer> layers() const &;
  std::span<const MaterialLayer> layers() const && = delete;
  std::span<const MaterialProjection> projections() const &;
  std::span<const MaterialProjection> projections() const && = delete;
  MaterialComparison compare(Id instance) const;
};
} // namespace nwd
