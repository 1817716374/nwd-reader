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
    return a.flags == b.flags && a.name_is_null == b.name_is_null &&
           a.name == b.name && value(a.value, b.value) &&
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
  NwcCacheComparison compare(const NwfReference &ref,
                             const CacheMetadata &cache) const {
    using Status = NwcCacheStatus;
    NwcCacheComparison result;
    auto fail = [&](Status status) {
      result.status = status;
      return result;
    };
    const bool legacy = ref.cache_format == NwfCacheFormat::nw5_validation;
    if (legacy) {
      if (cache.version != 5 || !cache.legacy || cache.legacy->prefix_word ||
          cache.legacy->trailing_words[0] || cache.legacy->trailing_words[1] ||
          !ref.collapse_type)
        return result;
    } else if (ref.cache_format != NwfCacheFormat::plugin_options ||
               cache.version != 7 || cache.legacy)
      return result;
    if (cache.source_filename.empty() || cache.source_filename_is_null ||
        ref.original_path_is_null || cache.source_filename != ref.original_path)
      return fail(Status::source_path);
    if (cache.source_sheet != ref.partition)
      return fail(Status::source_sheet);
    if (cache.flags || cache.saved_state || !cache.source_size ||
        cache.source_timestamp <= 0)
      return fail(Status::source_metadata);
    if (ref.plugin.empty() || ref.plugin_is_null)
      return fail(Status::plugin);
    if (legacy) {
      const auto &v = *cache.legacy;
      if (v.plugin_is_null || ref.cache_validation_plugin_is_null ||
          v.plugin != ref.plugin || v.plugin != ref.cache_validation_plugin)
        return fail(Status::plugin);
      if (v.plugin_version < 0 ||
          v.plugin_version != ref.cache_validation_version)
        return fail(Status::plugin_version);
      if (v.collapse_type != *ref.collapse_type)
        return fail(Status::collapse_type);
      if (v.option_count < 0 || v.option_count != ref.legacy_option_value_count ||
          size_t(v.option_count) != v.option_values.size() ||
          v.option_values.size() != ref.legacy_option_values.size())
        return fail(Status::option_count);
      for (size_t i = 0; i < v.option_values.size(); ++i)
        if (!value(ref.legacy_option_values[i], v.option_values[i])) {
          result.option = static_cast<Id>(i);
          return fail(Status::option_value);
        }
    } else {
      if (cache.plugins.empty() || cache.plugins.front().name != ref.plugin ||
          cache.plugins.size() != ref.cache_plugins.size())
        return fail(Status::plugin);
      for (size_t i = 0; i < cache.plugins.size(); ++i) {
        result.plugin = static_cast<Id>(i);
        const auto &a = ref.cache_plugins[i], &b = cache.plugins[i];
        if (a.name != b.name || a.name_is_null != b.name_is_null)
          return fail(Status::plugin);
        if (a.version != b.version)
          return fail(Status::plugin_version);
        if (a.has_options != b.has_options || !option(a.options, b.options))
          return fail(Status::option_value);
      }
      result.plugin = none;
      if (ref.cache_options.size() != cache.options.size())
        return fail(Status::option_count);
      for (size_t i = 0; i < cache.options.size(); ++i)
        if (!option(ref.cache_options[i], cache.options[i])) {
          result.option = static_cast<Id>(i);
          return fail(Status::option_value);
        }
    }
    // Only the NWF includes the primary source among the XRefs.
    size_t i = 0;
    for (size_t j = 0; j < ref.cached_files.size(); ++j) {
      const auto &a = ref.cached_files[j];
      result.reference = static_cast<Id>(j);
      if (!a.path_is_null && a.path == ref.original_path) {
        if (result.primary != none)
          return fail(Status::duplicate_primary);
        result.primary = result.reference;
        if (a.size != cache.source_size ||
            a.timestamp != uint64_t(cache.source_timestamp))
          return fail(Status::primary_metadata);
        continue;
      }
      if (i == cache.references.size())
        return fail(Status::dependency);
      const auto &b = cache.references[i];
      if (a.name != b.name || a.path != b.path ||
          a.name_is_null != b.name_is_null || a.path_is_null != b.path_is_null ||
          a.size != b.size || a.timestamp != b.timestamp) {
        result.dependency = static_cast<Id>(i);
        return fail(Status::dependency);
      }
      ++i;
    }
    result.reference = none;
    if (result.primary == none)
      return fail(Status::missing_primary);
    if (i != cache.references.size()) {
      result.dependency = static_cast<Id>(i);
      return fail(Status::dependency);
    }
    result.status = Status::matched;
    return result;
  }
  bool matches(const NwfReference &ref, const CacheMetadata &cache) const {
    return compare(ref, cache).matched();
  }
};
} // namespace nwd::detail
