#pragma once
#include "nwd/rcp_octree.hpp"
#include "rcp_number.hpp"
namespace nwd::detail::rcp_geometry {
using SelectionPoint = RcpSelectionPoint;
inline std::optional<uint32_t> layer_number(RcpField v) noexcept {
  if (!v || v->empty())
    return {};
  uint32_t result{};
  auto end = v->data() + v->size();
  auto r = std::from_chars(v->data(), end, result);
  if (r.ec != std::errc{} || r.ptr != end)
    return {};
  return result;
}
inline std::optional<bool> layer_flag(RcpField f) noexcept {
  // Layer records are zero-initialized before reading optional attributes.
  if (!f)
    return false;
  auto v = layer_number(f);
  if (!v)
    return {};
  return *v != 0;
}
inline SelectionPoint coordinates(const std::array<RcpField, 3> &xyz) {
  return {detail::rcp_number(xyz[0]), detail::rcp_number(xyz[1]),
          detail::rcp_number(xyz[2])};
}
inline SelectionPoint shape_position(const RcpSelectionShape &s) {
  return coordinates(s.xyz);
}
inline bool valid_point(const SelectionPoint &p) noexcept {
  return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}
inline bool valid_box(const SelectionPoint &a,
                      const SelectionPoint &b) noexcept {
  return valid_point(a) && valid_point(b) && a[0] <= b[0] && a[1] <= b[1] &&
         a[2] <= b[2];
}
inline bool tiny_box(const SelectionPoint &a,
                     const SelectionPoint &b) noexcept {
  return b[0] - a[0] < 1e-5 && b[1] - a[1] < 1e-5 && b[2] - a[2] < 1e-5;
}
} // namespace nwd::detail::rcp_geometry
