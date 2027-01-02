#include "internal.hpp"
#include <tuple>

namespace nwd {
namespace {
using detail::require;
struct LocationTable {
  std::vector<uint64_t> keys;
  std::vector<AnnotationLocation> locations;
  void add(uint64_t key, AnnotationLocation location) {
    if (!key)
      return;
    keys.push_back(key);
    locations.push_back(location);
  }
  void sort() {
    if (std::is_sorted(keys.begin(), keys.end()))
      return;
    std::vector<size_t> order;
    order.reserve(keys.size());
    for (size_t i = 0; i < keys.size(); ++i)
      order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      return std::tie(keys[a], a) < std::tie(keys[b], b);
    });
    LocationTable sorted;
    sorted.keys.reserve(order.size());
    sorted.locations.reserve(order.size());
    for (auto i : order)
      sorted.add(keys[i], locations[i]);
    *this = std::move(sorted);
  }
  std::span<const AnnotationLocation> find(uint64_t key) const {
    const auto [first, last] = std::equal_range(keys.begin(), keys.end(), key);
    return std::span(locations).subspan(first - keys.begin(), last - first);
  }
};
} // namespace

struct SavedAnnotationIndex::Impl {
  LocationTable comments, links, tags;
  Impl(const ProductData &products, uint64_t budget) {
    require(products.blocks.size() < none, "annotation block limit");
    auto consume = [&](size_t n) {
      require(n < none && n <= budget, "annotation record limit");
      budget -= n;
    };
    for (Id b = 0; b < products.blocks.size(); ++b) {
      const auto &block = products.blocks[b];
      auto saved = std::get_if<SavedItems>(&block.value);
      if (!saved || block.status != ProductStatus::decoded)
        continue;
      require(saved->items.size() < none, "annotation item limit");
      for (Id i = 0; i < saved->items.size(); ++i) {
        const auto &item = saved->items[i];
        auto collect = [&](const auto &list, AnnotationKind kind) {
          consume(list.size());
          if (products.version >= 47)
            for (Id j = 0; j < list.size(); ++j)
              comments.add(list[j].id, {b, {i, j}, kind});
        };
        collect(item.comments, AnnotationKind::comment);
        if (auto task = std::get_if<TimeLinerTask>(&item.timeliner))
          collect(task->task_comments, AnnotationKind::task_comment);
        consume(item.redlines.size());
        for (Id j = 0; j < item.redlines.size(); ++j) {
          const auto &line = item.redlines[j];
          if (line.type != RedlineType::tag)
            continue;
          AnnotationLocation location{b, {i, j}, AnnotationKind::tag};
          links.add(*line.comment_id(), location);
          tags.add(*line.tag_id(products.version), location);
        }
      }
    }
    comments.sort();
    links.sort();
    tags.sort();
  }
};

SavedAnnotationIndex::SavedAnnotationIndex(const ProductData &products,
                                           uint64_t limit)
    : impl_(std::make_shared<Impl>(products, limit)) {}
std::span<const AnnotationLocation>
SavedAnnotationIndex::comments(uint64_t id) const {
  return impl_->comments.find(id);
}
std::span<const AnnotationLocation>
SavedAnnotationIndex::tags_for_comment(uint64_t id) const {
  return impl_->links.find(id);
}
std::span<const AnnotationLocation>
SavedAnnotationIndex::tags(uint64_t id) const {
  return impl_->tags.find(id);
}
std::span<const AnnotationLocation>
SavedAnnotationIndex::local_comments(Id block, Id item, uint64_t id) const {
  auto range = comments(id);
  auto key = [](const AnnotationLocation &a) {
    return std::tuple{a.block, a.source.item, a.kind};
  };
  const auto target = std::tuple{block, item, AnnotationKind::comment};
  auto first = std::lower_bound(range.begin(), range.end(), target,
                                [&](const auto &a, auto b) { return key(a) < b; });
  auto last = std::upper_bound(first, range.end(), target,
                               [&](auto a, const auto &b) { return a < key(b); });
  return range.subspan(first - range.begin(), last - first);
}

namespace {
template <class T> void mix(size_t &h, const T &v) {
  h ^= std::hash<T>{}(v) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
}
struct CommentKey {
  const SavedComment *p;
  std::string_view author_key() const {
    return has_account() ? *p->author_id : p->author;
  }
  bool has_account() const {
    return p->author_id && !p->author_id->empty() && p->author_id->front();
  }
  bool operator==(const CommentKey &b) const {
    return p->id == b.p->id && p->timestamp == b.p->timestamp &&
           p->status == b.p->status && has_account() == b.has_account() &&
           author_key() == b.author_key() &&
           p->text == b.p->text;
  }
  size_t hash() const {
    size_t h = 0;
    mix(h, p->id);
    mix(h, p->timestamp);
    mix(h, p->status);
    mix(h, has_account());
    mix(h, author_key());
    mix(h, p->text);
    return h;
  }
};
struct RedlineKey {
  const Redline *p;
  uint32_t version;
  bool operator==(const RedlineKey &b) const {
    if (p == b.p)
      return true;
    const auto &a = *p, &r = *b.p;
    if (a.type != r.type || a.width != r.width || a.color != r.color ||
        a.style.value_or(0xffff) != r.style.value_or(0xffff) ||
        a.points != r.points)
      return false;
    if (a.type == RedlineType::text)
      return a.text == r.text;
    if (a.type != RedlineType::tag)
      return true;
    // The tag reader discards the reserved word. Tag equality checks box
    // validity, but not the six coordinates. Keep all raw fields in the item.
    return a.comment_id() == r.comment_id() &&
           a.tag_id(version) == r.tag_id(version) &&
           a.tag_position_flag == r.tag_position_flag &&
           (!a.tag_position_flag || a.tag_position == r.tag_position) &&
           a.tag_bounds_flag == r.tag_bounds_flag;
  }
  size_t hash() const {
    size_t h = 0;
    mix(h, static_cast<uint32_t>(p->type));
    mix(h, p->width);
    mix(h, p->style.value_or(0xffff));
    for (double x : p->color)
      mix(h, x);
    for (const auto &point : p->points)
      for (double x : point)
        mix(h, x);
    if (p->type == RedlineType::text)
      mix(h, p->text);
    if (p->type == RedlineType::tag) {
      mix(h, *p->comment_id());
      mix(h, *p->tag_id(version));
      mix(h, p->tag_position_flag);
      if (p->tag_position_flag)
        for (double x : p->tag_position)
          mix(h, x);
      mix(h, p->tag_bounds_flag);
    }
    return h;
  }
};
struct KeyHash {
  template <class T> size_t operator()(const T &key) const { return key.hash(); }
};
} // namespace

void detail::clash_annotations(const SavedItems &saved, uint32_t version,
                               ClashAnalysis &analysis, uint64_t budget) {
  struct Chain {
    Id first = none, last = none;
  };
  std::vector<Chain> chains;
  auto &rows = analysis.results;
  for (auto &row : rows) {
    if (row.status == ClashPairStatus::representative) {
      row.annotations = static_cast<Id>(chains.size());
      chains.emplace_back();
      analysis.annotations.emplace_back().representative = row.item;
    }
  }
  if (chains.empty())
    return;
  std::vector<Id> links(rows.size(), none);
  // Pair rows are in saved-item order. Each duplicate was the destination
  // during the reverse fold, so the final source order ends with the winner.
  auto append = [&](Id pos) {
    auto &row = rows[pos];
    auto &chain = chains[row.annotations];
    if (chain.first == none)
      chain.first = pos;
    else
      links[chain.last] = pos;
    chain.last = pos;
  };
  for (Id i = 0; i < rows.size(); ++i) {
    auto &row = rows[i];
    if (row.status != ClashPairStatus::duplicate)
      continue;
    const Id winner = row.annotations;
    require(winner < rows.size() && rows[winner].annotations < chains.size(),
            "invalid clash annotation representative");
    row.annotations = rows[winner].annotations;
    append(i);
  }
  for (Id i = 0; i < rows.size(); ++i)
    if (rows[i].status == ClashPairStatus::representative)
      append(i);

  auto consume = [&](size_t n) {
    require(n < none && n <= budget, "clash annotation limit");
    budget -= n;
  };
  for (Id i = 0; i < chains.size(); ++i) {
    auto &out = analysis.annotations[i];
    std::unordered_map<CommentKey, Id, KeyHash> comments;
    std::unordered_map<RedlineKey, Id, KeyHash> lines;
    for (Id pos = chains[i].first; pos != none; pos = links[pos]) {
      const auto &row = rows[pos];
      const auto &item = saved.items[row.item];
      consume(item.comments.size());
      consume(item.redlines.size());
      // Compare only to earlier lists. Identical records in the first
      // contributing list survive with their own indices.
      for (Id j = 0; j < item.comments.size(); ++j) {
        auto key = CommentKey{&item.comments[j]};
        if (comments.try_emplace(key, row.item).first->second == row.item)
          out.comments.push_back({row.item, j});
      }
      for (Id j = 0; j < item.redlines.size(); ++j) {
        auto key = RedlineKey{&item.redlines[j], version};
        if (lines.try_emplace(key, row.item).first->second == row.item)
          out.redlines.push_back({row.item, j});
      }
      // The running status stays resolved iff the original winner was
      // resolved. All other running statuses are in the range 0..3.
      if (row.status == ClashPairStatus::duplicate) {
        const auto status =
            std::get<ClashResult>(item.clash).normalized_status(version);
        if ((status == 4) != (row.merged_status == 4)) {
          consume(1);
          (status == 4 ? out.reopened : out.auto_resolved).push_back(row.item);
        }
      }
    }
  }
}
} // namespace nwd
