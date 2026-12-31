#pragma once
#include "internal.hpp"
#include <charconv>

namespace nwd::detail {
inline double rcp_number(const std::optional<std::string_view> &v) {
  detail::require(v && !v->empty(), "missing point cloud numeric field");
  auto text = *v;
  if (text.front() == '+') {
    text.remove_prefix(1);
    detail::require(!text.empty() && text.front() != '-',
                    "invalid point cloud numeric sign");
  }
  double x{};
  const auto end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, x);
  detail::require(result.ec == std::errc{} && result.ptr == end &&
                      std::isfinite(x),
                  "invalid point cloud numeric field");
  return x;
}
} // namespace nwd::detail
