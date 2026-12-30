#include "tagged_transform.hpp"
#include "affine_factor.hpp"
#include "nwd/reader.hpp"
#include <cmath>

namespace nwd::detail {
namespace {
constexpr std::array<double, 16> identity{1, 0, 0, 0, 0, 1, 0, 0,
                                          0, 0, 1, 0, 0, 0, 0, 1};
void finite(double x) {
  if (!std::isfinite(x))
    throw Error("tagged transform: nonfinite factor component");
}
} // namespace
std::array<double, 16>
affine_from_tagged_transform(const std::array<double, 16> &m, uint32_t flags) {
  auto out = identity;
  if (flags & 0x27)
    for (unsigned c = 0; c < 3; ++c)
      for (unsigned r = 0; r < 3; ++r)
        out[c * 4 + r] = m[c * 4 + r];
  if (flags & 0x30)
    for (unsigned r = 0; r < 3; ++r)
      out[12 + r] = m[12 + r];
  return out;
}
TaggedAffineFactors factor_tagged_transform(const std::array<double, 16> &m,
                                            uint32_t flags) {
  TaggedAffineFactors out;
  if (flags & 0x30)
    for (unsigned r = 0; r < 3; ++r)
      out.translation[r] = m[12 + r];
  if (!(flags & 0x27))
    return out;
  if (flags == 1) {
    for (unsigned c = 0; c < 3; ++c)
      for (unsigned r = 0; r < 3; ++r) {
        const double v = m[c * 4 + r];
        finite(v);
        out.rotation[c * 3 + r] = v;
      }
  } else if (flags == 2) {
    finite(m[0]);
    out.scales.fill(m[0]);
    out.stretch[0] = out.stretch[4] = out.stretch[8] = m[0];
  } else {
    auto linear = identity;
    for (unsigned c = 0; c < 3; ++c)
      for (unsigned r = 0; r < 3; ++r)
        linear[c * 4 + r] = m[c * 4 + r];
    const auto factors = factor_affine(linear);
    if (!factors.value)
      throw Error("tagged transform: general factorization failed");
    out.rotation = factors.value->rotation;
    out.stretch = factors.value->stretch;
    out.scales = factors.value->scales;
  }
  return out;
}
} // namespace nwd::detail
