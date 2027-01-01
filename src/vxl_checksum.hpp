#pragma once
#include "archive_checksum.hpp"
#include <nwd/reader.hpp>
namespace nwd::detail {
using VxlPrefix = std::optional<ArchiveChecksum>;
inline VxlPrefix vxl_prefix(std::string_view path) {
  if (path.empty())
    return {};
  ArchiveChecksum sink;
  sink.word(100);
  sink.word(181);
  if (!sink.string("lcldrc") || !sink.string("VXL") || !sink.string(path))
    return {};
  return sink;
}
inline uint32_t vxl_checksum(ArchiveChecksum sink, Id schema, Id scan,
                             const std::array<uint8_t, 16> &guid, Id voxel,
                             uint32_t flags, const std::array<float, 6> &bounds,
                             uint32_t flags2, uint32_t kind) {
  sink.word(schema + 1);
  sink.word(scan);
  sink.append(guid.data(), guid.size());
  sink.word(voxel);
  sink.word(flags);
  sink.append(bounds.data(), bounds.size() * sizeof(float));
  sink.word(flags2);
  sink.word(kind);
  sink.align(8);
  return sink.sum;
}
} // namespace nwd::detail
