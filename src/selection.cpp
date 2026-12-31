#include "saved_binding.hpp"
#include <nwd/selection.hpp>
#include <map>
#include <tuple>
namespace nwd {
namespace {
std::string_view namespace_of(std::string_view chunk) {
  auto split = chunk.rfind('\\');
  return split == chunk.npos ? std::string_view{} : chunk.substr(0, split);
}
std::string locator_part(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '?' && i + 1 < text.size()) {
      const char next = text[i + 1];
      if (next >= '1' && next <= '3') {
        out.push_back(next == '1' ? '/' : next == '2' ? ';' : '?');
        ++i;
        continue;
      }
    }
    out.push_back(text[i]);
  }
  return out;
}
} // namespace
SelectionLocator parse_selection_locator(std::string_view text,
                                         uint64_t max_parts) {
  detail::require(text.find('\0') == text.npos,
                  "selection locator contains NUL");
  SelectionLocator out;
  if (text.empty())
    return out;
  if (text == "/") {
    out.select_all = true;
    return out;
  }
  size_t begin = 0;
  for (;;) {
    auto end = text.find(';', begin);
    if (end == text.npos)
      end = text.size();
    auto segment = text.substr(begin, end - begin);
    detail::require(max_parts > 0, "selection locator part limit");
    --max_parts;
    auto &path = out.paths.emplace_back();
    auto slash = segment.find('/');
    path.root = locator_part(segment.substr(0, slash));
    while (slash != segment.npos) {
      auto next = segment.find('/', slash + 1);
      detail::require(max_parts > 0, "selection locator part limit");
      --max_parts;
      path.parts.push_back(locator_part(segment.substr(
          slash + 1, next == segment.npos ? next : next - slash - 1)));
      slash = next;
    }
    if (end == text.size())
      break;
    begin = end + 1;
  }
  return out;
}
struct SelectionSetIndex::Impl {
  struct Tree {
    Id block = none;
    bool ambiguous = false, available = false;
    std::map<std::pair<Id, std::string>, Id> children;
  };
  std::map<std::string, Tree, std::less<>> trees;
};
SelectionSetIndex::SelectionSetIndex(const ProductData &products,
                                     uint64_t max_items) {
  detail::require(products.chunks.size() == products.blocks.size(),
                  "selection index chunk table mismatch");
  auto index = std::make_shared<Impl>();
  for (size_t block = 0; block < products.blocks.size(); ++block) {
    auto chunk = std::string_view(products.chunks[block].name);
    auto split = chunk.rfind('\\');
    auto kind = split == chunk.npos ? chunk : chunk.substr(split + 1);
    if (kind != "LcOpSelectionSetsElement")
      continue;
    detail::require(block < none, "selection index block ID limit");
    auto [it, inserted] =
        index->trees.try_emplace(std::string(namespace_of(chunk)));
    auto &tree = it->second;
    if (!inserted) {
      tree.ambiguous = true;
      continue;
    }
    tree.block = static_cast<Id>(block);
    const auto &b = products.blocks[block];
    const auto *saved = std::get_if<SavedItems>(&b.value);
    if (b.status != ProductStatus::decoded || !saved)
      continue;
    detail::require(saved->items.size() <= max_items &&
                        saved->items.size() < none,
                    "selection index item limit");
    max_items -= saved->items.size();
    for (Id id = 0; id < saved->items.size(); ++id) {
      const auto &item = saved->items[id];
      detail::require(item.parent == none || item.parent < id,
                      "selection index parent order");
      auto [child, unique] =
          tree.children.emplace(std::pair{item.parent, item.name}, id);
      if (!unique)
        child->second = none;
    }
    tree.available = true;
  }
  impl_ = std::move(index);
}
SelectionLocatorResult
SelectionSetIndex::resolve(std::string_view owner_chunk,
                           const SelectionLocator &locator) const {
  detail::require(!locator.select_all || locator.paths.empty(),
                  "select-all locator also has paths");
  SelectionLocatorResult out;
  out.select_all = locator.select_all;
  auto tree_it = impl_->trees.find(namespace_of(owner_chunk));
  for (const auto &path : locator.paths) {
    auto &target = out.targets.emplace_back();
    if (path.root != "lcop_selection_set_tree") {
      target.status = SelectionTargetStatus::unsupported_root;
      continue;
    }
    if (tree_it == impl_->trees.end())
      continue;
    const auto &tree = tree_it->second;
    if (tree.ambiguous) {
      target.status = SelectionTargetStatus::ambiguous;
      continue;
    }
    target.block = tree.block;
    if (!tree.available) {
      target.status = SelectionTargetStatus::unavailable;
      continue;
    }
    target.status = SelectionTargetStatus::tree_root;
    Id parent = none;
    for (const auto &part : path.parts) {
      auto it = tree.children.find({parent, part});
      if (it == tree.children.end()) {
        target.status = SelectionTargetStatus::missing;
        break;
      }
      if (it->second == none) {
        target.status = SelectionTargetStatus::ambiguous;
        break;
      }
      parent = it->second;
      target.status = SelectionTargetStatus::resolved;
    }
    if (target.status == SelectionTargetStatus::resolved)
      target.item = parent;
  }
  return out;
}
namespace {
using Issue = SelectionIssueKind;
using Status = SelectionMemberStatus;
using Kind = SelectionMemberKind;
using detail::require;

struct MembershipReader {
  detail::SavedPathContext context;
  const ProductData &data;
  SelectionMemberLimits limits;
  // Exclusive ends, built once for each referenced preorder tree.
  std::map<Id, std::vector<Id>> ends;

  MembershipReader(detail::SavedPathContext c, SelectionMemberLimits l)
      : context(c), data(context.products()), limits(l) {
    require(data.blocks.size() == data.chunks.size(), "selection block table");
  }
  void work(size_t n = 1) {
    require(n <= limits.max_work, "selection membership work limit");
    limits.max_work -= n;
  }
  void record(size_t size) {
    require(limits.max_records && size < none - 1, "selection membership record limit");
    --limits.max_records;
  }
  void issue(SelectionMembership &out, Issue kind, SavedItemLocation source,
             Id target = none, Id member = none,
             SelectionTargetStatus status = SelectionTargetStatus::missing) {
    record(out.issues.size());
    out.issues.push_back({kind, source, target, member, status});
  }
  void append(SelectionMembership &out, const SavedItems &saved,
              SavedItemLocation source, Id target, Kind kind, Id slot, Id link) {
    work();
    record(out.members.size());
    auto &m = out.members.emplace_back();
    m.source = source;
    m.target = target;
    m.kind = kind;
    m.slot = slot;
    m.link = link;
    auto missing = [&] {
      issue(out, Issue::unbound_path, source, target,
            static_cast<Id>(out.members.size() - 1));
    };
    if (kind != Kind::path) {
      const auto *map = saved.legacy_selection_map.get();
      if (link > uint32_t(INT32_MAX) || (map && !link && !map->kind)) {
        m.status = Status::empty;
        return;
      }
      if (!map)
        return missing();
      if (!saved.implicit_node_map) {
        if (link >= saved.legacy_selection_targets.size() ||
            saved.legacy_selection_targets[link] == none)
          return missing();
        link = saved.legacy_selection_targets[link];
      }
    }
    auto b = context.bind(source.block, saved, link);
    if (b.status == ProductBindingStatus::unresolved)
      return missing();
    if (b.status == ProductBindingStatus::empty) {
      m.status = Status::empty;
      return;
    }
    m.node = b.node;
    if (b.project_root) {
      m.status = Status::project_root;
      return;
    }
    const auto &model = context.target(m.node)->models[b.model];
    m.model = b.model;
    m.path = b.path;
    m.object = path_reference(model, m.path);
    resolve_object(model, m.object);
    m.status = Status::resolved;
  }
  void paths(SelectionMembership &out, const SavedItems &saved,
             SavedItemLocation source, Id target, const SavedSelection &v) {
    const auto &legacy = saved.items[source.item].legacy_selection;
    if (v.kind == 1 || v.kind == 2) {
      // A find specification may itself have path links. They identify
      // search scope only. A zero-condition search can return a cache.
      auto reason = v.kind == 2 ? Issue::zones :
                    v.conditions.empty() ? Issue::cache : Issue::search;
      return issue(out, reason, source, target);
    }
    if (v.kind != 0)
      return issue(out, Issue::unsupported_item, source, target);
    if (legacy) {
      auto add = [&](Kind kind, const auto &rows) {
        require(rows.size() < none, "selection legacy slot limit");
        for (Id i = 0; i < rows.size(); ++i)
          append(out, saved, source, target, kind, i, rows[i].binding_id());
      };
      add(Kind::nw3_path, legacy->paths);
      add(Kind::nw3_node, legacy->node_paths);
    } else {
      require(v.path_links.size() < none, "selection path slot limit");
      for (Id i = 0; i < v.path_links.size(); ++i)
        append(out, saved, source, target, Kind::path, i, v.path_links[i]);
    }
  }
  const std::vector<Id> &subtrees(Id block, const SavedItems &saved) {
    auto [it, fresh] = ends.try_emplace(block);
    auto &end = it->second;
    if (!fresh)
      return end;
    const auto &items = saved.items;
    work(items.size());
    end.resize(items.size());
    // Walk back through the current branch. Each item closes once.
    Id open = none;
    auto close = [&](Id parent, Id at) {
      while (open != parent) {
        require(open != none, "selection tree preorder");
        end[open] = at;
        open = items[open].parent;
      }
    };
    for (Id i = 0; i < items.size(); ++i) {
      close(items[i].parent, i);
      open = i;
    }
    close(none, static_cast<Id>(items.size()));
    return end;
  }
  void expand(SelectionMembership &out, Id block, Id item, Id target) {
    require(block < data.blocks.size(), "selection block ID");
    std::string_view name = data.chunks[block].name;
    require(name.substr(name.rfind('\\') + 1) == "LcOpSelectionSetsElement",
            "expected selection sets");
    const auto &b = data.blocks[block];
    auto *saved = std::get_if<SavedItems>(&b.value);
    if (!saved || b.status != ProductStatus::decoded)
      return issue(out, Issue::unavailable, {block, item}, target);
    const auto &items = saved->items;
    require(items.size() < none && (item == none || item < items.size()),
            "selection item ID");
    const auto &end = subtrees(block, *saved);
    const Id limit = item == none ? static_cast<Id>(items.size()) : end[item];
    for (Id i = item == none ? 0 : item; i < limit;) {
      work();
      const auto &v = items[i];
      if (!v.complete || !saved->in_loaded_list(v))
        issue(out, Issue::unavailable, {block, i}, target);
      else if (v.type == 4) {
        ++i;
        continue;
      } else if (v.type == 5 && v.selection)
        paths(out, *saved, {block, i}, target, *v.selection);
      else
        issue(out, Issue::unsupported_item, {block, i}, target);
      i = end[i];
    }
  }
  void locate(SelectionMembership &out, const SelectionLocatorResult &locator) {
    out.select_all = locator.select_all;
    for (Id i = 0; i < locator.targets.size(); ++i) {
      work();
      auto &t = locator.targets[i];
      if (t.status == SelectionTargetStatus::resolved ||
          t.status == SelectionTargetStatus::tree_root)
        expand(out, t.block, t.item, i);
      else
        issue(out, Issue::locator, {t.block, t.item}, i, none, t.status);
    }
  }

  // Compute an optional disjoint view without changing source slot order.
  // Cache visited prefixes, including those with no selected ancestor.
  void cover(SelectionMembership &out) {
    auto &rows = out.members;
    if (rows.size() < 2)
      return;
    using Key = std::tuple<Id, Id, Id>;
    std::map<Key, Id> selected;
    Id root = none;
    for (Id i = 0; i < rows.size(); ++i) {
      auto &m = rows[i];
      if (m.status == Status::project_root && root == none)
        root = i;
      if (m.status == Status::resolved)
        selected.try_emplace(Key{m.node, m.model, m.path}, i);
    }
    std::map<Key, Id> cache;
    std::vector<Id> chain;
    for (Id i = 0; i < rows.size(); ++i) {
      auto &m = rows[i];
      if (root != none) {
        if (i != root && (m.status == Status::resolved ||
                          m.status == Status::project_root))
          m.covered_by = root;
        continue;
      }
      if (m.status != Status::resolved)
        continue;
      const auto &paths = context.target(m.node)->models[m.model].paths;
      Id top = none;
      chain.clear();
      for (Id p = m.path; p != none; p = paths[p].parent) {
        work();
        if (auto it = cache.find({m.node, m.model, p}); it != cache.end()) {
          top = it->second;
          break;
        }
        require(paths[p].parent == none || paths[p].parent < p, "selection path parent");
        chain.push_back(p);
      }
      for (auto j = chain.rbegin(); j != chain.rend(); ++j) {
        Key k{m.node, m.model, *j};
        if (top == none)
          if (auto it = selected.find(k); it != selected.end())
            top = it->second;
        cache.emplace(k, top);
      }
      if (top != i)
        m.covered_by = top;
    }
  }
  SelectionMembership single(Id block, Id item) {
    SelectionMembership out;
    expand(out, block, item, none);
    cover(out);
    return out;
  }
  TimeLinerMembership tasks(Id block, TimeLinerEventOptions options) {
    TimeLinerMembership out;
    out.timeline = timeliner_events(data, block, options);
    auto &ev = out.timeline;
    const auto &saved = std::get<SavedItems>(data.blocks[block].value);
    work(ev.tasks.size());
    out.task_groups.resize(ev.tasks.size(), none);
    std::vector<Id> shared(ev.selections.size(), none);
    using Form = TimeLinerSelectionForm;
    for (Id i = 0; i < ev.tasks.size(); ++i) {
      const auto &row = ev.tasks[i];
      if (row.selection == TimeLinerSelectionKind::absent)
        continue;
      Id &id = out.task_groups[i];
      if (row.form == Form::locator && shared.at(row.locator) != none) {
        id = shared[row.locator];
        continue;
      }
      record(out.groups.size());
      id = static_cast<Id>(out.groups.size());
      auto &group = out.groups.emplace_back();
      Id item = ev.playback.source.tree.nodes[i].item;
      const auto &task = std::get<TimeLinerTask>(saved.items[item].timeliner);
      if (row.form == Form::locator) {
        shared[row.locator] = id;
        locate(group, ev.selections[row.locator]);
      } else if (row.form == Form::legacy_cache) {
        issue(group, Issue::cache, {block, item});
      } else {
        const auto &selection = task.implicit_selection ? *task.implicit_selection
                                                        : *task.find_selection;
        paths(group, saved, {block, item}, none, selection);
      }
      cover(group);
    }
    return out;
  }
};
} // namespace

SelectionMembership selection_members(const Scene &s, Id block, Id item,
                                      SelectionMemberLimits limits) {
  return MembershipReader({&s}, limits).single(block, item);
}
SelectionMembership selection_members(const Project &p, Id owner, Id block,
                                      Id item, SelectionMemberLimits limits) {
  return MembershipReader({nullptr, &p, owner}, limits).single(block, item);
}
TimeLinerMembership timeliner_members(const Scene &s, Id block,
                                     TimeLinerEventOptions options,
                                     SelectionMemberLimits limits) {
  return MembershipReader({&s}, limits).tasks(block, options);
}
TimeLinerMembership timeliner_members(const Project &p, Id owner, Id block,
                                     TimeLinerEventOptions options,
                                     SelectionMemberLimits limits) {
  return MembershipReader({nullptr, &p, owner}, limits).tasks(block, options);
}
} // namespace nwd
