#pragma once
#include <nwd/fragment_display.hpp>
#include <nwd/fragment_frames.hpp>
#include <nwd/search.hpp>

namespace nwd {
// Unshifted modification categories. A category does not imply a change
// in the saved value. Material is an attribute category only.
struct ModificationMask {
  uint8_t mask = 0;
  constexpr bool transform() const { return mask & 1; }
  constexpr bool material() const { return mask & 2; }
  constexpr bool semantic_priority() const { return mask & 32; }
  constexpr bool overrides() const { return mask & 128; }
  constexpr uint8_t unassigned() const { return mask & 0x5c; }
};
struct NodeModifications {
  ModificationMask local, modified;
};
constexpr std::optional<NodeModifications> node_modifications(const Object &o) {
  if (!logical_node_type(o.type))
    return {};
  return NodeModifications{{uint8_t(o.flags)}, {uint8_t(o.flags >> 8)}};
}
constexpr ModificationMask fragment_modifications(FragmentDisplay display) {
  return {uint8_t(display.modified >> 8)};
}

struct FragmentPathUpdate {
  uint8_t original_overrides; // OR from root through this occurrence
  bool hide_render() const { return original_overrides & 1; }
  bool force_render() const { return original_overrides & 2; }
  bool ignore_clip() const { return original_overrides & 4; }
  bool ignore_pick() const { return original_overrides & 16; }
  uint64_t priorities, transforms; // includes repeated attributes
  std::optional<double> precision_factor;
};

// Root-to-occurrence reduction for a specific serialized scene state or
// saved view. Only the four fragment override bits are projected.
struct FragmentOverrides {
  NodeOverrideStatus status;
  uint8_t mask; // meaningful only for resolved paths
  bool hide_render() const { return mask & 1; }
  bool force_render() const { return mask & 2; }
  bool ignore_clip() const { return mask & 4; }
  bool ignore_pick() const { return mask & 16; }
};
// Source must be exactly the model at model_id in the supplied index.
// Incomplete ancestors propagate their status to their descendants.
std::vector<FragmentOverrides>
fragment_overrides(const Model &source, const NodeOverrideIndex &state,
                   Id model_id, uint64_t max_paths = 20000000);

struct FragmentRunCandidate {
  FragmentMatrix composed;  // all path transforms times geometry origin
  FragmentMatrix evaluated; // before run storage and quaternion round-trip
  uint32_t type; // factory result: 0 (identity), 14, 15, 16 or 17
  bool origin_fallback; // exact translation match, stream version >= 27
  constexpr uint32_t stored_type() const { return origin_fallback ? 0 : type; }
};

// Read-only source-model diagnostics. Keep the model alive and unchanged.
// Independent of saved modification bits, NWF overrides and live edits.
// The profile selects runtime arithmetic, not a file-version inference.
class FragmentUpdateIndex {
  const Model *model_;
  MetadataRegistry profile_;
  struct Entry {
    double product = 1;
    uint64_t priorities = 0, transforms = 0;
    Id frame = 0;
    uint8_t original = 0;
    bool available = false;
  };
  std::vector<Entry> paths_;
  std::vector<FragmentMatrix> frames_;
  const Entry &entry(Id path) const;
  std::optional<double> factor(const Entry &) const;

public:
  FragmentUpdateIndex(const Model &, MetadataRegistry,
                      uint64_t max_paths = 20000000,
                      uint64_t max_frames = 1000000,
                      uint64_t max_attributes = 100000000);
  FragmentPathUpdate path(Id path) const;
  const FragmentMatrix &path_matrix(Id path) const;
  // Null for unsafe arithmetic. All instance arguments index Model::instances.
  std::optional<double> precision(Id instance) const;
  // Ordinary path only. Returns null for internal frames which may
  // themselves depend on the saved run. Throws Error on missing inputs
  // or unreliable decomposition. Use world_matrix for actual placement.
  std::optional<FragmentRunCandidate> run(Id instance) const;
};
} // namespace nwd
