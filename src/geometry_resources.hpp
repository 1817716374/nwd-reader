#pragma once
#include "geometry_stream.hpp"
#include <nwd/geometry_store.hpp>

namespace nwd::detail {
void read_shared_table(Model &, std::span<const uint8_t>, const Options &,
                       GeometryStreamContext, std::vector<SharedNodeSlot> *);
} // namespace nwd::detail
