#pragma once
#include "nwd/asset_values.hpp"
#include "nwd/rfa_conversion.hpp"

namespace nwd {
// The native material and appearance are separate elements. Indices into
// records refer to the primary document in partition zero, checked across
// every physical partition before projection.
struct RfaMaterialRecord {
  Id element = none; // index in RfaDocument::elements
  RfaProperties properties;
};
struct RfaMaterialSource {
  Id record = none; // RfaMaterialMap::records, MaterialElem
  RfaElementLink
      appearance; // m_appearanceAssetId, independent of inline assets
  Id appearance_record = none; // RfaMaterialMap::records, AppearanceAssetElem
  bool revision_conflict = false;
};
struct RfaAssetField {
  Id property = none,
     parameter = none; // appearance properties and converted node parameters
  std::optional<bool>
      equal; // comparable values only, including known length conversions
};
struct RfaAssetBinding {
  // Indices in the appearance record's assets and converted graph nodes.
  Id asset = none, node = none;
  // For a connected node, indices in RfaProperties::properties and
  // AssetGraph::connections. Root has neither.
  Id property = none, connection = none;
  std::vector<RfaAssetField> fields; // unambiguous property names on both sides
};
struct RfaConvertedAsset {
  Id asset = none;    // merged Model::assets
  AssetValues values; // includes the file, URI and connection tables
};
struct RfaMaterialMatch {
  Id source = none;                      // RfaMaterialMap::sources
  Id appearance = none, material = none; // merged Model IDs, not RFA IDs
  Id converted_asset = none;             // RfaMaterialMap::assets
  // Independent observations. Empty for a missing or inapplicable comparison.
  std::optional<bool> diffuse, ambient, shininess, transparency, asset_name;
  std::vector<RfaAssetBinding> bindings;
};
struct RfaAppearanceLayer {
  Id binding = none;    // Project::appearance_bindings
  Id appearance = none; // owner NwfData::appearance_values
};
struct RfaMaterialGroup {
  Id group = none; // RfaConversion::groups, corroborated groups only
  std::vector<Id>
      matches; // RfaMaterialMap::matches, parallel to group.instances
  std::vector<RfaAppearanceLayer> layers; // original selector and slot order
  // Last direct owner snapshot, no enclosing aliases. none indicates
  // no replacement. A reset is reported separately from no snapshot.
  enum class Action { unchanged, reset, default_value, selection };
  Action action = Action::unchanged;
  Id appearance = none, binding = none;
};
struct RfaMaterialMap {
  RfaConversion conversion;
  Id owner = none;
  std::vector<RfaMaterialRecord> records;
  std::vector<RfaMaterialSource> sources;
  std::vector<RfaConvertedAsset> assets;
  std::vector<RfaMaterialMatch> matches;
  std::vector<RfaMaterialGroup> groups;
  // Unresolved owner slots or native slots without a confirmed merged path.
  // These are not applied and can affect the interpretation of the snapshot.
  std::vector<Id> unresolved;
};
// Compares merged base appearances and direct NWF layers separately. Does
// not fetch files, evaluate shaders or modify either input. Enable
// bind_native_rfa_paths for global PathMap selectors.
RfaMaterialMap rfa_material_map(const Project &, Id node, const Scene &merged,
                                Id model, const Options & = {});
} // namespace nwd
