#pragma once
#include "nwd/reader.hpp"
#include <map>
namespace nwd::detail {
std::filesystem::path rcp_canonical_file(const std::filesystem::path &);
struct RcpPathResolution {
  RcpExternalRcsStatus status = RcpExternalRcsStatus::missing;
  std::filesystem::path path;
  std::string diagnostic;
};
RcpPathResolution
rcp_resolve_external(std::optional<std::string_view> relative_path,
                     std::optional<std::string_view> saved_path,
                     const std::filesystem::path &project_directory,
                     std::span<const std::filesystem::path> search_paths,
                     std::span<const RcpPathRemap> remaps);

struct RcpProjectLoader {
  using Cache =
      std::map<std::filesystem::path, std::shared_ptr<const RcsReader>>;
  Cache scans;
  uint64_t xml_left, runtime_left;
  RcpProjectReader open(const std::filesystem::path &,
                        const RcpProjectOptions &);
};
} // namespace nwd::detail
