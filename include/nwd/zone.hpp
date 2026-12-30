#pragma once
#include "reader.hpp"

namespace nwd {
enum class ZoneType : uint32_t {
  site = 0,
  building = 1,
  floor = 2,
  area = 3,
  room = 4,
  other = 5,
  custom = 6
};

// Use SavedZone::zone_type to distinguish the stored value from the default.
inline std::optional<ZoneType> zone_type(const SavedZone &zone) noexcept {
  const auto type = zone.effective_zone_type();
  if (type > static_cast<uint32_t>(ZoneType::custom))
    return std::nullopt;
  return static_cast<ZoneType>(type);
}

// This is the saved application state, independent of the render flags.
inline std::optional<bool> zone_applied(const SavedZone &zone) noexcept {
  switch (zone.effective_apply_status()) {
  case 1:
    return true;
  case 2:
    return false;
  default:
    return std::nullopt;
  }
}
} // namespace nwd
