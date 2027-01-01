#include "nwd/rcp_views.hpp"
#include "guid_text.hpp"
#include "rcp_number.hpp"
#include <unordered_map>

namespace nwd {
namespace {
using detail::require;
using Status = RcpViewVisibility;
using Source = Status::Source;
using Field = std::optional<std::string_view>;
using Point = RcpSelectionPoint;
constexpr auto element = RcpXmlNodeKind::element;
} // namespace

struct RcpSavedViewQuery::Impl {
  RcpProjectDocument doc;
  Id id, set = none;
  RcpViewCamera camera;
  std::optional<bool> isolated;
  std::vector<RcpViewIssue> errors;
  std::vector<Status> scans, layers;
  std::vector<RcpViewColor> colors;
  std::vector<RcpViewClassification> classes;
  std::vector<RcpViewAnnotation> annotations;
  std::vector<std::optional<Point>> vertices;
  std::optional<RcpLimitBox> limit;
  std::optional<RcpClipSetFilter> filter;
  uint64_t remaining;

  const RcpProjectSavedView &view() const noexcept {
    return doc.saved_view_states()[id];
  }
  void take(uint64_t n = 1) {
    require(n <= remaining, "RCP saved view record limit");
    remaining -= n;
  }
  void issue(Id node, std::string message) {
    errors.push_back({node, std::move(message)});
  }
  template <class F> void children(Id node, F f) const {
    if (node == none)
      return;
    const auto nodes = doc.xml().nodes();
    for (Id i = nodes[node].first_child; i != none; i = nodes[i].next_sibling)
      if (nodes[i].kind == element)
        f(i, nodes[i].name);
  }
  // nullopt denotes duplicate containers, none denotes an absent container.
  std::optional<Id> child(Id node, std::string_view key) {
    std::optional<Id> found = none;
    children(node, [&](Id i, std::string_view name) {
      if (name != key || !found)
        return;
      if (*found == none)
        found = i;
      else {
        issue(i, "duplicate " + std::string(key));
        found.reset();
      }
    });
    return found;
  }
  Field attr(Id node, std::string_view key) const {
    return doc.xml().attribute(node, key);
  }
  std::optional<int32_t> number(Id node, std::string_view key,
                                bool required = false) {
    auto v = attr(node, key);
    if (!v && !required)
      return {};
    if (v && !v->empty()) {
      auto t = *v;
      if (t.front() == '+' && t.size() > 1 && t[1] != '-')
        t.remove_prefix(1);
      auto end = t.data() + t.size();
      int32_t n{};
      auto r = std::from_chars(t.data(), end, n);
      if (r.ec == std::errc{} && r.ptr == end)
        return n;
    }
    issue(node, "invalid or missing integer " + std::string(key));
    return {};
  }
  std::optional<bool> bit(Id node, std::string_view key) {
    auto n = number(node, key, true);
    if (!n)
      return {};
    if (*n == 0 || *n == 1)
      return *n != 0;
    issue(node, "invalid boolean " + std::string(key));
    return {};
  }
  std::optional<Point> point(Id node, const RcpProjectVector3 &v, bool lower) {
    Point p;
    try {
      for (unsigned i = 0; i < 3; ++i) {
        auto a = v.lowercase_xyz[i], b = v.uppercase_xyz[i];
        p[i] = detail::rcp_number((lower && a) || !b ? a : b);
      }
      return p;
    } catch (const Error &) {
      issue(node, "incomplete or invalid XYZ");
      return {};
    }
  }
  void read_camera() {
    auto &v = view();
    auto node = v.xml_node;
    if (v.fov) {
      try {
        camera.fov_radians = detail::rcp_number(v.fov);
      } catch (const Error &) {
        issue(node, "invalid FOV");
      }
    }
    camera.color_mode = number(node, "ColorMode");
    camera.point_size = number(node, "PointSize");
    camera.shading_mode = number(node, "ShadingMode");
    camera.lighting_sides = number(node, "LightingSides");
    camera.edge_lighting_mode = number(node, "EdgeLightingMode");
    if (attr(node, "ParallelMode"))
      camera.parallel = bit(node, "ParallelMode");
    auto c = child(node, "Camera");
    if (c && *c != none) {
      auto read = [&](std::string_view key,
                      const RcpProjectVector3 &vec) -> std::optional<Point> {
        auto i = child(*c, key);
        if (!i)
          return {};
        if (*i == none) {
          issue(*c, "missing " + std::string(key));
          return {};
        }
        return point(*i, vec, false);
      };
      camera.eye = read("Eye", v.camera_eye);
      camera.center = read("Center", v.camera_center);
      camera.up = read("Up", v.camera_up);
    }
    auto box = child(node, "LimitBox");
    if (box && *box != none) {
      require(v.limit_box_vertices.size() <= remaining,
              "RCP saved view record limit");
      try {
        limit.emplace(doc, *box);
      } catch (const Error &e) {
        issue(*box, e.what());
      }
      vertices.reserve(v.limit_box_vertices.size());
      children(*box, [&](Id i, std::string_view key) {
        take();
        if (key == "Vertex") {
          auto k = vertices.size();
          if (limit)
            vertices.emplace_back(limit->vertices()[k]);
          else
            vertices.push_back(point(i, v.limit_box_vertices[k], true));
        } else
          issue(i, "unexpected saved limit box child");
      });
    }
    auto bg = child(node, "BackgroundColor");
    if (!bg || *bg == none)
      return;
    auto g = child(*bg, "SimpleGradient");
    if (!g || *g == none) {
      if (g)
        issue(*bg, "unknown saved background");
      return;
    }
    children(*g, [&](Id i, std::string_view key) {
      take();
      if (key != "ColorRGBA") {
        issue(i, "unexpected gradient entry");
        return;
      }
      auto &color = colors.emplace_back();
      color.xml_node = i;
      try {
        std::array<double, 4> rgba;
        unsigned j = 0;
        for (auto channel : {"r", "g", "b", "a"})
          rgba[j++] = detail::rcp_number(attr(i, channel));
        color.rgba = rgba;
      } catch (const Error &) {
        issue(i, "incomplete or invalid RGBA");
      }
    });
  }
  void read_lists() {
    auto node = view().xml_node;
    auto hidden = child(node, "HiddenClassifications");
    if (hidden)
      children(*hidden, [&](Id i, std::string_view key) {
        take();
        if (key == "intValue")
          classes.push_back({i, number(i, "v", true)});
        else
          issue(i, "unexpected hidden classification entry");
      });
    auto visible = child(node, "VisibleAnnotations");
    if (visible)
      children(*visible, [&](Id i, std::string_view key) {
        take();
        if (key != "GUID") {
          issue(i, "unexpected annotation entry");
          return;
        }
        auto guid = detail::read_scan_guid(attr(i, "Value").value_or(""));
        if (!guid)
          issue(i, "invalid annotation GUID");
        annotations.push_back({i, guid});
      });
  }
  // Resolve both region lists together. A repeated ID in either list must
  // not leak through the other list or trigger fallback to project flags.
  struct Row {
    Id node = none;
    bool is_default = false, duplicate = false, used = false;
  };
  using Rows = std::unordered_map<std::string_view, Row>;
  bool read_statuses(Rows &rows, std::string_view container,
                     bool is_default = false) {
    auto owner = child(view().xml_node, container);
    if (!owner)
      return false;
    if (*owner == none)
      return true;
    if (container == "Regions" && attr(*owner, "Isolated"))
      isolated = bit(*owner, "Isolated");
    bool complete = true;
    children(*owner, [&](Id i, std::string_view key) {
      take();
      if (key != "Status") {
        issue(i, "unexpected visibility entry");
        complete = false;
        return;
      }
      auto value = attr(i, "ID");
      if (!value || value->empty()) {
        issue(i, "missing status ID");
        complete = false;
        return;
      }
      auto [it, inserted] = rows.try_emplace(*value, Row{i, is_default});
      if (!inserted) {
        it->second.duplicate = true;
        issue(i, "duplicate status ID");
      }
    });
    return complete;
  }
  template <class Records>
  void bind(Records targets, std::vector<Status> &result, bool regions) {
    Rows rows;
    bool ok = read_statuses(rows, regions ? "Regions" : "ScanLocations");
    if (regions && !read_statuses(rows, "DefaultRegionStatus", true))
      ok = false;
    auto ambiguous = [&](const auto &entries, auto get) {
      for (const auto &entry : entries) {
        if (get(entry) != RcpIdentityLinkStatus::ambiguous || !entry.id)
          continue;
        auto found = rows.find(*entry.id);
        if (found != rows.end() && !found->second.duplicate) {
          issue(entry.xml_node, "ambiguous status target");
          found->second.duplicate = true;
        }
      }
    };
    if (regions) {
      auto get = [](const auto &e) { return e.region_link; };
      ambiguous(view().regions, get);
      ambiguous(view().default_region_status, get);
    } else
      ambiguous(view().scan_locations,
                [](const auto &e) { return e.scan_link; });
    take(targets.size());
    result.resize(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
      const auto &record = targets[i];
      auto &out = result[i];
      if (!ok) {
        out = {Source::unresolved, view().xml_node, {}};
        continue;
      }
      auto at = rows.find(record.id.value_or(""));
      if (at == rows.end())
        continue;
      auto &r = at->second;
      r.used = true;
      out = {Source::unresolved, r.node, {}};
      if (r.duplicate)
        continue;
      if constexpr (requires { record.default_layer; })
        if (r.is_default != record.default_layer) {
          issue(r.node, "wrong region status container");
          continue;
        }
      if (auto visible = bit(r.node, "Visible"))
        out = {Source::saved, r.node, visible};
    }
    if (ok) {
      for (const auto &item : rows)
        if (!item.second.used)
          issue(item.second.node, "status has no matching project record");
    }
  }

  Impl(const RcpSelectionIndex &idx, Id view_id, uint64_t limit)
      : doc(idx.project.project()), id(view_id), remaining(limit) {
    require(id < doc.saved_view_states().size(),
            "invalid RCP saved view index");
    read_camera();
    read_lists();
    bind(doc.scans(), scans, false);
    bind(doc.region_layers(), layers, true);
    auto clip = child(view().xml_node, "ClippingBoundaries");
    if (!clip || *clip == none)
      return;
    for (size_t i = 0; i < idx.clip_sets.size(); ++i) {
      const auto &s = idx.clip_sets[i];
      if (s.xml_node != *clip)
        continue;
      if (set != none || s.owner_node != view().xml_node) {
        issue(*clip, "ambiguous saved clip set");
        set = none;
        return;
      }
      require(i < none, "RCP clip set index overflow");
      set = static_cast<Id>(i);
    }
    if (set == none) {
      issue(*clip, "missing saved clip set");
      return;
    }
    bool unexpected = false;
    children(*clip, [&](Id node, std::string_view key) {
      if (key != "OperationFlag" && key != "AllSpatialFilters") {
        take();
        issue(node, "unexpected saved clip entry");
        unexpected = true;
      }
    });
    if (unexpected)
      return;
    auto op = child(*clip, "OperationFlag");
    if (!op)
      return;
    if (*op == none || number(*op, "Value", true) != 0) {
      issue(*clip, "unsupported saved clip operation");
      return;
    }
    for (auto cid : idx.clip_sets[set].clips) {
      if (cid >= idx.clips.size()) {
        issue(*clip, "invalid saved clip node");
        return;
      }
      take(1 + idx.clips[cid].geometry_filters.size());
    }
    try {
      filter.emplace(idx, set);
    } catch (const Error &e) {
      issue(*clip, e.what());
    }
  }
};
RcpSavedViewQuery::RcpSavedViewQuery(const RcpSelectionIndex &idx, Id id,
                                     uint64_t max_records)
    : impl_(std::make_shared<Impl>(idx, id, max_records)) {}
const RcpProjectDocument &RcpSavedViewQuery::document() const noexcept {
  return impl_->doc;
}
const RcpProjectSavedView &RcpSavedViewQuery::view() const noexcept {
  return impl_->view();
}
Id RcpSavedViewQuery::index() const noexcept { return impl_->id; }
const RcpViewCamera &RcpSavedViewQuery::camera() const noexcept {
  return impl_->camera;
}
std::span<const RcpViewIssue> RcpSavedViewQuery::issues() const noexcept {
  return impl_->errors;
}
std::span<const RcpViewColor> RcpSavedViewQuery::gradient() const noexcept {
  return impl_->colors;
}
std::span<const RcpViewAnnotation>
RcpSavedViewQuery::visible_annotations() const noexcept {
  return impl_->annotations;
}
std::span<const RcpViewClassification>
RcpSavedViewQuery::hidden_classifications() const noexcept {
  return impl_->classes;
}
std::span<const std::optional<Point>>
RcpSavedViewQuery::limit_vertices() const noexcept {
  return impl_->vertices;
}
std::optional<bool> RcpSavedViewQuery::regions_isolated() const noexcept {
  return impl_->isolated;
}
Status RcpSavedViewQuery::scan(Id i) const {
  require(i < impl_->scans.size(), "invalid RCP saved view scan index");
  return impl_->scans[i];
}
Status RcpSavedViewQuery::runtime(Id i) const {
  auto rt = document().voxel_tree_runtime();
  require(i < rt.size(), "invalid RCP saved view runtime index");
  if (!rt[i].scan_index)
    return {Source::unresolved, rt[i].xml_node, {}};
  return scan(*rt[i].scan_index);
}
Status RcpSavedViewQuery::layer(Id i) const {
  require(i < impl_->layers.size(), "invalid RCP saved view layer index");
  return impl_->layers[i];
}
const RcpLimitBox *RcpSavedViewQuery::limit_box() const noexcept {
  return impl_->limit ? &*impl_->limit : nullptr;
}
Id RcpSavedViewQuery::clip_set() const noexcept { return impl_->set; }
const RcpClipSetFilter *RcpSavedViewQuery::clips() const noexcept {
  return impl_->filter ? &*impl_->filter : nullptr;
}
} // namespace nwd
