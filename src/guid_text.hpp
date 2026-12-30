#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
namespace nwd::detail {
// Braced or plain 8-4-4-4-12 text into Windows byte order. The caller
// decides whether a zero identifier is valid in the source field.
inline std::optional<std::array<uint8_t, 16>>
read_guid_text(std::string_view v) {
  using Guid = std::array<uint8_t, 16>;
  if (v.size() == 38 && v.front() == '{' && v.back() == '}')
    v = v.substr(1, 36);
  if (v.size() != 36)
    return {};
  Guid g{};
  size_t at = 0;
  for (size_t i = 0; i < 16; ++i) {
    if ((i == 4 || i == 6 || i == 8 || i == 10) && v[at++] != '-')
      return {};
    auto begin = v.data() + at;
    auto r = std::from_chars(begin, begin + 2, g[i], 16);
    if (r.ec != std::errc{} || r.ptr != begin + 2)
      return {};
    at += 2;
  }
  std::reverse(g.begin(), g.begin() + 4);
  std::swap(g[4], g[5]);
  std::swap(g[6], g[7]);
  return g;
}
} // namespace nwd::detail
