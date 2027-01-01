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

// Index a possible high-precision source. Keep this model alive and
// unchanged. Consumers can query multiple compressed models concurrently.
struct NormalSourceMatch {
  enum class Status { unsupported, no_key, mismatch, unique, ambiguous };
  Status status = Status::unsupported;
  // Reference IDs in the source model, never compressed-model IDs.
  std::vector<Id> references;
};
class NormalSourceIndex {
  const Model *source_;
  std::vector<std::pair<uint32_t, Id>> by_key_;

public:
  explicit NormalSourceIndex(const Model &source, const Options & = {});
  NormalSourceIndex(const Model &&, const Options & = {}) = delete;
  // Type 94, one type 100 channel, unquantized coordinates. Compare the
  // reference frame, strip order, XYZ slots and every retained normal bit.
  // Counts references and compared array entries against max_work.
  NormalSourceMatch find(const Model &compressed, Id reference,
                         uint64_t max_work = 50000000,
                         uint64_t max_matches = 1000000) const;
};
} // namespace nwd
