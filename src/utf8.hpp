#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace nwd::detail {
inline bool is_valid_utf8(std::string_view value) {
  std::size_t i = 0;
  while (i < value.size()) {
    const auto first = static_cast<uint8_t>(value[i]);
    if (first <= 0x7f) {
      ++i;
      continue;
    }
    uint32_t codepoint = 0;
    std::size_t count = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      codepoint = first & 0x1f;
      count = 1;
    } else if (first >= 0xe0 && first <= 0xef) {
      codepoint = first & 0x0f;
      count = 2;
    } else if (first >= 0xf0 && first <= 0xf4) {
      codepoint = first & 0x07;
      count = 3;
    } else {
      return false;
    }
    if (count > value.size() - i - 1)
      return false;
    for (std::size_t j = 1; j <= count; ++j) {
      const auto byte = static_cast<uint8_t>(value[i + j]);
      if ((byte & 0xc0) != 0x80)
        return false;
      codepoint = (codepoint << 6) | (byte & 0x3f);
    }
    if ((count == 2 && codepoint < 0x800) ||
        (count == 3 && codepoint < 0x10000) ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
        codepoint > 0x10ffff)
      return false;
    i += count + 1;
  }
  return true;
}
} // namespace nwd::detail
