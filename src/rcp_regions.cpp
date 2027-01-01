#include "nwd/rcp_regions.hpp"
#include "nwd/rcs_spatial.hpp"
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
    Id layer = none, tree = none;
    std::optional<uint8_t> code;
    std::optional<bool> visible, removed;
    Program program;
  };
  std::array<RcpLayerLink, 128> links;
  std::vector<RcpFilterIssue> errors;
  std::vector<Entry> users;
  std::optional<bool> default_visible;
  Id deletion = none;
  Program erase;
  bool ambiguous_deletion = false, ambiguous_layers = false;
  Impl(const RcpSelectionIndex &idx, Id runtime, RcpRegionOptions opt)
      : links(idx.layers) {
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
    for (Id i = 0; i < layers.size(); ++i) {
      const auto &l = layers[i];
      if (l.default_layer) {
        if (has_default)
          ambiguous_layers = true;
        has_default = true;
        default_visible = flag(l.visible);
        continue;
      }
      auto removed = flag(l.removed);
      if (removed == true)
        continue;
      auto &e = users.emplace_back();
      e.layer = i;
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
  RcpPointRegion point(P p, RcpRegionInput in) const noexcept {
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
    for (const auto &e : users) {
      auto hit = e.program.run<false>(p);
      if (hit == R::outside)
        continue;
      if (hit == R::unknown || !e.removed || !e.code)
        return {};
      return {Source::layer_tree, e.code, {Link::unique, e.layer}, e.tree};
    }
    return resolve(Source::unassigned, 0);
  }
  std::optional<bool> hidden(P p) const noexcept {
    if (!default_visible || ambiguous_layers || !valid_point(p))
      return {};
    bool unresolved = false;
    for (const auto &e : users) {
      if (e.visible == default_visible)
        continue;
      auto hit = e.program.run<false>(p);
      if (hit == R::outside)
        continue;
      if (hit == R::unknown || !e.visible || !e.removed)
        unresolved = true;
      else
        return *default_visible;
    }
    if (unresolved)
      return {};
    return !*default_visible;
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
  return impl_->hidden(p);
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
    const auto &[x, y, z] = raw.position;
    P result;
    for (unsigned i = 0; i < 3; ++i)
      result[i] = matrix[i] * x + matrix[i + 4] * y + matrix[i + 8] * z +
                  matrix[i + 12];
    return result;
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
  return scan_.query().point(position, input);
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
    result =
        query.point(scan_.impl_->position(scan_.reader().point(voxel_, i)));
  }
}
} // namespace nwd
