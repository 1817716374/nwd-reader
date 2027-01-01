#pragma once
#include <nwd/reader.hpp>

namespace nwd {
struct InlineShapeSlot {
  Id partition = none;   // graph 0, LegacyPartitionRecord::owner
  Id slot = none;        // InlineModelProjection::fragment_slots index
  Id source_slot = none; // original partition.shapes index
};
struct InlineFragmentOrder {
  // The first instance can be known even if the rest cannot be ordered.
  Id first = none;
  bool complete = false;
  std::vector<Id> instances; // direct, in runtime order after loading
};
// Borrow one immutable pre-28 model. Shape IDs are indices into
// inline_partition->shape_bindings and inline_projection->instances.
// A compact slot or spatial occurrence can exist without a path binding.
class InlineFragmentIndex {
  const Model *model_;
  ModelIndex paths_;
  std::vector<Id> by_instance_, offsets_;
  std::vector<InlineShapeSlot> slots_;

public:
  // Budget covers logical paths, definitions, partitions and raw slots.
  explicit InlineFragmentIndex(const Model &, uint64_t max_records = 20000000);
  InlineFragmentIndex(const Model &&, uint64_t = 20000000) = delete;
  Id shape(Id instance) const;
  // Resolve a graph 0 shape object, including unbound definitions.
  Id find_shape(Id object) const noexcept;
  std::span<const InlineShapeSlot> slots(Id shape) const &;
  std::span<const InlineShapeSlot> slots(Id) const && = delete;
  // Order for this logical path only. With no display choice, all available
  // modes must agree. No guess when a predecessor key is unknown.
  InlineFragmentOrder
  order(Id path, std::optional<InlineDisplayOptions> display = {}) const;
};
} // namespace nwd
