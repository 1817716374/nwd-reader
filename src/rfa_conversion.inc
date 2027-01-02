// Included in rfa.cpp to share the bounded graph, topology and assembly
// readers.
namespace {
using ConversionStatus = RfaConversionGroup::Status;
constexpr double conversion_tolerance = 1e-6; // metres
RfaMatrix metric_frame(RfaMatrix m, double scale) {
  check(scale > 0 && std::isfinite(scale), "invalid conversion units");
  for (unsigned i = 0; i < 16; i++)
    if (i % 4 != 3)
      m[i] *= scale;
  finite_matrix(m);
  return m;
}
std::optional<double> box_error(const LogicalBox &a, const LogicalBox &b) {
  if (a.status != LogicalBoxStatus::available ||
      b.status != LogicalBoxStatus::available)
    return {};
  double worst = 0;
  for (int i = 0; i < 6; ++i) {
    double diff = std::abs(a.bounds[i] - b.bounds[i]);
    if (!std::isfinite(diff))
      return {};
    worst = std::max(worst, diff);
  }
  return worst;
}
struct ConversionStyle {
  std::vector<Id> faces;
  LogicalBox edges, extrema;
};
using ConversionStyles = std::map<Id, ConversionStyle>;
void extend_sample(LogicalBox &box, const RfaMatrix &m, const Point3 &v) {
  Point3 q{};
  for (unsigned i = 0; i < 3; ++i)
    q[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i];
  for (auto x : q)
    check(std::isfinite(x), "invalid RFA converted point");
  detail::extend_box(
      box, {LogicalBoxStatus::available, {q[0], q[1], q[2], q[0], q[1], q[2]}});
}
// Only use the full parameter rectangle for a simple trim with all four
// sides present, including the intermediate samples on each side.
bool rectangular_trim(const RfaTopology &t, const RfaFace &face,
                      const RfaSurface &s) {
  using K = RfaTopology::Index::Kind;
  if (face.first_loop == none || !face.regions.empty())
    return false;
  auto li = t.by_object.at(face.first_loop);
  if (li.kind != K::loop)
    return false;
  auto &loop = t.loops.at(li.index);
  if (loop.open || !loop.closed_chain || loop.next_loop != none ||
      loop.ordered.size() != 4)
    return false;
  auto &b = s.envelope;
  constexpr double eps = 1e-9;
  for (int j = 0; j < 2; j++)
    if (!(b[j] + 2 * eps < b[2 + j] &&
          b[2 + j] - b[j] <= 2 * std::numbers::pi + eps &&
          std::abs(b[j]) < 1e5))
      return false;
  unsigned mask = 0;
  for (auto [id, side] : loop.ordered) {
    auto &edge = t.edges.at(t.by_object.at(id).index);
    auto &a = edge.endpoints[0][side], &z = edge.endpoints[1][side];
    if (edge.faces[side] != face.object)
      return false;
    for (unsigned i = 0; i < 4; i++) {
      auto j = i % 2, k = 1 - j;
      auto on_side = [&](const auto &p) {
        return std::abs(p[j] - b[i]) <= eps && p[k] >= b[k] - eps &&
               p[k] <= b[k + 2] + eps;
      };
      if (!on_side(a) || !on_side(z) ||
          std::abs(std::min(a[k], z[k]) - b[k]) > eps ||
          std::abs(std::max(a[k], z[k]) - b[k + 2]) > eps)
        continue;
      for (auto &pair : edge.interior)
        if (!on_side(pair[side]))
          return false;
      mask |= 1u << i;
    }
  }
  return mask == 15;
}
template <class F>
void angular_candidates(double lo, double hi, double a, double b, F use) {
  use(lo);
  use(hi);
  if (a == 0 && b == 0)
    return;
  constexpr double pi = std::numbers::pi;
  double first = std::atan2(b, a);
  first += std::ceil((lo - first) / pi) * pi;
  for (unsigned k = 0; k < 3; k++) {
    double x = first + k * pi;
    if (x > lo && x < hi)
      use(x);
  }
}
void revolution_extrema(const RfaTopology &t, const RfaFace &face,
                        const RfaMatrix &m, LogicalBox &box) {
  using K = RfaTopology::Index::Kind;
  if (face.surface == none)
    return;
  auto si = t.by_object.at(face.surface);
  if (si.kind != K::surface)
    return;
  auto &s = t.surfaces.at(si.index);
  if (s.kind != RfaSurface::Kind::revolution || s.profiles[0] == none)
    return;
  auto pi = t.by_object.at(s.profiles[0]);
  if (pi.kind != K::profile)
    return;
  auto &p = t.profiles.at(pi.index);
  if ((p.kind != RfaProfile::Kind::arc &&
       p.kind != RfaProfile::Kind::ellipse) ||
      !rectangular_trim(t, face, s))
    return;
  auto [u0, v0, u1, v1] = s.envelope;
  // Project onto each metric axis. At fixed v the radial term is
  // A cos(u)+B sin(u). For every candidate u the profile is sinusoidal in v.
  for (unsigned i = 0; i < 3; ++i) {
    auto dot = [&](const Point3 &x) {
      return m[i] * x[0] + m[i + 4] * x[1] + m[i + 8] * x[2];
    };
    double a = dot(s.x_axis), b = dot(s.y_axis), c = dot(s.z_axis);
    angular_candidates(u0, u1, a, b, [&](double u) {
      double d = a * std::cos(u) + b * std::sin(u);
      auto project = [&](const Point3 &x) { return d * x[0] + c * x[2]; };
      angular_candidates(v0, v1, p.radii[0] * project(p.x_axis),
                         p.radii[1] * project(p.y_axis), [&](double v) {
                           extend_sample(box, m, surface_point(t, s, {u, v}));
                         });
    });
  }
}
ConversionStyles conversion_styles(const RfaTopology &t,
                                   const RfaMatrix &matrix, Budget &budget) {
  ConversionStyles out;
  budget.take(t.faces.size(), sizeof(ConversionStyle) + sizeof(Id) + 64);
  for (auto &face : t.faces) {
    auto &style = out[face.render_style];
    style.faces.push_back(face.object);
    revolution_extrema(t, face, matrix, style.extrema);
  }
  for (auto &edge : t.edges)
    for (unsigned side = 0; side < 2; ++side) {
      if (edge.faces[side] == none)
        continue;
      auto &face = t.faces.at(t.by_object.at(edge.faces[side]).index);
      auto &style = out.at(face.render_style);
      budget.take(edge.interior.size() + 2);
      for (Id i = 0; i < edge.interior.size() + 2; i++) {
        auto v = rfa_edge_point(t, edge.object, i, side);
        if (!v) {
          style.edges = detail::unavailable_box();
          break;
        }
        extend_sample(style.edges, matrix, *v);
      }
    }
  for (auto &[id, style] : out)
    detail::extend_box(style.extrema, style.edges);
  return out;
}

} // namespace
#include "rfa_triangles.inc"
namespace {
struct ConversionRoot {
  RfaAssembly assembly;
  std::map<Id, ConversionStyles> styles;
  bool consistent = false;
};
struct SourceMaterial {
  Id element = none;
  std::u16string name;
  std::unique_ptr<RfaProperties> properties;
};
RfaProperties read_material_record(const RfaData &data, const RfaElement &e,
                                   Budget &budget) {
  PropertyReader reader{{data, e.records[1], {}, budget}};
  reader.read_graph();
  check(reader.result.graph.objects.front().class_id == e.class_id,
        "RFA material class mismatch");
  reader.project(e.id);
  budget = reader.b;
  return std::move(reader.result);
}
struct ConversionContext {
  const RfaData &data;
  const Model &m;
  const ModelIndex &index;
  const NodeGuidIndex &guids;
  const std::vector<LogicalPathBounds> &boxes;
  RfaConversion &out;
  Budget &budget;
  const RfaDocument &doc;
  std::map<Id, ConversionRoot> roots;
  std::map<Id, SourceMaterial> materials;
  bool retain_materials = false;

  bool guid_equal(Id path, const RfaGuid &expected) const {
    auto g = guids.resolve(out.model, path);
    return g.status == NodeGuidStatus::resolved && *g.guid == expected &&
           expected != RfaGuid{};
  }
  void saved_links(const Project &project, const NwfData &nwf, double meters) {
    std::map<Id, Id> paths;
    auto transform = detail::matrix4::multiply(
        out.merged_to_owner,
        metric_frame(detail::matrix4::identity(), m.meters_per_unit));
    for (Id i = 0; i < project.rfa_targets.size(); ++i) {
      auto &target = project.rfa_targets[i];
      if (target.node != out.node)
        continue;
      budget.take(1, sizeof(RfaConversionLink) + 64);
      auto &link = out.links.emplace_back();
      link.target = i;
      auto &saved = nwf.paths.at(target.link);
      Id parent = 0;
      if (target.parent != none) {
        auto it = paths.find(target.parent);
        if (it == paths.end() || saved.type == 32)
          continue;
        parent = it->second;
      } else if (saved.type != 32 || saved.parent != 0)
        continue;
      auto children = detail::path_children(m, index, parent, saved);
      if (children.size() != 1)
        continue;
      auto path = children.front();
      if ((!parent && path != out.file_path) ||
          !detail::match_path_fields(saved, m, path, index, false) ||
          ((saved.flags & 512) && !guid_equal(path, saved.guid)))
        continue;
      if (saved.bounds_bit16) {
        LogicalBox box{LogicalBoxStatus::available, *saved.bounds_bit16};
        for (double &v : box.bounds)
          v *= meters;
        link.bounds_error = box_error(
            box, detail::transform_box(boxes.at(path).path, transform));
        if (!link.bounds_error || *link.bounds_error > conversion_tolerance)
          continue;
      }
      link.path = path;
      paths.emplace(i, path);
    }
  }
  const std::u16string &material_name(Id id) {
    if (auto it = materials.find(id); it != materials.end())
      return it->second.name;
    budget.take(1, sizeof(SourceMaterial) + 64);
    auto &entry = materials[id];
    auto &name = entry.name;
    auto link = rfa_material_link(data, 0, 0, id);
    if (link.status != RfaMaterialLink::Status::resolved)
      return name;
    RfaAssembly material;
    material.definitions.push_back({link.element, {}});
    if (!equal_definitions(data, material, budget))
      return name;
    const auto &e = doc.elements.at(link.element);
    auto properties = read_material_record(data, e, budget);
    if (properties.material) {
      if (retain_materials) {
        budget.bytes(properties.material->name.size() * sizeof(char16_t));
        name = properties.material->name;
        entry.element = link.element;
        budget.bytes(sizeof(RfaProperties));
        entry.properties =
            std::make_unique<RfaProperties>(std::move(properties));
      } else
        name = std::move(properties.material->name);
    }
    return name;
  }
  ConversionStatus identify(RfaConversionGroup &g) {
    using S = ConversionStatus;
    std::vector<std::pair<Id, Id>> chain;
    for (Id id = g.path; id != out.file_path; id = m.paths.at(id).parent) {
      budget.take(1, sizeof(std::pair<Id, Id>));
      Id entity = none;
      for (auto ref : path_object(m, id).attributes) {
        if (ref.object == none) {
          if (m.paged_metadata && ref.graph >= 2 &&
              (ref.graph - 2 >= m.paged_metadata->pages.size() ||
               m.paged_metadata->pages[ref.graph - 2].status !=
                   PropertyPage::Status::decoded))
            return S::unresolved;
          continue;
        }
        auto &a = resolve_object(m, ref);
        if ((a.type != 64 && a.type != 66 && a.type != 67) ||
            !((a.flags >> 24) & 1))
          continue;
        if (entity != none)
          return S::ambiguous;
        if (a.type != 66 || a.wide.empty() || a.wide.front() >= none)
          return S::unresolved;
        entity = static_cast<Id>(a.wide.front());
      }
      if (entity != none)
        chain.emplace_back(id, entity);
    }
    if (chain.empty())
      return S::unresolved;
    g.root_path = chain.back().first;
    g.root_entity = chain.back().second;
    g.entity = chain.front().second;
    auto expected = rfa_element_guid(data, g.root_entity);
    if (!expected || !guid_equal(g.root_path, *expected))
      return S::identity_conflict;
    auto root = lookup(doc, g.root_entity);
    if (root.ambiguous)
      return S::ambiguous;
    if (root.index == none)
      return S::unresolved;
    auto [it, inserted] = roots.try_emplace(root.index);
    auto &cache = it->second;
    auto &assembly = cache.assembly;
    if (inserted) {
      budget.bytes(sizeof(ConversionRoot) + 64);
      assembly = read_assembly(data, 0, 0, root.index, budget);
      cache.consistent = equal_definitions(data, assembly, budget);
    }
    if (!cache.consistent)
      return S::revision_conflict;
    Id frame = 0;
    for (size_t j = chain.size() - 1; j > 0; --j) {
      auto [path, id] = chain[j - 1];
      auto guid = guids.resolve(out.model, path);
      if (guid.status != NodeGuidStatus::no_index) {
        auto native = rfa_element_guid(data, id);
        if (!native || guid.status != NodeGuidStatus::resolved ||
            *guid.guid != *native)
          return S::identity_conflict;
      }
      if (id == chain[j].second)
        continue;
      Id next = none;
      budget.take(assembly.frames.size());
      for (Id k = 1; k < assembly.frames.size(); ++k) {
        auto &child = assembly.frames[k];
        if (assembly.occurrences.at(child.placement).frame != frame)
          continue;
        if (doc.elements.at(assembly.definitions.at(child.definition).element)
                .id != id)
          continue;
        if (next != none)
          return S::ambiguous;
        next = k;
      }
      if (next == none)
        return S::unresolved;
      frame = next;
    }
    g.frame = frame;
    auto &f = assembly.frames.at(frame);
    auto [entry, fresh] = cache.styles.try_emplace(frame);
    auto &styles = entry->second;
    if (fresh)
      styles = conversion_styles(
          assembly.definitions.at(f.definition).topology,
          detail::matrix4::multiply(out.to_merged, f.to_root), budget);
    bool direct = chain.front().first == g.path;
    if (direct && styles.size() != 1)
      return S::material_unresolved;
    std::optional<std::u16string> name;
    if (!direct) {
      auto &o = path_object(m, g.path);
      if (o.name == none || m.paths.at(g.path).parent != chain.front().first)
        return S::material_unresolved;
      auto &graph = m.graphs.at(path_reference(m, g.path).graph);
      const auto &text = resolve_string(graph, o.name);
      budget.bytes(text.size() * sizeof(char16_t));
      name = detail::search_utf16(text, text.size());
      if (!name || name->empty())
        return S::material_unresolved;
    }
    Id match = none;
    for (auto &[id, style] : styles) {
      budget.take(1);
      auto &candidate = material_name(id);
      if (candidate.empty() || (name && *name != candidate))
        continue;
      if (match != none)
        return S::ambiguous;
      match = id;
    }
    if (match == none)
      return S::material_unresolved;
    g.material = match;
    auto &style = styles.at(match);
    budget.take(style.faces.size(), sizeof(Id));
    g.faces = style.faces;
    auto box = detail::transform_box(
        boxes.at(g.path).path,
        metric_frame(detail::matrix4::identity(), m.meters_per_unit));
    g.edge_error = box_error(box, style.edges);
    g.bounds_error = box_error(box, style.extrema);
    if (!g.bounds_error || !g.edge_error)
      return S::bounds_unavailable;
    return *g.bounds_error <= conversion_tolerance ? S::corroborated
                                                   : S::bounds_differ;
  }
  void groups() {
    std::vector<Id> stack{out.file_path};
    while (!stack.empty()) {
      auto path = stack.back();
      stack.pop_back();
      auto children = index.children(path);
      budget.take(children.size(), sizeof(Id));
      for (auto id : children)
        if (path_object(m, id).type != 32)
          stack.push_back(id);
      auto instances = index.instances(path);
      if (instances.empty())
        continue;
      budget.take(1, sizeof(RfaConversionGroup));
      budget.take(instances.size(), sizeof(Id));
      auto &g = out.groups.emplace_back();
      g.path = path;
      g.instances.assign(instances.begin(), instances.end());
      if (children.empty())
        g.status = identify(g);
    }
    // A split or duplicated material branch cannot be attributed to a
    // single leaf by comparing that leaf with the entire style.
    std::map<std::array<Id, 3>, Id> seen;
    for (Id i = 0; i < out.groups.size(); ++i) {
      auto &g = out.groups[i];
      if (g.material == none)
        continue;
      budget.bytes(64);
      auto [it, first] =
          seen.emplace(std::array<Id, 3>{g.root_path, g.frame, g.material}, i);
      if (!first)
        g.status = out.groups[it->second].status = ConversionStatus::ambiguous;
    }
    std::sort(out.groups.begin(), out.groups.end(),
              [](auto &a, auto &b) { return a.path < b.path; });
  }
};
} // namespace

#include "rfa_materials.inc"
struct detail::RfaConversionSource {
  static void bind(RfaConversion &c, const ProjectNode &n, const RfaData &s,
                   const Model &m) {
    c.occurrence_ = &n;
    c.source_ = &s;
    c.merged_ = &m;
  }
};
bool RfaConversion::refers_to(const Project &p, const Scene &s) const noexcept {
  if (node >= p.nodes.size() || model >= s.models.size())
    return false;
  auto &n = p.nodes[node];
  return &n == occurrence_ && n.source < p.sources.size() && source_ &&
         p.sources[n.source].rfa.get() == source_ && &s.models[model] == merged_;
}

static RfaConversion convert_family(const Project &project, Id node,
                                    const Scene &merged, Id model,
                                    const Options &options,
                                    std::vector<RfaFragmentFaces> *fragments,
                                    RfaMaterialMap *materials = nullptr) {
  using namespace detail::matrix4;
  using S = RfaConversion::Status;
  RfaConversion out;
  out.node = node;
  out.model = model;
  auto &child = project.nodes.at(node);
  auto &m = merged.models.at(model);
  if (child.parent == none || child.source == none || child.reference == none ||
      m.paths.empty() || m.missing_partition() || !merged.products)
    return out;
  auto &data = project.sources.at(child.source).rfa;
  auto &owner = project.sources.at(project.nodes.at(child.parent).source).nwf;
  if (!data || !owner || !data->diagnostics.empty() ||
      data->partitions.empty() || data->partitions[0].documents.empty())
    return out;
  auto &ref = owner->references.at(child.reference);
  if (ref.plugin != "LcNwcLoaderPlugin:lcldrevit" || !(ref.load_flags & 2) ||
      (ref.load_flags & ~3u) || ref.orientation_flag)
    return out;
  Budget budget{options.max_objects, options.max_decoded_chunk};
  budget.take(m.paths.size(), sizeof(LogicalPathBounds) + 8 * sizeof(Id));
  budget.take(m.instances.size(), sizeof(Id));
  budget.take(merged.models.size(), 128);
  budget.take(merged.products->chunks.size(), 64);
  ModelIndex index(m);
  NodeGuidIndex guids(merged);
  for (Id path : index.children(0)) {
    if (path_object(m, path).type != 32)
      continue;
    auto g = guids.resolve(model, path);
    if (g.status != NodeGuidStatus::resolved || *g.guid == RfaGuid{} ||
        (*g.guid != ref.source_guid && *g.guid != ref.reference_guid))
      continue;
    budget.take(owner->references.size());
    if (out.file_path != none ||
        std::any_of(owner->references.begin(), owner->references.end(),
                    [&](const auto &r) {
                      return &r != &ref && (*g.guid == r.source_guid ||
                                           *g.guid == r.reference_guid);
                    })) {
      out.file_path = none;
      out.status = S::ambiguous_file;
      return out;
    }
    out.file_path = path;
  }
  if (out.file_path == none) {
    out.status = S::missing_file;
    return out;
  }
  auto file = detail::rfa_file_frame(m, out.file_path);
  if (!file)
    return out;
  double meters = detail::grid_unit_meters(owner->linear_units);
  out.to_merged = metric_frame(*file, m.meters_per_unit);
  out.to_owner = metric_frame(
      detail::reference_unit_transform(3, identity(), ref, owner->linear_units)
          .matrix,
      meters);
  (void)inverse(out.to_owner);
  out.merged_to_owner = multiply(out.to_owner, inverse(out.to_merged));
  finite_matrix(out.merged_to_owner);
  auto boxes = logical_bounds(m, index);
  ConversionContext context{
      *data, m,   index,  guids,
      boxes, out, budget, data->partitions.front().documents.front(),
      {},    {}};
  context.retain_materials = materials != nullptr;
  context.saved_links(project, *owner, meters);
  context.groups();
  if (materials)
    collect_materials(context, project, child.parent, *owner, *materials);
  if (fragments) {
    attribution::Jobs jobs;
    for (Id i = 0; i < out.groups.size(); ++i) {
      auto &group = out.groups[i];
      if (group.status != ConversionStatus::corroborated)
        continue;
      auto root = lookup(context.doc, group.root_entity);
      const auto &assembly = context.roots.at(root.index).assembly;
      auto &frame = assembly.frames.at(group.frame);
      jobs.add(group, i, assembly.definitions.at(frame.definition).topology,
               multiply(out.to_merged, frame.to_root), *fragments, budget);
    }
    jobs.run(m, *fragments, budget, options.threads);
  }
  detail::RfaConversionSource::bind(out, child, *data, m);
  out.status = S::indexed;
  return out;
}
RfaMatrix rfa_converted_matrix(const RfaConversion &conversion,
                               const Scene &merged, Id instance) {
  auto &m = merged.models.at(conversion.model);
  auto &item = m.instances.at(instance);
  auto &groups = conversion.groups;
  auto it = std::lower_bound(groups.begin(), groups.end(), item.path,
                             [](auto &g, Id path) { return g.path < path; });
  check(conversion.status == RfaConversion::Status::indexed &&
            it != groups.end() && it->path == item.path &&
            it->status == ConversionStatus::corroborated &&
            std::binary_search(it->instances.begin(), it->instances.end(),
                               instance),
        "unverified RFA converted instance");
  auto matrix = detail::matrix4::multiply(
      conversion.merged_to_owner,
      metric_frame(world_matrix(m, item), m.meters_per_unit));
  finite_matrix(matrix);
  return matrix;
}

RfaConversion rfa_conversion(const Project &project, Id node,
                             const Scene &merged, Id model,
                             const Options &options) {
  return convert_family(project, node, merged, model, options, nullptr);
}
RfaTriangleMap rfa_triangle_map(const Project &project, Id node,
                                const Scene &merged, Id model,
                                const Options &options) {
  RfaTriangleMap result;
  result.conversion =
      convert_family(project, node, merged, model, options, &result.fragments);
  return result;
}

RfaMaterialMap rfa_material_map(const Project &project, Id node,
                                const Scene &merged, Id model,
                                const Options &options) {
  RfaMaterialMap result;
  result.conversion =
      convert_family(project, node, merged, model, options, nullptr, &result);
  return result;
}
