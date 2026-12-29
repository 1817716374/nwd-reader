#include "transform_evaluation.hpp"
#include "rotation.hpp"
#include "nwd/reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace nwd::detail {
namespace {
using M3 = std::array<double, 9>;
constexpr M3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
double &at(M3 &a, unsigned r, unsigned c) { return a[3 * c + r]; }
double at(const M3 &a, unsigned r, unsigned c) { return a[3 * c + r]; }
M3 transpose(const M3 &a) {
  M3 b{};
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r)
      at(b, r, c) = at(a, c, r);
  return b;
}
M3 multiply(const M3 &a, const M3 &b) {
  M3 out{};
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r)
      at(out, r, c) = (at(a, r, 0) * at(b, 0, c) + at(a, r, 1) * at(b, 1, c)) +
                      at(a, r, 2) * at(b, 2, c);
  return out;
}
template <size_t N> bool finite(const std::array<double, N> &a) {
  return std::all_of(a.begin(), a.end(),
                     [](double x) { return std::isfinite(x); });
}
bool near(double x, double y, double tolerance) {
  return std::abs(x - y) <= tolerance;
}
void fail() { throw Error("transform evaluation: unreliable factorization"); }

// The native unscaled, unsorted symmetric Jacobi sequence. Upper triangle,
// accumulated diagonal corrections, three threshold sweeps, at most 50 sweeps.
// Do not substitute the relative-convergence factor_affine implementation.
bool diagonalize(M3 a, std::array<double, 3> &d, M3 &axes) {
  d = {a[0], a[4], a[8]};
  auto b = d;
  std::array<double, 3> z{};
  axes = identity;
  for (unsigned sweep = 0; sweep < 50; ++sweep) {
    const double sum =
        (std::abs(at(a, 0, 1)) + std::abs(at(a, 0, 2))) + std::abs(at(a, 1, 2));
    if (!std::isfinite(sum))
      return false;
    if (sum == 0)
      return true;
    const double threshold = sweep < 3 ? (sum * .2) / 9 : 0;
    for (unsigned p = 0; p < 2; ++p)
      for (unsigned q = p + 1; q < 3; ++q) {
        const double off = at(a, p, q), g = 100 * std::abs(off);
        if (sweep > 3 && std::abs(d[p]) + g == std::abs(d[p]) &&
            std::abs(d[q]) + g == std::abs(d[q])) {
          at(a, p, q) = 0;
          continue;
        }
        if (!(std::abs(off) > threshold))
          continue;
        const double h = d[q] - d[p];
        double t;
        if (std::abs(h) + g == std::abs(h)) {
          t = off / h;
        } else {
          const double theta = (.5 * h) / off;
          t = 1 / (std::sqrt(1 + theta * theta) + std::abs(theta));
          if (theta < 0)
            t = -t;
        }
        const double c = 1 / std::sqrt(1 + t * t), s = t * c;
        const double tau = s / (1 + c), correction = t * off;
        z[p] -= correction;
        z[q] += correction;
        d[p] -= correction;
        d[q] += correction;
        at(a, p, q) = 0;
        const auto rotate = [&](double &x, double &y) {
          const double old = x;
          x = old - s * (y + tau * old);
          y = y + s * (old - tau * y);
        };
        for (unsigned j = 0; j < p; ++j)
          rotate(at(a, j, p), at(a, j, q));
        for (unsigned j = p + 1; j < q; ++j)
          rotate(at(a, p, j), at(a, j, q));
        for (unsigned j = q + 1; j < 3; ++j)
          rotate(at(a, p, j), at(a, q, j));
        for (unsigned j = 0; j < 3; ++j)
          rotate(at(axes, j, p), at(axes, j, q));
      }
    for (unsigned i = 0; i < 3; ++i) {
      b[i] += z[i];
      d[i] = b[i];
      z[i] = 0;
    }
  }
  return false;
}
struct Factors {
  std::array<double, 3> scales;
  M3 rotation;
};
Factors factor(const M3 &a) {
  const auto gram = multiply(transpose(a), a);
  std::array<double, 3> eigenvalues;
  M3 axes;
  if (!finite(gram) || !diagonalize(gram, eigenvalues, axes))
    fail();
  const double hi = std::max({eigenvalues[0], eigenvalues[1], eigenvalues[2]});
  const double lo = std::min({eigenvalues[0], eigenvalues[1], eigenvalues[2]});
  if (!finite(eigenvalues) ||
      !(lo > hi * (64 * std::numeric_limits<double>::epsilon())))
    fail();
  // Native six-term determinant, preserving its evaluation order.
  const double det =
      ((((a[0] * a[4] * a[8] + a[1] * a[5] * a[6]) + a[2] * a[3] * a[7]) -
        a[0] * a[5] * a[7]) -
       a[3] * a[1] * a[8]) -
      a[2] * a[4] * a[6];
  if (!std::isfinite(det) || det == 0)
    fail();
  Factors out;
  M3 inverse_scale{};
  for (unsigned i = 0; i < 3; ++i) {
    out.scales[i] = (det < 0 ? -1 : 1) * std::sqrt(eigenvalues[i]);
    inverse_scale[4 * i] = 1 / out.scales[i];
  }
  // Column-space counterpart of the native three Matrix3 products, retaining
  // the inner multiplication before applying A (not (A*U)*D^-1*U^T).
  const auto inverse_stretch =
      multiply(axes, multiply(inverse_scale, transpose(axes)));
  out.rotation = multiply(a, inverse_stretch);
  const auto ortho = multiply(transpose(out.rotation), out.rotation);
  if (!finite(out.rotation) || !finite(out.scales))
    fail();
  for (unsigned i = 0; i < 9; ++i)
    if (!near(ortho[i], identity[i], 2e-10))
      fail();
  M3 scale{};
  for (unsigned i = 0; i < 3; ++i)
    scale[4 * i] = out.scales[i];
  const auto stretch = multiply(axes, multiply(scale, transpose(axes)));
  const auto reconstructed = multiply(out.rotation, stretch);
  double magnitude = 0;
  for (double x : a)
    magnitude = std::max(magnitude, std::abs(x));
  if (!finite(reconstructed))
    fail();
  for (unsigned i = 0; i < 9; ++i)
    if (std::abs(reconstructed[i] / magnitude - a[i] / magnitude) > 2e-10)
      fail();
  return out;
}
} // namespace

EvaluatedTransform evaluate_tagged_transform(const std::array<double, 16> &m,
                                             uint32_t flags, double tolerance) {
  if (!std::isfinite(tolerance) || tolerance < 0)
    throw Error("transform evaluation: invalid tolerance");
  EvaluatedTransform out{m, flags};
  auto &v = out.matrix;
  if (out.flags & 32) {
    const std::array<double, 4> row{v[3], v[7], v[11], v[15]};
    out.repaired_projective_row = !finite(row);
    if (!out.repaired_projective_row &&
        (!near(row[0], 0, tolerance) || !near(row[1], 0, tolerance) ||
         !near(row[2], 0, tolerance) || !near(row[3], 1, tolerance)))
      return out; // No other component is examined on the projective branch.
    out.matrix4_to_affine = true;
    out.flags = 23; // Assignment, not a bit clear: unknown bits are discarded.
    v[3] = v[7] = v[11] = 0;
    v[15] = 1;
  }
  if (out.flags & 16) {
    const std::array<double, 3> t{v[12], v[13], v[14]};
    out.repaired_translation = !finite(t);
    if (out.repaired_translation ||
        (near(t[0], 0, tolerance) && near(t[1], 0, tolerance) &&
         near(t[2], 0, tolerance))) {
      v[12] = v[13] = v[14] = 0;
      out.flags &= ~16u;
    }
  }
  if (!(out.flags & 7))
    return out;
  M3 linear;
  bool is_identity = true;
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r) {
      const unsigned i = 3 * c + r;
      linear[i] = v[4 * c + r];
      is_identity &= near(linear[i], identity[i], tolerance);
    }
  out.repaired_linear = !finite(linear);
  if (out.repaired_linear || is_identity) {
    linear = identity;
    out.flags &= ~7u;
  } else {
    out.factor_used = true;
    const auto f = factor(linear);
    if (!near(f.scales[0], f.scales[1], tolerance) ||
        !near(f.scales[1], f.scales[2], tolerance))
      return out; // Nonuniform matrices retain all original linear tags/data.
    auto q = rotation_quaternion(f.rotation);
    if (!finite(q))
      fail();
    out.uniform_recomposed = true;
    out.flags &= ~4u;
    if (near(q[0], 0, tolerance) && near(q[1], 0, tolerance) &&
        near(q[2], 0, tolerance) && near(q[3], 1, tolerance)) {
      q = {0, 0, 0, 1};
      out.flags &= ~1u;
    } else {
      out.flags |= 1u;
    }
    linear = quaternion_matrix(q);
    if (near(f.scales[0], 1, tolerance)) {
      out.flags &= ~2u;
    } else {
      out.flags |= 2u;
      for (auto &x : linear)
        x *= f.scales[0];
    }
    if (!finite(linear))
      fail();
  }
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r)
      v[4 * c + r] = linear[3 * c + r];
  return out;
}
} // namespace nwd::detail
