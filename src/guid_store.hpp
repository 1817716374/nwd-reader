#pragma once
#include "internal.hpp"
namespace nwd::detail {
struct GuidScope {
  NodeGuidStatus status = NodeGuidStatus::missing_store;
  Id block = none;
  const GuidStore *store = nullptr;
};
std::vector<GuidScope> guid_scopes(const Scene &, std::span<const Chunk>);
void read_guid_store(GuidStore &, Cursor &, const Options &);
} // namespace nwd::detail
