#include "internal.hpp"
#include "utf8.hpp"
#include "rcp_project_internal.hpp"
#include "rcp_number.hpp"
#include "guid_text.hpp"
#include "nwd/rcp_octree.hpp"
#include "rcp_geometry_internal.hpp"
#include <numeric>
#include <type_traits>
#include <charconv>
#include "expat/nwd_expat_prefix.h"
#define XML_STATIC 1
#include "expat/lib/expat.h"
#include <climits>
#include <cstring>
#include <map>
#include <limits>
#include "bzlib.h"
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nwd {
namespace {
uint16_t zip_u16(std::span<const uint8_t> b, uint64_t at) {
  detail::require(at <= b.size() && 2 <= b.size() - at,
                  "RCP ZIP field outside archive");
  return uint16_t(b[at]) | uint16_t(b[at + 1]) << 8;
}
uint32_t zip_u32(std::span<const uint8_t> b, uint64_t at) {
  detail::require(at <= b.size() && 4 <= b.size() - at,
                  "RCP ZIP field outside archive");
  return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 |
         uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}
uint64_t zip_u64(std::span<const uint8_t> b, uint64_t at) {
  return uint64_t(zip_u32(b, at)) | uint64_t(zip_u32(b, at + 4)) << 32;
}
void zip_range(std::span<const uint8_t> b, uint64_t at, uint64_t n,
               std::string_view what) {
  detail::require(at <= b.size() && n <= b.size() - at,
                  std::string("RCP ZIP ") + std::string(what) +
                      " outside archive");
}
uint32_t zip_crc32(std::span<const uint8_t> bytes) {
  uLong crc = crc32(0L, Z_NULL, 0);
  size_t at = 0;
  while (at < bytes.size()) {
    const auto count = std::min<size_t>(bytes.size() - at, UINT_MAX);
    crc = crc32(crc, bytes.data() + at, static_cast<uInt>(count));
    at += count;
  }
  return static_cast<uint32_t>(crc);
}
void zip_append_utf8(std::string &out, uint32_t cp) {
  if (cp <= 0x7f) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7ff) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp <= 0xffff) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
}
std::string zip_decode_cp437(std::span<const uint8_t> bytes) {
  static constexpr std::array<char32_t, 128> upper = {
      0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
      0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
      0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
      0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
      0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
      0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
      0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
      0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
      0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f,
      0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
      0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
      0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
      0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
      0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
      0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
      0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0};
  std::string result;
  result.reserve(bytes.size());
  for (const auto byte : bytes)
    zip_append_utf8(result, byte < 0x80 ? byte : upper[byte - 0x80]);
  return result;
}
struct UnicodeExtraText {
  std::optional<std::string> text;
  bool conflict = false;
  bool invalid = false;
};
UnicodeExtraText
zip_unicode_extra(std::span<const uint8_t> extra,
                  std::span<const uint8_t> raw_text, uint16_t wanted_id) {
  UnicodeExtraText result;
  uint64_t at = 0;
  std::optional<uint32_t> original_crc;
  while (at < extra.size()) {
    detail::require(extra.size() - at >= 4,
                    "truncated RCP ZIP Unicode text extra field");
    const auto id = zip_u16(extra, at);
    const auto size = zip_u16(extra, at + 2);
    at += 4;
    detail::require(size <= extra.size() - at,
                    "truncated RCP ZIP Unicode text payload");
    const auto field = extra.subspan(static_cast<size_t>(at), size);
    if (id == wanted_id) {
      if (size < 5) {
        result.invalid = true;
        at += size;
        continue;
      }
      if (!original_crc)
        original_crc = zip_crc32(raw_text);
      if (zip_u32(field, 1) != *original_crc) {
        at += size;
        continue;
      }
      if (field[0] != 1) {
        result.invalid = true;
        at += size;
        continue;
      }
      const std::string_view text(
          reinterpret_cast<const char *>(field.data() + 5), size - 5);
      if (detail::is_valid_utf8(text)) {
        if (result.text && *result.text != text)
          result.conflict = true;
        else
          result.text = std::string(text);
      } else
        result.invalid = true;
    }
    at += size;
  }
  return result;
}
bool zip_has_extra(std::span<const uint8_t> extra, uint16_t wanted) {
  uint64_t at = 0;
  while (at < extra.size()) {
    detail::require(extra.size() - at >= 4,
                    "truncated RCP ZIP extra field");
    const auto id = zip_u16(extra, at);
    const auto size = zip_u16(extra, at + 2);
    at += 4;
    detail::require(size <= extra.size() - at,
                    "truncated RCP ZIP extra payload");
    if (id == wanted)
      return true;
    at += size;
  }
  return false;
}
std::pair<std::string, RcpTextEncoding>
zip_decode_name(std::span<const uint8_t> raw_name, uint16_t flags,
                std::span<const uint8_t> central_extra,
                std::span<const uint8_t> local_extra) {
  const std::string_view raw(reinterpret_cast<const char *>(raw_name.data()),
                             raw_name.size());
  if (flags & 0x0800) {
    detail::require(detail::is_valid_utf8(raw), "invalid UTF-8 RCP ZIP filename");
    return {std::string(raw), RcpTextEncoding::utf8_flag};
  }
  const auto central = zip_unicode_extra(central_extra, raw_name, 0x7075);
  const auto local = zip_unicode_extra(local_extra, raw_name, 0x7075);
  if (central.conflict || local.conflict ||
      (central.text && local.text && *central.text != *local.text))
    return {zip_decode_cp437(raw_name),
            RcpTextEncoding::unicode_extra_conflict};
  if (central.text)
    return {std::move(*central.text), RcpTextEncoding::unicode_path_extra};
  if (local.text)
    return {std::move(*local.text), RcpTextEncoding::unicode_path_extra};
  if (central.invalid || local.invalid)
    return {zip_decode_cp437(raw_name), RcpTextEncoding::invalid_unicode_extra};
  const bool unknown_legacy_encoding =
      zip_has_extra(central_extra, 0x0008) ||
      zip_has_extra(local_extra, 0x0008);
  return {zip_decode_cp437(raw_name),
          unknown_legacy_encoding ? RcpTextEncoding::unknown_legacy_encoding
                                  : RcpTextEncoding::cp437};
}
std::pair<std::string, RcpTextEncoding>
zip_decode_comment(std::span<const uint8_t> raw_comment, uint16_t flags,
                   std::span<const uint8_t> central_extra) {
  const char *raw_data = raw_comment.empty()
                             ? ""
                             : reinterpret_cast<const char *>(raw_comment.data());
  const std::string_view raw(raw_data, raw_comment.size());
  if (flags & 0x0800) {
    detail::require(detail::is_valid_utf8(raw),
                    "invalid UTF-8 RCP ZIP comment");
    return {std::string(raw), RcpTextEncoding::utf8_flag};
  }
  const auto unicode = zip_unicode_extra(central_extra, raw_comment, 0x6375);
  if (unicode.conflict)
    return {zip_decode_cp437(raw_comment),
            RcpTextEncoding::unicode_extra_conflict};
  if (unicode.text)
    return {std::move(*unicode.text), RcpTextEncoding::unicode_comment_extra};
  if (unicode.invalid)
    return {zip_decode_cp437(raw_comment),
            RcpTextEncoding::invalid_unicode_extra};
  const bool unknown_legacy_encoding = zip_has_extra(central_extra, 0x0008);
  return {zip_decode_cp437(raw_comment),
          unknown_legacy_encoding ? RcpTextEncoding::unknown_legacy_encoding
                                  : RcpTextEncoding::cp437};
}
struct ZipDirectory {
  uint64_t entries = 0, size = 0, offset = 0;
};
ZipDirectory zip_directory(std::span<const uint8_t> b) {
  detail::require(b.size() >= 22, "RCP ZIP end record absent");
  const uint64_t begin = b.size() > 22 + 65535 ? b.size() - 22 - 65535 : 0;
  uint64_t eocd = UINT64_MAX;
  for (uint64_t at = b.size() - 22;; --at) {
    if (zip_u32(b, at) == 0x06054b50u) {
      const auto comment = zip_u16(b, at + 20);
      if (at + 22ull + comment == b.size()) {
        eocd = at;
        break;
      }
    }
    if (at == begin)
      break;
  }
  detail::require(eocd != UINT64_MAX, "RCP ZIP end record not found");
  const auto disk = zip_u16(b, eocd + 4);
  const auto cd_disk = zip_u16(b, eocd + 6);
  const auto entries_disk = zip_u16(b, eocd + 8);
  const auto entries_total = zip_u16(b, eocd + 10);
  const auto cd_size32 = zip_u32(b, eocd + 12);
  const auto cd_offset32 = zip_u32(b, eocd + 16);
  const bool needs_zip64 = entries_disk == 0xffff || entries_total == 0xffff ||
                           cd_size32 == 0xffffffffu ||
                           cd_offset32 == 0xffffffffu;
  ZipDirectory out;
  if (needs_zip64) {
    detail::require(eocd >= 20 && zip_u32(b, eocd - 20) == 0x07064b50u,
                    "RCP ZIP64 locator absent");
    const auto locator_disk = zip_u32(b, eocd - 16);
    const auto zip64_offset = zip_u64(b, eocd - 12);
    const auto disks = zip_u32(b, eocd - 4);
    zip_range(b, zip64_offset, 12, "ZIP64 end header");
    detail::require(locator_disk == 0 && disks == 1 &&
                        zip_u32(b, zip64_offset) == 0x06064b50u,
                    "multi-disk or invalid RCP ZIP64 archive");
    const auto record_size = zip_u64(b, zip64_offset + 4);
    detail::require(record_size <= UINT64_MAX - 12,
                    "RCP ZIP64 end record size overflow");
    zip_range(b, zip64_offset, 12 + record_size, "ZIP64 end record");
    detail::require(record_size >= 44, "short RCP ZIP64 end record");
    const auto disk64 = zip_u32(b, zip64_offset + 16);
    const auto cd_disk64 = zip_u32(b, zip64_offset + 20);
    const auto entries_disk64 = zip_u64(b, zip64_offset + 24);
    out.entries = zip_u64(b, zip64_offset + 32);
    out.size = zip_u64(b, zip64_offset + 40);
    out.offset = zip_u64(b, zip64_offset + 48);
    detail::require(disk64 == 0 && cd_disk64 == 0 &&
                        entries_disk64 == out.entries,
                    "multi-disk RCP ZIP64 archive");
  } else {
    detail::require(disk == 0 && cd_disk == 0 && entries_disk == entries_total,
                    "multi-disk RCP ZIP archive");
    out.entries = entries_total;
    out.size = cd_size32;
    out.offset = cd_offset32;
  }
  zip_range(b, out.offset, out.size, "central directory");
  return out;
}

void parse_zip64_extra(std::span<const uint8_t> extra, RcpArchiveEntry &entry,
                       bool need_sizes, bool need_offset, bool need_disk) {
  uint64_t at = 0;
  bool found = false;
  while (at < extra.size()) {
    detail::require(extra.size() - at >= 4, "truncated RCP ZIP extra field");
    const auto id = zip_u16(extra, at);
    const auto size = zip_u16(extra, at + 2);
    at += 4;
    zip_range(extra, at, size, "extra field");
    if (id == 0x0001) {
      found = true;
      uint64_t p = at;
      const auto end = at + size;
      if (need_sizes) {
        detail::require(end - p >= 16, "short RCP ZIP64 sizes");
        entry.uncompressed_size = zip_u64(extra, p);
        entry.compressed_size = zip_u64(extra, p + 8);
        entry.zip64_sizes = true;
        p += 16;
      }
      if (need_offset) {
        detail::require(end - p >= 8, "short RCP ZIP64 offset");
        entry.local_header_offset = zip_u64(extra, p);
        entry.zip64_offset = true;
        p += 8;
      }
      if (need_disk) {
        detail::require(end - p >= 4, "short RCP ZIP64 disk number");
        entry.disk_number_start = zip_u32(extra, p);
      }
      break;
    }
    at += size;
  }
  detail::require(found || !(need_sizes || need_offset || need_disk),
                  "RCP ZIP64 extra field absent");
}

struct XmlParser {
  XML_Parser xml = XML_ParserCreate(nullptr);
  RcpXmlOptions limits;
  std::vector<RcpXmlNode> nodes;
  std::vector<Id> stack, last_child;
  Id root = none, last_top = none;
  uint64_t text_bytes = 0, attribute_count = 0;
  std::exception_ptr error;
  explicit XmlParser(RcpXmlOptions options) : limits(options) {
    if (!xml)
      throw std::bad_alloc();
  }
  ~XmlParser() { XML_ParserFree(xml); }
  template <class F> void guard(F &&f) noexcept {
    if (error)
      return;
    try {
      f();
    } catch (...) {
      error = std::current_exception();
      XML_StopParser(xml, XML_FALSE);
    }
  }
  void account(size_t size) {
    detail::require(size <= limits.max_text_bytes - text_bytes,
                    "RCP XML text budget");
    text_bytes += size;
  }
  std::string copy(std::string_view value) {
    account(value.size());
    return std::string(value);
  }
  Id add(RcpXmlNodeKind kind, std::string_view name, std::string_view value) {
    detail::require(nodes.size() < limits.max_nodes && nodes.size() < none,
                    "RCP XML node budget");
    const Id id = static_cast<Id>(nodes.size());
    RcpXmlNode node;
    node.kind = kind;
    node.parent = stack.empty() ? none : stack.back();
    node.byte_offset = static_cast<uint64_t>(XML_GetCurrentByteIndex(xml));
    node.name = copy(name);
    node.value = copy(value);
    nodes.push_back(std::move(node));
    auto &previous = stack.empty() ? last_top : last_child.back();
    if (previous != none)
      nodes[previous].next_sibling = id;
    else if (!stack.empty())
      nodes[stack.back()].first_child = id;
    previous = id;
    return id;
  }
  static void XMLCALL start(void *arg, const XML_Char *name,
                            const XML_Char **attrs) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([&] {
      detail::require(p.stack.size() < p.limits.max_depth,
                      "RCP XML depth budget");
      const auto id = p.add(RcpXmlNodeKind::element, name, {});
      if (p.stack.empty()) {
        detail::require(p.root == none, "RCP XML has multiple roots");
        p.root = id;
      }
      for (size_t i = 0; attrs[i]; i += 2) {
        detail::require(p.attribute_count < p.limits.max_attributes,
                        "RCP XML attribute budget");
        ++p.attribute_count;
        p.nodes[id].attributes.push_back(
            {p.copy(attrs[i]), p.copy(attrs[i + 1])});
      }
      p.stack.push_back(id);
      p.last_child.push_back(none);
    });
  }
  static void XMLCALL end(void *arg, const XML_Char *) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([&] {
      detail::require(!p.stack.empty(), "RCP XML unexpected close tag");
      p.stack.pop_back();
      p.last_child.pop_back();
    });
  }
  static void XMLCALL text(void *arg, const XML_Char *value,
                           int size) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([&] {
      if (size <= 0)
        return;
      const auto text = std::string_view(value, static_cast<size_t>(size));
      const auto previous =
          p.stack.empty() ? p.last_top : p.last_child.back();
      if (previous != none && p.nodes[previous].kind == RcpXmlNodeKind::text) {
        p.account(text.size());
        p.nodes[previous].value.append(text);
      } else
        p.add(RcpXmlNodeKind::text, {}, text);
    });
  }
  static void XMLCALL comment(void *arg, const XML_Char *value) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([&] { p.add(RcpXmlNodeKind::comment, {}, value); });
  }
  static void XMLCALL instruction(void *arg, const XML_Char *name,
                                  const XML_Char *value) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([&] { p.add(RcpXmlNodeKind::instruction, name, value); });
  }
  static void XMLCALL doctype(void *arg, const XML_Char *, const XML_Char *,
                              const XML_Char *, int) noexcept {
    auto &p = *static_cast<XmlParser *>(arg);
    p.guard([] { throw Error("RCP XML DTD is unsupported"); });
  }
  void parse(std::span<const uint8_t> bytes) {
    detail::require(bytes.size() <= limits.max_bytes, "RCP XML input budget");
    XML_SetUserData(xml, this);
    XML_SetElementHandler(xml, start, end);
    XML_SetCharacterDataHandler(xml, text);
    XML_SetCommentHandler(xml, comment);
    XML_SetProcessingInstructionHandler(xml, instruction);
    XML_SetStartDoctypeDeclHandler(xml, doctype);
    XML_SetParamEntityParsing(xml, XML_PARAM_ENTITY_PARSING_NEVER);
    size_t at = 0;
    do {
      const auto count = std::min<size_t>(bytes.size() - at, 65536);
      const char *data = count
                             ? reinterpret_cast<const char *>(bytes.data() + at)
                             : "";
      const auto status = XML_Parse(xml, data, static_cast<int>(count),
                                    at + count == bytes.size());
      if (error)
        std::rethrow_exception(error);
      if (status != XML_STATUS_OK)
        throw Error("RCP XML at byte " +
                    std::to_string(XML_GetCurrentByteIndex(xml)) + ": " +
                    XML_ErrorString(XML_GetErrorCode(xml)));
      at += count;
    } while (at < bytes.size());
    detail::require(root != none && stack.empty(), "RCP XML root absent");
  }
};
} // namespace

namespace {
struct RcpMapping {
  RcpMapping() = default;
  RcpMapping(const RcpMapping &) = delete;
  RcpMapping &operator=(const RcpMapping &) = delete;
  const uint8_t *data = nullptr;
  size_t size = 0;
#ifdef _WIN32
  HANDLE file = INVALID_HANDLE_VALUE;
  HANDLE mapping = nullptr;
#else
  int file = -1;
#endif
  ~RcpMapping() {
#ifdef _WIN32
    if (data)
      UnmapViewOfFile(data);
    if (mapping)
      CloseHandle(mapping);
    if (file != INVALID_HANDLE_VALUE)
      CloseHandle(file);
#else
    if (data)
      munmap(const_cast<uint8_t *>(data), size);
    if (file >= 0)
      close(file);
#endif
  }
  void open(const std::filesystem::path &path, int minimum = 22,
            uint64_t limit = SIZE_MAX) {
#ifdef _WIN32
    file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
      throw Error("cannot open RCP file");
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart < minimum ||
        static_cast<uint64_t>(length.QuadPart) >
            std::min<uint64_t>(limit, SIZE_MAX))
      throw Error("invalid RCP file size");
    size = static_cast<size_t>(length.QuadPart);
    mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping)
      throw Error("cannot map RCP file");
    data = static_cast<const uint8_t *>(
        MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    if (!data)
      throw Error("cannot map RCP file view");
#else
    file = ::open(path.c_str(), O_RDONLY);
    if (file < 0)
      throw Error("cannot open RCP file");
    struct stat info {};
    if (fstat(file, &info) != 0 || info.st_size < minimum ||
        static_cast<uint64_t>(info.st_size) >
            std::min<uint64_t>(limit, SIZE_MAX))
      throw Error("invalid RCP file size");
    size = static_cast<size_t>(info.st_size);
    void *view = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, file, 0);
    if (view == MAP_FAILED)
      throw Error("cannot map RCP file");
    data = static_cast<const uint8_t *>(view);
#endif
  }
};
} // namespace

struct RcpReader::Impl : RcpMapping {
  std::vector<RcpArchiveEntry> entries;
  void index(RcpArchiveOptions options) {
    const auto bytes = std::span<const uint8_t>(data, size);
    const auto directory = zip_directory(bytes);
    detail::require(directory.entries <= options.max_entries &&
                        directory.entries <= UINT32_MAX,
                    "RCP ZIP entry count budget");
    uint64_t cursor = directory.offset;
    uint64_t total_uncompressed = 0;
    entries.reserve(static_cast<size_t>(directory.entries));
    for (uint64_t i = 0; i < directory.entries; ++i) {
      zip_range(bytes, cursor, 46, "central directory record");
      detail::require(zip_u32(bytes, cursor) == 0x02014b50u,
                      "invalid RCP ZIP central directory signature");
      RcpArchiveEntry entry;
      entry.version_made_by = zip_u16(bytes, cursor + 4);
      entry.version_needed = zip_u16(bytes, cursor + 6);
      entry.flags = zip_u16(bytes, cursor + 8);
      entry.compression_method = zip_u16(bytes, cursor + 10);
      entry.crc32 = zip_u32(bytes, cursor + 16);
      const auto comp32 = zip_u32(bytes, cursor + 20);
      const auto uncomp32 = zip_u32(bytes, cursor + 24);
      const auto name_size = zip_u16(bytes, cursor + 28);
      const auto extra_size = zip_u16(bytes, cursor + 30);
      const auto comment_size = zip_u16(bytes, cursor + 32);
      const auto disk16 = zip_u16(bytes, cursor + 34);
      entry.external_attributes = zip_u32(bytes, cursor + 38);
      const auto offset32 = zip_u32(bytes, cursor + 42);
      const uint64_t record_size = 46ull + name_size + extra_size + comment_size;
      zip_range(bytes, cursor, record_size, "central directory record");
      const auto name_at = cursor + 46;
      entry.raw_name.assign(bytes.begin() + static_cast<ptrdiff_t>(name_at),
                            bytes.begin() +
                                static_cast<ptrdiff_t>(name_at + name_size));
      auto extra = bytes.subspan(static_cast<size_t>(name_at + name_size),
                                 extra_size);
      entry.central_extra.assign(extra.begin(), extra.end());
      const auto comment_at = name_at + name_size + extra_size;
      entry.central_comment.assign(
          bytes.begin() + static_cast<ptrdiff_t>(comment_at),
          bytes.begin() + static_cast<ptrdiff_t>(comment_at + comment_size));
      const bool need_sizes = comp32 == 0xffffffffu || uncomp32 == 0xffffffffu;
      const bool need_offset = offset32 == 0xffffffffu;
      const bool need_disk = disk16 == 0xffff;
      entry.compressed_size = comp32;
      entry.uncompressed_size = uncomp32;
      entry.local_header_offset = offset32;
      entry.disk_number_start = disk16;
      parse_zip64_extra(extra, entry, need_sizes, need_offset, need_disk);
      detail::require(entry.disk_number_start == 0,
                      "multi-disk RCP ZIP member");
      detail::require(entry.uncompressed_size <= options.max_entry_bytes,
                      "RCP ZIP member size budget");
      detail::require(entry.uncompressed_size <=
                          options.max_total_uncompressed_bytes -
                              total_uncompressed,
                      "RCP ZIP total expanded size budget");
      total_uncompressed += entry.uncompressed_size;
      zip_range(bytes, entry.local_header_offset, 30, "local header");
      const auto local = entry.local_header_offset;
      detail::require(zip_u32(bytes, local) == 0x04034b50u,
                      "invalid RCP ZIP local header signature");
      const auto local_flags = zip_u16(bytes, local + 6);
      const auto local_method = zip_u16(bytes, local + 8);
      const auto local_name_size = zip_u16(bytes, local + 26);
      const auto local_extra_size = zip_u16(bytes, local + 28);
      detail::require(local_flags == entry.flags &&
                          local_method == entry.compression_method &&
                          local_name_size == name_size,
                      "RCP ZIP local/central header mismatch");
      zip_range(bytes, local + 30, uint64_t(local_name_size) + local_extra_size,
                "local name/extra");
      detail::require(std::equal(entry.raw_name.begin(), entry.raw_name.end(),
                                 bytes.begin() +
                                     static_cast<ptrdiff_t>(local + 30)),
                      "RCP ZIP local/central filename mismatch");
      entry.payload_offset = local + 30ull + local_name_size + local_extra_size;
      const auto local_extra_at = local + 30ull + local_name_size;
      entry.local_extra.assign(
          bytes.begin() + static_cast<ptrdiff_t>(local_extra_at),
          bytes.begin() +
              static_cast<ptrdiff_t>(local_extra_at + local_extra_size));
      auto decoded_name = zip_decode_name(entry.raw_name, entry.flags,
                                          entry.central_extra,
                                          entry.local_extra);
      entry.name = std::move(decoded_name.first);
      entry.name_encoding = decoded_name.second;
      auto decoded_comment = zip_decode_comment(
          entry.central_comment, entry.flags, entry.central_extra);
      entry.comment = std::move(decoded_comment.first);
      entry.comment_encoding = decoded_comment.second;
      entry.directory = !entry.name.empty() &&
                        (entry.name.back() == '/' || entry.name.back() == '\\');
      zip_range(bytes, entry.payload_offset, entry.compressed_size,
                "member payload");
      entries.push_back(std::move(entry));
      cursor += record_size;
    }
    detail::require(cursor == directory.offset + directory.size,
                    "RCP ZIP central directory length mismatch");
  }
};

RcpReader::RcpReader(const std::filesystem::path &path,
                     RcpArchiveOptions options) {
  auto impl = std::make_shared<Impl>();
  impl->open(path);
  impl->index(options);
  impl_ = std::move(impl);
}
std::span<const RcpArchiveEntry> RcpReader::entries() const noexcept {
  return impl_->entries;
}
std::span<const uint8_t> RcpReader::raw_archive() const noexcept {
  return {impl_->data, impl_->size};
}
std::span<const uint8_t>
RcpReader::raw_compressed_entry(uint32_t entry_index) const {
  detail::require(entry_index < impl_->entries.size(),
                  "RCP ZIP entry index outside directory");
  const auto &entry = impl_->entries[entry_index];
  return {impl_->data + entry.payload_offset,
          static_cast<size_t>(entry.compressed_size)};
}
namespace {
void rcp_inflate(std::span<const uint8_t> input, std::span<uint8_t> output,
                 int window) {
  z_stream stream{};
  detail::require(inflateInit2(&stream, window) == Z_OK,
                  "RCP inflate initialization failed");
  struct EndInflate {
    z_stream *stream;
    ~EndInflate() { inflateEnd(stream); }
  } end{&stream};
  uint8_t empty_output = 0;
  stream.next_in = const_cast<Bytef *>(input.data());
  stream.avail_in = static_cast<uInt>(input.size());
  stream.next_out = output.empty() ? &empty_output : output.data();
  stream.avail_out = static_cast<uInt>(output.empty() ? 1 : output.size());
  const auto status = inflate(&stream, Z_FINISH);
  detail::require(status == Z_STREAM_END && stream.total_in == input.size() &&
                      stream.total_out == output.size(),
                  window < 0 ? "invalid RCP ZIP DEFLATE stream"
                             : "invalid RCP zlib stream");
}
} // namespace
std::vector<uint8_t> RcpReader::read_entry(uint32_t entry_index) const {
  detail::require(entry_index < impl_->entries.size(),
                  "RCP ZIP entry index outside directory");
  const auto &entry = impl_->entries[entry_index];
  detail::require((entry.flags & 1u) == 0 && (entry.flags & 0x40u) == 0,
                  "encrypted RCP ZIP member unsupported");
  const auto input = raw_compressed_entry(entry_index);
  detail::require(entry.uncompressed_size <= SIZE_MAX,
                  "RCP ZIP member exceeds address space");
  std::vector<uint8_t> output(static_cast<size_t>(entry.uncompressed_size));
  if (entry.compression_method == 0) {
    detail::require(entry.compressed_size == entry.uncompressed_size,
                    "stored RCP ZIP member length mismatch");
    if (!input.empty())
      std::memcpy(output.data(), input.data(), input.size());
  } else if (entry.compression_method == 8) {
    detail::require(input.size() <= UINT_MAX && output.size() <= UINT_MAX,
                    "RCP ZIP DEFLATE member exceeds zlib limit");
    rcp_inflate(input, output, -MAX_WBITS);
  } else if (entry.compression_method == 12) {
    detail::require(input.size() <= UINT_MAX && output.size() <= UINT_MAX,
                    "RCP ZIP BZIP2 member exceeds library limit");
    bz_stream stream{};
    stream.next_in = reinterpret_cast<char *>(
        const_cast<uint8_t *>(input.data()));
    stream.avail_in = static_cast<unsigned int>(input.size());
    uint8_t empty_output = 0;
    stream.next_out = output.empty()
                          ? reinterpret_cast<char *>(&empty_output)
                          : reinterpret_cast<char *>(output.data());
    stream.avail_out = static_cast<unsigned int>(output.empty()
                                                     ? 1
                                                     : output.size());
    detail::require(BZ2_bzDecompressInit(&stream, 0, 0) == BZ_OK,
                    "RCP ZIP BZIP2 initialization failed");
    struct EndBzip2 {
      bz_stream *stream;
      ~EndBzip2() { BZ2_bzDecompressEnd(stream); }
    } end{&stream};
    uint8_t overflow_output = 0;
    int status = BZ_OK;
    for (;;) {
      const auto previous_in = stream.total_in_lo32;
      const auto previous_in_hi = stream.total_in_hi32;
      const auto previous_out = stream.total_out_lo32;
      const auto previous_out_hi = stream.total_out_hi32;
      status = BZ2_bzDecompress(&stream);
      const uint64_t consumed = (uint64_t(stream.total_in_hi32) << 32) |
                                stream.total_in_lo32;
      const uint64_t produced = (uint64_t(stream.total_out_hi32) << 32) |
                                stream.total_out_lo32;
      detail::require(produced <= output.size(),
                      "RCP ZIP BZIP2 output exceeds declared length");
      if (status == BZ_STREAM_END) {
        detail::require(consumed == input.size() && produced == output.size(),
                        "RCP ZIP BZIP2 stream length mismatch");
        break;
      }
      detail::require(status == BZ_OK,
                      "invalid RCP ZIP BZIP2 stream (status " +
                          std::to_string(status) + ")");
      detail::require(consumed != input.size(),
                      "truncated RCP ZIP BZIP2 stream");
      if (stream.avail_out == 0) {
        stream.next_out = reinterpret_cast<char *>(&overflow_output);
        stream.avail_out = 1;
      }
      detail::require(stream.total_in_lo32 != previous_in ||
                          stream.total_in_hi32 != previous_in_hi ||
                          stream.total_out_lo32 != previous_out ||
                          stream.total_out_hi32 != previous_out_hi,
                      "RCP ZIP BZIP2 decoder made no progress");
    }
  } else {
    throw Error("unsupported RCP ZIP compression method " +
                std::to_string(entry.compression_method));
  }
  const auto crc = zip_crc32(output);
  detail::require(crc == entry.crc32, "RCP ZIP member CRC mismatch");
  return output;
}

struct RcpXmlDocument::Impl {
  std::vector<RcpXmlNode> nodes;
  Id root = none;
  Impl(std::span<const uint8_t> bytes, RcpXmlOptions options) {
    XmlParser parser(options);
    parser.parse(bytes);
    nodes = std::move(parser.nodes);
    root = parser.root;
  }
};
RcpXmlDocument::RcpXmlDocument(std::span<const uint8_t> bytes,
                               RcpXmlOptions options)
    : impl_(std::make_shared<Impl>(bytes, options)) {}
std::span<const RcpXmlNode> RcpXmlDocument::nodes() const noexcept {
  return impl_->nodes;
}
Id RcpXmlDocument::root() const noexcept { return impl_->root; }
std::optional<std::string_view>
RcpXmlDocument::attribute(Id element, std::string_view name) const {
  detail::require(element < impl_->nodes.size() &&
                      impl_->nodes[element].kind == RcpXmlNodeKind::element,
                  "RCP XML attribute lookup requires an element");
  for (const auto &attribute : impl_->nodes[element].attributes)
    if (attribute.name == name)
      return attribute.value;
  return std::nullopt;
}
std::vector<Id> RcpXmlDocument::elements_named(std::string_view name) const {
  std::vector<Id> out;
  for (Id i = 0; i < impl_->nodes.size(); ++i)
    if (impl_->nodes[i].kind == RcpXmlNodeKind::element &&
        impl_->nodes[i].name == name)
      out.push_back(i);
  return out;
}
std::string RcpXmlDocument::text_content(Id element, uint64_t max_bytes) const {
  detail::require(element < impl_->nodes.size() &&
                      impl_->nodes[element].kind == RcpXmlNodeKind::element,
                  "RCP XML text lookup requires an element");
  std::string out;
  std::vector<Id> pending{impl_->nodes[element].first_child};
  while (!pending.empty()) {
    const auto id = pending.back();
    pending.pop_back();
    if (id == none)
      continue;
    const auto &node = impl_->nodes[id];
    if (node.kind == RcpXmlNodeKind::text) {
      detail::require(node.value.size() <= max_bytes - out.size(),
                      "RCP XML text result budget");
      out += node.value;
    }
    if (node.next_sibling != none)
      pending.push_back(node.next_sibling);
    if (node.first_child != none)
      pending.push_back(node.first_child);
  }
  return out;
}

namespace {
std::optional<Id> rcp_child_element(const RcpXmlDocument &xml, Id parent,
                                    std::string_view name) {
  const auto nodes = xml.nodes();
  if (parent >= nodes.size())
    return std::nullopt;
  for (Id child = nodes[parent].first_child; child != none;
       child = nodes[child].next_sibling)
    if (nodes[child].kind == RcpXmlNodeKind::element &&
        nodes[child].name == name)
      return child;
  return std::nullopt;
}
std::vector<Id> rcp_child_elements(const RcpXmlDocument &xml, Id parent,
                                  std::string_view name) {
  std::vector<Id> result;
  const auto nodes = xml.nodes();
  if (parent >= nodes.size())
    return result;
  for (Id child = nodes[parent].first_child; child != none;
       child = nodes[child].next_sibling)
    if (nodes[child].kind == RcpXmlNodeKind::element &&
        nodes[child].name == name)
      result.push_back(child);
  return result;
}
std::optional<std::string_view> rcp_child_value(const RcpXmlDocument &xml,
                                               Id parent,
                                               std::string_view name) {
  const auto child = rcp_child_element(xml, parent, name);
  return child ? xml.attribute(*child, "Value") : std::nullopt;
}
std::array<std::optional<std::string_view>, 3>
rcp_vector_fields(const RcpXmlDocument &xml, Id parent, std::string_view name) {
  std::array<std::optional<std::string_view>, 3> out;
  if (const auto child = rcp_child_element(xml, parent, name)) {
    constexpr std::string_view axes[] = {"x", "y", "z"};
    for (size_t i = 0; i < 3; ++i)
      out[i] = xml.attribute(*child, axes[i]);
  }
  return out;
}
RcpProjectVector3 rcp_project_vector3_node(const RcpXmlDocument &xml,
                                           Id node) {
  RcpProjectVector3 out;
  constexpr std::string_view lowercase[] = {"x", "y", "z"};
  constexpr std::string_view uppercase[] = {"X", "Y", "Z"};
  for (size_t i = 0; i < 3; ++i) {
    out.lowercase_xyz[i] = xml.attribute(node, lowercase[i]);
    out.uppercase_xyz[i] = xml.attribute(node, uppercase[i]);
  }
  return out;
}
RcpProjectVector3 rcp_project_vector3(const RcpXmlDocument &xml, Id parent,
                                     std::string_view name) {
  if (const auto child = rcp_child_element(xml, parent, name))
    return rcp_project_vector3_node(xml, *child);
  return {};
}
template <class Records, class GetId>
std::unordered_map<std::string_view, std::vector<uint32_t>>
rcp_identity_index(const Records &records, GetId get_id) {
  std::unordered_map<std::string_view, std::vector<uint32_t>> result;
  for (uint32_t i = 0; i < records.size(); ++i)
    if (const auto id = get_id(records[i]); id && !id->empty())
      result[*id].push_back(i);
  return result;
}
template <class SourceRecords, class TargetIndex, class GetId, class SetLink>
void rcp_link_identities(const SourceRecords &sources,
                         const TargetIndex &source_index,
                         const TargetIndex &target_index, GetId get_id,
                         SetLink set_link) {
  for (uint32_t i = 0; i < sources.size(); ++i) {
    const auto id = get_id(sources[i]);
    if (!id || id->empty()) {
      set_link(i, RcpIdentityLinkStatus::missing_id, std::nullopt);
      continue;
    }
    const auto source = source_index.find(*id);
    const auto target = target_index.find(*id);
    if (target == target_index.end()) {
      set_link(i, RcpIdentityLinkStatus::no_match, std::nullopt);
      continue;
    }
    if (source == source_index.end() || source->second.size() != 1 ||
        target->second.size() != 1) {
      set_link(i, RcpIdentityLinkStatus::ambiguous, std::nullopt);
      continue;
    }
    set_link(i, RcpIdentityLinkStatus::unique, target->second.front());
  }
}
} // namespace

struct RcpProjectDocument::Impl {
  RcpXmlDocument xml;
  std::optional<std::string_view> project_uuid;
  RcpProjectCoordinates coordinates;
  std::vector<RcpProjectVoxelTreeRuntime> runtime;
  std::vector<RcpProjectScan> scans;
  std::vector<RcpProjectScanGroup> scan_groups;
  std::vector<RcpProjectShot> shots;
  std::vector<RcpProjectGroup> groups;
  std::vector<RcpProjectRegionLayer> region_layers;
  std::vector<RcpProjectSpatialFilter> clip_filters;
  std::vector<RcpProjectViewGroup> navigator_view_groups;
  std::vector<RcpProjectViewState> navigator_view_states;
  std::vector<RcpProjectSavedView> saved_view_states;
  Impl(std::span<const uint8_t> bytes, RcpXmlOptions options)
      : xml(bytes, options) {
    const auto root = xml.root();
    if (const auto project_id = rcp_child_element(xml, root, "ProjectId"))
      project_uuid = xml.attribute(*project_id, "UUID");
    auto &c = coordinates;
    c.coordinate_system = rcp_child_value(xml, root, "CoordinateSystem");
    c.unit_type = rcp_child_value(xml, root, "UnitType");
    if (auto unit = rcp_child_element(xml, root, "UnitType"))
      c.survey_mode = xml.attribute(*unit, "IsSurveyMode");
    c.unit_precision = rcp_child_value(xml, root, "UnitPrecision");
    c.auto_unit_adapt = rcp_child_value(xml, root, "AutoUnitAdapt");
    auto nested = [&](std::string_view parent, std::string_view child) {
      auto node = rcp_child_element(xml, root, parent);
      return node ? rcp_project_vector3(xml, *node, child) : RcpProjectVector3{};
    };
    c.geo_reference = nested("GeoReference", "Origin");
    c.grid_origin = nested("GridOrigin", "Origin");
    c.last_active_geo_reference = nested("LastActiveGeoReference", "Origin");
    c.coordinate_labels = nested("CoordLabel", "Label");
    if (auto matrix = rcp_child_element(xml, root, "GlobalTransformation")) {
      for (size_t i = 0; i < 16; ++i) {
        const char name[] = {'m', char('1' + i / 4), char('1' + i % 4), 0};
        c.global_transformation[i] = xml.attribute(*matrix, name);
      }
    }
    if (const auto point_cloud =
            rcp_child_element(xml, root, "PointCloudSegmentList")) {
      if (const auto manager =
              rcp_child_element(xml, *point_cloud, "RegionManager")) {
        const auto append_region_layers = [&](Id container, bool is_default) {
          for (const auto node : rcp_child_elements(xml, container, "Layer")) {
            RcpProjectRegionLayer record;
            record.xml_node = node;
            record.id = xml.attribute(node, "Id");
            record.name = xml.attribute(node, "Name");
            record.index = xml.attribute(node, "Index");
            record.visible = xml.attribute(node, "Visible");
            record.locked = xml.attribute(node, "Locked");
            record.removed = xml.attribute(node, "Removed");
            record.default_layer = is_default;
            if (const auto color = rcp_child_element(xml, node, "Color")) {
              record.color_node = *color;
              constexpr std::string_view channels[] = {"R", "G", "B"};
              for (size_t i = 0; i < 3; ++i)
                record.color.rgb[i] = xml.attribute(*color, channels[i]);
            }
            if (const auto bounds =
                    rcp_child_element(xml, node, "SelectionBounds")) {
              record.selection_bounds_node = *bounds;
              record.selection_bounds_min =
                  rcp_project_vector3(xml, *bounds, "Min");
              record.selection_bounds_max =
                  rcp_project_vector3(xml, *bounds, "Max");
            }
            region_layers.push_back(std::move(record));
          }
        };
        if (const auto default_layer =
                rcp_child_element(xml, *manager, "DefaultLayer"))
          append_region_layers(*default_layer, true);
        if (const auto region_array =
                rcp_child_element(xml, *manager, "RegionArray"))
          append_region_layers(*region_array, false);
      }
    }
    if (const auto point_cloud =
            rcp_child_element(xml, root, "PointCloudSegmentList")) {
      if (const auto manager =
              rcp_child_element(xml, *point_cloud, "ClipManager")) {
        for (const auto node :
             rcp_child_elements(xml, *manager, "MultiSpatialFilter")) {
          RcpProjectSpatialFilter filter;
          filter.xml_node = node;
          if (const auto flag =
                  rcp_child_element(xml, node, "OperationFlag")) {
            filter.operation_flag_node = *flag;
            filter.operation_flag = xml.attribute(*flag, "Value");
          }
          if (const auto all =
                  rcp_child_element(xml, node, "AllSpatialFilters"))
            filter.all_spatial_filters_node = *all;
          clip_filters.push_back(std::move(filter));
        }
      }
    }
    if (const auto nodes = rcp_child_element(xml, root, "Nodes"))
      for (const auto node :
           rcp_child_elements(xml, *nodes, "VoxelTreeRunTime")) {
      RcpProjectVoxelTreeRuntime record;
      record.xml_node = node;
      record.id = xml.attribute(node, "Id");
      record.node_name = rcp_child_value(xml, node, "NodeName");
      record.group = rcp_child_value(xml, node, "Group");
      record.path = rcp_child_value(xml, node, "Path");
      record.relative_path = rcp_child_value(xml, node, "RelativePath");
      record.num_points = rcp_child_value(xml, node, "NumPoints");
      record.translation = rcp_vector_fields(xml, node, "Translation");
      record.rotation = rcp_vector_fields(xml, node, "Rotation");
      record.scale = rcp_vector_fields(xml, node, "Scale");
      record.visible = rcp_child_value(xml, node, "Visible");
      record.registered = rcp_child_value(xml, node, "Registered");
      record.selected = rcp_child_value(xml, node, "Selected");
      record.has_rgb = rcp_child_value(xml, node, "HasRGB");
      record.has_normals = rcp_child_value(xml, node, "HasNormals");
      record.has_intensity = rcp_child_value(xml, node, "HasIntensity");
      record.normalize_intensity = rcp_child_value(xml, node, "NormalizeIntensity");
      record.max_intensity = rcp_child_value(xml, node, "MaxIntensity");
      record.min_intensity = rcp_child_value(xml, node, "MinIntensity");
      record.range_image_width = rcp_child_value(xml, node, "RangeImageWidth");
      record.range_image_height = rcp_child_value(xml, node, "RangeImageHeight");
      record.is_lidar_data = rcp_child_value(xml, node, "IsLidarData");
      record.lidar_classification = rcp_child_value(xml, node, "LidarClassification");
      if (const auto color = rcp_child_element(xml, node, "Color")) {
        constexpr std::string_view lower[] = {"r", "g", "b"};
        constexpr std::string_view upper[] = {"R", "G", "B"};
        for (size_t axis = 0; axis < 3; ++axis) {
          record.color_rgb[axis] = xml.attribute(*color, lower[axis]);
          record.color_RGB[axis] = xml.attribute(*color, upper[axis]);
        }
      }
      runtime.push_back(std::move(record));
      }
    if (const auto navigator =
            rcp_child_element(xml, root, "ProjectNavigator")) {
      // The two navigator trees have identical nesting rules. Only descend
      // through their own group elements, even for large custom depth limits.
      auto visit_tree = [&](std::string_view container, std::string_view group,
                            std::string_view leaf, auto &groups, auto &entries) {
        const auto tree = rcp_child_element(xml, *navigator, container);
        if (!tree)
          return;
        struct Frame {
          Id next, group;
        };
        const auto all = xml.nodes();
        std::vector<Frame> stack{{all[*tree].first_child, none}};
        while (!stack.empty()) {
          const auto [node, parent] = stack.back();
          if (node == none) {
            stack.pop_back();
            continue;
          }
          const auto &item = all[node];
          stack.back().next = item.next_sibling;
          if (item.kind != RcpXmlNodeKind::element)
            continue;
          auto fill = [&](auto &record) {
            record.xml_node = node;
            record.parent_group = parent;
            record.id = xml.attribute(node, "ID");
            record.title = xml.attribute(node, "Title");
            if constexpr (requires { record.visible; }) {
              record.visible = xml.attribute(node, "Visible");
              record.isolate_visible = xml.attribute(node, "IsolateVisible");
            }
            if constexpr (requires { record.virtual_scan; })
              record.virtual_scan = xml.attribute(node, "VirtualScan");
          };
          if (item.name == group) {
            auto id = static_cast<Id>(groups.size());
            fill(groups.emplace_back());
            stack.push_back({item.first_child, id});
          } else if (item.name == leaf)
            fill(entries.emplace_back());
        }
      };
      visit_tree("Scans", "ScanGroup", "Scan", scan_groups, scans);
      visit_tree("States", "StateGroup", "ViewState", navigator_view_groups,
                 navigator_view_states);
    }
    if (const auto project = rcp_child_element(xml, root, "Project")) {
      for (const auto node : rcp_child_elements(xml, *project, "ShotInfo")) {
        RcpProjectShot record;
        record.xml_node = node;
        record.id = xml.attribute(node, "id");
        record.name = xml.attribute(node, "name");
        record.point_cloud_id = xml.attribute(node, "PCPid");
        record.has_intensity = xml.attribute(node, "HasIntensity");
        record.path = xml.attribute(node, "path");
        record.relative_path = xml.attribute(node, "relativePath");
        record.raw_scan_path = xml.attribute(node, "rawScanPath");
        record.relative_raw_scan_path =
            xml.attribute(node, "relativeRawScanPath");
        record.type = xml.attribute(node, "type");
        shots.push_back(std::move(record));
      }
      if (const auto group_info =
              rcp_child_element(xml, *project, "GroupInfo"))
        for (const auto node :
             rcp_child_elements(xml, *group_info, "GroupInfo"))
          groups.push_back({node, xml.attribute(node, "id")});
    }
    if (const auto views = rcp_child_element(xml, root, "ViewStates"))
      for (const auto node : rcp_child_elements(xml, *views, "ViewState")) {
        RcpProjectSavedView record;
        record.xml_node = node;
        record.id = xml.attribute(node, "ID");
        record.title = xml.attribute(node, "Title");
        record.fov = xml.attribute(node, "FOV");
        record.point_size = xml.attribute(node, "PointSize");
        record.shading_mode = xml.attribute(node, "ShadingMode");
        if (const auto child = rcp_child_element(xml, node, "Camera")) {
          record.camera_node = *child;
          record.camera_eye = rcp_project_vector3(xml, *child, "Eye");
          record.camera_center = rcp_project_vector3(xml, *child, "Center");
          record.camera_up = rcp_project_vector3(xml, *child, "Up");
        }
        if (const auto child = rcp_child_element(xml, node, "LimitBox")) {
          record.limit_box_node = *child;
          record.limit_box_visible = xml.attribute(*child, "Visible");
          record.limit_box_node_name = xml.attribute(*child, "NodeName");
          record.limit_box_first_time = xml.attribute(*child, "FirstTime");
          for (const auto vertex :
               rcp_child_elements(xml, *child, "Vertex"))
            record.limit_box_vertices.push_back(
                rcp_project_vector3_node(xml, vertex));
        }
        if (const auto child =
                rcp_child_element(xml, node, "ClippingBoundaries")) {
          record.clipping_boundaries_node = *child;
          if (const auto flag =
                  rcp_child_element(xml, *child, "OperationFlag")) {
            record.clipping_operation_flag_node = *flag;
            record.clipping_operation_flag =
                xml.attribute(*flag, "Value");
          }
          if (const auto all =
                  rcp_child_element(xml, *child, "AllSpatialFilters"))
            record.clipping_all_spatial_filters_node = *all;
        }
        if (const auto child = rcp_child_element(xml, node, "Regions"))
          record.regions_node = *child;
        if (record.regions_node != none) {
          record.regions_isolated =
              xml.attribute(record.regions_node, "Isolated");
          for (const auto status :
               rcp_child_elements(xml, record.regions_node, "Status")) {
            RcpProjectRegionStatus region_status;
            region_status.xml_node = status;
            region_status.id = xml.attribute(status, "ID");
            region_status.visible = xml.attribute(status, "Visible");
            record.regions.push_back(std::move(region_status));
          }
        }
        if (const auto child =
                rcp_child_element(xml, node, "DefaultRegionStatus"))
          record.default_region_status_node = *child;
        if (record.default_region_status_node != none) {
          for (const auto status : rcp_child_elements(
                   xml, record.default_region_status_node, "Status")) {
            RcpProjectRegionStatus region_status;
            region_status.xml_node = status;
            region_status.id = xml.attribute(status, "ID");
            region_status.visible = xml.attribute(status, "Visible");
            record.default_region_status.push_back(std::move(region_status));
          }
        }
        if (const auto child = rcp_child_element(xml, node, "ScanLocations")) {
          record.scan_locations_node = *child;
          for (const auto status :
               rcp_child_elements(xml, *child, "Status")) {
            RcpProjectViewScanStatus scan_status;
            scan_status.xml_node = status;
            scan_status.id = xml.attribute(status, "ID");
            scan_status.visible = xml.attribute(status, "Visible");
            record.scan_locations.push_back(std::move(scan_status));
          }
        }
        if (const auto child =
                rcp_child_element(xml, node, "BackgroundColor"))
          record.background_color_node = *child;
        saved_view_states.push_back(std::move(record));
      }

    const auto runtime_index = rcp_identity_index(
        runtime, [](const auto &record) { return record.id; });
    const auto scan_index =
        rcp_identity_index(scans, [](const auto &record) { return record.id; });
    // A virtual panorama can share text with a physical runtime ID. Only
    // unflagged or explicitly physical entries participate in runtime links.
    auto physical_id = [](const RcpProjectScan &scan) {
      if (scan.virtual_scan && detail::rcp_integer(*scan.virtual_scan) != 0)
        return decltype(scan.id){};
      return scan.id;
    };
    std::optional<std::remove_const_t<decltype(scan_index)>> filtered;
    if (std::any_of(scans.begin(), scans.end(), [&](const auto &scan) {
          return scan.id && !physical_id(scan);
        }))
      filtered.emplace(rcp_identity_index(scans, physical_id));
    const auto &physical_index = filtered ? *filtered : scan_index;
    const auto region_layer_index = rcp_identity_index(
        region_layers, [](const auto &record) { return record.id; });
    rcp_link_identities(
        runtime, runtime_index, physical_index,
        [](const auto &record) { return record.id; },
        [&](uint32_t i, RcpIdentityLinkStatus status,
            std::optional<uint32_t> target) {
          runtime[i].scan_link = status;
          runtime[i].scan_index = target;
        });
    rcp_link_identities(
        scans, physical_index, runtime_index, physical_id,
        [&](uint32_t i, RcpIdentityLinkStatus status,
            std::optional<uint32_t> target) {
          if (status == RcpIdentityLinkStatus::missing_id && scans[i].id &&
              !scans[i].id->empty())
            status = RcpIdentityLinkStatus::no_match;
          scans[i].runtime_link = status;
          scans[i].voxel_tree_runtime_index = target;
        });
    const auto shot_index =
        rcp_identity_index(shots, [](const auto &record) { return record.id; });
    const auto shot_runtime_index = rcp_identity_index(
        shots, [](const auto &record) { return record.point_cloud_id; });
    const auto group_index =
        rcp_identity_index(groups, [](const auto &record) { return record.id; });
    const auto navigator_view_index = rcp_identity_index(
        navigator_view_states, [](const auto &record) { return record.id; });
    const auto saved_view_index = rcp_identity_index(
        saved_view_states, [](const auto &record) { return record.id; });
    rcp_link_identities(
        shots, shot_runtime_index, runtime_index,
        [](const auto &record) { return record.point_cloud_id; },
        [&](uint32_t i, RcpIdentityLinkStatus status,
            std::optional<uint32_t> target) {
          shots[i].runtime_link = status;
          shots[i].voxel_tree_runtime_index = target;
        });
    rcp_link_identities(
        shots, shot_index, group_index,
        [](const auto &record) { return record.id; },
        [&](uint32_t i, RcpIdentityLinkStatus status,
            std::optional<uint32_t> target) {
          shots[i].group_link = status;
          shots[i].group_index = target;
        });
    rcp_link_identities(
        navigator_view_states, navigator_view_index, saved_view_index,
        [](const auto &record) { return record.id; },
        [&](uint32_t i, RcpIdentityLinkStatus status,
            std::optional<uint32_t> target) {
          navigator_view_states[i].saved_view_link = status;
          navigator_view_states[i].saved_view_index = target;
        });
    for (auto &view : saved_view_states) {
      const auto status_index = rcp_identity_index(
          view.scan_locations,
          [](const auto &record) { return record.id; });
      rcp_link_identities(
          view.scan_locations, status_index, scan_index,
          [](const auto &record) { return record.id; },
          [&](uint32_t i, RcpIdentityLinkStatus status,
              std::optional<uint32_t> target) {
            view.scan_locations[i].scan_link = status;
            view.scan_locations[i].scan_index = target;
          });
      const auto link_region_statuses = [&](auto &statuses) {
        const auto source_index = rcp_identity_index(
            statuses, [](const auto &record) { return record.id; });
        rcp_link_identities(
            statuses, source_index, region_layer_index,
            [](const auto &record) { return record.id; },
            [&](uint32_t i, RcpIdentityLinkStatus status,
                std::optional<uint32_t> target) {
              statuses[i].region_link = status;
              statuses[i].region_layer_index = target;
            });
      };
      link_region_statuses(view.default_region_status);
      link_region_statuses(view.regions);
    }
  }
};
RcpProjectDocument::RcpProjectDocument(std::span<const uint8_t> bytes,
                                       RcpXmlOptions options)
    : impl_(std::make_shared<Impl>(bytes, options)) {}
const RcpXmlDocument &RcpProjectDocument::xml() const noexcept {
  return impl_->xml;
}
std::optional<std::string_view>
RcpProjectDocument::project_uuid() const noexcept {
  return impl_->project_uuid;
}
const RcpProjectCoordinates &RcpProjectDocument::coordinates() const noexcept {
  return impl_->coordinates;
}
std::span<const RcpProjectVoxelTreeRuntime>
RcpProjectDocument::voxel_tree_runtime() const noexcept {
  return impl_->runtime;
}
std::span<const RcpProjectScan> RcpProjectDocument::scans() const noexcept {
  return impl_->scans;
}
std::span<const RcpProjectScanGroup>
RcpProjectDocument::scan_groups() const noexcept {
  return impl_->scan_groups;
}
std::span<const RcpProjectShot> RcpProjectDocument::shots() const noexcept {
  return impl_->shots;
}
std::span<const RcpProjectGroup> RcpProjectDocument::groups() const noexcept {
  return impl_->groups;
}
std::span<const RcpProjectRegionLayer>
RcpProjectDocument::region_layers() const noexcept {
  return impl_->region_layers;
}
std::span<const RcpProjectSpatialFilter>
RcpProjectDocument::clip_filters() const noexcept {
  return impl_->clip_filters;
}
std::span<const RcpProjectViewGroup>
RcpProjectDocument::navigator_view_groups() const noexcept {
  return impl_->navigator_view_groups;
}
std::span<const RcpProjectViewState>
RcpProjectDocument::navigator_view_states() const noexcept {
  return impl_->navigator_view_states;
}
std::span<const RcpProjectSavedView>
RcpProjectDocument::saved_view_states() const noexcept {
  return impl_->saved_view_states;
}

namespace {
bool rcp_xml_name(std::string_view name) {
  if (name.size() < 4 || name[name.size() - 4] != '.')
    return false;
  constexpr std::string_view extension = ".xml";
  for (size_t i = 0; i < extension.size(); ++i) {
    auto c = name[name.size() - extension.size() + i];
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
    if (c != extension[i])
      return false;
  }
  return true;
}
uint32_t rcp_xml_member(const RcpReader &archive,
                        const RcpProjectOptions &options) {
  const auto entries = archive.entries();
  if (options.xml_member_index) {
    detail::require(*options.xml_member_index < entries.size(),
                    "RCP project XML member index outside archive");
    detail::require(!entries[*options.xml_member_index].directory,
                    "RCP project XML member is a directory");
    return *options.xml_member_index;
  }
  std::optional<uint32_t> result;
  for (uint32_t i = 0; i < entries.size(); ++i) {
    if (entries[i].directory || !rcp_xml_name(entries[i].name))
      continue;
    detail::require(!result, "RCP archive has multiple XML members");
    result = i;
  }
  detail::require(result.has_value(), "RCP archive has no XML member");
  return *result;
}
RcpProjectDocument rcp_load_project_document(
    const RcpReader &archive, const RcpProjectOptions &options,
    detail::RcpProjectLoader *loader) {
  const auto member = rcp_xml_member(archive, options);
  const auto size = archive.entries()[member].uncompressed_size;
  detail::require(size <= options.xml.max_bytes, "RCP XML input budget");
  if (loader) {
    detail::require(size <= loader->xml_left, "RCP attachment XML budget");
    loader->xml_left -= size;
  }
  auto bytes = archive.read_entry(member);
  return RcpProjectDocument(bytes, options.xml);
}
std::filesystem::path rcp_native_separators(std::string_view text) {
  std::string result(text);
  std::replace(result.begin(), result.end(), '\\', '/');
  // Expat returns UTF-8 even when the host ANSI code page differs.
  return std::filesystem::path(std::u8string(
      reinterpret_cast<const char8_t *>(result.data()), result.size()));
}
bool rcp_windows_absolute(std::string_view path) {
  return path.size() >= 3 &&
         ((path[0] >= 'A' && path[0] <= 'Z') ||
          (path[0] >= 'a' && path[0] <= 'z')) &&
         path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}
std::optional<std::filesystem::path>
rcp_absolute_regular_file(const std::filesystem::path &path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec) || ec)
    return std::nullopt;
  return detail::rcp_canonical_file(path);
}
detail::RcpPathResolution rcp_choose_file(
    std::span<const std::filesystem::path> candidates,
    std::string_view candidate_description) {
  std::vector<std::filesystem::path> found;
  for (const auto &candidate : candidates) {
    const auto actual = rcp_absolute_regular_file(candidate);
    if (actual && std::find(found.begin(), found.end(), *actual) == found.end())
      found.push_back(*actual);
  }
  if (found.empty())
    return {RcpExternalRcsStatus::missing, {},
            std::string(candidate_description) + " not found"};
  if (found.size() != 1)
    return {RcpExternalRcsStatus::ambiguous, {},
            std::string(candidate_description) + " matched multiple files"};
  return {RcpExternalRcsStatus::loaded, std::move(found.front()), {}};
}
} // namespace
std::filesystem::path
detail::rcp_canonical_file(const std::filesystem::path &path) {
#ifdef _WIN32
  // The standard library can preserve caller casing on Windows. Ask the
  // filesystem for its stored name without folding case-sensitive paths.
  struct File {
    HANDLE handle;
    ~File() {
      if (handle != INVALID_HANDLE_VALUE)
        CloseHandle(handle);
    }
  } file{CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE |
                     FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr)};
  if (file.handle != INVALID_HANDLE_VALUE) {
    std::wstring name(512, L'\0');
    auto length = GetFinalPathNameByHandleW(
        file.handle, name.data(), static_cast<DWORD>(name.size()), 0);
    if (length >= name.size()) {
      name.resize(length);
      length = GetFinalPathNameByHandleW(file.handle, name.data(), length, 0);
    }
    if (length && length < name.size()) {
      name.resize(length);
      if (name.starts_with(L"\\\\?\\UNC\\"))
        return std::filesystem::path(L"\\\\" + name.substr(8));
      if (name.starts_with(L"\\\\?\\") && name.size() >= 7 && name[5] == L':')
        return std::filesystem::path(name.substr(4));
      return std::filesystem::path(name);
    }
  }
#endif
  std::error_code ec;
  auto absolute = std::filesystem::canonical(path, ec);
  if (!ec)
    return absolute;
  absolute = std::filesystem::absolute(path, ec);
  return (ec ? path : absolute).lexically_normal();
}
detail::RcpPathResolution detail::rcp_resolve_external(
    std::optional<std::string_view> relative_path,
    std::optional<std::string_view> saved_path,
    const std::filesystem::path &project_directory,
    std::span<const std::filesystem::path> search_paths,
    std::span<const RcpPathRemap> remaps) {
  auto by_saved_path = [&](std::string_view saved) {
    std::vector<std::filesystem::path> mapped;
    for (const auto &remap : remaps)
      if (remap.saved_path == saved)
        mapped.push_back(remap.local_path);
    if (mapped.empty())
      return RcpPathResolution{RcpExternalRcsStatus::missing, {}, {}};
    auto result = rcp_choose_file(mapped, "explicit RCP path remap");
    if (result.status == RcpExternalRcsStatus::missing)
      result.diagnostic = "explicit RCP path remap target is missing";
    return result;
  };
  if (relative_path && !relative_path->empty()) {
    auto mapped = by_saved_path(*relative_path);
    if (!mapped.diagnostic.empty() || mapped.status == RcpExternalRcsStatus::loaded ||
        mapped.status == RcpExternalRcsStatus::ambiguous)
      return mapped;
  }
  if (saved_path && !saved_path->empty()) {
    auto mapped = by_saved_path(*saved_path);
    if (!mapped.diagnostic.empty() || mapped.status == RcpExternalRcsStatus::loaded ||
        mapped.status == RcpExternalRcsStatus::ambiguous)
      return mapped;
  }

  if (relative_path && !relative_path->empty()) {
    const auto text = *relative_path;
    const std::filesystem::path relative(rcp_native_separators(text));
    if (relative.is_absolute() || !rcp_windows_absolute(text)) {
      const std::array candidates{project_directory / relative};
      auto direct = rcp_choose_file(candidates, "RCP RelativePath");
      if (direct.status == RcpExternalRcsStatus::loaded)
        return direct;
    }
  }
  if (saved_path && !saved_path->empty()) {
    const auto text = *saved_path;
    const std::filesystem::path saved(rcp_native_separators(text));
    if (saved.is_absolute()) {
      const std::array candidates{saved};
      auto direct = rcp_choose_file(candidates, "RCP absolute Path");
      if (direct.status == RcpExternalRcsStatus::loaded)
        return direct;
    }
  }

  std::vector<std::filesystem::path> relative_candidates;
  std::vector<std::filesystem::path> saved_candidates;
  auto add_search_candidates = [&](std::optional<std::string_view> saved,
                                   std::vector<std::filesystem::path> &out) {
    if (!saved || saved->empty())
      return;
    const auto text = *saved;
    const std::filesystem::path path(rcp_native_separators(text));
    if (path.is_absolute() || rcp_windows_absolute(text))
      return;
    for (const auto &root : search_paths)
      out.push_back(root / path);
  };
  add_search_candidates(relative_path, relative_candidates);
  if (!relative_candidates.empty()) {
    auto result = rcp_choose_file(relative_candidates,
                                  "RCP RelativePath in search directories");
    if (result.status != RcpExternalRcsStatus::missing)
      return result;
  }
  add_search_candidates(saved_path, saved_candidates);
  if (!saved_candidates.empty()) {
    auto result = rcp_choose_file(saved_candidates,
                                  "RCP Path in search directories");
    if (result.status != RcpExternalRcsStatus::missing)
      return result;
  }

  auto add_filename_candidates = [&](std::optional<std::string_view> saved,
                                     std::vector<std::filesystem::path> &out) {
    if (!saved || saved->empty())
      return;
    const std::filesystem::path path(rcp_native_separators(*saved));
    if (path.filename().empty())
      return;
    for (const auto &root : search_paths)
      out.push_back(root / path.filename());
  };
  std::vector<std::filesystem::path> filename_candidates;
  add_filename_candidates(relative_path, filename_candidates);
  add_filename_candidates(saved_path, filename_candidates);
  if (!filename_candidates.empty()) {
    auto result = rcp_choose_file(filename_candidates,
                                  "RCP external filename fallback");
    if (result.status != RcpExternalRcsStatus::missing)
      return result;
  }
  return {RcpExternalRcsStatus::missing, {},
          "RCP external path did not resolve"};
}

struct RcpProjectReader::Impl {
  std::filesystem::path project_file;
  RcpReader archive;
  RcpProjectDocument project;
  std::vector<RcpExternalRcsFile> external;
  std::map<std::array<uint8_t, 16>, Id> runtime_by_guid;
  Impl(const std::filesystem::path &path, const RcpProjectOptions &options,
       detail::RcpProjectLoader *loader = nullptr)
      : archive(path, options.archive),
        project(rcp_load_project_document(archive, options, loader)) {
    std::error_code ec;
    project_file = std::filesystem::absolute(path, ec);
    if (ec)
      project_file = path;
    const auto directory = project_file.parent_path();
    detail::RcpProjectLoader::Cache local;
    auto &cache = loader ? loader->scans : local;
    const auto runtime = project.voxel_tree_runtime();
    if (runtime.size() > options.max_runtime_records || runtime.size() >= none)
      throw Error("RCP runtime record limit");
    if (loader) {
      detail::require(runtime.size() <= loader->runtime_left,
                      "RCP attachment runtime budget");
      loader->runtime_left -= runtime.size();
      const auto &xml = project.xml();
      detail::require(xml.nodes()[xml.root()].name == "Autodesk",
                      "expected Autodesk RCP project XML");
    }
    external.reserve(runtime.size());
    for (uint32_t i = 0; i < runtime.size(); ++i) {
      const auto &record = runtime[i];
      RcpExternalRcsFile file;
      file.runtime_index = i;
      if (record.id)
        file.runtime_guid = detail::read_scan_guid(*record.id);
      if (file.runtime_guid) {
        auto [it, inserted] = runtime_by_guid.try_emplace(*file.runtime_guid, i);
        if (!inserted)
          it->second = none;
      }
      file.saved_relative_path = record.relative_path;
      file.saved_path = record.path;
      if (!options.load_external_rcs) {
        file.status = RcpExternalRcsStatus::disabled;
        file.diagnostic = "external RCS loading disabled by options";
        external.push_back(std::move(file));
        continue;
      }
      if ((!record.relative_path || record.relative_path->empty()) &&
          (!record.path || record.path->empty())) {
        file.status = RcpExternalRcsStatus::missing_path;
        file.diagnostic = "runtime record has no saved RCS path";
        external.push_back(std::move(file));
        continue;
      }
      auto resolved = detail::rcp_resolve_external(
          record.relative_path, record.path, directory, options.search_paths,
          options.remaps);
      file.status = resolved.status;
      file.resolved_path = std::move(resolved.path);
      file.diagnostic = std::move(resolved.diagnostic);
      if (file.status == RcpExternalRcsStatus::loaded) {
        const auto existing = cache.find(file.resolved_path);
        if (existing != cache.end())
          file.rcs = existing->second;
        else {
          try {
            auto mapped = std::make_shared<const RcsReader>(
                file.resolved_path, options.max_rcs_voxels,
                options.max_rcs_other_data_fields);
            cache.emplace(file.resolved_path, mapped);
            file.rcs = std::move(mapped);
          } catch (const std::exception &error) {
            file.status = RcpExternalRcsStatus::invalid;
            file.diagnostic = std::string("RCS load failed: ") + error.what();
          }
        }
      }
      if (file.rcs && file.runtime_guid && file.rcs->index().scan_guid)
        file.scan_guid_matches =
            *file.runtime_guid == *file.rcs->index().scan_guid;
      external.push_back(std::move(file));
    }
  }
};
RcpProjectReader::RcpProjectReader(const std::filesystem::path &path,
                                   RcpProjectOptions options)
    : impl_(std::make_shared<Impl>(path, options)) {}
RcpProjectReader::RcpProjectReader(std::shared_ptr<const Impl> impl)
    : impl_(std::move(impl)) {}
RcpProjectReader detail::RcpProjectLoader::open(
    const std::filesystem::path &path, const RcpProjectOptions &options) {
  return RcpProjectReader(
      std::make_shared<RcpProjectReader::Impl>(path, options, this));
}
const std::filesystem::path &RcpProjectReader::source_path() const noexcept {
  return impl_->project_file;
}
const RcpReader &RcpProjectReader::archive() const noexcept {
  return impl_->archive;
}
const RcpProjectDocument &RcpProjectReader::project() const noexcept {
  return impl_->project;
}
std::span<const RcpExternalRcsFile>
RcpProjectReader::external_rcs_files() const noexcept {
  return impl_->external;
}
RcpScanMatch
RcpProjectReader::find_scan(const std::array<uint8_t, 16> &guid) const {
  if (guid == std::array<uint8_t, 16>{})
    return {};
  const auto found = impl_->runtime_by_guid.find(guid);
  if (found == impl_->runtime_by_guid.end())
    return {};
  const auto runtime = found->second;
  using Status = RcpScanMatch::Status;
  if (runtime == none)
    return {Status::ambiguous, none};
  const auto &file = impl_->external[runtime];
  if (!file.rcs || !file.scan_guid_matches)
    return {Status::unavailable, runtime};
  return {*file.scan_guid_matches ? Status::matched : Status::mismatch,
          runtime};
}
VxlBinding
RcpProjectReader::resolve_vxl(const ExternalGeometry &external,
                              std::span<const SchemaDefinition> schemas) const {
  auto out = nwd::resolve_vxl(external, schemas, {});
  if (out.status != VxlStatus::scan_unavailable)
    return out;
  const auto match = find_scan(out.saved_guid);
  using Status = RcpScanMatch::Status;
  switch (match.status) {
  case Status::missing:
  case Status::unavailable:
    return out;
  case Status::ambiguous:
    out.status = VxlStatus::ambiguous_scan;
    return out;
  case Status::mismatch:
    out.status = VxlStatus::guid_mismatch;
    return out;
  case Status::matched:
    break;
  }
  out.scan = match.runtime;
  const auto &file = impl_->external[out.scan];
  if (out.saved_voxel < 0 ||
      uint64_t(out.saved_voxel) >= file.rcs->index().voxels.size()) {
    out.status = VxlStatus::invalid_voxel;
    return out;
  }
  out.voxel = static_cast<Id>(out.saved_voxel);
  out.status = VxlStatus::resolved;
  return out;
}

namespace {
using detail::rcp_geometry::layer_number;
using LayerGuid = std::array<uint8_t, 16>;
std::optional<LayerGuid> layer_guid(std::optional<std::string_view> v) {
  if (!v)
    return {};
  auto g = detail::read_scan_guid(*v);
  if (g == LayerGuid{})
    return {};
  return g;
}
} // namespace
std::string RcpLayerCacheItem::filename() const {
  if (!cache_guid)
    return {};
  auto text = detail::guid_text(*cache_guid);
  return std::string(text.begin(), text.end()) + ".vch";
}
std::vector<RcpLayerCacheItem> rcp_layer_caches(const RcpProjectReader &reader,
                                                uint64_t max_items) {
  const auto &xml = reader.project().xml();
  const auto nodes = xml.nodes();
  std::vector<RcpLayerCacheItem> out;
  std::map<LayerGuid, Id> scans, caches;
  for (Id container = nodes[xml.root()].first_child; container != none;
       container = nodes[container].next_sibling) {
    if (nodes[container].kind != RcpXmlNodeKind::element ||
        nodes[container].name != "VoxelLayerCache")
      continue;
    for (Id node = nodes[container].first_child; node != none;
         node = nodes[node].next_sibling) {
      if (nodes[node].kind != RcpXmlNodeKind::element ||
          nodes[node].name != "VoxelLayerCacheItem")
        continue;
      if (out.size() >= max_items || out.size() >= none)
        throw Error("RCP layer cache item limit");
      Id index = static_cast<Id>(out.size());
      auto &item = out.emplace_back();
      item.container = container;
      item.xml_node = node;
      item.uuid = xml.attribute(node, "uuid");
      item.point_cloud_uuid = xml.attribute(node, "pointCloudUUID");
      item.crc = xml.attribute(node, "crc");
      item.cache_guid = layer_guid(item.uuid);
      item.scan_guid = layer_guid(item.point_cloud_uuid);
      item.checksum = layer_number(item.crc);
      if (item.scan_guid) {
        item.scan = reader.find_scan(*item.scan_guid);
        auto [it, added] = scans.emplace(*item.scan_guid, index);
        if (!added)
          item.duplicate_scan = out[it->second].duplicate_scan = true;
      }
      if (item.cache_guid) {
        auto [it, added] = caches.emplace(*item.cache_guid, index);
        if (!added)
          item.duplicate_cache = out[it->second].duplicate_cache = true;
      }
    }
  }
  return out;
}
struct RcpLayerCache::Impl : RcpMapping {
  std::vector<RcpLayerRecord> records;
};
RcpLayerCache::RcpLayerCache(const std::filesystem::path &path,
                             const RcsReader &scan, RcpLayerCacheOptions opt) {
  auto impl = std::make_shared<Impl>();
  impl->open(path, 8, opt.max_bytes);
  if (std::memcmp(impl->data, "ADVLC100", 8))
    throw Error("unknown RCP layer cache signature");
  const auto bytes = std::span(impl->data, impl->size);
  const auto &voxels = scan.index().voxels;
  if (voxels.size() > opt.max_voxels || voxels.size() >= none)
    throw Error("RCP layer cache voxel limit");
  if (voxels.size() > (bytes.size() - 8) / 32)
    throw Error("truncated RCP layer cache directory");
  impl->records.reserve(voxels.size());
  uint64_t cursor = 8;
  for (const auto &voxel : voxels) {
    if (bytes.size() - cursor < 32)
      throw Error("truncated RCP layer record");
    auto &r = impl->records.emplace_back();
    r.offset = cursor;
    uint64_t points = zip_u64(bytes, cursor);
    r.validity_bytes = zip_u64(bytes, cursor + 8);
    auto words = zip_u64(bytes, cursor + 16);
    r.layer_bytes = zip_u64(bytes, cursor + 24);
    if (points != voxel.point_count || words != (points + 31) / 32)
      throw Error("RCP layer cache does not match RCS point layout");
    if (points + 4 * words > opt.max_voxel_bytes || points >= UINT_MAX ||
        r.validity_bytes > UINT_MAX || r.layer_bytes > UINT_MAX)
      throw Error("RCP layer cache voxel byte limit");
    r.points = static_cast<uint32_t>(points);
    r.validity_words = static_cast<uint32_t>(words);
    cursor += 32;
    if (r.validity_bytes > bytes.size() - cursor)
      throw Error("truncated RCP layer validity mask");
    cursor += r.validity_bytes;
    if (r.layer_bytes > bytes.size() - cursor)
      throw Error("truncated RCP point layers");
    cursor += r.layer_bytes;
    if (points && (!r.validity_bytes || !r.layer_bytes))
      throw Error("missing RCP layer data");
  }
  if (cursor != bytes.size())
    throw Error("unmatched RCP layer cache tail");
  impl_ = std::move(impl);
}
std::span<const RcpLayerRecord> RcpLayerCache::records() const noexcept {
  return impl_->records;
}
std::span<const uint8_t> RcpLayerCache::raw() const noexcept {
  return {impl_->data, impl_->size};
}
uint32_t RcpLayerCache::checksum() const {
  // Non-reflected CRC-32, initial value all ones, no final complement.
  static constexpr auto table = [] {
    std::array<uint32_t, 256> values{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t x = i << 24;
      for (int j = 0; j < 8; ++j)
        x = (x << 1) ^ ((x >> 31) ? 0x04c11db7u : 0u);
      values[i] = x;
    }
    return values;
  }();
  uint32_t c = 0xffffffffu;
  for (uint8_t b : raw())
    c = (c << 8) ^ table[(c >> 24) ^ b];
  return c;
}
RcpPointLayers RcpLayerCache::decode(Id voxel) const {
  if (voxel >= records().size())
    throw Error("RCP layer voxel outside cache");
  auto &r = records()[voxel];
  auto pos = static_cast<size_t>(r.offset + 32);
  auto mask = raw().subspan(pos, static_cast<size_t>(r.validity_bytes));
  auto data =
      raw().subspan(pos + mask.size(), static_cast<size_t>(r.layer_bytes));
  RcpPointLayers result;
  result.validity.resize(size_t(r.validity_words) * 4);
  result.layers.resize(r.points);
  if (!r.points && mask.size() == 8 &&
      std::all_of(mask.begin(), mask.end(), [](uint8_t v) { return !v; }))
    mask = {};
  if (!mask.empty())
    rcp_inflate(mask, result.validity, MAX_WBITS);
  if (!data.empty())
    rcp_inflate(data, result.layers, MAX_WBITS);
  return result;
}
std::optional<uint8_t> RcpPointLayers::layer(Id point) const {
  if (point >= layers.size() || point / 8 >= validity.size())
    throw Error("RCP layer point outside voxel");
  if (!(validity[point / 8] & (1u << (point % 8))) || layers[point] > 127)
    return {};
  return layers[point];
}
namespace {
RcpLayerCacheItem checked_cache_item(const RcpProjectReader &project, Id node) {
  for (auto &item : rcp_layer_caches(project)) {
    if (item.xml_node != node)
      continue;
    if (!item.cache_guid || !item.checksum ||
        item.scan.status != RcpScanMatch::Status::matched)
      throw Error("unverified RCP layer cache identity or checksum field");
    if (item.duplicate_cache || item.duplicate_scan)
      throw Error("ambiguous RCP layer cache identity");
    return item;
  }
  throw Error("unknown RCP layer cache XML node");
}
RcpLayerCache checked_cache(const RcpProjectReader &p,
                            const RcpLayerCacheItem &item,
                            const std::filesystem::path &file,
                            RcpLayerCacheOptions opt) {
  RcpLayerCache cache(file, *p.external_rcs_files()[item.scan.runtime].rcs,
                      opt);
  if (cache.checksum() != *item.checksum)
    throw Error("RCP layer cache CRC mismatch");
  return cache;
}
} // namespace
RcpLayerCache open_rcp_layer_cache(const RcpProjectReader &project, Id node,
                                   const std::filesystem::path &file,
                                   RcpLayerCacheOptions opt) {
  return checked_cache(project, checked_cache_item(project, node), file, opt);
}
RcpLayerCache
find_rcp_layer_cache(const RcpProjectReader &project, Id node,
                     std::span<const std::filesystem::path> directories,
                     RcpLayerCacheOptions opt) {
  auto item = checked_cache_item(project, node);
  const auto &scan = project.external_rcs_files()[item.scan.runtime];
  auto name = item.filename();
  std::vector<std::filesystem::path> candidates{
      scan.resolved_path.parent_path() / name};
  for (auto &dir : directories)
    candidates.push_back(dir / name);
  auto path = rcp_choose_file(candidates, "RCP layer cache");
  if (path.status != RcpExternalRcsStatus::loaded)
    throw Error(path.diagnostic);
  return checked_cache(project, item, path.path, opt);
}

RcpOperationNode::Operation RcpOperationNode::meaning() const noexcept {
  auto flag = layer_number(leaf);
  if (flag == 1)
    return Operation::filter;
  if (flag != 0)
    return Operation::unknown;
  auto code = layer_number(operation);
  if (code == 0)
    return Operation::unite;
  if (code == 1)
    return Operation::subtract;
  if (code == 2)
    return Operation::intersect;
  return Operation::unknown;
}
RcpFilterResult RcpOperationNode::combine(RcpFilterResult a,
                                          RcpFilterResult b) const noexcept {
  return apply(meaning(), a, b);
}
RcpFilterResult RcpOperationNode::apply(Operation op, RcpFilterResult a,
                                        RcpFilterResult b) noexcept {
  using R = RcpFilterResult;
  if (op == Operation::subtract) {
    if (b == R::inside)
      b = R::outside;
    else if (b == R::outside)
      b = R::inside;
    op = Operation::intersect;
  }
  if (op != Operation::unite && op != Operation::intersect)
    return R::unknown;
  auto decisive = op == Operation::unite ? R::inside : R::outside;
  if (a == decisive || b == decisive)
    return decisive;
  if (a == R::unknown || b == R::unknown)
    return R::unknown;
  if (a == R::partial || b == R::partial)
    return R::partial;
  return a;
}
RcpFilterResult
RcpSelectionIndex::evaluate(Id tree, std::span<const RcpFilterResult> leaves,
                            std::span<RcpFilterResult> scratch) const {
  using R = RcpFilterResult;
  if (tree >= trees.size())
    throw Error("RCP selection tree index");
  const auto &t = trees[tree];
  if (t.roots.size() != 1 || t.first > nodes.size() ||
      t.count > nodes.size() - t.first || t.roots.front() != t.first)
    return R::unknown;
  if (leaves.size() != t.count || scratch.size() < t.count)
    throw Error("RCP selection workspace size");
  for (Id i = t.count; i > 0;) {
    --i;
    auto id = t.first + i;
    auto &node = nodes[id];
    auto result = R::unknown;
    if (node.tree != tree)
      return R::unknown;
    if (node.meaning() == RcpOperationNode::Operation::filter) {
      if (node.left.empty() && node.right.empty() && node.filters.size() == 1)
        result = leaves[i];
    } else if (node.left.size() == 1 && node.right.size() == 1 &&
               node.filters.empty()) {
      auto left = node.left.front(), right = node.right.front();
      if (left > id && right > id && left < t.first + t.count &&
          right < t.first + t.count && nodes[left].parent == id &&
          nodes[right].parent == id)
        result =
            node.combine(scratch[left - t.first], scratch[right - t.first]);
    }
    scratch[i] = result;
  }
  return t.count ? scratch[0] : R::unknown;
}

RcpSelectionIndex::RcpSelectionIndex(const RcpProjectReader &reader,
                                     uint64_t max_records)
    : project(reader) {
  const auto &doc = project.project();
  const auto &xml = doc.xml();
  const auto all = xml.nodes();
  const auto regions = doc.region_layers();
  std::map<Id, Id> by_node;
  using Link = RcpIdentityLinkStatus;
  for (auto &entry : layers)
    entry.status = Link::no_match;
  auto take = [&]() {
    if (!max_records)
      throw Error("RCP selection record limit");
    --max_records;
  };
  for (Id i = 0; i < regions.size(); ++i) {
    take();
    by_node.emplace(regions[i].xml_node, i);
    if (auto slot = layer_number(regions[i].index);
        slot && *slot < layers.size()) {
      auto &entry = layers[*slot];
      if (entry.status == Link::no_match)
        entry = {Link::unique, i};
      else
        entry = {Link::ambiguous, none};
    }
  }
  struct Scope {
    Id at = none, tree = none, node = none, selection = none, clip = none,
       volume = none, filter = none, imp = none;
    Id plane_group = none, clip_limit = none, properties = none,
       clip_set = none, geometry_record = none, limit_record = none;
    RcpField filter_id, filter_order, limit_type;
  };
  std::vector<Scope> stack;
  // The XML parser emits elements in preorder. Copy the parent context only
  // for the current branch, retaining repeated filters and child occurrences.
  for (Id i = 0; i < all.size(); ++i) {
    const auto &e = all[i];
    if (e.kind != RcpXmlNodeKind::element)
      continue;
    while (!stack.empty() && stack.back().at != e.parent)
      stack.pop_back();
    Scope c = stack.empty() ? Scope{} : stack.back();
    c.at = i;
    const auto &n = e.name;
    auto parent = e.parent == none ? std::string_view{}
                                   : std::string_view(all[e.parent].name);
    auto attr = [&](std::string_view name) { return xml.attribute(i, name); };
    auto child = [&](std::string_view name) {
      return rcp_child_element(xml, i, name).value_or(none);
    };
    auto value = [&](std::string_view name) {
      return rcp_child_value(xml, i, name);
    };
    using Side = RcpOperationNode::Side;
    if (c.tree == none &&
        ((n == "OperationTree" && by_node.contains(e.parent)) ||
         (n == "DeleteRegion" && parent == "DeleteRegionManager" &&
          all[e.parent].parent != none &&
          all[all[e.parent].parent].name == "PointCloudSegmentList"))) {
      take();
      c = Scope{};
      c.at = i;
      c.tree = static_cast<Id>(trees.size());
      auto &tree = trees.emplace_back();
      tree.first = static_cast<Id>(nodes.size());
      tree.xml_node = i;
      tree.owner_node = e.parent;
      tree.deletion = n == "DeleteRegion";
      if (auto it = by_node.find(e.parent); it != by_node.end())
        tree.region_layer = it->second;
    } else if (c.tree != none &&
               ((n == "RootNode" && trees[c.tree].xml_node == e.parent) ||
                ((n == "LeftChildNode" || n == "RightChildNode") &&
                 c.node != none && nodes[c.node].xml_node == e.parent))) {
      take();
      Id id = static_cast<Id>(nodes.size());
      auto &node = nodes.emplace_back();
      ++trees[c.tree].count;
      node.tree = c.tree;
      node.xml_node = i;
      node.parent = c.node;
      node.leaf = attr("LeafNode");
      node.operation = attr("OperationFlag");
      if (c.node == none)
        trees[c.tree].roots.push_back(id);
      else if (n == "LeftChildNode") {
        node.side = Side::left;
        nodes[c.node].left.push_back(id);
      } else {
        node.side = Side::right;
        nodes[c.node].right.push_back(id);
      }
      c.node = id;
    } else if (n == "ImpFilter" && c.node != none &&
               nodes[c.node].xml_node == e.parent) {
      take();
      nodes[c.node].filters.push_back(i);
      c.imp = i;
    } else if ((n == "MultiSpatialFilter" &&
                (parent == "ClipManager" || parent == "ClipFilters")) ||
               n == "ClippingBoundaries") {
      take();
      const Id owner = parent == "ClipFilters" ? c.properties : none;
      c = Scope{};
      c.at = i;
      c.clip_set = static_cast<Id>(clip_sets.size());
      auto &set = clip_sets.emplace_back();
      set.xml_node = i;
      set.owner_node = e.parent;
      set.properties = owner;
      set.operation_flag = value("OperationFlag");
      if (owner != none)
        properties[owner].clip_sets.push_back(c.clip_set);
    } else if (n == "ClipNode" && parent == "AllSpatialFilters") {
      take();
      const Id set = c.clip_set != none &&
                             clip_sets[c.clip_set].xml_node == all[e.parent].parent
                         ? c.clip_set : none;
      c = Scope{};
      c.at = i;
      c.clip = static_cast<Id>(clips.size());
      auto &clip = clips.emplace_back();
      clip.xml_node = i;
      clip.filters = e.parent;
      clip.guid = attr("guid");
      clip.outside = value("ClipOutSide");
      clip.set = set;
      if (set != none)
        clip_sets[set].clips.push_back(c.clip);
    } else if (n == "MultiPlaneFilter" && parent == "LimitBoxList" &&
               c.clip != none && clips[c.clip].xml_node == all[e.parent].parent) {
      take();
      c.clip_limit = i;
      c.limit_type = value("GeometryVolumeType");
      c.limit_record = static_cast<Id>(clip_limits.size());
      clips[c.clip].limits.push_back(c.limit_record);
      clip_limits.push_back({i, c.clip, c.limit_type, {}});
    } else if (n == "GeometryVolumeFilter" &&
               parent == "AllGeometryVolumeFilters" && c.clip != none &&
               clips[c.clip].xml_node == all[e.parent].parent) {
      take();
      c.filter = i;
      c.filter_id = attr("id");
      c.filter_order = attr("GeometryVolumeFilterOrder");
      c.geometry_record = static_cast<Id>(geometry_filters.size());
      clips[c.clip].geometry_filters.push_back(c.geometry_record);
      geometry_filters.push_back({i, c.clip, c.filter_order, c.filter_id, {}});
    } else if ((parent == "ImpFilter" && c.imp == e.parent && c.node != none) ||
               (parent == "GeometryVolumeFilter" && c.filter == e.parent &&
                c.filter != none) ||
               (parent == "MultiSelectionList" && c.selection != none)) {
      constexpr std::string_view kinds[] = {
          "RectangleSelection", "LassoSelection",      "CylinderSelection",
          "PlaneSelection",     "MultiPlaneSelection", "OctreeSelection",
          "SphereSelection",    "MultiSelection"};
      if (parent == "MultiSelectionList" &&
          std::find(std::begin(kinds), std::end(kinds), n) == std::end(kinds))
        selections[c.selection].order_status =
            RcpSelection::OrderStatus::unknown_child;
      for (unsigned k = 0; k < std::size(kinds); ++k)
        if (n == kinds[k]) {
          take();
          Id id = static_cast<Id>(selections.size());
          auto &sel = selections.emplace_back();
          sel.kind = static_cast<RcpSelection::Kind>(k);
          sel.xml_node = i;
          sel.container = e.parent;
          sel.parent = c.selection;
          sel.operation_node = c.node;
          if (c.selection != none)
            selections[c.selection].ordered_children.push_back(id);
          else if (c.node != none)
            nodes[c.node].selections.push_back(id);
          else if (c.geometry_record != none)
            geometry_filters[c.geometry_record].selections.push_back(id);
          sel.clip = c.clip;
          sel.order = attr("SelectionOrder");
          sel.volume_type = value("GeometryVolumeType");
          sel.geometry_filter = c.filter;
          if (c.filter != none) {
            sel.filter_id = c.filter_id;
            sel.filter_order = c.filter_order;
          }
          c.selection = id;
          c.properties = none;
          c.volume = c.plane_group = c.clip_limit = none;
          break;
        }
    } else if (n == "MultiSelectionList" && c.selection != none &&
               selections[c.selection].xml_node == e.parent &&
               selections[c.selection].kind == RcpSelection::Kind::multi) {
      auto &sel = selections[c.selection];
      if (sel.list_node != none)
        sel.order_status = RcpSelection::OrderStatus::duplicate_list;
      else
        sel.list_node = i;
    } else if (n == "CommonProperties" && c.selection != none &&
               selections[c.selection].xml_node == e.parent) {
      take();
      c.properties = static_cast<Id>(properties.size());
      selections[c.selection].properties.push_back(c.properties);
      auto &p = properties.emplace_back();
      p.xml_node = i;
      p.selection = c.selection;
      p.type = attr("SelectionType");
      p.id = value("SelectionId");
      p.source = value("SelectionSource");
      p.inverted = value("Inverted");
      p.layer_index = value("LayerIndex");
      if (p.layer_index) {
        auto index = layer_number(p.layer_index);
        if (index && *index < layers.size())
          p.layer = layers[*index];
        else
          p.layer.status = Link::no_match;
      }
      p.bounds = child("BoundingBox");
      p.limit_planes = child("LimitBoxPlanes");
      p.tree_lists = child("TreeLists");
      p.limit_enabled = value("LimitBoxEnabled");
      p.coordinate_system_changed = value("CoordinateSystemChanged");
      p.coordinate_node = child("CoordinateSystem");
      p.coordinate_system = value("CoordinateSystem");
      p.vertical_coordinate_system =
          rcp_child_value(xml, p.coordinate_node, "VerticalCoordinateSystem");
      p.global_transform = child("GlobalTransform");
      p.clip_filters = child("ClipFilters");
      p.offset = rcp_project_vector3(xml, i, "GlobalOffset");
      p.minimum = rcp_project_vector3(xml, p.bounds, "Min");
      p.maximum = rcp_project_vector3(xml, p.bounds, "Max");
      if (auto matrix = p.global_transform; matrix != none) {
        for (size_t j = 0; j < 16; ++j) {
          const char name[] = {'m', char('1' + j / 4), char('1' + j % 4), 0};
          p.transform[j] = xml.attribute(matrix, name);
        }
      }
    } else if (c.selection != none || c.clip != none) {
      using Kind = RcpSelectionShape::Kind;
      auto shape = [&](Kind k) -> RcpSelectionShape & {
        take();
        if (c.selection != none)
          selections[c.selection].shapes.push_back(
              static_cast<Id>(shapes.size()));
        auto &s = shapes.emplace_back();
        s.kind = k;
        s.xml_node = i;
        s.selection = c.selection;
        s.clip = c.clip;
        s.index = attr("Index");
        s.volume = c.volume;
        return s;
      };
      using Group = RcpPlaneGroup::Kind;
      if ((n == "Planes" && parent == "Volume" && c.volume != none) ||
          (n == "LimitBoxPlanes" && parent == "CommonProperties") ||
          (n == "PlaneList" &&
           ((parent == "MultiPlaneSelection" && c.selection != none) ||
            (parent == "MultiPlaneFilter" && c.clip_limit == e.parent)))) {
        take();
        c.plane_group = static_cast<Id>(plane_groups.size());
        auto &group = plane_groups.emplace_back();
        group.xml_node = i;
        group.owner_node = e.parent;
        group.selection = c.selection;
        group.clip = c.clip;
        group.volume = c.volume;
        group.index = attr("Index");
        if (n == "Planes")
          group.kind = Group::volume;
        else if (n == "LimitBoxPlanes")
          group.kind = Group::common_limit;
        else if (parent == "MultiPlaneFilter") {
          group.kind = Group::clip_limit;
          group.volume_type = c.limit_type;
          clip_limits[c.limit_record].plane_groups.push_back(c.plane_group);
        }
        if (group.kind == Group::common_limit && c.properties != none)
          properties[c.properties].plane_groups.push_back(c.plane_group);
        if (c.selection != none)
          selections[c.selection].plane_groups.push_back(c.plane_group);
        if (c.clip != none)
          clips[c.clip].plane_groups.push_back(c.plane_group);
      } else if (n == "Position" && parent == "Points" &&
                 c.volume != none &&
                 all[e.parent].parent == shapes[c.volume].xml_node) {
        take();
        shapes[c.volume].positions.push_back(
            static_cast<Id>(volume_positions.size()));
        volume_positions.push_back({i, e.parent, c.volume,
                                    {attr("x"), attr("y"), attr("z")},
                                    attr("EndPointType")});
      } else if (n == "Tree" && (parent == "TreeList" || parent == "TreeLists")) {
        take();
        auto &scan = scans.emplace_back();
        scan.xml_node = i;
        scan.selection = c.selection;
        scan.clip = c.clip;
        scan.index = attr("Index");
        scan.file_id = value("FileId");
        scan.visible_node = child("Visible");
        scan.visible = value("Visible");
        scan.position = rcp_project_vector3(xml, i, "CurrentPos");
        scan.rotation = rcp_project_vector3(xml, i, "CurrentRot");
        scan.scale = rcp_project_vector3(xml, i, "CurrentScale");
        const Id sid = static_cast<Id>(scans.size() - 1);
        if (parent == "TreeLists" && c.properties != none &&
            all[e.parent].parent == properties[c.properties].xml_node) {
          scan.properties = c.properties;
          properties[c.properties].scans.push_back(sid);
        } else if (parent == "TreeList" && c.clip != none &&
                   all[e.parent].parent == clips[c.clip].xml_node) {
          clips[c.clip].scans.push_back(sid);
        }
        if (auto g = layer_guid(scan.file_id))
          scan.scan = project.find_scan(*g);
      } else if (n == "Plane" &&
                 (parent == "LimitBoxPlanes" || parent == "Planes" ||
                  parent == "PlaneList")) {
        auto &s = shape(Kind::face);
        s.xyz = {attr("X"), attr("Y"), attr("Z")};
        s.plane_distance = attr("D");
        if (c.plane_group != none &&
            plane_groups[c.plane_group].xml_node == e.parent) {
          auto &group = plane_groups[c.plane_group];
          s.plane_group = c.plane_group;
          group.faces.push_back(static_cast<Id>(shapes.size() - 1));
          if (parent == "Planes")
            s.planes_index = group.index;
        }
      } else if (c.selection != none) {
        auto &sel = selections[c.selection];
        if (n == "VolumeInfo")
          sel.num_volumes = attr("NumVolumes");
        else if (n == "SphereInfo")
          sel.num_spheres = attr("NumSpheres");
        else if (n == "CylinderInfo" && parent == "CylinderSelection") {
          auto &s = shape(Kind::cylinder);
          s.xyz = {attr("CenterX"), attr("CenterY"), attr("CenterZ")};
          s.direction = {attr("DirectionX"), attr("DirectionY"),
                         attr("DirectionZ")};
          s.radius = attr("Radius");
        } else if (n == "PlaneInfo" && parent == "PlaneSelection") {
          auto &s = shape(Kind::plane);
          s.xyz = {attr("PlaneX"), attr("PlaneY"), attr("PlaneZ")};
          s.plane_distance = attr("PlaneDistance");
          s.distance = attr("distance");
        } else if (n == "OctreeInfo" && parent == "OctreeSelection") {
          auto &s = shape(Kind::octree);
          s.xyz = {attr("MinX"), attr("MinY"), attr("MinZ")};
          s.size = attr("Size");
          s.max_depth = attr("MaxDepth");
          s.element_count = attr("ElementNumber");
          s.data = attr("Data");
        } else if (n == "Sphere" && parent == "SphereLists") {
          auto &s = shape(Kind::sphere);
          s.xyz = {attr("X"), attr("Y"), attr("Z")};
          s.radius = attr("Radius");
        } else if (n == "Volume" && parent == "VolumeLists") {
          auto &s = shape(Kind::volume);
          s.points_node = child("Points");
          c.volume = static_cast<Id>(shapes.size() - 1);
        }
      }
    }
    stack.push_back(c);
  }
  using Status = RcpSelection::OrderStatus;
  using Op = RcpOperationNode::Operation;
  // Parents precede their children. Accumulate subtree ranges and build
  // dense order tables without allocating from an unchecked XML ordinal.
  for (size_t i = selections.size(); i-- > 0;) {
    auto &sel = selections[i];
    if (sel.parent != none) {
      // Attached clip geometry can occur between two direct children.
      auto &span = selections[sel.parent].subtree_count;
      span = std::max(span, static_cast<Id>(i + sel.subtree_count - sel.parent));
      if (sel.properties.size() == 1) {
        auto type = layer_number(properties[sel.properties[0]].type);
        if (type)
          sel.child_operation = *type == 0 ? Op::unite : Op::subtract;
      }
    }
    if (sel.kind != RcpSelection::Kind::multi)
      continue;
    auto children = std::move(sel.ordered_children);
    sel.ordered_children.clear();
    if (sel.list_node == none) {
      sel.order_status = Status::missing_list;
      continue;
    }
    if (sel.order_status == Status::duplicate_list ||
        sel.order_status == Status::unknown_child)
      continue;
    sel.ordered_children.resize(children.size(), none);
    sel.order_status = Status::ordered;
    for (auto id : children) {
      auto order = layer_number(selections[id].order);
      if (!selections[id].order)
        sel.order_status = Status::missing_order;
      else if (!order || *order >= children.size() ||
               selections[id].container != sel.list_node)
        sel.order_status = Status::invalid_order;
      else if (sel.ordered_children[*order] != none)
        sel.order_status = Status::duplicate_order;
      else {
        sel.ordered_children[*order] = id;
        continue;
      }
      sel.ordered_children.clear();
      break;
    }
  }
}

RcpFilterResult RcpSelectionIndex::evaluate_selection(
    Id root, std::span<const RcpFilterResult> leaves,
    std::span<RcpFilterResult> scratch) const {
  using R = RcpFilterResult;
  using Op = RcpOperationNode::Operation;
  detail::require(root < selections.size(), "RCP selection index");
  auto count = selections[root].subtree_count;
  detail::require(count && count <= selections.size() - root &&
                      leaves.size() == count && scratch.size() >= count,
                  "RCP composite workspace size");
  for (Id offset = count; offset > 0;) {
    --offset;
    const auto id = root + offset;
    const auto &sel = selections[id];
    if (sel.clip != selections[root].clip)
      continue;
    if (sel.kind != RcpSelection::Kind::multi) {
      scratch[offset] = sel.subtree_count == 1 ? leaves[offset] : R::unknown;
      continue;
    }
    R result = R::outside;
    if (sel.order_status != RcpSelection::OrderStatus::ordered)
      result = R::unknown;
    else {
      for (Id child : sel.ordered_children) {
        if (child <= id || child - root >= count ||
            selections[child].parent != id || selections[child].clip != sel.clip)
          return R::unknown;
        auto op = selections[child].child_operation;
        if (op != Op::unite && op != Op::subtract)
          result = R::unknown;
        else
          result = RcpOperationNode::apply(op, result, scratch[child - root]);
      }
    }
    scratch[offset] = result;
  }
  return scratch[0];
}

namespace {
using SelectionPoint = RcpSelectionPoint;
using Hit = RcpFilterResult;
using detail::rcp_geometry::shape_position;
using detail::rcp_geometry::valid_box;
using detail::rcp_geometry::valid_point;
using detail::rcp_geometry::tiny_box;
std::vector<uint8_t> octree_payload(std::string_view text, uint64_t limit) {
  detail::require(!text.empty() && text.size() <= limit &&
                      text.size() <= UINT_MAX && text.size() % 4 == 0,
                  "invalid RCP octree Base64 length");
  static constexpr auto table = [] {
    std::array<uint8_t, 256> t{};
    t.fill(255);
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (unsigned i = 0; i < 64; ++i)
      t[static_cast<unsigned char>(alphabet[i])] = static_cast<uint8_t>(i);
    return t;
  }();
  std::vector<uint8_t> out;
  out.reserve(text.size() / 4 * 3);
  uint32_t buffer = 0;
  unsigned bits = 0;
  const size_t padding = text.ends_with("==") ? 2 : text.ends_with("=") ? 1 : 0;
  for (char ch : text.substr(0, text.size() - padding)) {
    const auto value = table[static_cast<unsigned char>(ch)];
    detail::require(value < 64, "invalid RCP octree Base64 character");
    buffer = (buffer << 6) | value;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>(buffer >> bits));
    }
  }
  detail::require((buffer & ((1u << bits) - 1)) == 0,
                  "invalid RCP octree Base64 padding");
  return out;
}
constexpr uint8_t displacement_role = 255;
} // namespace
Id RcpOctreeNode::branch(unsigned octant) const noexcept {
  if (octant >= 8 || first_branch == none)
    return none;
  const unsigned bit = 1u << octant, branches = occupied & ~full;
  if (!(branches & bit))
    return none;
  return first_branch + std::popcount(branches & (bit - 1));
}
struct RcpSelectionOctree::Impl {
  SelectionPoint lo, hi;
  unsigned depth;
  double step;
  std::vector<uint32_t> words;
  // Zero for unused words, depth+1 for a node, 255 for a far offset.
  std::vector<uint8_t> roles;
  size_t unused = 0;
  RcpOctreeNode unpack(Id slot) const noexcept {
    auto w = words[slot];
    RcpOctreeNode n;
    n.slot = slot;
    n.depth = static_cast<uint8_t>(roles[slot] - 1);
    n.occupied = static_cast<uint8_t>(w >> 16);
    n.full = static_cast<uint8_t>(w >> 24);
    if (n.occupied != n.full) {
      n.first_branch = slot + (w & 0x7fffu);
      if (w & 0x8000u) {
        n.displacement_slot = n.first_branch;
        n.first_branch += words[n.displacement_slot];
      }
    }
    return n;
  }
  Impl(const RcpSelectionShape &shape, RcpOctreeOptions opt) {
    detail::require(shape.kind == RcpSelectionShape::Kind::octree,
                    "expected RCP octree shape");
    const auto count = layer_number(shape.element_count).value_or(0);
    depth = layer_number(shape.max_depth).value_or(0);
    detail::require(count && count <= opt.max_elements &&
                        count <= UINT_MAX / 4 && depth >= 1 && depth <= 30,
                    "invalid or excessive RCP octree dimensions");
    lo = shape_position(shape);
    const double size = detail::rcp_number(shape.size);
    step = std::ldexp(size, -static_cast<int>(depth));
    for (unsigned i = 0; i < 3; ++i) {
      hi[i] = lo[i] + size;
      detail::require(std::isfinite(hi[i]) && step > 0 &&
                          lo[i] + step > lo[i] && hi[i] - step < hi[i],
                      "invalid RCP octree bounds");
    }
    {
      auto bytes =
          octree_payload(shape.data.value_or(""), opt.max_encoded_bytes);
      words.resize(count);
      rcp_inflate(bytes,
                  {reinterpret_cast<uint8_t *>(words.data()), words.size() * 4},
                  MAX_WBITS);
      if constexpr (std::endian::native != std::endian::little) {
        for (auto &w : words) {
          const auto *p = reinterpret_cast<const uint8_t *>(&w);
          w = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
              (uint32_t(p[3]) << 24);
        }
      }
    }
    roles.resize(count);
    roles[0] = 1;
    // Forward offsets allow a single pass. Leaf-only words may carry unused
    // offsets.
    for (Id i = 0; i < count; ++i) {
      if (!roles[i]) {
        ++unused;
        continue;
      }
      if (roles[i] == displacement_role)
        continue;
      uint32_t word = words[i], valid = (word >> 16) & 255, full = word >> 24;
      detail::require(!(full & ~valid),
                      "RCP octree full mask outside occupancy");
      unsigned branches = std::popcount(valid & ~full);
      if (!branches)
        continue;
      detail::require(roles[i] < depth, "RCP octree exceeds declared depth");
      uint64_t first = uint64_t(i) + (word & 0x7fff);
      detail::require(first > i && first < count,
                      "invalid RCP octree child offset");
      if (word & 0x8000) {
        detail::require(!roles[first] && words[first],
                        "invalid RCP octree displacement");
        roles[first] = displacement_role;
        first += words[first];
      }
      detail::require(first + branches <= count,
                      "truncated RCP octree child run");
      for (unsigned j = 0; j < branches; ++j) {
        auto &role = roles[first + j];
        detail::require(!role, "overlapping RCP octree slots");
        role = static_cast<uint8_t>(roles[i] + 1);
      }
    }
  }
  Hit visit(Id slot, const SelectionPoint &a, const SelectionPoint &b,
            SelectionPoint lower, SelectionPoint upper) const noexcept {
    SelectionPoint mid;
    unsigned start = 0, end = 0;
    for (unsigned i = 0; i < 3; ++i) {
      mid[i] = std::midpoint(lower[i], upper[i]);
      if (a[i] >= mid[i])
        start |= 1u << i;
      if (b[i] >= mid[i])
        end |= 1u << i;
    }
    const auto n = unpack(slot);
    auto result = Hit::unknown;
    for (unsigned k = start; k <= end; ++k) {
      if ((k & start) != start || (k & end) != k)
        continue;
      Hit one = Hit::outside;
      if (n.full & (1u << k))
        one = Hit::inside;
      else if (auto child = n.branch(k); child != none) {
        auto l = lower, h = upper;
        for (unsigned i = 0; i < 3; ++i)
          ((k & (1u << i)) ? l[i] : h[i]) = mid[i];
        one = visit(child, a, b, l, h);
      }
      if (one == Hit::partial || (result != Hit::unknown && result != one))
        return Hit::partial;
      result = one;
    }
    return result;
  }
};
RcpSelectionOctree::RcpSelectionOctree(const RcpSelectionShape &s,
                                       RcpOctreeOptions o)
    : impl_(std::make_shared<Impl>(s, o)) {}
SelectionPoint RcpSelectionOctree::minimum() const noexcept {
  return impl_->lo;
}
SelectionPoint RcpSelectionOctree::maximum() const noexcept {
  return impl_->hi;
}
double RcpSelectionOctree::resolution() const noexcept { return impl_->step; }
unsigned RcpSelectionOctree::max_depth() const noexcept { return impl_->depth; }
size_t RcpSelectionOctree::unused_words() const noexcept {
  return impl_->unused;
}
std::span<const uint32_t> RcpSelectionOctree::words() const noexcept {
  return impl_->words;
}
std::optional<RcpOctreeNode> RcpSelectionOctree::node(Id slot) const noexcept {
  if (slot >= impl_->roles.size() || !impl_->roles[slot] ||
      impl_->roles[slot] == displacement_role)
    return {};
  return impl_->unpack(slot);
}
Hit RcpSelectionOctree::point(SelectionPoint p) const noexcept {
  if (!valid_point(p))
    return Hit::unknown;
  const auto &t = *impl_;
  std::array<unsigned, 3> grid;
  const auto last = (1u << t.depth) - 1;
  for (unsigned i = 0; i < 3; ++i) {
    if (p[i] < t.lo[i] || p[i] > t.hi[i])
      return Hit::outside;
    grid[i] = static_cast<unsigned>(
        std::min(double(last), (p[i] - t.lo[i]) / t.step));
  }
  Id slot = 0;
  for (unsigned level = t.depth; level; --level) {
    const unsigned shift = level - 1;
    unsigned k = ((grid[0] >> shift) & 1) | (((grid[1] >> shift) & 1) << 1) |
                 (((grid[2] >> shift) & 1) << 2);
    auto n = t.unpack(slot);
    if (n.full & (1u << k))
      return Hit::inside;
    slot = n.branch(k);
    if (slot == none)
      return Hit::outside;
  }
  return Hit::unknown;
}
Hit RcpSelectionOctree::box(SelectionPoint a, SelectionPoint b) const noexcept {
  if (!valid_box(a, b))
    return Hit::unknown;
  if (tiny_box(a, b))
    return point(a);
  const auto &t = *impl_;
  for (unsigned i = 0; i < 3; ++i)
    if (b[i] <= t.lo[i] || a[i] >= t.hi[i])
      return Hit::outside;
  return t.visit(0, a, b, t.lo, t.hi);
}

RcpSelectionSpheres::RcpSelectionSpheres(const RcpSelectionIndex &index,
                                         Id id) {
  detail::require(id < index.selections.size() &&
                      index.selections[id].kind == RcpSelection::Kind::sphere,
                  "expected RCP sphere selection");
  const auto &sel = index.selections[id];
  for (auto shape : sel.shapes) {
    detail::require(shape < index.shapes.size(),
                    "invalid RCP sphere shape index");
    const auto &s = index.shapes[shape];
    if (s.kind == RcpSelectionShape::Kind::face)
      continue; // Common limit planes
    detail::require(s.kind == RcpSelectionShape::Kind::sphere &&
                        s.selection == id,
                    "invalid RCP sphere identity");
    auto r = detail::rcp_number(s.radius);
    detail::require(r >= 0 && std::isfinite(r * r) && (!r || r * r > 0),
                    "invalid RCP sphere radius");
    spheres_.push_back({shape_position(s), r, s.xml_node});
  }
  detail::require(!spheres_.empty() &&
                      (!sel.num_spheres ||
                       layer_number(sel.num_spheres) == spheres_.size()),
                  "invalid RCP sphere count");
}
namespace {
double selection_distance2(SelectionPoint a, SelectionPoint b) noexcept {
  const double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
  return x * x + y * y + z * z;
}
} // namespace
Hit RcpSelectionSpheres::point(SelectionPoint p) const noexcept {
  if (!valid_point(p))
    return Hit::unknown;
  for (const auto &s : spheres_)
    if (selection_distance2(s.center, p) <= s.radius * s.radius)
      return Hit::inside;
  return Hit::outside;
}
Hit RcpSelectionSpheres::box(SelectionPoint a,
                             SelectionPoint b) const noexcept {
  if (!valid_box(a, b))
    return Hit::unknown;
  if (tiny_box(a, b))
    return point(a);
  auto result = Hit::outside;
  for (const auto &s : spheres_) {
    unsigned corners = 0;
    for (unsigned k = 0; k < 8; ++k) {
      SelectionPoint p{(k & 1) ? b[0] : a[0], (k & 2) ? b[1] : a[1],
                       (k & 4) ? b[2] : a[2]};
      if (selection_distance2(s.center, p) < s.radius * s.radius)
        ++corners;
    }
    if (corners == 8)
      return Hit::inside;
    // With no corner inside, the sphere's bounding cube is a conservative test.
    bool overlap = true;
    for (unsigned i = 0; i < 3; ++i)
      if (a[i] >= s.center[i] + s.radius || b[i] <= s.center[i] - s.radius)
        overlap = false;
    if (corners || overlap)
      result = Hit::partial;
  }
  return result;
}
} // namespace nwd
