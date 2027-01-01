#include "nwd/rcp_views.hpp"
#include "rcp_geometry_internal.hpp"
#include <algorithm>

namespace nwd {
namespace {
using namespace detail::rcp_geometry;
using detail::require;
using P = RcpSelectionPoint;
using R = RcpFilterResult;
using Op = RcpOperationNode::Operation;
using Link = RcpIdentityLinkStatus;
using Source = RcpPointRegion::Source;
constexpr unsigned slots = 512;
static P registered_position(const std::array<double, 16> &matrix,
                             P p) noexcept {
  const auto &[x, y, z] = p;
  P result;
  for (unsigned i = 0; i < 3; ++i)
    result[i] =
        matrix[i] * x + matrix[i + 4] * y + matrix[i + 8] * z + matrix[i + 12];
  return result;
}
struct Program {
  enum class Action { literal, test, combine, skip, gate };
  struct Instruction {
    Action action;
    unsigned dest;
    Id value = none; // leaf index or jump target
    Op op = Op::unknown;
    R constant = R::unknown;
  };
  std::vector<Instruction> code;
  std::vector<RcpSelectionFilter> leaves;
  template <bool Box> R run(P a, P b = {}) const noexcept {
    if constexpr (Box) {
      if (!valid_box(a, b))
        return R::unknown;
    } else if (!valid_point(a))
      return R::unknown;
    if (code.empty())
      return R::outside;
    R results[slots];
    for (size_t pc = 0; pc < code.size();) {
      const auto &i = code[pc++];
      auto &out = results[i.dest];
      switch (i.action) {
      case Action::literal:
        out = i.constant;
        break;
      case Action::test:
        if constexpr (Box)
          out = leaves[i.value].box(a, b);
        else
          out = leaves[i.value].point(a);
        break;
      case Action::skip:
        if (out == i.constant) {
          pc = i.value;
          if (i.op == Op::subtract)
            out = R::outside;
        }
        break;
      case Action::combine:
        // Binary nodes visit right first. Composite lists visit children
        // in SelectionOrder and keep the accumulator on the left.
        out = i.value ? RcpOperationNode::apply(i.op, results[i.dest + 1], out)
                      : RcpOperationNode::apply(i.op, out, results[i.dest + 1]);
        break;
      case Action::gate:
        if constexpr (!Box)
          out = RcpOperationNode::apply(Op::intersect, out, i.constant);
        break;
      }
    }
    return results[0];
  }
};
struct Compiler {
  const RcpSelectionIndex &idx;
  Id runtime;
  RcpRegionOptions opt;
  std::vector<RcpFilterIssue> &issues;
  Id tree = none;
  Program program;
  using Action = Program::Action;
  Compiler(const RcpSelectionIndex &index, Id scan, RcpRegionOptions options,
           std::vector<RcpFilterIssue> &errors)
      : idx(index), runtime(scan), opt(options), issues(errors) {
    require(runtime == none ||
                runtime < idx.project.project().voxel_tree_runtime().size(),
            "invalid RCP runtime index");
  }
  Id emit(Program::Instruction i) {
    require(opt.max_instructions && program.code.size() < none - 1,
            "RCP filter instruction limit");
    --opt.max_instructions;
    program.code.push_back(i);
    return static_cast<Id>(program.code.size() - 1);
  }
  void fail(unsigned slot, Id node, Id sel, const char *message) {
    issues.push_back({tree, node, sel, message});
    emit({Action::literal, slot});
  }
  void selection(Id id, Id node, unsigned slot, unsigned depth) {
    require(slot < slots && depth < slots, "RCP selection nesting limit");
    if (id >= idx.selections.size())
      return fail(slot, node, id, "invalid RCP selection link");
    const auto &s = idx.selections[id];
    if (s.operation_node != node || s.clip != none)
      return fail(slot, node, id, "invalid RCP operation selection owner");
    if (s.kind != RcpSelection::Kind::multi) {
      try {
        program.leaves.emplace_back(idx, id, runtime, opt.octrees);
      } catch (const Error &e) {
        return fail(slot, node, id, e.what());
      }
      if (const auto *constraints = program.leaves.back().constraints();
          constraints && constraints->scan_status() == R::unknown)
        issues.push_back(
            {tree, node, id, "unresolved RCP leaf scan membership"});
      const auto &g = program.leaves.back().geometry();
      if (auto oct = g.octree()) {
        opt.octrees.max_elements -= oct->words().size();
        for (auto shape : s.shapes) {
          require(shape < idx.shapes.size(), "invalid RCP octree link");
          const auto &sh = idx.shapes[shape];
          if (sh.kind == RcpSelectionShape::Kind::octree) {
            auto bytes = sh.data.value_or("").size();
            require(bytes <= opt.octrees.max_encoded_bytes,
                    "RCP octree byte limit");
            opt.octrees.max_encoded_bytes -= bytes;
          }
        }
      }
      emit({Action::test, slot, static_cast<Id>(program.leaves.size() - 1)});
      return;
    }
    if (s.order_status != RcpSelection::OrderStatus::ordered)
      return fail(slot, node, id, "unresolved RCP composite order");
    emit({Action::literal, slot, none, Op::unknown, R::outside});
    for (Id child : s.ordered_children) {
      if (child <= id || child >= idx.selections.size() ||
          idx.selections[child].parent != id)
        return fail(slot, node, id, "invalid RCP composite child");
      auto op = idx.selections[child].child_operation;
      if (op != Op::unite && op != Op::subtract) {
        fail(slot, node, child, "unknown RCP composite operation");
        continue;
      }
      auto skip = emit({Action::skip, slot, none, Op::unknown,
                        op == Op::unite ? R::inside : R::outside});
      selection(child, node, slot + 1, depth + 1);
      emit({Action::combine, slot, 0, op});
      program.code[skip].value = static_cast<Id>(program.code.size());
    }
    if (runtime != none && opt.check_composite_scan) {
      R status = R::unknown;
      try {
        require(s.properties.size() == 1,
                "missing or ambiguous RCP composite properties");
        status = rcp_selection_scan_status(idx, s.properties.front(), runtime);
        require(status != R::unknown,
                "unresolved RCP composite scan membership");
      } catch (const Error &e) {
        issues.push_back({tree, node, id, e.what()});
      }
      if (status != R::inside)
        emit({Action::gate, slot, none, Op::intersect, status});
    }
  }
  void node(Id id, unsigned slot, unsigned depth) {
    require(slot < slots && depth < slots, "RCP operation nesting limit");
    const auto &n = idx.nodes[id];
    auto op = n.meaning();
    if (op == Op::filter) {
      if (!n.left.empty() || !n.right.empty() || n.filters.size() != 1 ||
          n.selections.size() != 1)
        return fail(slot, id, none, "missing or ambiguous RCP filter");
      auto sid = n.selections[0];
      if (sid >= idx.selections.size() || idx.selections[sid].parent != none ||
          idx.selections[sid].container != n.filters[0])
        return fail(slot, id, sid, "invalid RCP filter owner");
      auto xml = idx.project.project().xml().nodes();
      auto filter = n.filters.front();
      if (filter >= xml.size())
        return fail(slot, id, sid, "invalid RCP filter XML node");
      for (Id c = xml[filter].first_child; c != none; c = xml[c].next_sibling)
        if (xml[c].kind == RcpXmlNodeKind::element &&
            c != idx.selections[sid].xml_node)
          return fail(slot, id, sid, "unrecognized RCP filter sibling");
      return selection(sid, id, slot, depth + 1);
    }
    if (op == Op::unknown || n.left.size() != 1 || n.right.size() != 1 ||
        !n.filters.empty())
      return fail(slot, id, none, "unresolved RCP operation");
    const auto &t = idx.trees[tree];
    auto valid = [&](Id c, RcpOperationNode::Side side) {
      return c > id && c - t.first < t.count && idx.nodes[c].tree == tree &&
             idx.nodes[c].parent == id && idx.nodes[c].side == side;
    };
    auto left = n.left[0], right = n.right[0];
    if (!valid(left, RcpOperationNode::Side::left) ||
        !valid(right, RcpOperationNode::Side::right))
      return fail(slot, id, none, "invalid RCP child node");
    node(right, slot, depth + 1);
    auto skip = emit({Action::skip, slot, none, op,
                      op == Op::intersect ? R::outside : R::inside});
    node(left, slot + 1, depth + 1);
    emit({Action::combine, slot, 1, op});
    program.code[skip].value = static_cast<Id>(program.code.size());
  }
  Program compile(Id id) {
    require(id < idx.trees.size(), "invalid RCP operation tree");
    tree = id;
    program = {};
    const auto &t = idx.trees[id];
    if (t.count == 0 && t.roots.empty()) {
      auto xml = idx.project.project().xml().nodes();
      require(t.xml_node < xml.size(), "invalid RCP tree XML node");
      for (Id c = xml[t.xml_node].first_child; c != none;
           c = xml[c].next_sibling)
        if (xml[c].kind == RcpXmlNodeKind::element) {
          fail(0, none, none, "unknown RCP operation tree content");
          break;
        }
    } else if (t.roots.size() != 1 || !t.count || t.first >= idx.nodes.size() ||
               t.count > idx.nodes.size() - t.first ||
               t.roots.front() != t.first || idx.nodes[t.first].tree != id ||
               idx.nodes[t.first].parent != none)
      fail(0, none, none, "invalid RCP operation tree root");
    else
      node(t.first, 0, 0);
    return std::move(program);
  }
};
std::optional<bool> flag(RcpField f) {
  // Layer records are zero-initialized before reading optional attributes.
  if (!f)
    return false;
  auto v = layer_number(f);
  if (!v)
    return {};
  return *v != 0;
}
} // namespace
struct RcpOperationFilter::Impl {
  std::vector<RcpFilterIssue> errors;
  Program program;
  Impl(const RcpSelectionIndex &idx, Id tree, Id runtime, RcpRegionOptions opt)
      : program(Compiler(idx, runtime, opt, errors).compile(tree)) {}
};
RcpOperationFilter::RcpOperationFilter(const RcpSelectionIndex &idx, Id tree,
                                       Id runtime, RcpRegionOptions opt)
    : impl_(std::make_shared<Impl>(idx, tree, runtime, opt)) {}
std::span<const RcpFilterIssue> RcpOperationFilter::issues() const noexcept {
  return impl_->errors;
}
R RcpOperationFilter::point(P p) const noexcept {
  return impl_->program.run<false>(p);
}
R RcpOperationFilter::box(P a, P b) const noexcept {
  return impl_->program.run<true>(a, b);
}
struct RcpRegionQuery::Impl {
  struct Entry {
    Id layer = none, tree = none, ordinal = none;
    std::optional<uint8_t> code;
    std::optional<bool> visible, removed;
    Program program;
  };
  std::array<RcpLayerLink, 128> links;
  std::vector<RcpFilterIssue> errors;
  std::vector<Entry> users;
  std::optional<bool> default_visible;
  RcpProjectDocument document;
  Id deletion = none, default_layer = none;
  Program erase;
  bool ambiguous_deletion = false, ambiguous_layers = false;
  Impl(const RcpSelectionIndex &idx, Id runtime, RcpRegionOptions opt)
      : links(idx.layers), document(idx.project.project()) {
    Compiler compiler(idx, runtime, opt, errors);
    auto layers = idx.project.project().region_layers();
    std::vector<Id> trees(layers.size(), none);
    auto xml = idx.project.project().xml().nodes();
    auto unique = [&](Id parent, std::string_view name, bool &bad) {
      Id result = none;
      if (parent >= xml.size())
        return result;
      for (Id i = xml[parent].first_child; i != none; i = xml[i].next_sibling)
        if (xml[i].kind == RcpXmlNodeKind::element && xml[i].name == name) {
          if (result != none)
            bad = true;
          result = i;
        }
      return result;
    };
    Id list = unique(idx.project.project().xml().root(),
                     "PointCloudSegmentList", ambiguous_layers);
    ambiguous_deletion = ambiguous_layers;
    auto deletions = unique(list, "DeleteRegionManager", ambiguous_deletion);
    auto check_children = [&](Id parent, std::string_view name, bool &bad) {
      if (parent >= xml.size())
        return;
      for (Id c = xml[parent].first_child; c != none; c = xml[c].next_sibling)
        if (xml[c].kind == RcpXmlNodeKind::element && xml[c].name != name)
          bad = true;
    };
    check_children(deletions, "DeleteRegion", ambiguous_deletion);
    Id manager = unique(list, "RegionManager", ambiguous_layers);
    unique(manager, "DefaultLayer", ambiguous_layers);
    auto array = unique(manager, "RegionArray", ambiguous_layers);
    check_children(array, "Layer", ambiguous_layers);
    for (Id i = 0; i < idx.trees.size(); ++i) {
      const auto &t = idx.trees[i];
      if (t.deletion) {
        if (deletion != none)
          ambiguous_deletion = true;
        deletion = i;
      } else {
        require(t.region_layer < layers.size(),
                "invalid RCP region tree owner");
        auto &tree = trees[t.region_layer];
        if (tree != none)
          ambiguous_layers = true;
        tree = i;
      }
    }
    if (ambiguous_deletion)
      errors.push_back(
          {deletion, none, none, "ambiguous RCP deletion manager or tree"});
    else if (deletion != none)
      erase = compiler.compile(deletion);
    bool has_default = false;
    Id ordinal = 0;
    for (Id i = 0; i < layers.size(); ++i) {
      const auto &l = layers[i];
      if (l.default_layer) {
        if (has_default)
          ambiguous_layers = true;
        has_default = true;
        default_layer = i;
        default_visible = flag(l.visible);
        continue;
      }
      ++ordinal;
      auto removed = flag(l.removed);
      if (removed == true)
        continue;
      auto &e = users.emplace_back();
      e.layer = i;
      e.ordinal = ordinal;
      e.tree = trees[i];
      e.removed = removed;
      e.visible = flag(l.visible);
      auto code = layer_number(l.index);
      if (code && *code > 0 && *code < links.size() && *code != 61)
        e.code = static_cast<uint8_t>(*code);
      if (!e.code || !e.removed || !e.visible)
        errors.push_back({e.tree, none, none,
                          "invalid or incomplete RCP region fields at layer " +
                              std::to_string(i)});
      if (e.tree != none)
        e.program = compiler.compile(e.tree);
    }
    if (ambiguous_layers)
      errors.push_back(
          {none, none, none, "ambiguous RCP region manager or tree"});
    if (!default_visible.has_value())
      errors.push_back(
          {none, none, none, "missing RCP default region visibility"});
  }
  RcpPointRegion resolve(Source source, uint8_t code,
                         Id tree = none) const noexcept {
    if (code >= links.size())
      return {};
    return {source, code,
            code == 61 ? RcpLayerLink{Link::no_match, none} : links[code],
            tree};
  }
  RcpPointRegion
  point(P p, RcpRegionInput in,
        const std::vector<Id> *candidates = nullptr) const noexcept {
    if (in.scan)
      return resolve(Source::scan, *in.scan);
    if (in.voxel)
      return resolve(Source::voxel, *in.voxel);
    if (in.cached)
      return resolve(Source::cache, *in.cached);
    if (!valid_point(p) || ambiguous_deletion)
      return {};
    auto removed = erase.run<false>(p);
    if (removed == R::unknown)
      return {};
    if (removed != R::outside)
      return resolve(Source::deletion_tree, 61, deletion);
    if (ambiguous_layers)
      return {};
    auto n = candidates ? candidates->size() : users.size();
    for (size_t i = 0; i < n; ++i) {
      const auto &e = users[candidates ? (*candidates)[i] : i];
      auto hit = e.program.run<false>(p);
      if (hit == R::outside)
        continue;
      if (hit == R::unknown || !e.removed || !e.code)
        return {};
      return {Source::layer_tree, e.code, {Link::unique, e.layer}, e.tree};
    }
    return resolve(Source::unassigned, 0);
  }
  template <class Visibility>
  std::optional<bool> hidden(P p, Visibility get) const {
    if (default_layer == none || ambiguous_layers || !valid_point(p))
      return {};
    auto base = get(default_layer, default_visible);
    if (!base)
      return {};
    bool unresolved = false;
    for (const auto &e : users) {
      auto visible = get(e.layer, e.visible);
      if (visible == base)
        continue;
      auto hit = e.program.run<false>(p);
      if (hit == R::outside)
        continue;
      if (hit == R::unknown || !visible || !e.removed)
        unresolved = true;
      else
        return *base;
    }
    if (unresolved)
      return {};
    return !*base;
  }
};
RcpRegionQuery::RcpRegionQuery(const RcpSelectionIndex &idx, Id runtime,
                               RcpRegionOptions opt)
    : impl_(std::make_shared<Impl>(idx, runtime, opt)) {}
std::span<const RcpFilterIssue> RcpRegionQuery::issues() const noexcept {
  return impl_->errors;
}
RcpPointRegion RcpRegionQuery::point(P p, RcpRegionInput input) const noexcept {
  return impl_->point(p, input);
}
std::optional<bool> RcpRegionQuery::hidden(P p) const noexcept {
  return impl_->hidden(p, [](Id, auto v) { return v; });
}
std::optional<bool>
RcpSavedViewQuery::region_hidden(const RcpRegionQuery &query, P p,
                                 RcpViewFallback policy) const {
  const auto &q = *query.impl_;
  require(&q.document.xml() == &document().xml(),
          "RCP saved view and region query belong to different documents");
  require(policy == RcpViewFallback::unknown ||
              policy == RcpViewFallback::project,
          "invalid RCP view fallback");
  return q.hidden(p, [&](Id i, auto original) {
    auto status = layer(i);
    if (status.source == RcpViewVisibility::Source::absent &&
        policy == RcpViewFallback::project)
      return original;
    return status.visible;
  });
}

struct RcpRegionScan::Impl {
  Id runtime, cache_node;
  std::shared_ptr<const RcsReader> reader;
  std::array<double, 16> matrix;
  std::optional<RcpLayerCache> cache;
  RcpRegionQuery query;
  static std::shared_ptr<const RcsReader> checked(const RcpProjectReader &p,
                                                  Id id) {
    auto files = p.external_rcs_files();
    require(id < files.size() && files[id].runtime_guid,
            "missing RCP region scan GUID");
    auto match = p.find_scan(*files[id].runtime_guid);
    require(match.status == RcpScanMatch::Status::matched &&
                match.runtime == id && files[id].rcs,
            "unverified or ambiguous RCP region scan");
    return files[id].rcs;
  }
  Impl(const RcpSelectionIndex &idx, Id id, Id node,
       const std::filesystem::path &file, RcpRegionOptions opt,
       RcpLayerCacheOptions limits)
      : runtime(id), cache_node(node), reader(checked(idx.project, id)),
        matrix(rcp_registered_matrix(idx.project, id)), query(idx, id, opt) {
    if (node == none) {
      require(file.empty(), "RCP region cache file requires an XML item");
      return;
    }
    bool matches = false;
    for (const auto &item : rcp_layer_caches(idx.project))
      if (item.xml_node == node &&
          item.scan.status == RcpScanMatch::Status::matched &&
          item.scan.runtime == id) {
        matches = true;
        break;
      }
    require(matches,
            "RCP region cache belongs to a different or unverified scan");
    cache = file.empty()
                ? find_rcp_layer_cache(idx.project, node, {}, limits)
                : open_rcp_layer_cache(idx.project, node, file, limits);
  }
  P position(const RcsRawPoint &raw) const noexcept {
    return registered_position(matrix, raw.position);
  }
};
RcpRegionScan::RcpRegionScan(const RcpSelectionIndex &idx, Id runtime,
                             RcpRegionOptions opt)
    : RcpRegionScan(idx, runtime, none, {}, opt, {}) {}
RcpRegionScan::RcpRegionScan(const RcpSelectionIndex &idx, Id runtime, Id node,
                             const std::filesystem::path &file,
                             RcpRegionOptions opt, RcpLayerCacheOptions limits)
    : impl_(std::make_shared<Impl>(idx, runtime, node, file, opt, limits)) {}
Id RcpRegionScan::runtime() const noexcept { return impl_->runtime; }
Id RcpRegionScan::cache_node() const noexcept { return impl_->cache_node; }
const RcsReader &RcpRegionScan::reader() const noexcept {
  return *impl_->reader;
}
const RcpRegionQuery &RcpRegionScan::query() const noexcept {
  return impl_->query;
}
const std::array<double, 16> &RcpRegionScan::matrix() const noexcept {
  return impl_->matrix;
}
RcpRegionVoxel RcpRegionScan::voxel(Id id, std::optional<uint8_t> scan,
                                    std::optional<uint8_t> voxel) const {
  return RcpRegionVoxel(*this, id, {scan, voxel, {}});
}
RcpRegionVoxel::RcpRegionVoxel(const RcpRegionScan &scan, Id id,
                               RcpRegionInput input)
    : scan_(scan), voxel_(id), inherited_(input) {
  const auto &voxels = scan.reader().index().voxels;
  require(id < voxels.size(), "invalid RCP region voxel");
  require(input.scan.value_or(0) < 128 && input.voxel.value_or(0) < 128,
          "invalid RCP inherited region");
  count_ = voxels[id].point_count;
  if (scan.impl_->cache && !input.scan && !input.voxel)
    layers_ =
        std::make_shared<const RcpPointLayers>(scan.impl_->cache->decode(id));
}
RcpPointRegion RcpRegionVoxel::region_at(Id i, P position) const {
  auto input = inherited_;
  if (layers_)
    input.cached = layers_->layer(i);
  return scan_.query().impl_->point(position, input, candidates_.get());
}
RcpRegionPoint RcpRegionVoxel::point(Id i) const {
  auto raw = scan_.reader().point(voxel_, i);
  auto p = scan_.impl_->position(raw);
  return {raw, p, region_at(i, p)};
}
void RcpRegionVoxel::regions(Id first, std::span<RcpPointRegion> output) const {
  require(first <= count_ && output.size() <= count_ - first,
          "invalid RCP point region range");
  const auto &query = scan_.query();
  if (inherited_.scan || inherited_.voxel) {
    std::fill(output.begin(), output.end(), query.point({}, inherited_));
    return;
  }
  for (auto &result : output) {
    auto i = first++;
    if (layers_) {
      if (auto cached = layers_->layer(i)) {
        result = query.point({}, {{}, {}, cached});
        continue;
      }
    }
    result = query.impl_->point(
        scan_.impl_->position(scan_.reader().point(voxel_, i)), {},
        candidates_.get());
  }
}

namespace {
using Bounds = RcpRegionBounds;
using Decision = RcpRegionDecision;
using Status = Decision::Status;
std::optional<Bounds> transformed_bounds(const std::array<double, 16> &m,
                                         const std::array<double, 6> &box) {
  if (!valid_box({box[0], box[1], box[2]}, {box[3], box[4], box[5]}))
    return {};
  Bounds b;
  for (unsigned i = 0; i < 8; ++i) {
    P p = registered_position(
        m, {box[i & 1 ? 3 : 0], box[i & 2 ? 4 : 1], box[i & 4 ? 5 : 2]});
    if (!valid_point(p))
      return {};
    if (!i)
      b.minimum = b.maximum = p;
    else
      for (unsigned k = 0; k < 3; ++k) {
        b.minimum[k] = std::min(b.minimum[k], p[k]);
        b.maximum[k] = std::max(b.maximum[k], p[k]);
      }
  }
  return b;
}
bool intersect_bounds(Bounds &voxel, const Bounds &scan) {
  Bounds clipped;
  for (unsigned k = 0; k < 3; ++k) {
    if (voxel.maximum[k] <= scan.minimum[k] ||
        scan.maximum[k] <= voxel.minimum[k])
      return false;
    clipped.minimum[k] = std::max(voxel.minimum[k], scan.minimum[k]);
    clipped.maximum[k] = std::min(voxel.maximum[k], scan.maximum[k]);
  }
  voxel = clipped;
  return true;
}
} // namespace
struct RcpRegionHierarchy::Impl {
  RcpRegionScan scan;
  RcpRegionMode mode;
  Decision whole;
  std::vector<Id> partial;
  std::vector<int16_t> flags;
  bool known = false;

  Decision classify(Bounds b, bool top, std::vector<Id> *next) const {
    Decision d;
    d.bounds = b;
    const auto &q = *scan.query().impl_;
    if (q.ambiguous_deletion)
      return d;
    d.deletion = q.erase.run<true>(b.minimum, b.maximum);
    if (d.deletion == R::unknown)
      return d;
    auto src = top ? Source::scan : Source::voxel;
    if (d.deletion == R::inside) {
      d.status = Status::assigned;
      d.region = q.resolve(src, 61, q.deletion);
      return d;
    }
    if (q.ambiguous_layers)
      return d;
    bool mixed = d.deletion == R::partial;
    bool subset = !top && mode == RcpRegionMode::refined;
    size_t count = subset ? partial.size() : q.users.size();
    for (size_t j = 0; j < count; ++j) {
      auto i = subset ? partial[j] : static_cast<Id>(j);
      const auto &e = q.users[i];
      auto test = e.program.run<true>(b.minimum, b.maximum);
      if (test == R::outside)
        continue;
      if (test == R::unknown || !e.removed || !e.code)
        return d;
      if (test == R::inside) {
        // The first covering layer terminates this pass even after a partial
        // test. The scan pass writes the array ordinal, the voxel pass Index.
        if (top && (e.ordinal != *e.code))
          return d;
        d.region = {src, e.code, {Link::unique, e.layer}, e.tree};
        d.status = Status::assigned;
        return d;
      }
      mixed = true;
      if (next)
        next->push_back(i);
    }
    if (mixed)
      d.status = Status::partial;
    else {
      d.region = q.resolve(src, 0);
      d.status = Status::assigned;
    }
    return d;
  }

  Decision at(Id id, std::vector<Id> *candidates = nullptr) const {
    const auto &v = scan.reader().index().voxels;
    require(id < v.size(), "invalid RCP hierarchy descriptor");
    if (whole.status != Status::partial)
      return whole;
    auto b = transformed_bounds(scan.matrix(), v[id].primary_bounds);
    if (!b)
      return {};
    bool clipped = intersect_bounds(*b, whole.bounds);
    auto d = classify(*b, false, candidates);
    d.intersected = clipped;
    return d;
  }

  Impl(const RcpRegionScan &source, RcpRegionMode policy, uint64_t max_voxels)
      : scan(source), mode(policy) {
    const auto &file = scan.reader().index();
    require(mode == RcpRegionMode::full || mode == RcpRegionMode::refined,
            "invalid RCP region mode");
    require(file.voxels.size() <= max_voxels && file.voxels.size() < none,
            "RCP region voxel limit");
    auto b = transformed_bounds(scan.matrix(), file.header.secondary_bounds);
    if (!b)
      return;
    whole =
        classify(*b, true, mode == RcpRegionMode::refined ? &partial : nullptr);
    if (whole.status == Status::unknown)
      return;
    known = true;
    if (whole.status == Status::assigned)
      return;
    flags.resize(file.voxels.size(), -1);
    for (Id id = 0; id < flags.size(); ++id) {
      auto d = at(id);
      if (d.status == Status::unknown)
        known = false;
      else if (d.region.code)
        flags[id] = *d.region.code;
    }
  }
};
RcpRegionHierarchy::RcpRegionHierarchy(const RcpRegionScan &s, RcpRegionMode m,
                                       uint64_t max_voxels)
    : impl_(std::make_shared<Impl>(s, m, max_voxels)) {}
const RcpRegionScan &RcpRegionHierarchy::scan() const noexcept {
  return impl_->scan;
}
const Decision &RcpRegionHierarchy::scan_decision() const noexcept {
  return impl_->whole;
}
Decision RcpRegionHierarchy::decision(Id id) const { return impl_->at(id); }
RcpRegionVoxel RcpRegionHierarchy::voxel(Id id) const {
  const auto &h = *impl_;
  require(id < h.scan.reader().index().voxels.size(),
          "invalid RCP hierarchy descriptor");
  if (h.whole.status == Status::assigned)
    return h.scan.voxel(id, h.whole.region.code);
  if (h.whole.status == Status::unknown)
    return h.scan.voxel(id);
  if (h.flags[id] >= 0)
    return h.scan.voxel(id, {}, static_cast<uint8_t>(h.flags[id]));
  auto voxel = h.scan.voxel(id);
  if (h.mode == RcpRegionMode::refined) {
    auto ids = std::make_shared<std::vector<Id>>();
    if (h.at(id, ids.get()).status == Status::partial)
      voxel.candidates_ = std::move(ids);
  }
  return voxel;
}
bool RcpRegionHierarchy::complete() const noexcept { return impl_->known; }
RcsRegions RcpRegionHierarchy::regions() const & {
  require(complete(), "unresolved RCP region bounds or filters");
  if (impl_->whole.region.code)
    return {*impl_->whole.region.code, {}};
  return {-1, impl_->flags};
}
} // namespace nwd
