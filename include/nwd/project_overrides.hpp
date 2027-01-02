#pragma once
#include <nwd/search.hpp>

namespace nwd {
struct ProjectOverrideMatch {
  Id record = none;   // index in NodeOverrides::paths or ::nodes
  uint32_t count = 0; // records for the same key, including duplicates
  uint32_t raw = 0;   // last serialized record, before accumulation
  uint16_t word = 0;  // accumulated legacy bits or last modern word
};
struct ProjectOverrideResult {
  NodeOverrideStatus status = NodeOverrideStatus::unavailable;
  Id owner = none; // NWF occurrence or source model occurrence
  Id block = none; // Project.sources[Project.nodes[owner].source].products
  ProjectOverrideMatch path, node; // independent keys, never broadcast
  bool legacy_snapshot = false;
  std::optional<uint8_t> original; // absent for native-only or missing roots
  // Only populated for resolved queries. This byte belongs to this path,
  // before ancestor visibility, animation and saved view changes.
  std::optional<uint8_t> flags;
};
struct ProjectVisibility {
  NodeOverrideStatus status = NodeOverrideStatus::unavailable;
  // Outermost hidden or unresolved target. A generated root uses path none.
  Id node = none, path = none;
  Id owner = none, block = none, record = none; // effective layer and path row
  bool operator==(const ProjectVisibility &) const = default;
  std::optional<bool> hidden() const noexcept {
    if (status != NodeOverrideStatus::resolved)
      return {};
    return node != none;
  }
};
struct RfaConversion;
struct CloudConversion;
struct FbxConversion;
struct AnimatorFbx;
struct ConvertedOverridePath {
  Id path = none; // merged model path, including the file partition
  ProjectOverrideResult state;
  ProjectVisibility visibility; // native occurrence + merged path, or NWF root
};
struct ConvertedOverrides {
  // Projection status. Check individual rows for unknown original bytes
  // or unresolved ancestors. No matches outside this one file subtree.
  NodeOverrideStatus status = NodeOverrideStatus::unavailable;
  Id node = none, model = none, file_path = none;
  std::vector<ConvertedOverridePath> paths;
  const ConvertedOverridePath *find(Id path) const noexcept;
};
class ProjectOverrideIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  // Borrow an immutable Project loaded with reader.products = true.
  // max_records counts scene rows once per source and NWF rows per owner.
  explicit ProjectOverrideIndex(const Project &,
                                uint64_t max_records = 10000000);
  ProjectOverrideIndex(Project &&, uint64_t = 10000000) = delete;
  // Supply the same conversions to recover previously unbound global
  // FBX path rows. The record limit also bounds the conversion links.
  ProjectOverrideIndex(const Project &, std::span<const AnimatorFbx>,
                       uint64_t max_records);
  ProjectOverrideIndex(Project &&, std::span<const AnimatorFbx>,
                       uint64_t) = delete;
  // Use a model occurrence and path, or an NWF occurrence and none for
  // its partition root. A single-child alias shares its child's root key.
  ProjectOverrideResult resolve(Id target, Id path) const;
  // Inspect one layer before enclosing NWF replacement. owner must be
  // the target model or an enclosing NWF (including the root itself).
  ProjectOverrideResult layer(Id owner, Id target, Id path) const;
  // Input indexes Project::product_bindings. Inspect a native cloud or
  // RFA target in its direct NWF owner. No converted base byte is assumed.
  ProjectOverrideResult native_layer(Id binding) const;
  // Pass the unchanged inputs used for the corresponding conversion.
  // Evaluate the NWF layer on original bytes from that conversion only.
  // The merged document's own overrides, parent root and siblings are ignored.
  ConvertedOverrides converted(const Scene &, const RfaConversion &,
                               SelectionMemberLimits &) const;
  ConvertedOverrides converted(const Project &, const CloudConversion &,
                               SelectionMemberLimits &) const;
  ConvertedOverrides converted(const Scene &, const FbxConversion &,
                               SelectionMemberLimits &) const;
  // Inspect the full saved chain, including aggregate NWF roots. The batch
  // form returns one row per Model::paths entry in parent-first order and
  // charges its work against the supplied budget.
  ProjectVisibility visibility(Id target, Id path,
                               uint64_t max_work = 50000000) const;
  std::vector<ProjectVisibility>
  visibility_paths(Id target, SelectionMemberLimits &) const;
};
} // namespace nwd
