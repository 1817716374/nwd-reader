#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Saved type-13 bitfield, distinct from FragmentFlags (the shape word).
struct FragmentDisplay {
  PrimitiveTypes primitives;
  bool force_render, hide_render;
  std::optional<bool> ignore_clip; // absent before version 78
  uint16_t modified;               // saved bits 8..15 in their original positions
  uint32_t unassigned;             // all other bits for this version

  // The modern primitive filter alone. Does not apply path visibility,
  // parent traversal, clipping, overrides or a rendering policy.
  constexpr bool passes_primitive_filter(PrimitiveTypes enabled) const {
    return !hide_render && (primitives.mask & enabled.mask & 31u) != 0;
  }
};
constexpr FragmentDisplay fragment_display(uint32_t bits, uint32_t version) {
  auto mask = 0xff03u;
  if (version >= 10)
    mask |= 0x3cu;
  if (version >= 78)
    mask |= 0x40u;
  if (version >= 96)
    mask |= 0x80u;
  return {primitive_types(bits, version), (bits & 1) != 0, (bits & 2) != 0,
          version >= 78 ? std::optional<bool>((bits & 64) != 0) : std::nullopt,
          static_cast<uint16_t>(bits & 0xff00), bits & ~mask};
}
constexpr FragmentDisplay fragment_display(const Model &m, const Instance &i) {
  return fragment_display(i.bits, m.fragment_version);
}
} // namespace nwd
