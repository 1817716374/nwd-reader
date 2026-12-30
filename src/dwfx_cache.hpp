#pragma once
#include "nwd/dwfx.hpp"
#include <map>
#include <unordered_map>

namespace nwd::detail {
class DwfxCache {
  struct File {
    std::shared_ptr<const RcpReader> archive;
    struct Cached {
      std::shared_ptr<const DwfxSheet> sheet;
      std::map<std::array<uint8_t, 16>, Id> guids;
      std::unordered_map<std::string_view, Id> names;
    };
    std::map<std::string, Cached, std::less<>> sheets;
  };
  std::map<std::string, File> files;
  uint64_t selectors = 0;

public:
  DwfxOccurrence resolve(const std::string &key,
                         const std::filesystem::path &file,
                         std::string_view section, const Options &limits,
                         const NwfData &nwf, Id owner, Id node);
};
} // namespace nwd::detail
