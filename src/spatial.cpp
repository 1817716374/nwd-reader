#include <nwd/spatial.hpp>
#include "logical_box.hpp"
#include "spatial_rules.hpp"
#include "fragment_bounds.hpp"

namespace nwd {
using detail::require;

struct SpatialIndex::GraphTree {
  SpatialHierarchy hierarchy;
  std::vector<Id> source;
};

SpatialIndex SpatialIndex::for_graph(const Scene &scene, Id model, Id graph,
                                     uint64_t max_records) {
  require(model < scene.models.size(), "spatial model index");
  const auto &m = scene.models[model];
  require(scene.version >= 28 && m.fragment_version == scene.version &&
              graph < m.graphs.size(),
          "spatial graph context");
  const auto &g = m.graphs[graph];
  const auto count =
      uint64_t(g.spatial_child_lists.size()) + g.spatial_children.size();
  require(!g.spatial_child_lists.empty(), "missing tagged spatial lists");
  require(count <= max_records && count < none &&
              m.instances.size() <= max_records && m.instances.size() < none &&
              g.spatial_child_edges.size() == g.spatial_children.size(),
          "spatial graph record limit or edge count");
  auto data = std::make_shared<GraphTree>();
  auto &tree = data->hierarchy;
  tree.model = model;
  tree.associations_verified = true;
  tree.nodes.reserve(count);
  data->source.reserve(count);
  // The reader reserves a contiguous edge range before descending into
  // each list. Child records themselves are in preorder, one per edge.
  Id next = 0;
  size_t edge = 0;
  auto visit = [&](auto &&self, Id parent, uint32_t first, uint32_t n,
                   unsigned depth) -> void {
    require(depth < 512 && first == edge &&
                uint64_t(first) + n <= g.spatial_child_edges.size(),
            "spatial graph list extent");
    edge += n;
    Id previous = none;
    for (Id j = 0; j < n; ++j) {
      const Id child = g.spatial_child_edges[first + j];
      require(child == next && child < g.spatial_children.size(),
              "spatial graph child order");
      ++next;
      const auto &c = g.spatial_children[child];
      detail::check_spatial_tag(scene.version, tree.nodes[parent].type, c.tag);
      const Id id = static_cast<Id>(tree.nodes.size());
      if (previous == none)
        tree.nodes[parent].first_child = id;
      else
        tree.nodes[previous].next_sibling = id;
      previous = id;
      tree.nodes.push_back({c.tag, parent});
      data->source.push_back(child);
      if (c.tag == 1 || c.tag == 4) {
        require(c.stream_table_index && !c.child_count,
                "spatial graph shape fields");
        tree.nodes[id].fragment = *c.stream_table_index;
      } else {
        require(!c.stream_table_index, "spatial graph group fields");
        self(self, id, c.first_child, c.child_count, depth + 1);
      }
    }
  };
  Id last = none;
  for (const auto &list : g.spatial_child_lists) {
    require(list.owner < g.objects.size() &&
                (last == none || list.owner > last),
            "spatial graph list owner");
    last = list.owner;
    const auto type = g.objects[list.owner].type;
    require(type == 1 || type == 2, "spatial graph list type");
    const Id root = static_cast<Id>(tree.nodes.size());
    tree.nodes.push_back({type == 1 ? 3u : 2u});
    data->source.push_back(list.owner);
    visit(visit, root, list.first_child, list.child_count, 1);
  }
  require(next == g.spatial_children.size(), "unvisited spatial children");
  detail::bind_native_fragment_slots(m, scene.version, tree);
  return SpatialIndex(scene, model, graph, std::move(data), max_records);
}

SpatialIndex::SpatialIndex(const Scene &scene, Id model, Id block,
                           uint64_t max_records)
    : SpatialIndex(scene, model, block, nullptr, max_records) {}

SpatialIndex::SpatialIndex(const Scene &scene, Id model, Id source,
                           std::shared_ptr<const GraphTree> data,
                           uint64_t max_records)
    : scene_(&scene), model_(model), block_(data ? none : source),
      graph_(data ? source : none), graph_tree_(std::move(data)) {
  require(model < scene.models.size(), "spatial model index");
  const auto &m = scene.models[model];
  if (graph_tree_) {
    tree_ = &graph_tree_->hierarchy;
    size_ = tree_->nodes.size();
  } else if (block_ == none) {
    require(m.inline_partition && m.inline_projection && !m.graphs.empty(),
            "missing inline spatial projection");
    size_ = m.inline_partition->spatial_occurrences.size();
    require(m.inline_projection->spatial_instances.size() == size_,
            "inline spatial projection size");
  } else {
    require(scene.products && block_ < scene.products->blocks.size(),
            "missing spatial product block");
    const auto &b = scene.products->blocks[block_];
    tree_ = std::get_if<SpatialHierarchy>(&b.value);
    require(b.status == ProductStatus::decoded && tree_ &&
                tree_->associations_verified && tree_->model == model,
            "spatial block not bound to this model");
    size_ = tree_->nodes.size();
    require(size_ != 0, "missing spatial root");
  }
  require(size_ <= max_records && size_ < none &&
              m.instances.size() <= max_records && m.instances.size() < none,
          "spatial index record limit");
  // Build the reverse table in two linear passes. Fill from the back so
  // offsets become the final starts without another array of write cursors.
  offsets_.resize(m.instances.size() + 1);
  for (Id i = 0; i < size_; ++i) {
    const auto occ = at(i);
    require(occ.parent == none || occ.parent < i, "spatial parent order");
    if (tree_) {
      if (!graph_tree_)
        require((i == 0) == (occ.parent == none), "spatial root order");
      detail::check_spatial_tag(
          scene.version,
          occ.parent == none ? none : tree_->nodes[occ.parent].type,
          tree_->nodes[i].type);
    }
    if (occ.instance != none)
      ++offsets_[occ.instance];
    else if (occ.is_fragment())
      ++unbound_;
  }
  Id total = 0;
  for (auto &end : offsets_) {
    total += end;
    end = total;
  }
  occurrences_.resize(total);
  for (Id i = static_cast<Id>(size_); i;) {
    --i;
    Id instance = none;
    if (tree_) {
      const auto &n = tree_->nodes[i];
      if (auto slot = n.partition_fragment_slot())
        instance = tree_->instance_for_fragment_slot(*slot).value_or(none);
    } else
      instance = m.inline_projection->spatial_instances[i];
    if (instance != none)
      occurrences_[--offsets_[instance]] = i;
  }
}

SpatialOccurrence SpatialIndex::at(Id occurrence) const {
  require(occurrence < size_, "spatial occurrence index");
  const auto &m = scene_->models[model_];
  SpatialOccurrence out;
  if (tree_) {
    const auto &n = tree_->nodes[occurrence];
    out.kind = static_cast<SpatialKind>(n.type);
    out.parent = n.parent;
    if (graph_tree_) {
      if (n.parent == none)
        out.list_owner = graph_tree_->source[occurrence];
      else
        out.spatial_child = graph_tree_->source[occurrence];
    }
    if (auto slot = n.partition_fragment_slot()) {
      out.slot = *slot;
      out.instance = tree_->instance_for_fragment_slot(*slot).value_or(none);
    }
  } else {
    const auto &p = m.inline_partition->spatial_occurrences[occurrence];
    out.parent = p.parent;
    out.object = p.object;
    require(p.object < m.graphs[0].objects.size(),
            "inline spatial object index");
    switch (m.graphs[0].objects[p.object].type) {
    case 1:
      out.kind = SpatialKind::static_group;
      break;
    case 2:
      out.kind = SpatialKind::static_leaf;
      break;
    case 13:
      out.kind = SpatialKind::shape;
      break;
    default:
      throw Error("inline spatial object type");
    }
    out.instance = m.inline_projection->spatial_instances[occurrence];
  }
  if (out.instance != none) {
    require(out.is_fragment() && out.instance < m.instances.size(),
            "spatial instance index");
    const auto &instance = m.instances[out.instance];
    out.path = instance.path;
    out.geometry_reference = instance.geometry_reference;
  }
  return out;
}

std::span<const Id> SpatialIndex::occurrences(Id instance) const & {
  require(instance < offsets_.size() - 1, "spatial reverse instance index");
  return std::span<const Id>(occurrences_)
      .subspan(offsets_[instance], offsets_[instance + 1] - offsets_[instance]);
}

std::optional<SpatialAttachments> SpatialIndex::attachments() const {
  const auto &m = scene_->models[model_];
  if (!tree_ || !tree_->fragment_slots_verified || unbound_ ||
      m.fragment_wire_ids.size() != m.instances.size())
    return std::nullopt;
  SpatialAttachments out;
  // The ordinary reverse index already knows the earliest occurrence per
  // slot. Only aliased streams need to combine these across slots.
  std::vector<Id> first;
  if (!m.fragment_aliases.empty()) {
    first.resize(m.instances.size(), none);
    Id last = none;
    for (const auto &alias : m.fragment_aliases) {
      require(alias.definition < alias.instance &&
                  alias.instance < m.instances.size() &&
                  (last == none || last < alias.instance) &&
                  m.fragment_wire_ids[alias.definition] ==
                      m.fragment_wire_ids[alias.instance],
              "invalid spatial fragment alias");
      last = alias.instance;
      const auto refs = occurrences(alias.instance);
      if (!refs.empty())
        first[alias.definition] =
            std::min(first[alias.definition], refs.front());
    }
    for (const auto &alias : m.fragment_aliases) {
      const auto refs = occurrences(alias.definition);
      auto &origin = first[alias.definition];
      if (!refs.empty())
        origin = std::min(origin, refs.front());
      first[alias.instance] = origin;
    }
  }
  for (Id i = 0; i < size_; ++i) {
    const auto &node = tree_->nodes[i];
    const auto slot = node.partition_fragment_slot();
    if (!slot)
      continue;
    const Id instance = tree_->fragment_instances[*slot];
    const Id origin = !first.empty() && first[instance] != none
                          ? first[instance]
                          : occurrences_[offsets_[instance]];
    require(origin <= i, "missing spatial fragment definition");
    if (origin == i) {
      ++out.distinct_shapes;
      continue;
    }
    // Static leaves call SetChildren after reading the entire child list.
    // Single leaves and direct shapes wrapped by static groups attach now.
    if (node.parent == tree_->nodes[origin].parent && node.parent != none &&
        tree_->nodes[node.parent].type == 2) {
      ++out.same_leaf_repeats;
      continue;
    }
    const Id definition = m.fragment_source(instance)->definition;
    out.first_conflict = SpatialAttachmentConflict{origin, i, definition};
    break;
  }
  return out;
}

std::vector<LogicalBox> SpatialIndex::bounds() const {
  return boxes(nullptr, none);
}
std::vector<LogicalBox> SpatialIndex::bounds(const Project &p, Id node) const {
  require(node < p.nodes.size(), "spatial project node");
  const auto &n = p.nodes[node];
  require(n.source < p.sources.size() && n.model == model_ &&
              p.sources[n.source].scene.get() == scene_,
          "spatial project occurrence does not share the indexed model");
  return boxes(&p, node);
}

std::vector<LogicalBox> SpatialIndex::boxes(const Project *project,
                                            Id node) const {
  using namespace detail;
  const auto &m = scene_->models[model_];
  bool placed = true;
  if (project) {
    placed = m.meters_per_unit > 0 && std::isfinite(m.meters_per_unit);
    for (Id j = node; j != none; j = project->nodes[j].parent) {
      const auto &n = project->nodes[j];
      require(n.parent == none || n.parent < j, "spatial placement cycle");
      placed &= n.placement_supported && n.status == "loaded";
    }
  }
  std::vector<LogicalBox> out(size_);
  for (Id i = static_cast<Id>(size_); i;) {
    --i;
    const auto occ = at(i);
    auto &box = out[i];
    if (occ.is_fragment()) {
      if (!placed || occ.instance == none)
        box = unavailable_box();
      else {
        const auto &inst = m.instances[occ.instance];
        box = reference_box(m, inst);
        if (box.status == LogicalBoxStatus::available) {
          try {
            const auto transform =
                project ? project_world_matrix(*project, node, occ.instance)
                        : world_matrix(m, inst);
            box = transform_box(box, transform);
          } catch (const Error &) {
            box = unavailable_box();
          }
        }
      }
    }
    if (occ.parent != none)
      extend_box(out[occ.parent], box);
  }
  return out;
}
} // namespace nwd
