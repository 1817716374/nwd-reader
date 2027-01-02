#pragma once
#include "internal.hpp"
#include "utf8.hpp"
#include <nwd/attributes.hpp>
#include <nwd/search.hpp>

namespace nwd::detail {
// A resolved null label is distinct from both empty text and missing context.
struct SearchNameLabel {
  NodeMatch status = NodeMatch::match;
  std::optional<std::string_view> display;
};
inline SearchNameLabel search_label(std::optional<std::string_view> text,
                                    uint64_t limit) {
  if (text) {
    auto s = text->substr(0, text->find('\0'));
    if (s.size() > limit) {
      // Count UTF-16 units only when the byte bound cannot prove the limit.
      if (!search_utf16(s, limit))
        return {NodeMatch::unsupported_value, {}};
    } else if (!is_valid_utf8(s))
      return {NodeMatch::unsupported_value, {}};
    text = s;
  }
  return {NodeMatch::match, text};
}
inline SearchNameLabel search_name_label(SearchValueView v, uint64_t limit,
                                         const NodeSearchOptions *options) {
  const auto ref = v.value.reference;
  if (ref.object == none)
    return {};
  if (v.graphs.empty())
    return {NodeMatch::unsupported_value, {}};
  require(ref.graph < v.graphs.size(), "search name graph outside source");
  const auto &g = v.graphs[ref.graph];
  require(ref.object < g.objects.size(), "search name outside graph");
  const auto &o = g.objects[ref.object];
  if ((o.type != 52 && o.type != 82) || o.strings.size() != 2)
    return {NodeMatch::unsupported_value, {}};
  const auto n = metadata_name(g, ref.object);
  NodeNameView name{n.display, n.internal, {}};
  if (options && options->resources && n.internal) {
    if (auto label = options->resources->display(*n.internal)) {
      name.display = label;
      name.flags = 1;
    } else if (!options->resolve_name && options->resources->raw(*n.internal))
      return {NodeMatch::name_context, {}};
  }
  if (options && options->resolve_name) {
    auto resolved = options->resolve_name(name);
    if (!resolved)
      return {NodeMatch::name_context, {}};
    return search_label(resolved->display, limit);
  }
  return search_label(name.display, limit);
}
// Logical collation breaks folded ties with a case-sensitive pass. For
// equality this reduces to exact text, including leading zeroes in digit runs.
inline NodeMatch match_name_labels(SearchOperator op, const SearchNameLabel &a,
                                   const SearchNameLabel &b) {
  if (a.status != NodeMatch::match)
    return a.status;
  if (b.status != NodeMatch::match)
    return b.status;
  return (a.display == b.display) == (op == SearchOperator::equals)
             ? NodeMatch::match
             : NodeMatch::no_match;
}
} // namespace nwd::detail
