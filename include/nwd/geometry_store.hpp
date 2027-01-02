#pragma once
#include "reader.hpp"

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
};
} // namespace nwd
