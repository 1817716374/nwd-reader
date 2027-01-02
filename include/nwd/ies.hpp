#pragma once
#include <nwd/reader.hpp>

namespace nwd {
struct IesTilt {
  uint32_t geometry = 0;
  std::vector<double> angles, factors;
};
struct IesProfile {
  // Empty for unversioned files. Labels preserve order and duplicates.
  std::string version;
  std::vector<std::string> labels;
  std::optional<IesTilt> tilt;
  std::string tilt_file; // external TILT name, never opened by the decoder
  uint32_t lamps = 0;
  double lumens_per_lamp = 0, candela_multiplier = 0;
  uint32_t photometric_type = 0, units = 0;
  double width = 0, length = 0, height = 0;
  double ballast_factor = 0, auxiliary = 0, watts = 0;
  std::vector<double> vertical, horizontal, candela;
  // One horizontal plane, in vertical angle order. Raw samples, before
  // candela_multiplier, ballast or tilt corrections. Borrows this profile.
  std::span<const double> plane(size_t horizontal_index) const;
};
// Budget counts labels, numeric fields and samples. Throws Error on malformed
// tables, non-finite numbers, unsupported headers or unexpected trailing data.
IesProfile decode_ies(std::span<const uint8_t>, uint64_t max_records = 4000000);
IesTilt decode_ies_tilt(std::span<const uint8_t>,
                        uint64_t max_records = 4000000);
} // namespace nwd
