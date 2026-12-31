#include "saved_binding.hpp"
#include <nwd/search.hpp>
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
  using Occurrence = std::pair<Id, Id>; // project node, scene model
  const SelectionSearchOptions *search = nullptr;
  SelectionSearchStats stats;
  std::optional<SelectionSetIndex> sets;
  std::map<const Model *, PropertyLocatorIndex> properties;
  std::vector<SavedItemLocation> active;
  std::map<const Scene *, NodeGuidIndex> guids;
  std::map<const Scene *, NodeOverrideIndex> overrides;
  // Reuse evaluated searches in nested folders and task locators. A member
  // retains the caller's target slot even when the search itself is shared.
  std::map<std::pair<Id, Id>, SelectionMembership> cache;

  void find(SelectionMembership &out, const SavedItems &saved,
            SavedItemLocation source, Id target, const SavedSelection &v) {
    if (std::find(active.begin(), active.end(), source) != active.end())
      return issue(out, Issue::search_cycle, source, target);
    const auto key = std::pair{source.block, source.item};
    auto it = cache.find(key);
    if (it == cache.end()) {
      require(active.size() < std::min(search->max_depth, 128u),
              "selection search depth limit");
      active.push_back(source);
      SelectionMembership found;
      evaluate(found, saved, source, v);
      active.pop_back();
      it = cache.emplace(key, std::move(found)).first;
    }
    const auto &result = it->second;
    work(result.members.size() + result.issues.size());
    for (auto m : result.members) {
      record(out.members.size());
      m.target = target;
      out.members.push_back(m);
    }
    for (const auto &problem : result.issues)
      issue(out, problem.kind, problem.source, target, none,
            problem.locator_status);
  }
  void evaluate(SelectionMembership &out, const SavedItems &saved,
                SavedItemLocation source, const SavedSelection &v) {
    if (context.project) {
      const auto &owner = context.source(context.owner);
      if (owner.nwf && (!saved.implicit_node_map ||
                        namespace_of(data.chunks[source.block].name) !=
                            owner.nwf->path_map_namespace))
        return issue(out, Issue::search_scope, source);
    }
    if (v.search_mode < 1 || v.search_mode > 3)
      return issue(out, Issue::search_scope, source);
    SelectionMembership scope;
    SelectionLocator locator;
    std::vector<Id> property_parts;
    if (!v.locator.empty()) {
      work(v.locator.size());
      if (v.locator == "/")
        scope.select_all = true;
      else {
        locator = parse_selection_locator(v.locator, limits.max_work);
        require(locator.paths.size() < none, "search locator count");
        for (Id i = 0; i < locator.paths.size(); ++i) {
          auto &part = locator.paths[i];
          if (search->property_tree && part.root == "lcop_property_tree") {
            property_parts.push_back(i);
            continue;
          }
          if (!sets)
            sets.emplace(data, limits.max_work);
          SelectionLocator single;
          single.paths.push_back(std::move(part));
          auto result = sets->resolve(data.chunks[source.block].name, single);
          const auto &t = result.targets.front();
          if (t.status == SelectionTargetStatus::resolved ||
              t.status == SelectionTargetStatus::tree_root)
            expand(scope, t.block, t.item, i);
          else
            issue(scope, Issue::locator, source, i, none, t.status);
        }
      }
    } else {
      explicit_paths(scope, saved, source, none, v);
    }
    // A partial input selection can change exclusion and pruning. Do not
    // infer the remainder or expose indexes from the temporary scope.
    if (!scope.complete()) {
      for (auto &p : scope.issues)
        issue(out, p.kind, p.source, none, none, p.locator_status);
      return issue(out, Issue::search_scope, source);
    }
    std::map<Occurrence, std::vector<Id>> roots;
    bool all = scope.select_all;
    for (auto &m : scope.members) {
      if (m.status == Status::project_root)
        all = true;
      if (m.status == Status::resolved)
        roots[{m.node, m.model}].push_back(m.path);
    }
    if (all || !property_parts.empty()) {
      if (context.project && context.source(context.owner).nwf) {
        const auto &nodes = context.project->nodes;
        require(nodes.size() < none, "search project node limit");
        work(nodes.size());
        std::vector<bool> inside(nodes.size()), has_child(nodes.size());
        inside.at(context.owner) = true;
        for (Id i = context.owner + 1; i < nodes.size(); ++i) {
          const auto &n = nodes[i];
          if (n.parent == none)
            continue;
          require(n.parent < i, "search project parent order");
          if (!inside[n.parent])
            continue;
          inside[i] = true;
          has_child[n.parent] = true;
          if (n.model != none) {
            auto &paths = roots[{i, n.model}];
            if (all)
              paths.push_back(0);
          }
        }
        for (Id i = context.owner; i < nodes.size(); ++i)
          if (inside[i] && !has_child[i] && nodes[i].model == none)
            issue(out, Issue::search_scope, source);
      } else {
        // Collections without path links intentionally have no bound model.
        // Resolve a symbolic "/" only within a unique chunk namespace.
        auto id = saved.model;
        if (id == none && !saved.implicit_node_map) {
          auto s = context.target(context.owner);
          if (!s || s->models.size() >= none)
            return issue(out, Issue::search_scope, source);
          work(s->models.size());
          const auto name = namespace_of(data.chunks[source.block].name);
          for (Id i = 0; i < s->models.size(); ++i)
            if (s->models[i].name == name) {
              if (id != none)
                return issue(out, Issue::search_scope, source);
              id = i;
            }
        }
        if (id == none || saved.implicit_node_map ||
            (context.project &&
             context.project->nodes.at(context.owner).model != id))
          return issue(out, Issue::search_scope, source);
        auto &paths = roots[{context.owner, id}];
        if (all)
          paths.push_back(0);
      }
    }
    // A per-model value label cannot prove uniqueness across unrelated
    // source trees. Repeated placements of the same model share one index.
    const Model *property_model = nullptr;
    if (!property_parts.empty()) {
      if (!out.complete())
        return;
      for (const auto &[where, selected] : roots) {
        auto s = context.target(where.first);
        if (!s || where.second >= s->models.size())
          return issue(out, Issue::search_scope, source);
        auto m = &s->models[where.second];
        if ((property_model && property_model != m) || m->missing_partition() ||
            (m->paged_metadata && !m->paged_metadata->properties_complete()))
          return issue(out, Issue::search_scope, source);
        property_model = m;
      }
    }
    for (auto &[where, selected] : roots) {
      const auto [node, model] = where;
      auto scene = context.target(node);
      if (!scene || model >= scene->models.size() ||
          scene->models[model].paths.empty()) {
        issue(out, Issue::search_scope, source);
        continue;
      }
      if (property_model) {
        const auto &m = *property_model;
        if (!properties.contains(&m))
          work(m.paths.size());
        const auto &index =
            properties.try_emplace(&m, m, *search->property_tree).first->second;
        std::vector<bool> seen(m.paths.size());
        for (auto id : selected)
          seen.at(id) = true;
        for (Id i : property_parts) {
          auto resolved = index.resolve(locator.paths[i]);
          record(stats.property_scopes.size());
          stats.property_scopes.push_back(
              {source, i, node, model, resolved.status});
          if (resolved.status != PropertyLocatorStatus::resolved)
            return issue(out, Issue::search_scope, source);
          work(resolved.records.size());
          for (const auto &entry : resolved.records) {
            auto owners = index.owners(entry.attribute);
            work(owners.size());
            for (Id id : owners)
              if (!seen.at(id)) {
                selected.push_back(id);
                seen[id] = true;
              }
          }
        }
      }
      auto options = search->query;
      if (search->configure)
        search->configure(options, *scene, node, model);
      options.source_version = scene->version;
      options.schemas = scene->schemas;
      work(v.conditions.size());
      NodeQuery query(saved.objects, v.conditions, std::move(options));
      run(out, source, v, *scene, where, selected, query);
    }
  }
  void run(SelectionMembership &out, SavedItemLocation source,
           const SavedSelection &v, const Scene &scene, Occurrence where,
           std::span<const Id> selected, const NodeQuery &query) {
    const auto [node, model] = where;
    const auto &m = scene.models[model];
    const auto &paths = m.paths;
    require(paths.size() < none && paths.front().parent == none,
            "search logical root");
    const NodeGuidIndex *ids = nullptr;
    const NodeOverrideIndex *state = nullptr;
    if (query.uses_guid())
      ids = &guids.try_emplace(&scene, scene).first->second;
    if (search->source_overrides && query.uses_overrides())
      state =
          &overrides.try_emplace(&scene, scene, search->max_override_records)
               .first->second;
    std::map<std::pair<NodeMatch, Id>, size_t> unknown;
    // 0 outside, 1 in scope, 2 pruned, 3 pruning depends on a missing value.
    auto visit = [&](Id path, uint8_t inherited) -> uint8_t {
      if (inherited == 2) {
        ++stats.pruned;
        return 2;
      }
      work(v.conditions.size());
      ++stats.evaluated;
      std::optional<NodeGuidResult> guid;
      std::optional<NodeOverrideResult> flags;
      if (ids)
        guid = ids->resolve(model, path);
      if (state)
        flags = state->resolve(model, path);
      auto hit = query.match(m, path, guid, flags);
      if (hit.status == NodeMatch::no_match)
        return inherited;
      if (hit.status != NodeMatch::match) {
        ++stats.uncertain;
        const auto key = std::pair{hit.status, hit.condition};
        auto [it, first] = unknown.try_emplace(key, stats.diagnostics.size());
        if (first) {
          record(stats.diagnostics.size());
          stats.diagnostics.push_back({source, node, model, path, hit});
        }
        ++stats.diagnostics[it->second].count;
        return v.prune_below_match ? 3 : inherited;
      }
      if (inherited == 3)
        ++stats.dependent;
      else {
        record(out.members.size());
        auto slot = static_cast<Id>(out.members.size());
        auto &member = out.members.emplace_back();
        member.source = source;
        member.slot = slot;
        member.status = Status::resolved;
        member.kind = Kind::search_hit;
        member.node = node;
        member.model = model;
        member.path = path;
        member.object = path_reference(m, path);
      }
      // For a definite match below an uncertain ancestor, either one of
      // them will prune the descendants. Neither is a definite result here.
      return v.prune_below_match ? 2 : inherited;
    };
    work(selected.size());
    if (v.search_mode == 1) {
      // The selected-only iterator skips consecutive contained entries.
      // A known match below an uncertain entry always skips its children.
      // Retain the outer uncertainty for later siblings in that same run.
      Id uncertain = none, skipped = none;
      for (auto path : selected) {
        require(path < paths.size(), "search selected path");
        auto contains = [&](Id ancestor) {
          if (ancestor == none)
            return false;
          auto k = path;
          while (k != none && k != ancestor) {
            work();
            const auto parent = paths[k].parent;
            require(parent == none || parent < k, "search selected parent");
            k = parent;
          }
          return k != none;
        };
        if (contains(skipped)) {
          ++stats.pruned;
          continue;
        }
        skipped = none;
        if (!contains(uncertain))
          uncertain = none;
        auto next = visit(path, uncertain == none ? 1 : 3);
        if (next == 2)
          skipped = path;
        if (next == 3 && uncertain == none)
          uncertain = path;
      }
    } else {
      work(paths.size());
      std::vector<uint8_t> marks(paths.size());
      for (auto path : selected) {
        require(path < paths.size(), "search scope path");
        marks[path] = 1;
      }
      for (Id i = 0; i < paths.size(); ++i) {
        const auto parent = paths[i].parent;
        require(!i || parent < i, "search hierarchy parent order");
        auto inherited = i ? marks[parent] : uint8_t(0);
        bool exact = marks[i];
        if (exact && !inherited)
          inherited = 1;
        if (!inherited)
          continue;
        marks[i] =
            exact && v.search_mode == 2 ? inherited : visit(i, inherited);
      }
    }
    if (!unknown.empty())
      issue(out, Issue::search_context, source);
  }
  void paths(SelectionMembership &out, const SavedItems &saved,
             SavedItemLocation source, Id target, const SavedSelection &v) {
    if (search && v.kind == 1 && !v.conditions.empty())
      return find(out, saved, source, target, v);
    if (v.kind == 1 || v.kind == 2) {
      // A find specification may itself have path links. They identify
      // search scope only. A zero-condition search can return a cache.
      auto reason = v.kind == 2            ? Issue::zones
                    : v.conditions.empty() ? Issue::cache
                                           : Issue::search;
      return issue(out, reason, source, target);
    }
    if (v.kind != 0)
      return issue(out, Issue::unsupported_item, source, target);
    explicit_paths(out, saved, source, target, v);
  }
  void explicit_paths(SelectionMembership &out, const SavedItems &saved,
                      SavedItemLocation source, Id target,
                      const SavedSelection &v) {
    const auto &legacy = saved.items[source.item].legacy_selection;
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

SelectionSearchResult search_members(const Scene &s, Id block, Id item,
                                     const SelectionSearchOptions &o) {
  MembershipReader reader({&s}, o.limits);
  reader.search = &o;
  return {reader.single(block, item), std::move(reader.stats)};
}
SelectionSearchResult search_members(const Project &p, Id owner, Id block,
                                     Id item, const SelectionSearchOptions &o) {
  MembershipReader reader({nullptr, &p, owner}, o.limits);
  reader.search = &o;
  return {reader.single(block, item), std::move(reader.stats)};
}
TimeLinerSearchResult search_timeliner_members(const Scene &s, Id task,
                                               const SelectionSearchOptions &o,
                                               TimeLinerEventOptions events) {
  MembershipReader reader({&s}, o.limits);
  reader.search = &o;
  return {reader.tasks(task, std::move(events)), std::move(reader.stats)};
}
TimeLinerSearchResult search_timeliner_members(const Project &p, Id owner,
                                               Id task,
                                               const SelectionSearchOptions &o,
                                               TimeLinerEventOptions events) {
  MembershipReader reader({nullptr, &p, owner}, o.limits);
  reader.search = &o;
  return {reader.tasks(task, std::move(events)), std::move(reader.stats)};
}
} // namespace nwd
