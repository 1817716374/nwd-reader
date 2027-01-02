#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Successive source-model frames. No live overrides are applied in the
// file, so the last two frames coincide. Neither includes NWF placement.
enum class FragmentSpace : uint8_t {
  geometry,       // coordinates stored with geometry
  origin,         // after adding the geometry reference origin
  fragment,       // after the fragment-internal transform
  item,           // after the item-internal transform
  model,          // before runtime overrides
  world           // world_matrix in source units
};
struct FragmentMatrix {
  std::array<double, 16> matrix; // column vectors, column-major
  bool reverses; // saved orientation parity, independent of the determinant
};
// Immutable, per source model. Keep the original model alive and unchanged.
// Path frames share storage down branches with no new transform attribute.
class FragmentFrameIndex {
  const Model *model_;
  struct Entry {
    Id frame = none;
    Reference attribute;
  };
  std::vector<Entry> paths_;
  std::vector<FragmentMatrix> frames_;

public:
  explicit FragmentFrameIndex(const Model &, uint64_t max_paths = 20000000,
                              uint64_t max_frames = 1000000);
  // First direct transform on this occurrence, or a null reference.
  Reference attribute(Id path) const;
  // Root through path, including this node. Missing ancestry is an error.
  const FragmentMatrix &path_matrix(Id path) const;
  // A Model::instances index. Throws Error if a required frame cannot
  // be reconstructed. Direct geometry-to-world needs no hierarchy.
  FragmentMatrix between(Id instance, FragmentSpace from, FragmentSpace to) const;
};
} // namespace nwd
