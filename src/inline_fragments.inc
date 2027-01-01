#include <nwd/inline_fragments.hpp>
#include "inline_instances.hpp"

namespace nwd {
namespace detail {
size_t validate_inline_instances(const Model &m) {
  require(m.inline_partition && m.inline_projection &&
              m.fragment_version < 28 && m.hierarchy_graph == 0 &&
              !m.graphs.empty(),
          "expected inline model");
  auto &graph = m.graphs.front();
  auto &index = *m.inline_partition;
  auto &projection = *m.inline_projection;
  auto &bindings = index.shape_bindings;
  require(
      bindings.size() < none &&
          bindings.size() == projection.instances.size() &&
          bindings.size() ==
              (graph.geometry_arena ? graph.geometry_arena->shapes.size() : 0),
      "inline shape count");
  Id bound = 0;
  for (size_t i = 0; i < bindings.size(); ++i) {
    auto &b = bindings[i];
    auto &p = projection.instances[i];
    auto &shape = graph.geometry_arena->shapes[i];
    require(b.owner == p.owner && shape.owner == b.owner &&
                b.owner < graph.objects.size() &&
                graph.objects[b.owner].type == 13 &&
                (!i || bindings[i - 1].owner < b.owner),
            "inline shape owner");
    if (b.status != InlineShapePathStatus::resolved) {
      require(b.path == none && p.value == none,
              "unbound inline shape instance");
      continue;
    }
    require(b.path_binding < index.path_bindings.size() &&
                b.path < m.paths.size() && bound < m.instances.size() &&
                p.value == bound && m.instances[bound].path == b.path,
            "inline shape instance");
    auto &path = index.path_bindings[b.path_binding];
    require(path.owner == shape.path_object && path.count &&
                uint64_t(path.offset) + path.count <=
                    index.path_candidates.size() &&
                index.path_candidates[path.offset] == b.path,
            "inline shape path");
    ++bound;
  }
  require(bound == m.instances.size(), "inline instance count");
  return bindings.size() - bound;
}
} // namespace detail

namespace {
const Model &checked_inline_model(const Model &m, uint64_t limit) {
  detail::require(m.inline_projection && m.inline_partition &&
                      !m.graphs.empty(),
                  "missing inline projection");
  auto &p = *m.inline_projection;
  auto consume = [&](size_t n) {
    detail::require(n <= limit && n < none, "inline fragment record limit");
    limit -= n;
  };
  consume(m.paths.size());
  consume(p.instances.size());
  consume(m.graphs[0].legacy_partitions.size());
  const auto available = limit;
  for (auto &r : m.graphs[0].legacy_partitions)
    consume(r.shapes.size());
  detail::require(p.fragment_slots.size() <= available - limit,
                  "inline fragment slot count");
  detail::validate_inline_instances(m);
  return m;
}
} // namespace
InlineFragmentIndex::InlineFragmentIndex(const Model &m, uint64_t max_records)
    : model_(&checked_inline_model(m, max_records)), paths_(m) {
  auto &p = *m.inline_projection;
  auto &parts = m.graphs[0].legacy_partitions;
  detail::require(p.fragment_offsets.size() == parts.size() + 1 &&
                      p.fragment_offsets.front() == 0 &&
                      p.fragment_offsets.back() == p.fragment_slots.size(),
                  "inline fragment offsets");
  by_instance_.resize(m.instances.size());
  offsets_.resize(p.instances.size() + 1);
  // One reverse lookup per definition. Count and fill by shape, preserving
  // partition and original slot order within each range.
  for (Id i = 0; i < p.instances.size(); ++i) {
    auto instance = p.instances[i].value;
    if (instance != none)
      by_instance_[instance] = i;
  }
  Id slot = 0;
  std::vector<Id> owners;
  detail::require(p.fragment_slots.size() < none, "inline fragment slot limit");
  owners.reserve(p.fragment_slots.size());
  for (size_t i = 0; i < parts.size(); ++i) {
    auto &part = parts[i];
    detail::require(part.owner < m.graphs[0].objects.size() &&
                        m.graphs[0].objects[part.owner].type == 32 &&
                        (part.shapes_present || part.shapes.empty()),
                    "inline slot partition");
    for (Id s = 0; s < part.shapes.size(); ++s) {
      auto ref = part.shapes[s];
      if (ref.object == none)
        continue;
      detail::require(ref.graph == 0 && slot < p.fragment_slots.size(),
                      "inline slot owner");
      auto &q = p.fragment_slots[slot++];
      // Bound slots already carry the dense instance ID. Binary lookup is
      // needed only for unbound definitions.
      auto id = q.instance == none ? find_shape(ref.object) : shape(q.instance);
      detail::require(id != none && p.instances[id].owner == ref.object &&
                          q.source_slot == s &&
                          q.instance == p.instances[id].value,
                      "inline slot identity");
      ++offsets_[id + 1];
      owners.push_back(id);
    }
    detail::require(slot == p.fragment_offsets[i + 1],
                    "inline partition slot count");
  }
  for (size_t i = 1; i < offsets_.size(); ++i)
    offsets_[i] += offsets_[i - 1];
  slots_.resize(slot);
  // Fill backwards with exclusive ends, then shift starts back into place.
  for (size_t i = parts.size(); i > 0; --i)
    for (Id j = p.fragment_offsets[i]; j > p.fragment_offsets[i - 1]; --j) {
      auto index = j - 1;
      slots_[--offsets_[owners[index] + 1]] = {
          parts[i - 1].owner, index, p.fragment_slots[index].source_slot};
    }
  for (size_t i = 1; i < offsets_.size(); ++i)
    offsets_[i - 1] = offsets_[i];
  offsets_.back() = slot;
}
Id InlineFragmentIndex::shape(Id instance) const {
  detail::require(instance < by_instance_.size(), "inline instance ID");
  return by_instance_[instance];
}
Id InlineFragmentIndex::find_shape(Id object) const noexcept {
  auto &items = model_->inline_projection->instances;
  auto it = std::lower_bound(items.begin(), items.end(), object,
                             [](const auto &x, Id v) { return x.owner < v; });
  return it != items.end() && it->owner == object
             ? static_cast<Id>(it - items.begin())
             : none;
}
std::span<const InlineShapeSlot> InlineFragmentIndex::slots(Id shape) const & {
  detail::require(shape < offsets_.size() - 1, "inline shape ID");
  return std::span(slots_).subspan(offsets_[shape],
                                   offsets_[shape + 1] - offsets_[shape]);
}
InlineFragmentOrder
InlineFragmentIndex::order(Id path,
                           std::optional<InlineDisplayOptions> display) const {
  auto &m = *model_;
  auto &p = *m.inline_projection;
  auto ids = paths_.instances(path);
  InlineFragmentOrder out;
  if (m.fragment_version >= 5 || ids.size() < 2) {
    out.instances.assign(ids.rbegin(), ids.rend());
    out.first = ids.empty() ? none : ids.back();
    out.complete = true;
    return out;
  }
  if (display && p.selected_display &&
      display->index() != p.selected_display->index())
    return out;
  // The last shape enters with key zero. Its own key never influences its
  // position. Earlier keys affect placement only through zero vs nonzero.
  const unsigned modes = display || p.display_checksums.empty() ? 1 : 4;
  Id first = none;
  for (unsigned mode = 0; mode < modes; ++mode) {
    Id candidate = none;
    size_t front = 0, back = ids.size();
    bool complete = true;
    if (!mode)
      out.instances.resize(ids.size());
    for (Id id : ids) {
      auto key =
          id == ids.back()
              ? std::optional<uint32_t>(0)
              : detail::early_key(m, id, display ? display->index() : mode);
      if (!key) {
        complete = false;
        break;
      }
      if (!*key && candidate == none)
        candidate = id;
      auto at = *key ? --back : front++;
      if (!mode)
        out.instances[at] = id;
      else if (!out.instances.empty() && out.instances[at] != id)
        complete = false;
    }
    if (!mode)
      first = candidate;
    else if (first != candidate)
      first = none;
    if (!complete)
      out.instances.clear();
  }
  out.complete = !out.instances.empty();
  out.first = first;
  return out;
}
} // namespace nwd
