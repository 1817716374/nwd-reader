#include "internal.hpp"
#include <nwd/search.hpp>
namespace nwd {
using detail::require;
NodePathText node_source_basename(std::string_view source,
                                  const NodeSearchOptions &options) {
  source = source.substr(0, source.find('\0'));
  auto storage = detail::search_utf16(source, options.values.max_text_units);
  if (!storage)
    return {NodeMatch::unsupported_value, {}};
  std::u16string_view path = *storage;
  size_t first = 0, end = path.size();
  auto space = [&](char16_t c) -> std::optional<bool> {
    if (options.path_space)
      return options.path_space(c);
    if (c >= 128)
      return {};
    return c == u' ' || (c >= u'\t' && c <= u'\r');
  };
  while (first < end) {
    const auto trim = space(path[first]);
    if (!trim)
      return {NodeMatch::text_context, {}};
    if (!*trim)
      break;
    ++first;
  }
  while (first < end) {
    const auto trim = space(path[end - 1]);
    if (!trim)
      return {NodeMatch::text_context, {}};
    if (!*trim)
      break;
    --end;
  }
  path = path.substr(first, end - first);
  size_t root = 0;
  if (path.starts_with(u'/'))
    root = 1;
  else if (path.size() >= 3 && path[1] == u':' &&
           (path[2] == u'/' || path[2] == u'\\'))
    root = 3; // Native code does not restrict the first unit to a drive letter.
  else if (path.starts_with(u"\\\\"))
    root = 2;
  // Separate ordered passes are intentional; mixed suffixes are not a set.
  while (path.ends_with(u'\\'))
    path.remove_suffix(1);
  while (path.ends_with(u'/'))
    path.remove_suffix(1);
  if (path.size() < root)
    return {}; // Native restores a root separator, whose filename is empty.
  const auto separator = path.find_last_of(u"/\\");
  size_t begin = separator == path.npos ? 0 : separator + 1;
  if (separator != path.npos && root && separator < root - 1)
    begin = root;
  end = first + path.size();
  begin += first;
  // Convert validated UTF-16 boundaries back to a borrowed UTF-8 slice.
  // No rewritten path or temporary graph/string table is materialized.
  size_t unit = 0, byte = 0, byte_begin = 0;
  bool found_begin = false;
  while (unit < end) {
    if (unit == begin) {
      byte_begin = byte;
      found_begin = true;
    }
    auto c = static_cast<uint8_t>(source[byte]);
    const auto width = c < 0x80 ? 1u : c < 0xe0 ? 2u : c < 0xf0 ? 3u : 4u;
    unit += width == 4 ? 2 : 1;
    byte += width;
    require(unit <= end, "path whitespace predicate split a surrogate pair");
  }
  if (begin == end) {
    byte_begin = byte;
    found_begin = true;
  }
  require(found_begin, "path whitespace predicate split a surrogate pair");
  return {NodeMatch::match, source.substr(byte_begin, byte - byte_begin)};
}
} // namespace nwd
