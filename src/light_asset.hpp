#pragma once
#include "nwd/asset_values.hpp"
namespace nwd::detail {
// Caller supplies the complete graph-local list for owner, in wire order.
// File records survive malformed asset JSON. Skip typed value projection.
MetadataAssetValues light_asset_files(const ObjectGraph &, Id owner,
                                      uint32_t version, std::span<const Id>,
                                      uint64_t &remaining, std::string &error);
} // namespace nwd::detail
