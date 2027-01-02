#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// The stream context is supplied by the serializer, not encoded in a FileInfo
// body. Ordinary NWD/NWC/NWF blocks use the normal Document entry points.
enum class SheetStreamProfile { freedom_2013, manage_2026 };
enum class SheetFileRole { thumbnail, backing_file };
struct SheetAttachment {
  Id item = none; // SheetFileInfoData::saved.items
  SheetFileRole role = SheetFileRole::thumbnail;
  uint64_t offset = 0, end_offset = 0; // body after the presence flag
  EmbeddedAssetFile file;
};
struct SheetFileInfoData {
  SavedItems saved;
  std::vector<SheetAttachment> attachments; // only present files, wire order
  bool serialized_file_slots = false;
};
// Decode a complete, decompressed FileInfo body at offset zero. Context 0
// is ordinary persistence. Both profiles carry file slots in 1, 2 and 3.
// The 2026 profile also carries them in 6. Other modes are rejected.
SheetFileInfoData decode_sheet_file_info(
    std::span<const uint8_t> bytes, uint32_t version, SheetStreamProfile profile,
    uint32_t context, Options options = {},
    std::span<const SchemaDefinition> schemas = {});

// Split at the first separator, keeping the distinction between an absent
// separator and a present but empty sheet. Views borrow the input string.
struct SheetFileKey {
  std::u16string_view file;
  std::optional<std::u16string_view> sheet;
};
SheetFileKey split_sheet_file_key(std::u16string_view, SheetStreamProfile);
std::u16string combine_sheet_file_key(std::u16string_view file,
                                      std::u16string_view sheet,
                                      SheetStreamProfile);
enum class SheetCacheStatus : uint8_t {
  incomplete, current_not_found, invalid_encoding, unindexed, indexed
};
struct SheetCacheSelection {
  SheetCacheStatus status = SheetCacheStatus::incomplete;
  Id current = none, selected = none; // first matching SavedItems indices
  int32_t sheet_index = -1;           // direct child ordinal for the suffix
  uint32_t current_matches = 0, selected_matches = 0;
  std::optional<std::u16string> sheet;
};
// Manage 2026 source-file lookup. With no requested ID, first find the
// current sheet, then look up its initial sheet ID in the same list.
// Repeated IDs keep their counts. This is independent of saved_default().
SheetCacheSelection sheet_cache_selection(const SavedItems &file_info,
                                          std::u16string_view requested = {});
// Use the source file's zero-based sheet position, not the NWF directory
// index. -1 means no suffix. No filesystem lookup or normalization.
std::optional<std::u16string> sheet_cache_filename(std::u16string_view file,
                                                   int32_t sheet_index,
                                                   SheetStreamProfile);
} // namespace nwd
