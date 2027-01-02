#include "saved_binding.hpp"
#include "fbx_bindings.hpp"
#include "zone_match.hpp"
#include "inline_instances.hpp"
#include <set>
#include <nwd/search.hpp>
#include <nwd/animator.hpp>
#include <nwd/clash_targets.hpp>
#include <nwd/timeliner_targets.hpp>
#include <nwd/saved_materials.hpp>
#include <nwd/material_overlay.hpp>
#include <cmath>
#include <limits>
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
    require(limits.max_records && size < none - 1,
            "selection membership record limit");
    --limits.max_records;
  }
  void issue(SelectionMembership &out, Issue kind, SavedItemLocation source,
             Id target = none, Id member = none,
             SelectionTargetStatus status = SelectionTargetStatus::missing) {
    record(out.issues.size());
    out.issues.push_back({kind, source, target, member, status});
  }
  std::span<const AnimatorFbx> fbxs;
  detail::FbxBindings fbx_links;
  std::map<Id, ConvertedOverrides> fbx_state;
  void conversions(std::span<const AnimatorFbx> inputs) {
    if (inputs.empty())
      return;
    require(context.project && context.owner != none,
            "expected project FBX owner");
    fbxs = inputs;
    fbx_links.add(*context.project, inputs, limits.max_work, context.owner);
  }
  const AnimatorFbx *converted_fbx(Id node) const {
    auto i = fbx_links.input(node);
    return i != none && fbxs[i].conversion->complete() ? &fbxs[i] : nullptr;
  }
  const ConvertedOverrides &fbx_overrides(Id node) {
    auto [it, fresh] = fbx_state.try_emplace(node);
    if (fresh) {
      auto input = converted_fbx(node);
      require(input, "expected converted FBX");
      it->second =
          project_index().converted(*input->merged, *input->conversion, limits);
    }
    return it->second;
  }
  void append(SelectionMembership &out, const SavedItems &saved,
              SavedItemLocation source, Id target, Kind kind, Id slot, Id link,
              bool clash = false) {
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
      const auto *map =
          clash ? saved.embedded_path_map() : saved.legacy_selection_map.get();
      if (clash && saved.legacy_selection_map)
        return missing();
      if (link > uint32_t(INT32_MAX) || (map && !link && !map->kind)) {
        m.status = Status::empty;
        return;
      }
      if (!map)
        return missing();
      if (!saved.implicit_node_map) {
        const auto &targets =
            clash ? saved.legacy_clash_targets : saved.legacy_selection_targets;
        if (link >= targets.size() || targets[link] == none)
          return missing();
        link = targets[link];
      }
    }
    auto b = context.bind(source.block, saved, link, &m.binding);
    if (b.status == ProductBindingStatus::unresolved) {
      if (kind == Kind::path && context.project) {
        if (const auto *hit =
                fbx_links.saved(*context.project, m.binding, saved, data)) {
          m.status = Status::converted_fbx;
          m.fbx = hit->input;
          m.node = hit->node;
          m.model = hit->model;
          m.path = hit->path;
          m.object =
              path_reference(fbxs[m.fbx].merged->models.at(m.model), m.path);
          return;
        }
      }
      return missing();
    }
    if (b.status == ProductBindingStatus::empty) {
      m.status = Status::empty;
      return;
    }
    m.node = b.node;
    if (b.status == ProductBindingStatus::native_rfa) {
      m.status = Status::native_rfa;
      m.rfa_target = b.rfa_target;
      return;
    }
    if (b.status == ProductBindingStatus::native_cloud) {
      m.status = Status::native_cloud;
      m.cloud = b.cloud;
      return;
    }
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
  std::optional<ProjectOverrideIndex> project_state;
  const ProjectOverrideIndex &project_index() {
    require(context.project && search, "project override context");
    if (!project_state)
      project_state.emplace(*context.project, fbxs,
                            search->max_override_records);
    return *project_state;
  }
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
  using Roots = std::map<Occurrence, std::vector<Id>>;
  bool active_namespace(SavedItemLocation source,
                        const SavedItems &saved) const {
    if (!context.project)
      return true;
    auto &owner = context.source(context.owner);
    return !owner.nwf || (saved.implicit_node_map &&
                          namespace_of(data.chunks[source.block].name) ==
                              owner.nwf->path_map_namespace);
  }
  void collect_roots(SelectionMembership &out, const SavedItems &saved,
                     SavedItemLocation source, bool all, Roots &roots,
                     std::vector<Id> *external = nullptr) {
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
        if (inside[i] && !has_child[i] && nodes[i].model == none) {
          if (external && i != context.owner)
            external->push_back(i);
          else if (auto f = converted_fbx(i); all && f)
            roots[{i, f->conversion->model}].push_back(
                f->conversion->file_path);
          else
            issue(out, Issue::search_scope, source);
        }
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
  std::optional<SavedItemPathIndex> zone_index;
  std::map<const Model *, ModelIndex> fragments;
  std::map<const Model *, bool> unbound_inline;
  bool incomplete_inline(const Model &m) {
    if (!m.inline_projection && !m.inline_partition)
      return false;
    auto [it, fresh] = unbound_inline.try_emplace(&m);
    if (fresh) {
      if (m.inline_projection)
        work(m.inline_projection->instances.size());
      it->second = detail::validate_inline_instances(m) != 0;
    }
    return it->second;
  }
  std::map<const Geometry *, PrimitiveView> primitives;
  std::map<const Geometry *, std::optional<CircularRepresentation>> circular;
  void zones(SelectionMembership &out, const SavedItems &saved,
             SavedItemLocation source, Id target, const SavedSelection &v) {
    work(v.item_paths.size());
    for (auto &[a, b] : v.item_paths)
      work(a.size() + b.size());
    if (!zone_index) {
      work(data.blocks.size());
      zone_index.emplace(data, limits.max_work);
    }
    record(stats.zones.size());
    auto &report = stats.zones.emplace_back();
    report.source = source;
    require(v.item_paths.size() <= limits.max_records,
            "selection zone record limit");
    limits.max_records -= v.item_paths.size();
    report.selection = *resolve_zone_selection(
        *zone_index, data.chunks[source.block].name, v, v.item_paths.size());
    auto &spec = report.selection;
    auto incomplete = [&] { issue(out, Issue::zones, source, target); };
    if (!spec.valid_spec || !spec.contained_only)
      return incomplete();
    bool contained = *spec.contained_only;
    bool missing = false;
    std::set<std::pair<Id, Id>> seen;
    std::vector<detail::ZoneFrame> boxes;
    for (auto &slot : spec.slots) {
      auto &z = slot.target;
      if (z.status != SavedItemPathStatus::resolved) {
        missing = true;
        continue;
      }
      if (!seen.emplace(z.block, z.item).second)
        continue;
      auto &item =
          std::get<SavedItems>(data.blocks.at(z.block).value).items.at(z.item);
      if (!item.complete || !item.zone) {
        missing = true;
        continue;
      }
      if (!item.zone->shape)
        continue;
      if (item.zone->shape != 1 || !item.zone->cuboid) {
        missing = true;
        continue;
      }
      auto frame = detail::ZoneFrame::make(*item.zone->cuboid);
      if (!frame) {
        missing = true;
        continue;
      }
      boxes.push_back(*frame);
    }
    if (missing)
      incomplete();
    if (boxes.empty())
      return;
    const bool project = search->zone_space == ZoneSpace::project_meters;
    if ((project && !context.project) ||
        (!project && context.project && context.source(context.owner).nwf))
      return incomplete();
    if (!active_namespace(source, saved))
      return incomplete();
    Roots roots;
    collect_roots(out, saved, source, true, roots);
    const size_t start = out.members.size();
    for (auto &[where, paths] : roots) {
      auto [node, model] = where;
      auto *scene = context.target(node);
      if (!scene || model >= scene->models.size()) {
        incomplete();
        continue;
      }
      auto &m = scene->models[model];
      if (!fragments.contains(&m))
        work(m.instances.size());
      if (m.paths.empty() || m.missing_partition() ||
          (!fragments.contains(&m) &&
           std::any_of(m.instances.begin(), m.instances.end(),
                       [](const auto &v) { return v.path == none; }))) {
        incomplete();
        continue;
      }
      if (incomplete_inline(m))
        incomplete();
      size_t depth = 0;
      if (project) {
        bool valid = m.meters_per_unit > 0 && std::isfinite(m.meters_per_unit);
        for (Id id = node; id != none;
             id = context.project->nodes.at(id).parent) {
          work();
          auto &placement = context.project->nodes.at(id);
          require(placement.parent == none || placement.parent < id,
                  "zone placement order");
          valid &= placement.placement_supported;
          ++depth;
        }
        if (!valid) {
          incomplete();
          continue;
        }
      }
      work(m.paths.size());
      auto &index = fragments.try_emplace(&m, m).first->second;
      auto check = [&](Id id,
                       const detail::ZoneFrame &box) -> std::optional<bool> {
        work(1 + depth);
        ++report.fragments;
        auto &ins = m.instances[id];
        if (ins.geometry_reference == none)
          return {};
        auto geometry =
            m.geometry_references.at(ins.geometry_reference).geometry;
        if (geometry == none)
          return {};
        auto &g = m.geometries.at(geometry);
        if ((g.type < 94 || g.type > 96) && g.type != 104 && g.type != 105)
          return {};
        auto mat = project ? project_world_matrix(*context.project, node, id)
                           : world_matrix(m, ins);
        if (g.type == 104 || g.type == 105) {
          auto [it, inserted] = circular.try_emplace(&g);
          if (inserted)
            it->second = circular_representation(*circular_geometry(g));
          const auto &rep = it->second;
          if (!rep || rep->degenerate())
            return {};
          work(rep->size() + rep->vertex_count());
          return box.test(detail::CircularZoneView(*rep), mat, contained);
        }
        if (!primitives.contains(&g))
          work(g.coordinate_indices.size() + g.strip_lengths.size() +
               g.strip_indices.size());
        auto &p = primitives.try_emplace(&g, g).first->second;
        work(p.size() + p.strip_lengths().size());
        return box.test(p, mat, contained);
      };
      // A single zone must accept the whole path in containment mode.
      // Only then are the per-zone path sets combined.
      for (Id path = 0; path < m.paths.size(); ++path) {
        auto instances = index.instances(path);
        if (instances.empty())
          continue;
        ++report.paths;
        bool selected = false, unknown = false;
        for (auto &box : boxes) {
          // Containment requires all fragments. Intersection needs any one.
          bool accepted = contained, uncertain = false;
          for (auto id : instances) {
            auto hit = check(id, box);
            if (!hit)
              uncertain = true;
            else if (*hit != contained) {
              accepted = *hit;
              uncertain = false;
              break;
            }
          }
          if (uncertain) {
            unknown = true;
            continue;
          }
          if (accepted) {
            selected = true;
            break;
          }
        }
        if (!selected) {
          if (unknown)
            ++report.unknown;
          continue;
        }
        record(out.members.size());
        auto slot = static_cast<Id>(out.members.size() - start);
        auto &hit = out.members.emplace_back();
        hit.source = source;
        hit.target = target;
        hit.slot = slot;
        hit.kind = Kind::zone_hit;
        hit.status = Status::resolved;
        hit.node = node;
        hit.model = model;
        hit.path = path;
        hit.object = path_reference(m, path);
      }
    }
    if (report.unknown)
      incomplete();
  }
  uint64_t property_entries = 0, property_bytes = 0;
  struct PropertySources {
    std::vector<PropertyLocatorIndex> indexes;
    std::vector<uint64_t> placements;
    std::map<Occurrence, size_t> slots;
  };
  bool property_sources(const Roots &roots, PropertySources &sources) {
    if (roots.empty())
      return false;
    work(roots.size());
    std::map<const Model *, size_t> unique;
    for (const auto &[where, selected] : roots) {
      auto *scene = context.target(where.first);
      if (!scene || where.second >= scene->models.size())
        return false;
      const auto &m = scene->models[where.second];
      if (m.paths.empty() || m.missing_partition() ||
          (m.paged_metadata && !m.paged_metadata->properties_complete()))
        return false;
      auto [slot, first] = unique.try_emplace(&m, sources.indexes.size());
      sources.slots.emplace(where, slot->second);
      if (!first) {
        ++sources.placements[slot->second];
        continue;
      }
      sources.placements.push_back(1);
      auto index = properties.find(&m);
      if (index == properties.end()) {
        work(m.paths.size());
        auto options = *search->property_tree;
        require(options.max_entries >= property_entries &&
                    options.max_label_bytes >= property_bytes,
                "selection property index limit");
        options.max_entries -= property_entries;
        options.max_label_bytes -= property_bytes;
        if (options.scalars)
          options.scalars->source_version = scene->version;
        if (options.schema) {
          options.schema->source_version = scene->version;
          options.schema->schemas = scene->schemas;
        }
        index = properties.try_emplace(&m, m, std::move(options)).first;
        property_entries += index->second.entry_count();
        property_bytes += index->second.label_bytes();
      }
      sources.indexes.push_back(index->second);
    }
    return true;
  }
  PropertyLocatorBatch property_scope(const PropertySources &sources,
                                      SavedItemLocation source, Id part,
                                      const SelectionLocatorPath &path) {
    work(sources.slots.size());
    auto batch = PropertyLocatorIndex::resolve_weighted(
        sources.indexes, sources.placements, path, {}, limits.max_work);
    work(batch.replayed_records);
    for (const auto &[where, slot] : sources.slots) {
      record(stats.property_scopes.size());
      const auto &local = batch.sources[slot];
      stats.property_scopes.push_back(
          {source, part, where.first, where.second, local.status, batch.status,
           local.occurrences, batch.occurrences});
    }
    return batch;
  }
  template <class Emit>
  void property_paths(const PropertyLocatorIndex &index,
                      const PropertyLocatorResult &found, Emit emit) {
    work(found.records.size());
    // All leaves of one attribute are contiguous in the index. Expand a
    // shared owner's paths once even if many vector elements match.
    Reference previous{none, none};
    for (auto &row : found.records) {
      if (row.attribute.graph == previous.graph &&
          row.attribute.object == previous.object)
        continue;
      previous = row.attribute;
      auto owners = index.owners(row.attribute);
      work(owners.size());
      for (auto id : owners)
        emit(id);
    }
  }
  // Plain FindSelection records (Animator, Clash and TimeLiner) use the
  // locator as the actual selection. A search instead treats it as a scope.
  void locator_members(SelectionMembership &out, const SavedItems &saved,
                       SavedItemLocation source,
                       const SelectionLocator &locator) {
    if (locator.select_all) {
      out.select_all = true;
      return;
    }
    require(locator.paths.size() < none, "selection locator size");
    Roots roots;
    PropertySources sources;
    bool initialized = false, ready = false;
    for (Id i = 0; i < locator.paths.size(); ++i) {
      auto &part = locator.paths[i];
      work(1 + part.parts.size());
      if (part.root == "lcop_property_tree" && search->property_tree) {
        if (!initialized) {
          initialized = true;
          if (active_namespace(source, saved)) {
            SelectionMembership scope;
            collect_roots(scope, saved, source, false, roots);
            if (scope.complete())
              ready = property_sources(roots, sources);
          }
        }
        if (!ready) {
          issue(out, Issue::search_scope, source, i);
          continue;
        }
        auto batch = property_scope(sources, source, i, part);
        if (batch.status != PropertyLocatorStatus::resolved) {
          issue(out, Issue::search_scope, source, i);
          continue;
        }
        Id slot = 0;
        for (const auto &[where, index] : sources.slots) {
          const auto &model = context.target(where.first)->models[where.second];
          std::set<Id> seen;
          auto emit = [&](Id path) {
            if (!seen.insert(path).second)
              return;
            record(out.members.size());
            auto &m = out.members.emplace_back();
            m.source = source;
            m.target = i;
            m.slot = slot++;
            m.kind = Kind::property_hit;
            m.status = Status::resolved;
            m.node = where.first;
            m.model = where.second;
            m.path = path;
            m.object = path_reference(model, path);
          };
          property_paths(sources.indexes[index], batch.sources[index], emit);
        }
        continue;
      }
      if (!sets)
        sets.emplace(data, limits.max_work);
      SelectionLocator single;
      single.paths.push_back(part);
      auto r = sets->resolve(data.chunks[source.block].name, single);
      located_target(out, r.targets.front(), i);
    }
  }
  void evaluate(SelectionMembership &out, const SavedItems &saved,
                SavedItemLocation source, const SavedSelection &v) {
    if (!active_namespace(source, saved))
      return issue(out, Issue::search_scope, source);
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
    Roots roots;
    bool all = scope.select_all;
    for (auto &m : scope.members) {
      if (m.status == Status::native_cloud || m.status == Status::native_rfa)
        return issue(out, Issue::search_scope, source);
      if (m.status == Status::project_root)
        all = true;
      if (m.status == Status::resolved || m.status == Status::converted_fbx)
        roots[{m.node, m.model}].push_back(m.path);
    }
    if (all || !property_parts.empty())
      collect_roots(out, saved, source, all, roots);
    PropertySources sources;
    std::vector<PropertyLocatorBatch> batches;
    if (!property_parts.empty()) {
      if (!out.complete())
        return;
      if (!property_sources(roots, sources))
        return issue(out, Issue::search_scope, source);
      // Validate all prefixes and typed values before emitting any search
      // hit. A later model can invalidate an apparently unique local match.
      for (Id i : property_parts) {
        auto batch = property_scope(sources, source, i, locator.paths[i]);
        if (batch.status != PropertyLocatorStatus::resolved)
          return issue(out, Issue::search_scope, source, i);
        batches.push_back(std::move(batch));
      }
    }
    for (auto &[where, selected] : roots) {
      const auto [node, model] = where;
      auto input = converted_fbx(node);
      auto scene = input ? input->merged : context.target(node);
      if (!scene || model >= scene->models.size() ||
          scene->models[model].paths.empty()) {
        issue(out, Issue::search_scope, source);
        continue;
      }
      if (!batches.empty()) {
        const auto &m = scene->models[model];
        const auto index = sources.slots.at(where);
        if (selected.empty() &&
            std::none_of(batches.begin(), batches.end(), [&](const auto &batch) {
              return !batch.sources[index].records.empty();
            }))
          continue;
        work(m.paths.size());
        std::vector<bool> seen(m.paths.size());
        for (auto id : selected)
          seen.at(id) = true;
        for (const auto &batch : batches) {
          auto add = [&](Id id) {
            if (!seen.at(id)) {
              selected.push_back(id);
              seen[id] = true;
            }
          };
          property_paths(sources.indexes[index], batch.sources[index], add);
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
    const ProjectOverrideIndex *project = nullptr;
    const ConvertedOverrides *projected = nullptr;
    auto fbx = converted_fbx(node);
    if (search->project_overrides && context.project &&
        query.uses_overrides()) {
      if (fbx)
        projected = &fbx_overrides(node);
      else
        project = &project_index();
    } else if ((search->source_overrides || search->project_overrides) &&
               query.uses_overrides())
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
      if (project || projected) {
        auto row = projected ? projected->find(path) : nullptr;
        const auto r = project ? project->resolve(node, path)
                       : row   ? row->state
                               : ProjectOverrideResult{};
        flags =
            NodeOverrideResult{r.status, r.flags.value_or(0), r.block, &m, path,
                               none,     r.path.record};
      } else if (state)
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
        member.status = fbx ? Status::converted_fbx : Status::resolved;
        if (fbx)
          member.fbx = fbx_links.input(node);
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
    if (search && v.kind == 1) {
      if (!v.conditions.empty())
        return find(out, saved, source, target, v);
      // ReadContents resets the explicit selection before the nonempty
      // condition vector can trigger FindAll. The scope is never a hit list.
      record(stats.empty_searches.size());
      stats.empty_searches.push_back(source);
      return;
    }
    if (search && v.kind == 2 && search->zone_space != ZoneSpace::disabled)
      return zones(out, saved, source, target, v);
    if (v.kind == 1 || v.kind == 2) {
      // Static membership never consults a transient cache or treats a
      // saved search scope as the final hit list.
      auto reason = v.kind == 2            ? Issue::zones
                    : v.conditions.empty() ? Issue::cache
                                           : Issue::search;
      return issue(out, reason, source, target);
    }
    if (v.kind != 0)
      return issue(out, Issue::unsupported_item, source, target);
    explicit_paths(out, saved, source, target, v);
  }
  void legacy_paths(SelectionMembership &out, const SavedItems &saved,
                    SavedItemLocation source, Id target,
                    const LegacySelection &legacy, bool clash) {
    auto add = [&](Kind kind, const auto &rows) {
      require(rows.size() < none, "selection legacy slot limit");
      for (Id i = 0; i < rows.size(); ++i)
        append(out, saved, source, target, kind, i, rows[i].binding_id(),
               clash);
    };
    add(Kind::nw3_path, legacy.paths);
    add(Kind::nw3_node, legacy.node_paths);
  }
  void explicit_paths(SelectionMembership &out, const SavedItems &saved,
                      SavedItemLocation source, Id target,
                      const SavedSelection &v) {
    const auto &legacy = saved.items[source.item].legacy_selection;
    if (legacy) {
      legacy_paths(out, saved, source, target, *legacy, false);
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
  void located_target(SelectionMembership &out, const SelectionTarget &t,
                      Id i) {
    if (t.status == SelectionTargetStatus::resolved ||
        t.status == SelectionTargetStatus::tree_root)
      expand(out, t.block, t.item, i);
    else
      issue(out, Issue::locator, {t.block, t.item}, i, none, t.status);
  }
  void locate(SelectionMembership &out, const SelectionLocatorResult &locator) {
    out.select_all = locator.select_all;
    for (Id i = 0; i < locator.targets.size(); ++i) {
      work();
      located_target(out, locator.targets[i], i);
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
    using CloudKey = std::tuple<Id, NativeCloudTarget::Kind, Id, Id>;
    std::map<CloudKey, Id> cloud_members;
    std::map<Id, Id> family_members;
    Id root = none;
    for (Id i = 0; i < rows.size(); ++i) {
      auto &m = rows[i];
      if (m.status == Status::project_root && root == none)
        root = i;
      if (m.status == Status::resolved || m.status == Status::converted_fbx)
        selected.try_emplace(Key{m.node, m.model, m.path}, i);
      if (m.status == Status::native_rfa)
        family_members.try_emplace(m.rfa_target, i);
      if (m.status == Status::native_cloud)
        cloud_members.try_emplace(
            CloudKey{m.node, m.cloud.kind, m.cloud.runtime, m.cloud.voxel}, i);
    }
    std::map<Key, Id> cache;
    std::vector<Id> chain;
    for (Id i = 0; i < rows.size(); ++i) {
      auto &m = rows[i];
      if (root != none) {
        if (i != root &&
            (m.status == Status::resolved || m.status == Status::project_root ||
             m.status == Status::native_cloud ||
             m.status == Status::native_rfa ||
             m.status == Status::converted_fbx))
          m.covered_by = root;
        continue;
      }
      if (m.status == Status::native_rfa) {
        Id top = none;
        for (Id id = m.rfa_target; id != none;) {
          work();
          if (auto it = family_members.find(id); it != family_members.end())
            top = it->second;
          const auto &t = context.project->rfa_targets.at(id);
          require(t.node == m.node && (t.parent == none || t.parent < id),
                  "invalid selection family path");
          id = t.parent;
        }
        if (top != i)
          m.covered_by = top;
        continue;
      }
      if (m.status == Status::native_cloud) {
        using C = NativeCloudTarget::Kind;
        for (auto key :
             {CloudKey{m.node, C::file, none, none},
              CloudKey{m.node, C::scan, m.cloud.runtime, none},
              CloudKey{m.node, C::voxel, m.cloud.runtime, m.cloud.voxel}}) {
          work();
          auto it = cloud_members.find(key);
          if (it != cloud_members.end()) {
            if (it->second != i)
              m.covered_by = it->second;
            break;
          }
        }
        continue;
      }
      if (m.status != Status::resolved && m.status != Status::converted_fbx)
        continue;
      auto scene = m.status == Status::converted_fbx ? fbxs[m.fbx].merged
                                                     : context.target(m.node);
      const auto &paths = scene->models.at(m.model).paths;
      Id top = none;
      chain.clear();
      for (Id p = m.path; p != none; p = paths[p].parent) {
        work();
        if (auto it = cache.find({m.node, m.model, p}); it != cache.end()) {
          top = it->second;
          break;
        }
        require(paths[p].parent == none || paths[p].parent < p,
                "selection path parent");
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
  BlockSearchResult block_members(Id block) {
    require(block < data.blocks.size(), "selection block ID");
    auto &b = data.blocks[block];
    auto *s = std::get_if<SavedItems>(&b.value);
    require(s && b.status == ProductStatus::decoded,
            "expected decoded saved items");
    auto &items = s->items;
    require(items.size() < none, "selection use item limit");
    work(items.size());
    BlockSearchResult result;
    std::vector<bool> loaded(items.size());
    std::map<std::string_view, Id> shared;
    std::map<Id, Id> objects;
    for (Id i = 0; i < items.size(); ++i) {
      auto &item = items[i];
      require(item.parent == none || item.parent < i, "selection use parent");
      loaded[i] = (item.parent == none || loaded[item.parent]) &&
                  s->in_loaded_list(item);
      auto use = [&](SelectionUseKind kind, Id slot, const SavedSelection &sel,
                     Id object = none, Id owner = none,
                     const LegacySelection *legacy = nullptr,
                     const SelectionLocator *early = nullptr) {
        work();
        record(result.uses.size());
        auto &u = result.uses.emplace_back();
        u = {kind, i, slot, none, object, owner, loaded[i]};
        if (!item.complete) {
          record(result.groups.size());
          u.group = static_cast<Id>(result.groups.size());
          issue(result.groups.emplace_back(), Issue::unavailable, {block, i});
          return;
        }
        if (owner != none) {
          if (auto it = objects.find(owner); it != objects.end()) {
            u.group = it->second;
            return;
          }
        }
        if (!sel.locator.empty()) {
          work(sel.locator.size());
          if (auto it = shared.find(sel.locator); it != shared.end()) {
            u.group = it->second;
            return;
          }
        }
        record(result.groups.size());
        u.group = static_cast<Id>(result.groups.size());
        auto &g = result.groups.emplace_back();
        if (owner != none)
          objects.emplace(owner, u.group);
        if (!sel.locator.empty())
          shared.emplace(sel.locator, u.group);
        if (early || !sel.locator.empty()) {
          if (early)
            locator_members(g, *s, {block, i}, *early);
          else
            locator_members(
                g, *s, {block, i},
                parse_selection_locator(sel.locator, limits.max_work));
        } else if (legacy)
          legacy_paths(g, *s, {block, i}, none, *legacy, true);
        else
          explicit_paths(g, *s, {block, i}, none, sel);
        cover(g);
      };
      using U = SelectionUseKind;
      if (auto *test = std::get_if<ClashTest>(&item.clash);
          test && test->type != 4) {
        auto *old = test->legacy_options.get();
        for (Id j = 0; j < 2; ++j) {
          const auto *loc = old && !old->locators[j].paths.empty()
                                ? &old->locators[j]
                                : nullptr;
          const auto *legacy =
              old && data.version < 36 ? &old->selections[j] : nullptr;
          use(U::clash_side, j, test->selections[j], none, none, legacy, loc);
        }
      }
      if ((item.type == 37 || item.type == 58) && item.selection)
        use(item.type == 37 ? U::animation_track : U::validation, none,
            *item.selection);
      if (!item.script)
        continue;
      auto script = [&](U kind, Id slot, Id id) {
        if (id == none)
          return;
        auto *a = animation_object(s->objects, id);
        if (!a)
          return;
        if (auto *h = std::get_if<AnimationHotspotRecord>(&a->value)) {
          if (h->hotspot.object == none)
            return;
          require(h->hotspot.graph == 0, "script hotspot graph");
          a = animation_object(s->objects, h->hotspot.object);
          if (!a)
            return;
        }
        std::visit(
            [&](const auto &v) {
              if constexpr (requires { v.selection; })
                use(kind, slot, v.selection, id, a->owner);
            },
            a->value);
      };
      auto &sc = *item.script;
      require(sc.conditions.size() < none && sc.actions.size() < none,
              "script use limit");
      work(sc.conditions.size() + sc.actions.size());
      for (Id j = 0; j < sc.conditions.size(); ++j)
        script(U::script_condition, j, sc.conditions[j].event);
      for (Id j = 0; j < sc.actions.size(); ++j)
        script(U::script_action, j, sc.actions[j]);
    }
    result.stats = std::move(stats);
    return result;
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
        if (search && search->property_tree && task.find_selection &&
            task.find_selection->locator.find("lcop_property_tree") !=
                std::string::npos) {
          auto &text = task.find_selection->locator;
          work(text.size());
          locator_members(group, saved, {block, item},
                          parse_selection_locator(text, limits.max_work));
        } else
          locate(group, ev.selections[row.locator]);
      } else if (row.form == Form::legacy_cache &&
                 (!search || !task.implicit_selection ||
                  task.implicit_selection->kind != 1)) {
        issue(group, Issue::cache, {block, item});
      } else {
        const auto &selection = task.implicit_selection
                                    ? *task.implicit_selection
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
SelectionMembership selection_members(const Project &p, Id owner, Id block,
                                      Id item, SelectionMemberLimits limits,
                                      std::span<const AnimatorFbx> inputs) {
  MembershipReader reader({nullptr, &p, owner}, limits);
  reader.conversions(inputs);
  return reader.single(block, item);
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
  reader.conversions(o.fbxs);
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
  reader.conversions(o.fbxs);
  reader.search = &o;
  return {reader.tasks(task, std::move(events)), std::move(reader.stats)};
}
BlockSearchResult search_block_members(const Scene &s, Id block,
                                       const SelectionSearchOptions &o) {
  MembershipReader reader({&s}, o.limits);
  reader.search = &o;
  return reader.block_members(block);
}
BlockSearchResult search_block_members(const Project &p, Id owner, Id block,
                                       const SelectionSearchOptions &o) {
  MembershipReader reader({nullptr, &p, owner}, o.limits);
  reader.conversions(o.fbxs);
  reader.search = &o;
  return reader.block_members(block);
}

#include "animator.inc"
#include "clash_targets.inc"
#include "timeliner_targets.inc"
#include "saved_materials.inc"
#include "material_overlay.inc"
} // namespace nwd
