#pragma once
#include "internal.hpp"

namespace nwd::detail {
void read_cache_metadata(CacheMetadata &, Cursor &, uint32_t, const Options &);

// Compare decoded values, never arena indices from unrelated documents.
class CacheComparison {
  const ObjectGraph &left, &right;
  bool text(Id a, Id b) const {
    if (a == none || b == none)
      return a == b;
    return a < left.strings.size() && b < right.strings.size() &&
           left.strings[a] == right.strings[b];
  }
  bool value(const Value &a, const Value &b) const {
    if (a.tag != b.tag || a.integer != b.integer || a.number != b.number ||
        !text(a.string, b.string))
      return false;
    if (a.tag != 8)
      return true;
    const auto x = a.reference, y = b.reference;
    if (x.object == none || y.object == none)
      return x.object == y.object;
    if (x.graph || y.graph || x.object >= left.objects.size() ||
        y.object >= right.objects.size())
      return false;
    const auto &l = left.objects[x.object], &r = right.objects[y.object];
    // Only these types are completely described by two strings.
    return l.type == r.type && (l.type == 52 || l.type == 82) &&
           l.strings.size() == 2 && r.strings.size() == 2 &&
           text(l.strings[0], r.strings[0]) && text(l.strings[1], r.strings[1]);
  }
  bool option(const CacheOption &a, const CacheOption &b) const {
    return a.flags == b.flags && a.name == b.name && value(a.value, b.value) &&
           options(a.children, b.children);
  }
  bool options(const std::vector<CacheOption> &a,
               const std::vector<CacheOption> &b) const {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (!option(a[i], b[i]))
        return false;
    return true;
  }

public:
  CacheComparison(const ObjectGraph &a, const ObjectGraph &b)
      : left(a), right(b) {}
  bool matches(const NwfReference &ref, const CacheMetadata &cache) const {
    if (cache.flags || cache.saved_state || cache.source_sheet != ref.partition ||
        cache.source_filename != ref.original_path || !cache.source_size ||
        cache.source_timestamp <= 0 || cache.plugins.empty() ||
        cache.plugins.front().name != ref.plugin ||
        cache.plugins.size() != ref.cache_plugins.size() ||
        !options(ref.cache_options, cache.options))
      return false;
    for (size_t i = 0; i < cache.plugins.size(); ++i) {
      const auto &a = ref.cache_plugins[i], &b = cache.plugins[i];
      if (a.name != b.name || a.version != b.version ||
          a.has_options != b.has_options || !option(a.options, b.options))
        return false;
    }
    // The NWF additionally records the primary input among its XRefs.
    // All other dependencies, including missing ones, must agree in order.
    bool primary = false;
    size_t i = 0;
    for (const auto &a : ref.cached_files) {
      if (a.path == ref.original_path) {
        if (primary || a.size != cache.source_size ||
            a.timestamp != uint64_t(cache.source_timestamp))
          return false;
        primary = true;
        continue;
      }
      if (i == cache.references.size())
        return false;
      const auto &b = cache.references[i++];
      if (a.name != b.name || a.path != b.path ||
          a.name_is_null != b.name_is_null || a.path_is_null != b.path_is_null ||
          a.size != b.size || a.timestamp != b.timestamp)
        return false;
    }
    return primary && i == cache.references.size();
  }
};
} // namespace nwd::detail
