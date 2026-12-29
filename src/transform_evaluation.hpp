#pragma once
#include <array>
#include <cstdint>

namespace nwd::detail {
// Private runtime operation. The carrier is column-major; inactive components
// remain untouched, just as in Evaluate (unlike GetAffine materialization).
struct EvaluatedTransform {
  std::array<double, 16> matrix;
  uint32_t flags = 0;
  bool matrix4_to_affine = false;
  bool repaired_projective_row = false;
  bool repaired_translation = false;
  bool repaired_linear = false;
  bool factor_used = false;
  bool uniform_recomposed = false;
};
// Models the 2017/2026 Evaluate decision tree. Explicit tolerance; NWF uses 0.
// The unscaled Gram/Jacobi path is deliberate: normalized decomposition can
// change exact-equality decisions. Not a promise of native bitwise equivalence.
// Nonfinite serialized components are repaired with provenance. Singular,
// overflowing or numerically unreliable factorization throws instead of
// reproducing native propagation of NaN/Inf through division by zero.
EvaluatedTransform evaluate_tagged_transform(const std::array<double, 16> &,
                                             uint32_t flags,
                                             double tolerance = 0);
} // namespace nwd::detail
