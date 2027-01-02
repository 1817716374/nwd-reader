#pragma once
#include "reader.hpp"
#include "plot.hpp"
#include "text.hpp"

namespace nwd {
struct GeometryBlock {
  uint64_t file_offset = 0;
  uint32_t compressed_size = 0, decoded_size = 0;
};
struct GeometryLocation {
  uint64_t decoded_offset = 0; // relative to the uncompressed geometry stream
  uint32_t size = 0, first_block = 0, block_count = 0;
};
struct GeometryBatch {
  std::vector<Id> ids;           // sorted unique geometry IDs
  std::vector<Geometry> records; // parallel to ids
  std::vector<Id> slots;         // request position -> records index
  uint32_t blocks_read = 0;
  uint64_t bytes_inflated = 0;
};

// Offsets in the decoded shared-node chunk. An alias has its own extent
// but refers to the original object, even when it was defined within a root.
struct SharedNodeSlot {
  enum class Kind { null_value, definition, alias };
  uint64_t offset = 0, end = 0;
  Id object = none, wire_id = 0;
  Kind kind = Kind::null_value;
};

struct GeometryResources;
class GeometrySelection {
  friend class GeometryStore;
  std::shared_ptr<const GeometryResources> resources_;
  GeometryBatch batch_;
  GeometrySelection() = default;
  const Geometry &at(Id page) const;

public:
  // All views borrow from this selection. Page numbers are original store IDs.
  const GeometryBatch &batch() const noexcept { return batch_; }
  std::optional<size_t> shared_chunk() const noexcept;
  const ObjectGraph *shared_nodes() const noexcept;
  std::span<const SharedNodeSlot> shared_slots() const noexcept;
  // Omit owner for a text page, supply the graph object for nested text.
  std::optional<TextGeometryView> text(Id page, Id owner = none) const;
  // Resolve a drawing field from the specified page, including inline links.
  PlotLinkView plot_link(Id page, Id owner, PlotEdgeRole role) const;
  // A shared GeomRef may address a page outside this batch.
  std::optional<Id> referenced_page(Id shared_object) const;
};

// One indexed LcOpNwdGeometry directory entry. Retains the Document mapping.
// IDs are zero-based page slots, not the one-based data IDs of GeomRef.
// Shared styles and references remain in their original source scope.
class GeometryStore {
  static std::span<const uint8_t> mapped(const Document &, bool &mesh);
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit GeometryStore(const Document &, size_t chunk_index);
  size_t chunk_index() const noexcept;
  uint32_t size() const noexcept;
  uint32_t block_size() const noexcept;
  std::span<const GeometryBlock> blocks() const noexcept;
  std::span<const SchemaDefinition> schemas() const noexcept;
  GeometryLocation locate(Id) const;
  // Includes any record padding. Does not interpret the root object.
  std::vector<uint8_t> read_raw(Id) const;
  // Only selected blocks are validated. No recursive reference expansion.
  GeometryBatch read(std::span<const Id>) const;
  // Explicitly decode the matching shared table, even with metadata disabled.
  // An empty ID span requests the dictionary alone. Cached per store.
  GeometrySelection read_linked(std::span<const Id>) const;
};
} // namespace nwd
