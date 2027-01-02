#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// One decoded LcOpLightsElement. GUIDs use Windows byte order.
// All returned references and spans borrow the index, not the source.
// The three ranges are independent, unfiltered by light type, and retain
// collisions. Model references can be passed to PartitionLightIndex::find.
class LightLinkIndex {
public:
  using Guid = std::array<uint8_t, 16>;
  enum class AssetStatus {
    absent, legacy_without_guid, zero, missing_version, invalid_version,
    ambiguous_root, unsupported_root, protein_guid, json_version
  };
  struct Asset {
    AssetStatus status = AssetStatus::absent;
    Id object = none; // in the light's object graph
    std::optional<Guid> guid; // only nonzero identifiers
  };
  struct Links {
    std::span<const Id> items, saved_assets; // SavedItems::items
    std::span<const Reference> model_assets;
  };
  struct Duplicates {
    std::span<const Id> items; // includes the query item when comparable
    std::span<const Reference> model_objects;
  };

  // Products alone (including NWF) have no model side. A Scene resolves
  // only a single exact block namespace. Requires decoded asset layouts.
  LightLinkIndex(const ProductData &, Id block, uint64_t max_records = 4000000);
  LightLinkIndex(const Scene &, Id block, uint64_t max_records = 4000000);
  Id model() const noexcept { return model_; }
  const Asset &saved_asset(Id item) const;
  const Asset &model_asset(Reference light) const;
  Links find(const Guid &) const noexcept;
  // 2026 duplicate-content comparison of stored objects, before any edits
  // or handle transforms. Not an instance key. Nulls and NaNs never match.
  Duplicates duplicates(Id item) const;

private:
  struct Entry {
    Asset asset;
    Id group = none;
  };
  struct ModelEntry {
    Reference light;
    Asset asset;
  };
  struct Group {
    std::vector<Id> items;
    std::vector<Reference> objects;
  };
  struct Identity {
    Guid guid;
    Group assets;
    std::vector<Id> items;
  };
  Id model_ = none;
  std::vector<Entry> saved_;
  std::vector<ModelEntry> lights_;
  std::vector<Group> groups_;
  std::vector<Identity> ids_;
  void build(const ProductData &, Id, const Scene *, uint64_t);
};

// Compare lights across graphs and wire generations. Only types 27..29,
// eye, cast-shadow and decoded numeric properties participate.
bool duplicate_light_contents(const Object &, const Object &) noexcept;

// Saved handles and object geometry in the selected occurrence's root units.
// With no base change the object's own fields may differ from the handles.
// With a base change the handles drive the geometry. A missing object has
// neither field. A degenerate transformed direction stays unavailable.
struct PlacedLight {
  SavedLight handles;
  std::optional<std::array<double, 3>> position, direction;
  bool geometry_updated = false;
};
struct LightPlacementStep {
  Id reference_node = none;
  uint32_t flags = 0, input_units = 0, output_units = 0;
  std::array<double, 16> affine{};
};

// Borrows the selected block from an immutable Project. Model blocks take
// a model node, SceneSet blocks take their NWF occurrence, not a child node.
class ProjectLightPlacement {
  const SavedItems *saved_ = nullptr;
  std::vector<LightPlacementStep> steps_;
  uint32_t root_units_ = 0;
  double meters_per_unit_ = 1;

public:
  ProjectLightPlacement(const Project &, Id node, Id block);
  ProjectLightPlacement(Project &&, Id, Id) = delete;
  ProjectLightPlacement(const Project &&, Id, Id) = delete;
  std::span<const LightPlacementStep> steps() const noexcept { return steps_; }
  uint32_t root_units() const noexcept { return root_units_; }
  double meters_per_unit() const noexcept { return meters_per_unit_; }
  PlacedLight light(Id item) const;
};
} // namespace nwd
