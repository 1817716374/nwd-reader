#pragma once
#include <cstdint>

namespace nwd::detail {
// Bits 18, 19 and 21 encode a three-bit group classification. Older
// versions choose the first active class in priority order.
enum class GroupClass : uint8_t { other, insert, layer, collection, composite };
constexpr GroupClass group_class(uint32_t flags, uint32_t version) {
  if (version < 249) {
    if (flags & 0x80000)
      return GroupClass::layer;
    if (flags & 0x200000)
      return version >= 5 ? GroupClass::composite : GroupClass::other;
    return flags & 0x40000 ? GroupClass::insert : GroupClass::other;
  }
  switch (flags & 0x2c0000) {
  case 0x40000:
    return GroupClass::insert;
  case 0x80000:
    return GroupClass::layer;
  case 0xc0000:
    return GroupClass::collection;
  case 0x200000:
    return GroupClass::composite;
  default:
    return GroupClass::other;
  }
}
} // namespace nwd::detail
