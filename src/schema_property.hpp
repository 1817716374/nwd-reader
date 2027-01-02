#pragma once
#include <nwd/reader.hpp>
#include <algorithm>

namespace nwd::detail {
// The dictionary uses the leaf display ID for both names. Localization
// requires context when the narrow ID cannot be widened as ASCII.
inline bool valid_schema_key(std::string_view id) noexcept {
  return !id.empty() && id.find('\0') == std::string_view::npos;
}
inline bool ascii_schema_key(std::string_view id) noexcept {
  return std::all_of(id.begin(), id.end(),
                     [](unsigned char c) { return c < 128; });
}
// Text and formatted GUIDs use SchemaPropertyView::text instead.
inline Value schema_numeric_value(const SchemaPropertyView &p) noexcept {
  Value v;
  v.tag = p.tag;
  v.number[0] = p.value().number;
  v.integer = p.tag == 3 ? p.value().integer != 0 : p.value().integer;
  return v;
}
} // namespace nwd::detail
