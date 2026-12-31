#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Decoded partition (type 32). All spans borrow the Object. String IDs
// resolve in its own graph. Optional string IDs distinguish absent from
// serialized null (none), and codes are the original saved values.
struct PartitionFields {
  std::optional<uint32_t> model_type, node_guid_slot;
  uint32_t usage = 0;
  std::span<const Reference>
      lights; // original order, including nulls and duplicates
  std::array<double, 3> global_ambient{};
  uint32_t reserved_word = 0; // consumed and discarded by native readers
  std::optional<Id> creator, collate_locale, source_filename;
  std::optional<uint32_t> file_version, linear_units, angular_units,
      sort_status;
  std::optional<uint32_t> merged_duplicate_geometry_word;
  std::optional<PartitionOrientation> orientation;
  // The saved 2D tessellation box, even if empty or reversed.
  std::optional<std::array<double, 4>> tessellation_box;
  std::optional<uint32_t> schema_flag;
  std::span<const Id> schema_slots; // raw, 0 null, positive slots are one-based
};
PartitionFields partition_fields(const Object &, uint32_t version);

// One table per model, independent of saved items. Equal references retain
// every partition and light slot. Repeated paths share one slot table.
class PartitionLightIndex {
public:
  struct Partition {
    Reference object;
    std::vector<Id> paths; // root is 0, empty if no logical paths loaded
  };
  struct Slot {
    Id partition = none, ordinal = none;
    Reference light;
  };

private:
  std::vector<Partition> partitions_;
  std::vector<Slot> slots_;

public:
  explicit PartitionLightIndex(const Model &, uint64_t max_records = 20000000);
  std::span<const Partition> partitions() const noexcept { return partitions_; }
  // Sorted by graph, object, partition, ordinal. Includes null slots.
  std::span<const Slot> slots() const noexcept { return slots_; }
  // Exact non-null graph/object reference, including all duplicate slots.
  std::span<const Slot> find(Reference) const noexcept;
};

// Each NWF context and each referenced model is independent. A saved block
// belongs to its exact context, even when no model contains matching lights.
struct ProjectLightScope {
  Id source = none, model = none; // model == none for an NWF occurrence group
  std::vector<Id> nodes; // Project::nodes, retaining repeated placements
  std::vector<Id> lights,
      headlights; // source.products block IDs; inspect status
  bool products_loaded = false;
  bool ambiguous_model =
      false; // multiple models with this namespace, no block assignments
  std::optional<PartitionLightIndex>
      partitions; // only for models with metadata
};
// Linear in project nodes plus distinct model hierarchies apart from sorting
// and lookup. No projection of a saved light onto referenced geometry.
std::vector<ProjectLightScope>
project_light_scopes(const Project &, uint64_t max_records = 20000000);
} // namespace nwd
