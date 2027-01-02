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
class ProjectOverrideIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  // Borrow an immutable Project loaded with reader.products = true.
  // max_records counts scene rows once per source and NWF rows per owner.
  explicit ProjectOverrideIndex(const Project &,
                                uint64_t max_records = 10000000);
  ProjectOverrideIndex(Project &&, uint64_t = 10000000) = delete;
  // Use a model occurrence and path, or an NWF occurrence and none for
  // its partition root. A single-child alias shares its child's root key.
  ProjectOverrideResult resolve(Id target, Id path) const;
  // Inspect one layer before enclosing NWF replacement. owner must be
  // the target model or an enclosing NWF (including the root itself).
  ProjectOverrideResult layer(Id owner, Id target, Id path) const;
  // Input indexes Project::product_bindings. Inspect a native cloud or
  // RFA target in its direct NWF owner. No converted base byte is assumed.
  ProjectOverrideResult native_layer(Id binding) const;
  // Inspect the full saved chain, including aggregate NWF roots. The batch
  // form returns one row per Model::paths entry in parent-first order and
  // charges its work against the supplied budget.
  ProjectVisibility visibility(Id target, Id path,
                               uint64_t max_work = 50000000) const;
  std::vector<ProjectVisibility>
  visibility_paths(Id target, SelectionMemberLimits &) const;
};
} // namespace nwd
