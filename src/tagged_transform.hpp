#pragma once
#include <array>
#include <cstdint>

namespace nwd::detail {
// Column-major carrier of native matrix3/affine/matrix4 union storage.
// Flags are explicit runtime metadata, not inferred from matrix contents.
struct TaggedAffineFactors {
  std::array<double, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::array<double, 9> stretch{1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::array<double, 3> scales{1, 1, 1}, translation{};
};
// Follows GetAffine gates; matrix4 drops its last row without dividing by W.
std::array<double, 16>
affine_from_tagged_transform(const std::array<double, 16> &, uint32_t flags);
// Native Factor whole-word shortcuts, otherwise checked general Factor.
// Translation is copied by its flag and checked only by consumers that use it.
// A rotation tag trusts the stored matrix, not a polar decomposition of it.
TaggedAffineFactors factor_tagged_transform(const std::array<double, 16> &,
                                            uint32_t flags);
} // namespace nwd::detail
