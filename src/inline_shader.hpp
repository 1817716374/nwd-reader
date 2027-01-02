#pragma once
#include "internal.hpp"

namespace nwd::detail {
// Inline Presenter shaders use their own tag table, distinct from scene
// properties and archive fields. The caller owns the string table and budget.
template <typename ReadString>
Value inline_shader_value(Cursor &r, ReadString read_string) {
  Value v;
  v.tag = r.u32();
  switch (v.tag) {
  case 1:
    v.integer = r.read<int32_t>();
    break;
  case 2:
  case 5:
  case 6:
    v.integer = r.u32();
    break;
  case 3:
    v.number[0] = r.read<double>();
    break;
  case 7:
  case 8:
  case 9:
    for (auto &x : v.number)
      x = r.read<double>();
    break;
  case 10:
    v.string = read_string();
    break;
  default:
    throw UnsupportedLayout("Presenter shader argument type " +
                            std::to_string(v.tag));
  }
  return v;
}
} // namespace nwd::detail
