#pragma once
#include <array>
#include <cstdint>

namespace nwd::detail {
// The writer tests the shifted codes against +/- (2^(bits-1)-1).
// At one bit all six entries coincide and the first wins.
inline int32_t normal_axis(const std::array<int, 3> &code, unsigned bits) {
  const int peak = (1 << (bits - 1)) - 1;
  for (unsigned j = 0; j < 3; ++j)
    if (!code[(j + 1) % 3] && !code[(j + 2) % 3] &&
        (code[j] == peak || code[j] == -peak))
      return -1 - static_cast<int>(2 * j) - (code[j] < 0);
  return 0;
}
} // namespace nwd::detail
