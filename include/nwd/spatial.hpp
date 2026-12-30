#pragma once
#include "reader.hpp"

namespace nwd {
// IDs are scoped to one index. For a separate block they are SpatialHierarchy
// node IDs. For inline partitions they index spatial_occurrences in graph 0.
enum class SpatialKind : uint8_t {
  null_root,
  shape,
  static_leaf,
  static_group,
  single_leaf,
  dynamic_group
};
struct SpatialOccurrence {
  SpatialKind kind = SpatialKind::null_root;
  Id parent = none;
  Id object = none; // graph 0, inline only
  Id slot = none;   // partition fragment slot, separate hierarchy only
  Id instance = none, path = none, geometry_reference = none;
  bool is_fragment() const noexcept {
    return kind == SpatialKind::shape || kind == SpatialKind::single_leaf;
  }
};

struct SpatialAttachmentConflict {
  Id first = none, repeated = none; // occurrence IDs in this hierarchy
  Id definition = none; // Model.instances index shared by these occurrences
};
struct SpatialAttachments {
  uint64_t distinct_shapes = 0, same_leaf_repeats = 0;
  std::optional<SpatialAttachmentConflict> first_conflict;
};

// Borrow an immutable Scene. Reuse the same index for every placement of
// this model. Omit block only for a pre-28 inline partition forest.
class SpatialIndex {
  const Scene *scene_;
  Id model_, block_;
  const SpatialHierarchy *tree_ = nullptr;
  std::vector<Id> offsets_, occurrences_;
  size_t size_ = 0;
  uint64_t unbound_ = 0;
  std::vector<LogicalBox> boxes(const Project *, Id) const;

public:
  SpatialIndex(const Scene &, Id model, Id block = none,
               uint64_t max_records = 20'000'000);
  SpatialIndex(const Scene &&, Id, Id = none, uint64_t = 20'000'000) = delete;
  Id model() const noexcept { return model_; }
  Id block() const noexcept { return block_; }
  size_t size() const noexcept { return size_; }
  uint64_t unbound_fragments() const noexcept { return unbound_; }
  SpatialOccurrence at(Id occurrence) const;
  // Simulate the saved hierarchy's parent checks in stream order. Counts
  // stop before the first conflict. No value for inline or unverified data.
  // This diagnostic does not discard occurrences or change block status.
  std::optional<SpatialAttachments> attachments() const;
  // All occurrences of an instance, preserving source order and aliases.
  std::span<const Id> occurrences(Id instance) const &;
  std::span<const Id> occurrences(Id) const && = delete;
  // Box per occurrence. An unresolved descendant makes its ancestors
  // unavailable. Source boxes are in model units. Project boxes are in
  // meters and include reference placement and instance overrides.
  std::vector<LogicalBox> bounds() const;
  std::vector<LogicalBox> bounds(const Project &, Id node) const;
};
} // namespace nwd
