#pragma once
#include "nwd/reader.hpp"

namespace nwd::detail {
std::optional<std::array<double, 16>> rfa_file_frame(const Model &, Id path);
// Input slots contain direct reference nodes at verified file roots.
// Output slots contain indices into Project::rfa_targets, or none.
void bind_rfa_paths(Project &, Id owner, std::span<Id> slots,
                    double meters_per_unit, const Options &);
} // namespace nwd::detail
