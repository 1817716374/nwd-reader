#pragma once
#include <nwd/reader.hpp>
#include <utility>

namespace nwd {
// Candidate binary archive checksums, not unique identifiers. A later save
// can retain a key made before quantization, conversion or a format change.
struct GeometryChecksumComparison {
  Id geometry = none;            // Model::geometries, shared between references
  std::optional<uint32_t> saved; // absent before stream version 5
  std::optional<uint32_t> direct; // current uncompressed geometry layout
  std::optional<uint32_t> nw3;    // combined reference, including this origin
  std::optional<bool> direct_match() const noexcept {
    if (!saved || !direct)
      return {};
    return *saved == *direct;
  }
  std::optional<bool> nw3_match() const noexcept {
    if (!saved || !nw3)
      return {};
    return *saved == *nw3;
  }
};
// One row per Model::geometry_references entry. No modification of keys,
// fragment order or bindings. Unsupported candidates remain absent. For
// early inline partitions use InlineModelProjection::checksum instead.
std::vector<GeometryChecksumComparison>
geometry_checksums(const Model &, const Options & = {});
// With scene schemas, direct VXL v1 keys can be compared without opening
// external scan resources.
std::vector<GeometryChecksumComparison>
geometry_checksums(const Scene &, Id model, const Options & = {});

enum class NormalSourcePolicy {
  direct_only,
  // Allow a retained, nonzero saved key if all supported channels match.
  // Inspect evidence before using any candidate from a converted model.
  include_retained
};
struct NormalSourceEvidence {
  bool direct_match = false;
  unsigned uv_passes = 0; // first exact replay, zero if no packed UV
};
struct NormalSourceMatch {
  enum class Status { unsupported, no_key, mismatch, unique, ambiguous };
  Status status = Status::unsupported;
  // Reference IDs in the source model, never compressed-model IDs.
  std::vector<Id> references;
  std::vector<NormalSourceEvidence> evidence; // parallel to references
};
// Keep the source alive and unchanged. Concurrent queries are supported.
class NormalSourceIndex {
  const Model *source_;
  struct Entry {
    uint32_t key;
    Id reference;
    bool direct;
  };
  std::vector<Entry> by_key_;
  Options opts_;

public:
  explicit NormalSourceIndex(
      const Model &source, const Options & = {},
      NormalSourcePolicy = NormalSourcePolicy::direct_only);
  NormalSourceIndex(const Model &&, const Options & = {},
                    NormalSourcePolicy = NormalSourcePolicy::direct_only) =
      delete;
  // Type 94 with type 100 normals, optional type 58 color and type 61 UV.
  // Source positions and UV must be unquantized, source colors full width.
  // Match reference frame, strip order, slots and encoded attributes.
  // Counts references and compared array entries against max_work.
  NormalSourceMatch find(const Model &compressed, Id reference,
                         uint64_t max_work = 50000000,
                         uint64_t max_matches = 1000000,
                         unsigned max_uv_passes = 4) const;
};
} // namespace nwd
