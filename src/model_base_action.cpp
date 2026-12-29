#include "model_base_action.hpp"
#include "nwd/reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace nwd::detail {
namespace {
using M3 = std::array<double, 9>;
using M4 = std::array<double, 16>;
constexpr M3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
void fail() { throw Error("model base action: unreliable affine inverse"); }
void finite(double x) {
  if (!std::isfinite(x))
    fail();
}
void affine(const M4 &m) {
  if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1)
    throw Error("model base action: expected affine input");
}
M3 linear(const M4 &m) {
  M3 a;
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r)
      a[c * 3 + r] = m[c * 4 + r];
  return a;
}
void set_linear(M4 &m, const M3 &a) {
  for (unsigned c = 0; c < 3; ++c)
    for (unsigned r = 0; r < 3; ++r)
      m[c * 4 + r] = a[c * 3 + r];
}

// Row-major M=A^T in native storage. Scaled partial-pivot LU, retaining the
// native tie choice (last maximum row), followed by three basis solves.
M3 inverse_lu(M3 a) {
  std::array<double, 3> scale;
  std::array<unsigned, 3> pivots;
  for (unsigned r = 0; r < 3; ++r) {
    const double largest = std::max(
        {std::abs(a[3 * r]), std::abs(a[3 * r + 1]), std::abs(a[3 * r + 2])});
    if (largest == 0)
      fail();
    scale[r] = 1 / largest;
    finite(scale[r]);
  }
  for (unsigned c = 0; c < 3; ++c) {
    for (unsigned r = 0; r < c; ++r) {
      double sum = a[3 * r + c];
      for (unsigned k = 0; k < r; ++k)
        sum -= a[3 * r + k] * a[3 * k + c];
      a[3 * r + c] = sum;
    }
    double largest = 0;
    unsigned pivot = c;
    for (unsigned r = c; r < 3; ++r) {
      double sum = a[3 * r + c];
      for (unsigned k = 0; k < c; ++k)
        sum -= a[3 * r + k] * a[3 * k + c];
      finite(sum);
      a[3 * r + c] = sum;
      const double candidate = scale[r] * std::abs(sum);
      finite(candidate);
      if (candidate >= largest) {
        largest = candidate;
        pivot = r;
      }
    }
    if (pivot != c) {
      for (unsigned k = 0; k < 3; ++k)
        std::swap(a[3 * pivot + k], a[3 * c + k]);
      scale[pivot] = scale[c];
    }
    pivots[c] = pivot;
    if (a[4 * c] == 0)
      fail();
    if (c != 2) {
      const double reciprocal = 1 / a[4 * c];
      finite(reciprocal);
      for (unsigned r = c + 1; r < 3; ++r)
        a[3 * r + c] *= reciprocal;
    }
  }
  M3 out;
  for (unsigned c = 0; c < 3; ++c) {
    std::array<double, 3> b{};
    b[c] = 1;
    int first = -1;
    for (unsigned r = 0; r < 3; ++r) {
      double sum = b[pivots[r]];
      b[pivots[r]] = b[r];
      if (first >= 0)
        for (unsigned k = static_cast<unsigned>(first); k < r; ++k)
          sum -= a[3 * r + k] * b[k];
      else if (sum != 0)
        first = static_cast<int>(r);
      b[r] = sum;
    }
    for (int r = 2; r >= 0; --r) {
      double sum = b[r];
      for (unsigned k = r + 1; k < 3; ++k)
        sum -= a[3 * r + k] * b[k];
      b[r] = sum / a[4 * r];
      finite(b[r]);
      out[3 * r + c] = b[r];
    }
  }
  return out;
}
// A backward residual checks the returned inverse without rejecting a merely
// large magnitude or pretending to certify forward accuracy in ill-conditioned
// systems. The subsequent Evaluate has its own checked factorization boundary.
void check_inverse(const M3 &a, const M3 &b) {
  double an = 0, bn = 0;
  for (unsigned r = 0; r < 3; ++r) {
    double ar = 0, br = 0;
    for (unsigned c = 0; c < 3; ++c) {
      finite(b[3 * r + c]);
      ar += std::abs(a[3 * r + c]);
      br += std::abs(b[3 * r + c]);
    }
    an = std::max(an, ar);
    bn = std::max(bn, br);
  }
  finite(an);
  finite(bn);
  for (unsigned r = 0; r < 3; ++r)
    for (unsigned c = 0; c < 3; ++c) {
      const double x =
          (a[3 * r] * b[c] + a[3 * r + 1] * b[3 + c]) + a[3 * r + 2] * b[6 + c];
      finite(x);
      const double residual = std::abs(x - (r == c ? 1. : 0.)) / an / bn;
      if (!(residual <= 256 * std::numeric_limits<double>::epsilon()))
        fail();
    }
}
M3 inverse_general(const M3 &a, AffineInversePath &path) {
  for (double x : a)
    finite(x);
  if (a == identity) {
    path = AffineInversePath::matrix_identity;
    return identity;
  }
  // Keep the inverse routine's positive/negative accumulation order; it is
  // different from the six-term determinant used by Evaluate's Factor.
  const std::array<double, 6> terms{
      (a[0] * a[4]) * a[8],    (a[1] * a[5]) * a[6],
      (a[2] * a[3]) * a[7],    ((-a[2]) * a[4]) * a[6],
      ((-a[1]) * a[3]) * a[8], ((-a[0]) * a[5]) * a[7]};
  double positive = 0, negative = 0;
  for (double x : terms) {
    finite(x);
    (x >= 0 ? positive : negative) += x;
  }
  const double determinant = negative + positive, sum = positive - negative;
  finite(determinant);
  finite(sum);
  if (sum == 0)
    fail(); // Native division by zero is not a valid inverse.
  M3 out;
  if (std::abs(determinant / sum) < 1e-15) {
    path = AffineInversePath::lu;
    out = inverse_lu(a);
  } else {
    path = AffineInversePath::cofactors;
    const double d = 1 / determinant;
    finite(d);
    out = {(a[4] * a[8] - a[7] * a[5]) * d, -((a[1] * a[8] - a[7] * a[2]) * d),
           (a[1] * a[5] - a[2] * a[4]) * d, -((a[3] * a[8] - a[6] * a[5]) * d),
           (a[0] * a[8] - a[6] * a[2]) * d, -((a[5] * a[0] - a[3] * a[2]) * d),
           (a[3] * a[7] - a[6] * a[4]) * d, -((a[0] * a[7] - a[6] * a[1]) * d),
           (a[0] * a[4] - a[3] * a[1]) * d};
  }
  check_inverse(a, out);
  return out;
}
} // namespace

TaggedAffineInverse inverse_tagged_affine(const TaggedAffineTransform &s) {
  if (s.flags & 32)
    throw Error("model base action: affine inverse received Matrix4 tag");
  if (s.flags == 0)
    return {s, AffineInversePath::inactive};
  TaggedAffineInverse out{};
  out.transform.flags = s.flags;
  auto &m = out.transform.matrix;
  m[15] = 1;
  const unsigned kind = s.flags & 7;
  if (kind) {
    const auto a = linear(s.matrix);
    M3 inverse;
    if (kind == 1) {
      out.path = AffineInversePath::transpose;
      for (unsigned c = 0; c < 3; ++c)
        for (unsigned r = 0; r < 3; ++r) {
          finite(a[3 * r + c]);
          inverse[3 * c + r] = a[3 * r + c];
        }
    } else {
      inverse = inverse_general(a, out.path);
    }
    set_linear(m, inverse);
  }
  if (s.flags & 16) {
    std::array<double, 3> t;
    for (unsigned r = 0; r < 3; ++r) {
      t[r] = -s.matrix[12 + r];
      finite(t[r]);
    }
    if (!kind)
      out.path = AffineInversePath::translation;
    for (unsigned r = 0; r < 3; ++r) {
      m[12 + r] =
          kind ? (m[r] * t[0] + m[4 + r] * t[1]) + m[8 + r] * t[2] : t[r];
      finite(m[12 + r]);
    }
  }
  return out;
}

TaggedAffineTransform append_affine_transform(const TaggedAffineTransform &s,
                                              const M4 &next) {
  affine(next);
  if (s.flags & 32)
    throw Error("model base action: affine composition received Matrix4 tag");
  if (!s.flags)
    return {next, 23};
  TaggedAffineTransform out{{}, s.flags | 23};
  auto &m = out.matrix;
  m[15] = 1;
  if (s.flags == 16) {
    set_linear(m, linear(next));
  } else {
    for (unsigned c = 0; c < 3; ++c)
      for (unsigned r = 0; r < 3; ++r)
        m[4 * c + r] =
            (s.matrix[4 * c] * next[r] + s.matrix[4 * c + 1] * next[4 + r]) +
            s.matrix[4 * c + 2] * next[8 + r];
  }
  for (unsigned r = 0; r < 3; ++r)
    m[12 + r] = !(s.flags & ~7u)
                    ? next[12 + r]
                    : ((s.matrix[12] * next[r] + s.matrix[13] * next[4 + r]) +
                       s.matrix[14] * next[8 + r]) +
                          next[12 + r];
  return out;
}

PreparedModelBaseAction prepare_model_base_action(const M4 &old_base,
                                                  const M4 &new_base,
                                                  bool orientation_hint) {
  affine(old_base);
  affine(new_base);
  PreparedModelBaseAction out;
  out.orientation_hint = orientation_hint;
  out.evaluated_old = evaluate_tagged_transform(old_base, 23);
  out.inverse_old = inverse_tagged_affine(
      {out.evaluated_old.matrix, out.evaluated_old.flags});
  out.composed = append_affine_transform(out.inverse_old.transform, new_base);
  out.delta =
      evaluate_tagged_transform(out.composed.matrix, out.composed.flags);
  out.update_required = out.delta.flags != 0;
  out.stored_base = out.update_required ? new_base : old_base;
  return out;
}
} // namespace nwd::detail
