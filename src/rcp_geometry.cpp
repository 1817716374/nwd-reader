#include "nwd/rcp_views.hpp"
#include "nwd/rcs_spatial.hpp"
#include "rcp_geometry_internal.hpp"
#include <limits>

namespace nwd {
namespace {
using namespace detail::rcp_geometry;
using P = RcpSelectionPoint;
using Hit = RcpFilterResult;
using Kind = RcpSelection::Kind;
using Shape = RcpSelectionShape;
using Plane = RcpSelectionPlane;
using Volume = RcpSelectionVolume;
using detail::require;
P difference(P a, P b) noexcept {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
double dot(P a, P b) noexcept {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
P cross(P a, P b) noexcept {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
          a[0] * b[1] - a[1] * b[0]};
}
double normalize(P &p) {
  auto len = std::hypot(p[0], p[1], p[2]);
  require(len > 0 && std::isfinite(len),
          "invalid RCP plane normal or cylinder axis");
  for (auto &v : p)
    v /= len;
  return len;
}
Plane read_plane(const Shape &s) {
  auto n = shape_position(s);
  const auto constant = detail::rcp_number(s.plane_distance);
  if (n == P{})
    return {{0, 0, 1}, 0, s.xml_node, true};
  auto len = normalize(n);
  double d = constant / len;
  require(std::isfinite(d), "RCP plane distance out of range");
  return {n, d, s.xml_node};
}
std::optional<std::array<P, 6>> reconstruct(const std::array<Plane, 5> &faces) {
  // Two end planes followed by three side planes in file order.
  std::array<P, 6> out;
  for (unsigned end = 0; end < 2; ++end) {
    const auto &a = faces[end];
    for (unsigned side = 0; side < 3; ++side) {
      const auto &b = faces[2 + side];
      const auto &c = faces[2 + (side + 1) % 3];
      const P u = cross(b.normal, c.normal), v = cross(c.normal, a.normal),
              w = cross(a.normal, b.normal);
      auto det = dot(a.normal, u);
      if (std::abs(det) <= 64 * std::numeric_limits<double>::epsilon())
        return {};
      auto &p = out[3 * end + side];
      for (unsigned i = 0; i < 3; ++i)
        p[i] = -(a.d * u[i] + b.d * v[i] + c.d * w[i]) / det;
      if (!valid_point(p))
        return {};
    }
  }
  return out;
}
Plane group_plane(const RcpSelectionIndex &idx, Id id, Id i) {
  const auto &g = idx.plane_groups[id];
  require(i < idx.shapes.size(), "invalid RCP plane shape index");
  const auto &s = idx.shapes[i];
  require(s.kind == Shape::Kind::face && s.plane_group == id &&
              s.selection == g.selection && s.clip == g.clip &&
              s.volume == g.volume,
          "invalid RCP plane owner");
  return read_plane(s);
}
Volume read_volume(const RcpSelectionIndex &idx, Id id, Id group) {
  const auto &s = idx.shapes[id];
  Volume result;
  result.xml_node = s.xml_node;
  require(group < idx.plane_groups.size() &&
              idx.plane_groups[group].volume == id &&
              idx.plane_groups[group].faces.size() == 5,
          "expected five RCP volume planes");
  for (unsigned j = 0; j < 5; ++j)
    result.planes[j] =
        group_plane(idx, group, idx.plane_groups[group].faces[j]);
  if (s.points_node == none) {
    require(s.positions.empty(), "unexpected RCP volume positions");
    result.vertices = reconstruct(result.planes);
    if (result.vertices)
      result.source = Volume::VertexSource::derived;
  } else {
    require(s.positions.size() == 6, "expected six RCP volume positions");
    auto &points = result.vertices.emplace();
    for (unsigned i = 0; i < 6; ++i) {
      Id pos = s.positions[i];
      require(pos < idx.volume_positions.size(), "invalid RCP position index");
      const auto &p = idx.volume_positions[pos];
      require(p.volume == id && p.points_node == s.points_node,
              "invalid RCP position owner");
      points[i] = coordinates(p.xyz);
    }
    result.source = Volume::VertexSource::stored;
  }
  return result;
}
P corner(P a, P b, unsigned mask) noexcept {
  return {(mask & 1) ? b[0] : a[0], (mask & 2) ? b[1] : a[1],
          (mask & 4) ? b[2] : a[2]};
}
std::pair<double, double> interval(const Plane &plane, P a, P b) noexcept {
  for (unsigned i = 0; i < 3; ++i)
    if (plane.normal[i] < 0)
      std::swap(a[i], b[i]);
  return {plane.signed_distance(a), plane.signed_distance(b)};
}
Hit planes_point(std::span<const Plane> planes, P p,
                 std::optional<double> width) noexcept {
  for (auto &f : planes) {
    auto d = f.signed_distance(p);
    if (!std::isfinite(d))
      return Hit::unknown;
    if (width ? std::abs(d) >= *width : d > 0)
      return Hit::outside;
  }
  return Hit::inside;
}
Hit planes_box(std::span<const Plane> planes, P a, P b,
               std::optional<double> width) noexcept {
  Hit result = Hit::inside;
  for (const auto &p : planes) {
    auto [lo, hi] = interval(p, a, b);
    if (!std::isfinite(lo) || !std::isfinite(hi))
      return Hit::unknown;
    if (width) {
      if (lo > *width || hi < -*width)
        return Hit::outside;
      if (lo <= -*width || hi >= *width)
        result = Hit::partial;
    } else {
      // The far support point is tested for coplanarity first.
      constexpr double tol = 1e-10;
      if (hi <= tol)
        continue;
      if (lo >= -tol)
        return Hit::outside;
      result = Hit::partial;
    }
  }
  return result;
}
Hit volume_point(std::span<const Volume> volumes, P p) noexcept {
  for (const auto &v : volumes) {
    bool inside = true;
    for (const auto &f : v.planes) {
      auto distance = f.signed_distance(p);
      if (!std::isfinite(distance))
        return Hit::unknown;
      if (distance > 1e-4) {
        inside = false;
        break;
      }
    }
    if (inside)
      return Hit::inside;
  }
  return Hit::outside;
}
Hit volumes_box(std::span<const Volume> volumes, P a, P b,
                bool lasso) noexcept {
  if (tiny_box(a, b))
    return volume_point(volumes, a);
  // Rectangle accepts corners covered by different volumes. Lasso requires
  // all eight corners to be covered by the same triangular volume.
  unsigned covered = 0;
  Hit result = Hit::outside;
  for (const auto &v : volumes) {
    unsigned mask = 255;
    bool overlap = true;
    for (const auto &f : v.planes) {
      auto [lo, hi] = interval(f, a, b);
      if (!std::isfinite(lo) || !std::isfinite(hi))
        return Hit::unknown;
      if (lo >= -0.01)
        overlap = false;
      if (lo > 1e-4) {
        mask = 0;
        break;
      }
      if (hi <= 1e-4)
        continue;
      for (unsigned k = 0; k < 8; ++k)
        if ((mask & (1u << k)) && f.signed_distance(corner(a, b, k)) > 1e-4)
          mask &= ~(1u << k);
      if (!mask && !overlap)
        break;
    }
    covered |= mask;
    if (mask == 255 || (!lasso && covered == 255))
      return Hit::inside;
    if (overlap)
      result = Hit::partial;
  }
  return result;
}
double length(P p) noexcept { return std::hypot(p[0], p[1], p[2]); }
Hit cylinder_point(const RcpSelectionCylinder &c, P p) noexcept {
  const auto distance = length(cross(difference(p, c.center), c.axis));
  if (!std::isfinite(distance))
    return Hit::unknown;
  return distance <= c.radius ? Hit::inside : Hit::outside;
}
Hit cylinder_box(const RcpSelectionCylinder &c, P a, P b) noexcept {
  std::array<P, 8> radial;
  unsigned inside = 0;
  for (unsigned k = 0; k < 8; ++k) {
    radial[k] = cross(difference(corner(a, b, k), c.center), c.axis);
    if (!valid_point(radial[k]))
      return Hit::unknown;
    if (length(radial[k]) < c.radius)
      ++inside;
  }
  if (inside == 8)
    return Hit::inside;
  if (inside)
    return Hit::partial;
  // Minimize distance to the infinite axis along each of the twelve edges.
  for (unsigned i = 0; i < 3; ++i) {
    P e{};
    e[i] = 1;
    auto v = cross(e, c.axis);
    const auto den = dot(v, v);
    if (den == 0 || a[i] == b[i])
      continue;
    for (unsigned k = 0; k < 8; ++k)
      if (!(k & (1u << i))) {
        auto q = radial[k];
        double t = -dot(q, v) / den;
        if (t <= 0 || t >= b[i] - a[i])
          continue;
        for (unsigned j = 0; j < 3; ++j)
          q[j] += t * v[j];
        if (!valid_point(q))
          return Hit::unknown;
        if (length(q) < c.radius)
          return Hit::partial;
      }
  }
  // The source filter uses the XY projection of the origin before a
  // nearest-face test along the axis. Preserve that conservative behavior.
  if (a[0] <= c.center[0] && c.center[0] <= b[0] && a[1] <= c.center[1] &&
      c.center[1] <= b[1])
    return Hit::partial;
  for (unsigned i = 0; i < 3; ++i) {
    if (!c.axis[i])
      continue;
    const auto l = a[i] - c.center[i], h = b[i] - c.center[i];
    const double t = (std::abs(l) < std::abs(h) ? l : h) / c.axis[i];
    if (!std::isfinite(t))
      continue;
    unsigned j = (i + 1) % 3, k = (i + 2) % 3;
    auto x = c.center[j] + t * c.axis[j], y = c.center[k] + t * c.axis[k];
    if (x > a[j] && x < b[j] && y > a[k] && y < b[k])
      return Hit::partial;
  }
  return Hit::outside;
}
} // namespace
RcpLimitBox::RcpLimitBox(const RcpProjectDocument &doc, Id node) : node_(node) {
  const auto &xml = doc.xml();
  auto nodes = xml.nodes();
  require(node < nodes.size() && nodes[node].kind == RcpXmlNodeKind::element &&
              nodes[node].name == "LimitBox" &&
              nodes[node].parent < nodes.size(),
          "invalid RCP limit box node");
  auto owner = nodes[nodes[node].parent].name;
  bool grouped = owner == "LimitBoxes";
  require(grouped || owner == "ViewState", "unsupported RCP limit box owner");
  auto bit = [&](std::string_view key) -> std::optional<bool> {
    auto v = xml.attribute(node, key);
    if (!v)
      return {};
    auto x = layer_number(v);
    require(x && *x <= 1, "invalid RCP limit box flag");
    return *x != 0;
  };
  visible_ = bit("Visible");
  first_time_ = bit("FirstTime");
  size_t count = 0;
  auto append = [&](Id i) {
    require(nodes[i].name == "Vertex" && count < vertices_.size(),
            "unexpected RCP limit box entry");
    auto &p = vertices_[count++];
    for (unsigned j = 0; j < 3; ++j) {
      char key = static_cast<char>('x' + j);
      auto field = xml.attribute(i, {&key, 1});
      if (!field) {
        key = static_cast<char>('X' + j);
        field = xml.attribute(i, {&key, 1});
      }
      p[j] = detail::rcp_number(field);
    }
    if (count % 4 == 1)
      planes_[count / 4].xml_node = grouped ? nodes[i].parent : i;
  };
  for (Id i = nodes[node].first_child; i != none; i = nodes[i].next_sibling) {
    if (nodes[i].kind != RcpXmlNodeKind::element)
      continue;
    if (!grouped) {
      append(i);
      continue;
    }
    require(nodes[i].name == "Face", "unexpected RCP limit box child");
    auto start = count;
    for (Id j = nodes[i].first_child; j != none; j = nodes[j].next_sibling)
      if (nodes[j].kind == RcpXmlNodeKind::element)
        append(j);
    require(count - start == 4, "RCP limit box face requires four vertices");
  }
  require(count == vertices_.size(), "RCP limit box requires six quads");
  for (size_t i = 0; i < planes_.size(); ++i) {
    const auto *v = vertices_.data() + 4 * i;
    auto &f = planes_[i];
    f.normal = cross(difference(v[1], v[0]), difference(v[2], v[0]));
    normalize(f.normal);
    f.d = -dot(v[0], f.normal);
    require(std::isfinite(f.d), "invalid RCP limit box plane");
  }
}
Hit RcpLimitBox::point(P p) const noexcept {
  if (!valid_point(p))
    return Hit::unknown;
  for (size_t i = 0; i < planes_.size(); ++i) {
    double distance = dot(planes_[i].normal, difference(p, vertices_[4 * i]));
    if (!std::isfinite(distance))
      return Hit::unknown;
    if (distance > 0)
      return Hit::outside;
  }
  return Hit::inside;
}
Hit RcpLimitBox::box(P a, P b) const noexcept {
  if (!valid_box(a, b))
    return Hit::unknown;
  Hit result = Hit::inside;
  for (size_t i = 0; i < planes_.size(); ++i) {
    // Keep distances relative to the original anchor to avoid cancellation
    // at survey coordinates. Never merge vertices from neighboring faces.
    auto lo = difference(a, vertices_[4 * i]),
         hi = difference(b, vertices_[4 * i]);
    const auto &n = planes_[i].normal;
    for (unsigned j = 0; j < 3; ++j)
      if (n[j] < 0)
        std::swap(lo[j], hi[j]);
    auto lower = dot(n, lo), upper = dot(n, hi);
    if (!std::isfinite(lower) || !std::isfinite(upper))
      return Hit::unknown;
    if (lower > 0)
      return Hit::outside;
    if (upper > 0)
      result = Hit::partial;
  }
  return result;
}
double RcpSelectionPlane::signed_distance(P p) const noexcept {
  return dot(normal, p) + d;
}
std::vector<Plane> rcp_selection_planes(const RcpSelectionIndex &idx, Id id) {
  require(id < idx.plane_groups.size(), "invalid RCP plane group index");
  const auto &g = idx.plane_groups[id];
  std::vector<Plane> result;
  result.reserve(g.faces.size());
  for (auto i : g.faces)
    result.push_back(group_plane(idx, id, i));
  return result;
}
struct RcpSelectionGeometry::Impl {
  Kind kind;
  Id node = none;
  std::optional<RcpSelectionOctree> tree;
  std::optional<RcpSelectionSpheres> balls;
  std::optional<RcpSelectionCylinder> cyl;
  std::vector<Plane> planes;
  std::optional<double> width;
  std::vector<Volume> volumes;
  Impl(const RcpSelectionIndex &idx, Id id, RcpOctreeOptions opt) {
    require(id < idx.selections.size(), "invalid RCP selection index");
    const auto &sel = idx.selections[id];
    kind = sel.kind;
    node = sel.xml_node;
    if (kind == Kind::sphere) {
      balls.emplace(idx, id);
      return;
    }
    if (kind == Kind::multi)
      throw Error("RCP composite requires separate child selection tests");
    Id plane_list = none;
    std::vector<Id> groups;
    for (Id g : sel.plane_groups) {
      require(g < idx.plane_groups.size() &&
                  idx.plane_groups[g].selection == id,
              "invalid RCP selection plane group");
      const auto &group = idx.plane_groups[g];
      using G = RcpPlaneGroup::Kind;
      if (group.kind == G::common_limit)
        continue;
      if (group.kind == G::volume &&
          (kind == Kind::rectangle || kind == Kind::lasso))
        groups.push_back(g);
      else {
        require(kind == Kind::multi_plane && group.kind == G::selection &&
                    plane_list == none && group.owner_node == node,
                "unexpected RCP plane group");
        plane_list = g;
      }
    }
    const Shape *single = nullptr;
    for (Id i : sel.shapes) {
      require(i < idx.shapes.size() && idx.shapes[i].selection == id,
              "invalid RCP selection shape");
      const auto &s = idx.shapes[i];
      if (s.kind == Shape::Kind::face) {
        require(s.plane_group < idx.plane_groups.size(), "ungrouped RCP face");
        continue;
      }
      if (kind == Kind::rectangle || kind == Kind::lasso) {
        require(s.kind == Shape::Kind::volume && volumes.size() < groups.size(),
                "missing RCP volume planes");
        volumes.push_back(read_volume(idx, i, groups[volumes.size()]));
      } else {
        require(!single, "multiple RCP leaf shapes");
        single = &s;
      }
    }
    switch (kind) {
    case Kind::rectangle:
    case Kind::lasso:
      require(!volumes.empty() && groups.size() == volumes.size() &&
                  (!sel.num_volumes ||
                   layer_number(sel.num_volumes) == volumes.size()),
              "invalid RCP selection volume count");
      break;
    case Kind::multi_plane:
      require(!single && plane_list != none, "missing RCP plane list");
      planes = rcp_selection_planes(idx, plane_list);
      break;
    case Kind::plane:
      require(single && single->kind == Shape::Kind::plane,
              "expected RCP plane");
      planes.push_back(read_plane(*single));
      width = detail::rcp_number(single->distance);
      require(*width >= 0, "negative RCP plane distance limit");
      break;
    case Kind::cylinder: {
      require(single && single->kind == Shape::Kind::cylinder,
              "expected RCP cylinder");
      auto dir = coordinates(single->direction);
      normalize(dir);
      auto r = detail::rcp_number(single->radius);
      require(r >= 0, "negative RCP cylinder radius");
      cyl.emplace(RcpSelectionCylinder{shape_position(*single), dir, r,
                                       single->xml_node});
      break;
    }
    case Kind::octree:
      require(single, "missing RCP octree");
      tree.emplace(*single, opt);
      break;
    default:
      throw Error("invalid RCP selection kind");
    }
  }
};
RcpSelectionGeometry::RcpSelectionGeometry(const RcpSelectionIndex &index,
                                           Id selection,
                                           RcpOctreeOptions options)
    : impl_(std::make_shared<Impl>(index, selection, options)) {}
Kind RcpSelectionGeometry::kind() const noexcept { return impl_->kind; }
Id RcpSelectionGeometry::xml_node() const noexcept { return impl_->node; }
const RcpSelectionOctree *RcpSelectionGeometry::octree() const noexcept {
  return impl_->tree ? &*impl_->tree : nullptr;
}
const RcpSelectionSpheres *RcpSelectionGeometry::spheres() const noexcept {
  return impl_->balls ? &*impl_->balls : nullptr;
}
const RcpSelectionCylinder *RcpSelectionGeometry::cylinder() const noexcept {
  return impl_->cyl ? &*impl_->cyl : nullptr;
}
std::span<const Plane> RcpSelectionGeometry::planes() const noexcept {
  return impl_->planes;
}
std::optional<double>
RcpSelectionGeometry::plane_distance_limit() const noexcept {
  return impl_->width;
}
std::span<const Volume> RcpSelectionGeometry::volumes() const noexcept {
  return impl_->volumes;
}
Hit RcpSelectionGeometry::point(P p) const noexcept {
  if (!valid_point(p))
    return Hit::unknown;
  const auto &t = *impl_;
  if (t.tree)
    return t.tree->point(p);
  if (t.balls)
    return t.balls->point(p);
  if (t.cyl)
    return cylinder_point(*t.cyl, p);
  if (!t.volumes.empty())
    return volume_point(t.volumes, p);
  return planes_point(t.planes, p, t.width);
}
Hit RcpSelectionGeometry::box(P a, P b) const noexcept {
  if (!valid_box(a, b))
    return Hit::unknown;
  const auto &t = *impl_;
  if (t.tree)
    return t.tree->box(a, b);
  if (t.balls)
    return t.balls->box(a, b);
  if (!t.volumes.empty())
    return volumes_box(t.volumes, a, b, t.kind == Kind::lasso);
  if (a == b && t.kind != Kind::multi_plane)
    return point(a);
  if (t.cyl)
    return cylinder_box(*t.cyl, a, b);
  return planes_box(t.planes, a, b, t.width);
}
std::array<double, 16> rcp_selection_scan_matrix(const RcpSelectionScan &s) {
  RcpProjectVoxelTreeRuntime r;
  r.translation = s.position.uppercase_xyz;
  r.rotation = s.rotation.uppercase_xyz;
  r.scale = s.scale.uppercase_xyz;
  return rcp_scan_matrix(r);
}
std::array<double, 16>
rcp_selection_global_matrix(const RcpSelectionProperties &p) {
  RcpProjectCoordinates c;
  c.global_transformation = p.transform;
  return rcp_global_matrix(c);
}
namespace {
using Op = RcpOperationNode::Operation;
Hit intersection(Hit a, Hit b) noexcept {
  return RcpOperationNode::apply(Op::intersect, a, b);
}
struct Query {
  P a, b;
  bool box;
  Hit test(std::span<const Plane> ps) const noexcept {
    return box ? planes_box(ps, a, b, {}) : planes_point(ps, a, {});
  }
  template <class T> Hit test_filter(const T &f) const noexcept {
    return box ? f.box(a, b) : f.point(a);
  }
};
Id unique_element(const RcpSelectionIndex &idx, Id parent, std::string_view tag,
                  bool required = true) {
  auto nodes = idx.project.project().xml().nodes();
  require(parent < nodes.size(), "invalid RCP filter XML owner");
  Id found = none;
  for (Id i = nodes[parent].first_child; i != none; i = nodes[i].next_sibling) {
    if (nodes[i].kind == RcpXmlNodeKind::element && nodes[i].name == tag) {
      require(found == none, "duplicate RCP filter element");
      found = i;
    }
  }
  require(!required || found != none, "missing RCP filter element");
  return found;
}
void check_list(const RcpSelectionIndex &idx, Id parent, std::string_view name,
                size_t count) {
  auto nodes = idx.project.project().xml().nodes();
  require(parent < nodes.size(), "invalid RCP filter list");
  size_t actual = 0;
  for (Id i = nodes[parent].first_child; i != none; i = nodes[i].next_sibling)
    if (nodes[i].kind == RcpXmlNodeKind::element) {
      require(nodes[i].name == name, "unknown RCP filter list entry");
      ++actual;
    }
  require(actual == count, "inconsistent RCP filter list");
}
} // namespace
Hit rcp_selection_scan_status(const RcpSelectionIndex &idx, Id props,
                              Id runtime) {
  require(props < idx.properties.size(), "invalid RCP selection properties");
  unique_element(idx, idx.properties[props].xml_node, "TreeLists", false);
  if (runtime == none)
    return Hit::inside;
  auto runs = idx.project.project().voxel_tree_runtime();
  require(runtime < runs.size(), "invalid RCP runtime index");
  auto id = runs[runtime].id;
  if (!id || id->empty())
    return Hit::unknown;
  const auto &p = idx.properties[props];
  if (p.tree_lists == none)
    return Hit::unknown;
  check_list(idx, p.tree_lists, "Tree", p.scans.size());
  Hit result = Hit::outside;
  for (auto i : p.scans) {
    require(i < idx.scans.size() && idx.scans[i].properties == props,
            "invalid RCP selection scan");
    const auto &s = idx.scans[i];
    unique_element(idx, s.xml_node, "FileId", false);
    unique_element(idx, s.xml_node, "Visible", false);
    auto visible = layer_number(s.visible);
    if (!s.visible && s.visible_node != none)
      visible = 1;
    if (visible && !*visible)
      continue;
    if (!s.file_id || s.file_id->empty()) {
      if (result != Hit::inside)
        result = Hit::unknown;
    } else if (*s.file_id == *id) {
      if (visible)
        result = Hit::inside;
      else if (result != Hit::inside)
        result = Hit::unknown;
    }
  }
  return result;
}
struct RcpClipSetFilter::Impl {
  struct Item {
    RcpSelectionGeometry geometry;
    std::vector<Plane> planes;
  };
  struct Group {
    size_t end;
    bool complement;
  };
  std::vector<RcpClipStage> stages;
  std::vector<Item> items;
  std::vector<Group> groups;
  Impl(const RcpSelectionIndex &idx, Id id) {
    require(id < idx.clip_sets.size(), "invalid RCP clip set");
    const auto &set = idx.clip_sets[id];
    auto list = unique_element(idx, set.xml_node, "AllSpatialFilters");
    check_list(idx, list, "ClipNode", set.clips.size());
    for (Id cid : set.clips) {
      require(cid < idx.clips.size() && idx.clips[cid].set == id,
              "invalid RCP clip link");
      const auto &clip = idx.clips[cid];
      unique_element(idx, clip.xml_node, "ClipOutSide");
      auto outside = layer_number(clip.outside);
      require(outside.has_value(), "invalid RCP clip direction");
      auto n = clip.geometry_filters.size();
      require(n == clip.limits.size(),
              "RCP clip geometry and limit counts differ");
      check_list(idx,
                 unique_element(idx, clip.xml_node, "AllGeometryVolumeFilters"),
                 "GeometryVolumeFilter", n);
      auto limits = unique_element(idx, clip.xml_node, "LimitBoxList", n != 0);
      if (limits != none)
        check_list(idx, limits, "MultiPlaneFilter", n);
      std::vector<Id> order(n, none);
      for (auto fid : clip.geometry_filters) {
        require(fid < idx.geometry_filters.size() &&
                    idx.geometry_filters[fid].clip == cid,
                "invalid RCP geometry filter link");
        auto pos = layer_number(idx.geometry_filters[fid].order);
        require(pos && *pos < n && order[*pos] == none,
                "invalid RCP geometry filter order");
        order[*pos] = fid;
      }
      for (size_t k = 0; k < n; ++k) {
        auto fid = order[k];
        const auto &filter = idx.geometry_filters[fid];
        require(filter.selections.size() == 1, "ambiguous RCP clip selection");
        auto sid = filter.selections.front();
        require(sid < idx.selections.size(), "invalid RCP clip selection");
        const auto &s = idx.selections[sid];
        require(s.clip == cid && s.geometry_filter == filter.xml_node &&
                    s.parent == none,
                "invalid RCP clip selection owner");
        require(s.kind == Kind::rectangle || s.kind == Kind::lasso ||
                    s.kind == Kind::plane || s.kind == Kind::multi_plane,
                "unsupported RCP clip shape");
        unique_element(idx, s.xml_node, "GeometryVolumeType");
        auto type = layer_number(s.volume_type);
        require(type.has_value(), "invalid RCP geometry volume type");
        auto lid = clip.limits[k];
        require(lid < idx.clip_limits.size(), "invalid RCP clip limit");
        const auto &limit = idx.clip_limits[lid];
        require(limit.clip == cid && limit.plane_groups.size() == 1,
                "ambiguous RCP clip limit");
        auto gid = limit.plane_groups.front();
        require(gid < idx.plane_groups.size(), "invalid RCP clip planes");
        const auto &g = idx.plane_groups[gid];
        require(g.kind == RcpPlaneGroup::Kind::clip_limit && g.clip == cid &&
                    g.owner_node == limit.xml_node,
                "invalid RCP clip plane owner");
        check_list(idx, g.xml_node, "Plane", g.faces.size());
        stages.push_back(
            {cid, fid, sid, lid, gid, *type ? Op::subtract : Op::unite});
        items.push_back(
            {RcpSelectionGeometry(idx, sid), rcp_selection_planes(idx, gid)});
      }
      groups.push_back({items.size(), !*outside});
    }
  }
  Hit run(const Query &q) const noexcept {
    Hit result = Hit::inside;
    size_t k = 0;
    for (auto group : groups) {
      Hit acc = Hit::outside;
      for (; k < group.end; ++k) {
        const auto &item = items[k];
        auto h = q.test(item.planes);
        if (h != Hit::outside)
          h = intersection(h, q.test_filter(item.geometry));
        acc = RcpOperationNode::apply(stages[k].operation, acc, h);
      }
      if (group.complement)
        acc = RcpOperationNode::apply(Op::subtract, Hit::inside, acc);
      result = intersection(result, acc);
      if (result == Hit::outside)
        break;
    }
    return result;
  }
};
RcpClipSetFilter::RcpClipSetFilter(const RcpSelectionIndex &idx, Id id)
    : impl_(std::make_shared<Impl>(idx, id)) {}
std::span<const RcpClipStage> RcpClipSetFilter::stages() const noexcept {
  return impl_->stages;
}
Hit RcpClipSetFilter::point(P p) const noexcept {
  return valid_point(p) ? impl_->run({p, p, false}) : Hit::unknown;
}
Hit RcpClipSetFilter::box(P a, P b) const noexcept {
  return valid_box(a, b) ? impl_->run({a, b, true}) : Hit::unknown;
}

struct RcpSelectionConstraints::Impl {
  Hit scan = Hit::inside;
  std::vector<Plane> limits;
  std::optional<RcpClipSetFilter> clips;
  Impl(const RcpSelectionIndex &idx, Id id, Id runtime) {
    require(id < idx.properties.size(), "invalid RCP selection properties");
    const auto &p = idx.properties[id];
    scan = rcp_selection_scan_status(idx, id, runtime);
    unique_element(idx, p.xml_node, "LimitBoxEnabled", false);
    auto enabled = layer_number(p.limit_enabled);
    require(!p.limit_enabled || enabled.has_value(), "invalid RCP limit flag");
    if (p.limit_planes != none) {
      require(p.plane_groups.size() == 1, "ambiguous RCP selection limit");
      auto gid = p.plane_groups.front();
      require(gid < idx.plane_groups.size(), "invalid RCP selection limit");
      const auto &g = idx.plane_groups[gid];
      require(g.kind == RcpPlaneGroup::Kind::common_limit &&
                  g.owner_node == p.xml_node && g.xml_node == p.limit_planes &&
                  g.faces.size() == 6,
              "expected six RCP selection limit planes");
      check_list(idx, g.xml_node, "Plane", 6);
      limits = rcp_selection_planes(idx, gid);
    } else
      require(!enabled || !*enabled, "missing RCP selection limits");
    if (p.clip_filters != none) {
      unique_element(idx, p.xml_node, "ClipFilters");
      check_list(idx, p.clip_filters, "MultiSpatialFilter", p.clip_sets.size());
      require(p.clip_sets.size() <= 1, "ambiguous RCP selection clip set");
      if (!p.clip_sets.empty()) {
        auto set = p.clip_sets.front();
        require(set < idx.clip_sets.size() &&
                    idx.clip_sets[set].properties == id,
                "invalid RCP selection clip set");
        clips.emplace(idx, set);
      }
    }
  }
  Hit run(const Query &q) const noexcept {
    if (scan == Hit::outside)
      return scan;
    auto h = intersection(scan, q.test(limits));
    return h != Hit::outside && clips ? intersection(h, q.test_filter(*clips))
                                      : h;
  }
};
RcpSelectionConstraints::RcpSelectionConstraints(const RcpSelectionIndex &idx,
                                                 Id props, Id runtime)
    : impl_(std::make_shared<Impl>(idx, props, runtime)) {}
Hit RcpSelectionConstraints::scan_status() const noexcept {
  return impl_->scan;
}
std::span<const Plane> RcpSelectionConstraints::planes() const noexcept {
  return impl_->limits;
}
const RcpClipSetFilter *RcpSelectionConstraints::clips() const noexcept {
  return impl_->clips ? &*impl_->clips : nullptr;
}
Hit RcpSelectionConstraints::point(P p) const noexcept {
  return valid_point(p) ? impl_->run({p, p, false}) : Hit::unknown;
}
Hit RcpSelectionConstraints::box(P a, P b) const noexcept {
  return valid_box(a, b) ? impl_->run({a, b, true}) : Hit::unknown;
}
RcpSelectionFilter::RcpSelectionFilter(const RcpSelectionIndex &idx, Id id,
                                       Id runtime, RcpOctreeOptions opt)
    : geometry_(idx, id, opt) {
  const auto &props = idx.selections[id].properties;
  if (props.empty() && runtime == none)
    return;
  require(props.size() == 1 && props.front() < idx.properties.size() &&
              idx.properties[props.front()].selection == id,
          "missing or ambiguous RCP selection properties");
  constraints_.emplace(idx, props.front(), runtime);
}
Hit RcpSelectionFilter::point(P p) const noexcept {
  auto h = constraints_ ? constraints_->point(p) : Hit::inside;
  return h == Hit::outside ? h : intersection(h, geometry_.point(p));
}
Hit RcpSelectionFilter::box(P a, P b) const noexcept {
  auto h = constraints_ ? constraints_->box(a, b) : Hit::inside;
  return h == Hit::outside ? h : intersection(h, geometry_.box(a, b));
}
} // namespace nwd
