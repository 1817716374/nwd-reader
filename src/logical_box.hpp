#pragma once
#include "internal.hpp"

namespace nwd::detail {
using BoxStatus = LogicalBoxStatus;
inline LogicalBox unavailable_box() { return {BoxStatus::unavailable}; }
inline void extend_box(LogicalBox &a, const LogicalBox &b) {
  if (a.status == BoxStatus::unavailable || b.status == BoxStatus::empty)
    return;
  if (a.status == BoxStatus::empty || b.status == BoxStatus::unavailable) {
    a = b;
    return;
  }
  for (unsigned j = 0; j < 3; ++j) {
    a.bounds[j] = std::min(a.bounds[j], b.bounds[j]);
    a.bounds[j + 3] = std::max(a.bounds[j + 3], b.bounds[j + 3]);
  }
}
inline LogicalBox transform_box(const LogicalBox &box,
                                const std::array<double, 16> &matrix) {
  if (box.status != BoxStatus::available)
    return box;
  if (matrix[3] != 0 || matrix[7] != 0 || matrix[11] != 0 || matrix[15] != 1)
    return unavailable_box();
  // Extremes of each affine output row over the three input intervals.
  LogicalBox result{BoxStatus::available};
  for (unsigned row = 0; row < 3; ++row) {
    double lo = 0, hi = 0;
    for (unsigned col = 0; col < 3; ++col) {
      const double v = matrix[4 * col + row];
      const double x = v * box.bounds[col], y = v * box.bounds[col + 3];
      lo += std::min(x, y);
      hi += std::max(x, y);
    }
    lo += matrix[12 + row];
    hi += matrix[12 + row];
    if (!std::isfinite(lo) || !std::isfinite(hi))
      return unavailable_box();
    result.bounds[row] = lo;
    result.bounds[row + 3] = hi;
  }
  return result;
}
inline LogicalBox reference_box(const Model &m, const Instance &item) {
  if (item.geometry_reference >= m.geometry_references.size() ||
      m.fragment_version < 2)
    return unavailable_box();
  const auto &ref = m.geometry_references[item.geometry_reference];
  if (ref.bounds == std::array<float, 6>{1, 1, 1, 0, 0, 0})
    return {};
  LogicalBox part{BoxStatus::available};
  for (unsigned j = 0; j < 3; ++j) {
    const auto lo = ref.bounds[j], hi = ref.bounds[j + 3];
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi ||
        !std::isfinite(ref.origin[j]))
      return unavailable_box();
    part.bounds[j] = lo;
    part.bounds[j + 3] = hi;
  }
  return part;
}
} // namespace nwd::detail
