#pragma once
#include "internal.hpp"

namespace nwd::detail::matrix4 {
using Matrix = std::array<double, 16>;
inline Matrix identity() {
  return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}
inline Matrix multiply(const Matrix &a, const Matrix &b) {
  Matrix c{};
  for (unsigned col = 0; col < 4; ++col)
    for (unsigned row = 0; row < 4; ++row)
      for (unsigned k = 0; k < 4; ++k)
        c[col * 4 + row] += a[k * 4 + row] * b[col * 4 + k];
  return c;
}
inline Matrix inverse(const Matrix &m) {
  double a[4][8]{};
  for (unsigned row = 0; row < 4; ++row) {
    for (unsigned col = 0; col < 4; ++col)
      a[row][col] = m[col * 4 + row];
    a[row][4 + row] = 1;
  }
  for (unsigned col = 0; col < 4; ++col) {
    unsigned pivot = col;
    for (unsigned row = col + 1; row < 4; ++row)
      if (std::abs(a[row][col]) > std::abs(a[pivot][col]))
        pivot = row;
    require(a[pivot][col] != 0 && std::isfinite(a[pivot][col]),
            "singular source base transform");
    for (unsigned j = 0; j < 8; ++j)
      std::swap(a[pivot][j], a[col][j]);
    double scale = a[col][col];
    for (double &v : a[col])
      v /= scale;
    for (unsigned row = 0; row < 4; ++row)
      if (row != col) {
        double factor = a[row][col];
        for (unsigned j = 0; j < 8; ++j)
          a[row][j] -= factor * a[col][j];
      }
  }
  Matrix out{};
  for (unsigned col = 0; col < 4; ++col)
    for (unsigned row = 0; row < 4; ++row) {
      out[col * 4 + row] = a[row][4 + col];
      require(std::isfinite(out[col * 4 + row]),
              "nonfinite inverse base transform");
    }
  return out;
}
} // namespace nwd::detail::matrix4
