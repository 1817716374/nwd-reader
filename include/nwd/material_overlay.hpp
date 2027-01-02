#pragma once
#include <nwd/saved_materials.hpp>
#include <compare>

namespace nwd {
struct SavedMaterialStep {
  Id use = none;        // SavedMaterialMap::uses
  uint32_t options = 0; // caller's Apply options
};
struct SavedMaterialAction {
  enum class Kind {
    replace,
    reset,
    overlay,
    clear_overlay,
    reset_color_transparency
  };
  Kind kind{};
  Id step = none, use = none;
  Id group = none, appearance = none; // map indices, none for absent values
  // Every matching selector target, including duplicates, for this one
  // operation.
  Id first = 0, count = 0; // SavedMaterialTrace::targets
};
struct SavedMaterialIssue {
  enum class Reason { unknown_scope, unknown_tail, incomplete_group };
  Reason reason{};
  Id step = none, group = none;
};
struct SavedMaterialTrace {
  std::vector<SavedMaterialAction> actions;
  std::vector<Id> targets; // indices into the action group's fragments.targets
  std::vector<SavedMaterialIssue> issues;
  // Indices into actions. Reset requests require the runtime original backup.
  Id base = none, reset_color_transparency = none;
  // Last writers after the last clear, including sentinel writes.
  Id material = none, polygon = none;
  SavedMaterialOverlay raw;
  bool active() const noexcept { return material != none || polygon != none; }
  // Known path-local inputs only. No runtime cache or backup inference.
  SavedMaterialOverlay filtered() const noexcept;
  // Apply the temporary material channels to an explicit resolved base.
  // An active layer also requests disabled vertex color, even for sentinels.
  Material over(Material resolved_base) const noexcept;
};

// Borrow one unchanged saved_materials() result. The index keeps one row per
// nonempty target, without copying ranges or expanding views over instances.
class SavedMaterialIndex {
  struct Key {
    Id record, node, model, path, family, cloud, row;
    Id fbx = none;
    auto operator<=>(const Key &) const = default;
  };
  struct Match {
    Id group, target;
    auto operator<=>(const Match &) const = default;
  };
  struct Row {
    Key key;
    Match match;
    auto operator<=>(const Row &) const = default;
  };
  const SavedMaterialMap *map_;
  std::vector<Row> rows_;
  std::vector<Id> incomplete_;
  SavedMaterialTrace resolve(Key, const Model *,
                             std::span<const SavedMaterialStep>,
                             SelectionMemberLimits) const;

public:
  explicit SavedMaterialIndex(const SavedMaterialMap &,
                              SelectionMemberLimits = {});
  SavedMaterialIndex(const SavedMaterialMap &&,
                     SelectionMemberLimits = {}) = delete;
  // Use the same unmodified scene or project as the map. Instance IDs are
  // local to the model. Project queries are restricted to the owner subtree.
  SavedMaterialTrace trace(const Scene &, Id model, Id instance,
                           std::span<const SavedMaterialStep>,
                           SelectionMemberLimits = {}) const;
  SavedMaterialTrace trace(const Project &, Id node, Id instance,
                           std::span<const SavedMaterialStep>,
                           SelectionMemberLimits = {}) const;
  // Identify a converted family group, FBX group or cloud fragment by a target
  // in the same map. Only exact conversion rows share identity across groups.
  SavedMaterialTrace trace_converted(Id group, Id target,
                                     std::span<const SavedMaterialStep>,
                                     SelectionMemberLimits = {}) const;
};
} // namespace nwd
