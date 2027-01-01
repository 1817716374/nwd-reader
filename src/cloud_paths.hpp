#pragma once
#include "nwd/reader.hpp"

namespace nwd::detail {
// File slots have already passed the owner's reference lookup. Populate
// descendants only within the same direct occurrence and global map.
void bind_cloud_paths(const Project &, Id owner,
                      std::span<NativeCloudTarget> paths, const Options &);
} // namespace nwd::detail
