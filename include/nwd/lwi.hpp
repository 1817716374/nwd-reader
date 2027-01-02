#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Standalone LightWorkImage streams. LtImage archive objects use
// decode_lightworks_image instead. Text is stored verbatim, without recoding.
enum class LwiTag : uint8_t {
  real_pair = 0,
  dimensions = 1,
  pair2 = 2,
  pair3 = 3,
  scalar = 4,
  marker = 5,
  colour = 6,
  background = 7,
  clear = 8,
  coloured_pair = 9,
  coloured_quad = 10,
  line = 11,
  real_quad = 12,
  points13 = 13,
  points14 = 14,
  points15 = 15,
  coloured_points = 16,
  raster = 17,
  end = 18,
  control = 19,
  comment = 20,
  producer = 21,
  source = 22,
  user = 23,
  signature = 24,
  timestamp = 25,
  text26 = 26,
  text27 = 27,
  marker28 = 28,
  primitive = 29,
  real = 30
};
struct LwiPoint {
  int32_t x = 0, y = 0;
  std::optional<std::array<uint8_t, 3>> rgb;
};
struct LwiRecord {
  LwiTag tag{};
  size_t offset = 0, size = 0; // includes tag and any terminator
  std::string_view text;
  std::optional<std::array<uint8_t, 3>> rgb;
  // Big-endian 32-bit operands converted to host order. This includes
  // primitive flags and count, signature version and raster x, y, width.
  std::array<uint32_t, 8> words{};
  uint8_t word_count = 0;
  int32_t integer(size_t index) const;
  float real(size_t index) const;
  // Tags 13..16 and variable-length point primitives. No per-point copies.
  std::span<const uint8_t> point_data;
  uint32_t point_count = 0;
  LwiPoint point(size_t index) const;
  Id raster = none;
};

class LwiRaster {
  friend class LwiDocument;
  uint32_t x_ = 0, y_ = 0, width_ = 0;
  std::span<const uint8_t> runs_;
  std::vector<size_t> rows_;

public:
  uint32_t x() const noexcept { return x_; }
  uint32_t y() const noexcept { return y_; }
  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept {
    return rows_.empty() ? 0 : static_cast<uint32_t>(rows_.size() - 1);
  }
  // Each row is in saved order. Each run is count, red, green, blue.
  std::span<const uint8_t> encoded_row(uint32_t row) const;
  void decode_row(uint32_t row, std::span<uint8_t> rgb) const;
  LightWorksImage decode(uint64_t max_bytes = 256ull << 20) const;
};

struct LwiLimits {
  uint64_t max_records = 1000000;
  uint64_t max_rows = 1000000;
  uint64_t max_points = 20000000;
};
// Signature check only. A matching header does not validate the body.
bool is_lwi(std::span<const uint8_t>) noexcept;
// Borrowed views. Keep the input buffer alive and unchanged. Unknown opcodes
// leave the first undecoded record and all subsequent bytes in tail().
class LwiDocument {
  uint32_t version_ = 0, width_ = 0, height_ = 0;
  std::vector<LwiRecord> records_;
  std::vector<LwiRaster> rasters_;
  std::span<const uint8_t> tail_;
  std::string diagnostic_;
  bool explicit_end_ = false, drawing_ = false;

public:
  explicit LwiDocument(std::span<const uint8_t>, LwiLimits = {});
  uint32_t version() const noexcept { return version_; }
  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept { return height_; }
  bool complete() const noexcept { return diagnostic_.empty(); }
  bool explicit_end() const noexcept { return explicit_end_; }
  std::string_view diagnostic() const noexcept { return diagnostic_; }
  std::span<const uint8_t> tail() const noexcept { return tail_; }
  std::span<const LwiRecord> records() const noexcept { return records_; }
  std::span<const LwiRaster> rasters() const noexcept { return rasters_; }
  // Only for one complete, full-size raster with no competing primitives.
  const LwiRaster *single_raster() const noexcept;
};

enum class LwiOrigin {
  presenter,
  texture,
  plot,
  resource,
  fbx_texture,
  fbx_video,
  inline_presenter
};
struct LwiUse {
  LwiOrigin origin{};
  Id source = none;
  // Project index for presenter, inline_presenter, texture and plot. Scene::resources
  // or FbxData::textures/videos index for the other three origins.
  Id index = none;
  Id block = none; // scene resource directory index for origin == resource
};
struct LwiAsset {
  std::span<const uint8_t> bytes;
  std::vector<LwiUse> uses;
};
// Groups loaded references by exact buffer identity. No disk access.
// The returned views borrow the unchanged Project and its sources.
std::vector<LwiAsset> lwi_assets(const Project &, uint64_t max_uses = 1000000);
} // namespace nwd
