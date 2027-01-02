#pragma once
#include <nwd/animator.hpp>

namespace nwd {
struct SavedMaterialUse {
  Id item = none, ordinal = none; // SavedItem::element_records[ordinal]
  Id record = none;               // index into SavedMaterialMap::records
};
// Runtime Apply modes observed in 2017 and 2026. Supply the caller's
// options, not a serialized appearance flag word.
struct SavedMaterialPlan {
  enum class Base { unknown, replace, reset, overlay, clear_overlay };
  Base base = Base::unknown;
  bool overlay_groups = false;
  // After the base, before ordered groups. 3 restores color and transparency.
  uint32_t reset_mask = 0;
};
struct SavedMaterialRecord {
  Id object = none, tail_object = none; // SavedItems object IDs
  Id default_appearance = none; // index into appearances, not the tail ID
  Id first = 0, count = 0;      // groups in saved order, including empty groups
  // Symbolic scope for a default or reset, never expanded per view.
  // Project root means the owner NWF. Unknown scope has neither root nor path.
  Id model = none, partition_path = none;
  bool project_root = false;
  // Raw saved object type, zero for an absent tail. Types 54, 182 and 185
  // do not supply a default appearance. Keep the original object ID.
  uint32_t tail_type = 0;
  SavedMaterialPlan plan(uint32_t apply_options) const noexcept;
};
struct SavedMaterialOverlay {
  std::optional<std::array<float, 3>> diffuse;
  std::optional<float> transparency;
  std::optional<uint32_t> polygon_mode;
};
struct SavedMaterialAppearance {
  Id object = none;
  Appearance value; // material and asset IDs belong to the saved graph
  std::optional<Material> material;
  // Inputs to the temporary layer. Includes any raw sentinel values.
  SavedMaterialOverlay overlay() const noexcept;
};
struct SavedMaterialSelection {
  Id appearance = none; // index into appearances
  bool private_paths = false;
  // No ancestor suppression. member indices in targets and gaps address
  // selectors.members. For private sets link is the original local ID.
  // source identifies the first use. Consult uses for every view.
  // target is the element object, slot is the ordinal within this group.
  SelectionMembership selectors;
  AnimatorGroup fragments;
  bool complete() const noexcept {
    return selectors.complete() && fragments.gaps.empty();
  }
};
struct SavedMaterialMap {
  Id owner = none, block = none;
  std::vector<SavedMaterialUse> uses;
  std::vector<SavedMaterialRecord> records;
  std::vector<SavedMaterialAppearance> appearances;
  std::vector<SavedMaterialSelection> groups;
  std::vector<Id> instances; // shared ranges, indexed by target.first/count
};
// One decoded SavedItems block. Records and appearances are shared by
// saved object ID. No playback, active-view inference or model mutation.
SavedMaterialMap saved_materials(const Scene &, Id block,
                                 SelectionMemberLimits = {});
SavedMaterialMap saved_materials(const Project &, Id owner, Id block,
                                 SelectionMemberLimits = {},
                                 std::span<const AnimatorFamily> = {},
                                 std::span<const AnimatorCloud> = {},
                                 std::span<const AnimatorFbx> = {});

// Numeric evidence only. Test raw and converted source projections separately.
// A matching edit pattern does not identify the operation or its origin.
struct MaterialEditPattern {
  uint16_t differences = 0;                 // bits in Material::values order
  bool color = false, transparency = false; // compatible changed channels
};
MaterialEditPattern material_edit_pattern(const Material &before,
                                          const Material &after,
                                          const Appearance &after_appearance);
} // namespace nwd
