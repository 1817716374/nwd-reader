#pragma once
#include "utf8.hpp"
#include <optional>
#include <zlib.h>

namespace nwd::detail {
// Ordinary binary geometry archive. Lengths are UTF-8 byte counts.
// A copy keeps the checksum state before writing per-fragment fields.
struct ArchiveChecksum {
  uint32_t sum = 1;
  size_t bytes = 0;

  void append(const void *data, size_t n) {
    if (n) {
      sum = static_cast<uint32_t>(
          adler32_z(sum, static_cast<const Bytef *>(data), n));
      bytes += n;
    }
  }
  void align(unsigned width) {
    const uint64_t zero = 0;
    append(&zero, (width - bytes % width) % width);
  }
  void word(uint32_t v) {
    align(4);
    append(&v, sizeof(v));
  }
  bool string(std::optional<std::string_view> value) {
    if (!value) {
      word(UINT32_MAX);
      return true;
    }
    // Keep the wire value in the graph. Do not guess a lossy conversion.
    if (value->size() > 0x1000000 || value->find('\0') != value->npos ||
        !is_valid_utf8(*value))
      return false;
    word(static_cast<uint32_t>(value->size()));
    append(value->data(), value->size());
    return true;
  }
};
} // namespace nwd::detail
