#pragma once
#include "internal.hpp"

namespace nwd::detail {
inline std::optional<uint32_t> fragment_key(const Model &m, Id id) {
  if (id >= m.instances.size())
    return {};
  const auto ref = m.instances[id].geometry_reference;
  if (ref >= m.geometry_references.size())
    return {};
  const auto &r = m.geometry_references[ref];
  if (m.fragment_version >= 5)
    return !r.checksum && m.fragment_version < 79 ? 1u : r.checksum;
  if (!m.inline_projection ||
      r.geometry >= m.inline_projection->runtime_checksums.size())
    return {};
  return m.inline_projection->runtime_checksums[r.geometry];
}

inline Id first_fragment(const Model &m, std::span<const Id> ids) {
  if (ids.empty())
    return none;
  if (!m.inline_projection || m.fragment_version >= 28)
    return ids.front();
  if (m.fragment_version >= 5 || ids.size() == 1)
    return ids.back();
  const auto path = m.instances.at(ids.front()).path;
  const auto &first = m.inline_projection->first_instances;
  return path < first.size() ? first[path] : none;
}

// A new inline fragment enters with a zero key before it receives geometry.
// It moves past positive predecessors and stops at the latest zero. Thus
// zeros keep definition order, followed by positives in reverse order.
inline void index_early_fragments(const Model &m, InlineModelProjection &p) {
  p.first_instances.assign(m.paths.size(), none);
  // An unknown blocks later definitions, but is harmless if it is last.
  // Reserve a temporary state distinct from an unseen path.
  constexpr Id uncertain = none - 1;
  require(m.instances.size() <= uncertain, "inline fragment index limit");
  for (Id i = 0; i < m.instances.size(); ++i) {
    auto &first = p.first_instances.at(m.instances[i].path);
    if (first == uncertain)
      continue;
    if (first != none) {
      const auto ref = m.instances[first].geometry_reference;
      const auto geometry = m.geometry_references.at(ref).geometry;
      const auto &key = p.runtime_checksums.at(geometry);
      if (key) {
        if (!*key)
          continue;
      } else if (geometry >= p.display_checksums.size() ||
                 !std::all_of(p.display_checksums[geometry].begin(),
                              p.display_checksums[geometry].end(),
                              [](auto k) { return k && *k; })) {
        first = uncertain;
        continue;
      }
    }
    first = i;
  }
  std::replace(p.first_instances.begin(), p.first_instances.end(), uncertain,
               none);
}

// A display choice applies to the whole path. Unknown encodings are
// different from a known zero and cannot be used as wildcard values.
inline std::optional<uint32_t> early_key(const Model &m, Id id, unsigned mode) {
  if (const auto key = fragment_key(m, id))
    return key;
  if (!m.inline_projection || id >= m.instances.size())
    return {};
  const auto ref = m.instances[id].geometry_reference;
  if (ref >= m.geometry_references.size())
    return {};
  const auto geometry = m.geometry_references[ref].geometry;
  const auto &variants = m.inline_projection->display_checksums;
  if (geometry >= variants.size())
    return {};
  return variants[geometry][mode];
}

// The first key is zero if any fragment has a zero key. Otherwise it is
// the last key in definition order. Index each distinct possibility once.
template <typename F>
void each_first_key(const Model &m, std::span<const Id> ids, F visit) {
  if (ids.empty())
    return;
  const auto first = first_fragment(m, ids);
  if (first != none) {
    if (const auto key = fragment_key(m, first)) {
      visit(*key);
      return;
    }
  }
  if (m.fragment_version >= 5 || !m.inline_projection ||
      m.inline_projection->display_checksums.empty())
    return;
  std::array<uint32_t, 4> seen{};
  size_t count = 0;
  for (unsigned mode = 0; mode < 4; ++mode) {
    std::optional<uint32_t> key;
    if (first != none)
      key = early_key(m, first, mode);
    else
      for (Id id : ids) {
        key = early_key(m, id, mode);
        if (!key || !*key)
          break;
      }
    if (key && std::find(seen.begin(), seen.begin() + count, *key) ==
                   seen.begin() + count) {
      seen[count++] = *key;
      visit(*key);
    }
  }
}

inline bool early_sequence(const Model &m, std::span<const Id> ids,
                           std::span<const uint32_t> expected) {
  if (ids.size() != expected.size())
    return false;
  const unsigned modes =
      m.inline_projection && !m.inline_projection->display_checksums.empty()
          ? 4
          : 1;
  for (unsigned mode = 0; mode < modes; ++mode) {
    size_t front = 0, back = ids.size();
    for (Id id : ids) {
      const auto key = early_key(m, id, mode);
      if (!key || expected[*key ? back - 1 : front] != *key)
        break;
      if (*key)
        --back;
      else
        ++front;
    }
    if (front == back)
      return true;
  }
  return false;
}
} // namespace nwd::detail
