#include "nwd/rcp_annotations.hpp"
#include "guid_text.hpp"
#include "rcp_guid_link.hpp"
#include "rcp_number.hpp"
#include <algorithm>
#include <map>
#include <unordered_map>
namespace nwd {
namespace {
using detail::require;
using Key = std::string_view;
using Kind = RcpAnnotationKind;
using Guid = RcpAnnotationGuid;
using Status = RcpIdentityLinkStatus;
using Point = RcpSelectionPoint;
using Field = RcpField;
using Nodes = std::unordered_map<Key, Id>;
bool discussion_field(Key name) {
  return name == "Comment" || name == "CommentId" || name == "ReplyCount" ||
         name == "HasUnreadItems" || name == "IsResolved";
}
Kind kind(Key name) {
  constexpr Key names[] = {
      "alNote",     "alDistance",     "SinglePointMeasurement",
      "Angle",      "RC25DNote",      "RC25DDistance",
      "RC25DAngle", "Advanced",       "alPick",
      "RCMarkup",   "AttachedProject"};
  for (unsigned i = 0; i < std::size(names); ++i)
    if (name == names[i])
      return static_cast<Kind>(i);
  return Kind::unknown;
}
Id get(const Nodes &nodes, Key name) {
  auto it = nodes.find(name);
  return it == nodes.end() ? none : it->second;
}
std::array<double, 9> rotation(const RcpXmlDocument &xml, Id i) {
  constexpr Key keys[] = {"xx", "xy", "xz", "yx", "yy", "yz", "zx", "zy", "zz"};
  std::array<double, 9> r;
  for (size_t j = 0; j < r.size(); ++j)
    r[j] = detail::rcp_number(xml.attribute(i, keys[j]));
  return r;
}
} // namespace

RcpSavedTransform rcp_saved_transform(const RcpProjectDocument &doc, Id node) {
  const auto &xml = doc.xml();
  auto all = xml.nodes();
  require(node < all.size() && all[node].kind == RcpXmlNodeKind::element &&
              all[node].name == "tform",
          "expected RCP tform element");
  RcpSavedTransform out;
  out.xml_node = node;
  if (auto t = xml.attribute(node, "t")) {
    out.type = detail::rcp_integer(*t);
    require(out.type.has_value(), "invalid RCP tform type");
  }
  for (Id i = all[node].first_child; i != none; i = all[i].next_sibling) {
    const auto &row = all[i];
    if (row.kind != RcpXmlNodeKind::element)
      continue;
    if (row.name == "R") {
      require(!out.rotation, "duplicate RCP tform rotation");
      out.rotation = rotation(xml, i);
    } else if (row.name == "T" || row.name == "S") {
      auto &dst = row.name == "T" ? out.translation : out.scale;
      require(!dst, "duplicate RCP tform vector");
      dst = Point{detail::rcp_number(xml.attribute(i, "x")),
                  detail::rcp_number(xml.attribute(i, "y")),
                  detail::rcp_number(xml.attribute(i, "z"))};
    }
  }
  return out;
}

struct RcpAnnotationIndex::Impl {
  RcpProjectReader project;
  const RcpXmlDocument &xml;
  std::vector<RcpAnnotation> items;
  std::vector<RcpView25D> saved;
  std::vector<RcpNavigatorView25D> navigator;
  std::vector<RcpAnnotationVisibility> visible;
  RcpAnnotationDisplay display;
  std::vector<RcpViewIssue> errors;
  std::map<Guid, Id> lookup, shots;
  using Uses = std::map<Guid, std::vector<RcpAnnotationUse>>;
  Uses tags, attachments;
  std::vector<RcpComment> comments;
  std::vector<RcpCommentField> comment_fields;
  std::map<Key, Id, std::less<>> comment_ids;
  uint64_t remaining;
  void take() {
    require(remaining != 0, "RCP annotation record limit");
    --remaining;
  }
  void issue(Id i, std::string message) {
    errors.push_back({i, std::move(message)});
  }
  template <class F> void children(Id owner, F f) {
    if (owner == none)
      return;
    auto all = xml.nodes();
    for (Id i = all[owner].first_child; i != none; i = all[i].next_sibling)
      if (all[i].kind == RcpXmlNodeKind::element)
        f(i, Key(all[i].name));
  }
  Nodes fields(Id owner) {
    Nodes result;
    children(owner, [&](Id i, Key name) {
      take();
      // These are repeatable records, collected separately in XML order.
      if (discussion_field(name))
        return;
      auto [it, added] = result.emplace(name, i);
      if (!added) {
        issue(i, "duplicate " + std::string(name));
        it->second = none;
      }
    });
    return result;
  }
  Id child(Id owner, Key name, bool *complete = nullptr) {
    Id out = none;
    bool seen = false;
    children(owner, [&](Id i, Key key) {
      if (name != key)
        return;
      take();
      if (seen) {
        issue(i, "duplicate " + std::string(key));
        if (complete)
          *complete = false;
        out = none;
      } else
        out = i;
      seen = true;
    });
    return out;
  }
  Field attr(Id node, Key key = "Value") const {
    if (node == none)
      return {};
    return xml.attribute(node, key);
  }
  std::optional<int32_t> integer(Id i, Key key = "Value") {
    auto field = attr(i, key);
    if (!field)
      return {};
    if (auto n = detail::rcp_integer(*field))
      return n;
    issue(i, "invalid integer " + std::string(key));
    return {};
  }
  std::optional<double> number(Id i, Key key) {
    auto field = attr(i, key);
    if (!field)
      return {};
    try {
      return detail::rcp_number(field);
    } catch (const Error &) {
      issue(i, "invalid number " + std::string(key));
      return {};
    }
  }
  std::optional<Point> xyz(Id node, Key x = "x", Key y = "y", Key z = "z",
                           bool optional = false) {
    if (node == none)
      return {};
    auto a = attr(node, x), b = attr(node, y), c = attr(node, z);
    if (optional && !a && !b && !c)
      return {};
    try {
      return Point{detail::rcp_number(a), detail::rcp_number(b),
                   detail::rcp_number(c)};
    } catch (const Error &) {
      issue(node, "invalid or incomplete triple");
      return {};
    }
  }
  std::optional<std::array<double, 2>> angle(Id i) {
    if (i == none)
      return {};
    auto x = number(i, "x"), y = number(i, "y");
    if (x && y)
      return std::array{*x, *y};
    issue(i, "invalid or incomplete pick angle");
    return {};
  }
  RcpAnnotationRef ref(Id i, Key key = "Value") {
    RcpAnnotationRef out{i, attr(i, key), {}};
    if (i == none)
      return out;
    if (out.value)
      out.guid = detail::read_scan_guid(*out.value);
    if (out.guid == Guid{})
      out.guid.reset();
    if (!out.guid)
      issue(i, "invalid or missing annotation reference " + std::string(key));
    return out;
  }
  RcpAnnotationScan scan(Id i, Key key = "Value") {
    RcpAnnotationScan out{ref(i, key), {}, {}};
    if (out.guid) {
      out.match = project.find_scan(*out.guid);
      out.shot = detail::rcp_guid_link(shots, *out.guid);
    }
    return out;
  }
  RcpAnnotationLink find(const Guid &guid) const noexcept {
    return detail::rcp_guid_link(lookup, guid);
  }
  void resolve(RcpAnnotationRelation &r) {
    if (!r.guid)
      return;
    r.target = find(*r.guid);
    if (r.target.status != Status::unique)
      issue(r.xml_node, r.target.status == Status::ambiguous
                            ? "ambiguous annotation GUID"
                            : "unmatched annotation GUID");
  }
  void identify(Id index, bool duplicate) {
    auto &item = items[index];
    auto a = item.guid.guid, b = item.info.id.guid;
    bool conflict = duplicate || (a && b && a != b);
    if (conflict)
      issue(item.xml_node, "conflicting GUID and AnnotationInfo ID");
    auto add = [&](Guid id) {
      auto [it, added] = lookup.emplace(id, conflict ? none : index);
      if (!added) {
        it->second = none;
        issue(item.xml_node, "duplicate annotation identity");
      }
    };
    if (a)
      add(*a);
    if (b && b != a)
      add(*b);
  }
  void info(RcpAnnotationInfo &out, Id node) {
    if (node == none)
      return;
    out.xml_node = node;
    if (attr(node, "ID"))
      out.id = ref(node, "ID");
    out.title = attr(node, "Title");
    out.description = attr(node, "Description");
    out.source = xyz(node, "SourceX", "SourceY", "SourceZ", true);
    auto local = child(node, "LocalScanAnnotation");
    out.local_scan = scan(local, "ScanId");
    if (Id t = child(local, "tform"); t != none) {
      try {
        out.local_transform = rcp_saved_transform(project.project(), t);
      } catch (const Error &e) {
        issue(t, e.what());
      }
    }
    auto list = [&](Key key, auto &values) {
      children(child(node, key), [&](Id i, Key name) {
        take();
        if (name == "GUID")
          values.push_back(ref(i));
        else
          issue(i, "unexpected annotation reference entry");
      });
    };
    list("AnnotationAttachments", out.attachments);
    list("AnnnotationTags", out.tags);
  }
  RcpAnnotationPosition position(Id i) {
    RcpAnnotationPosition out;
    if (i == none)
      return out;
    out.xml_node = i;
    out.xyz = xyz(i);
    out.endpoint_type = attr(i, "EndPointType");
    Id end = child(i, "CylinderEndPoint");
    if (end != none) {
      auto &c = out.cylinder.emplace();
      c.xml_node = end;
      c.snap_mode = attr(end, "CylinderSnapMode");
      c.quality_preview_uuid = attr(end, "QualityPreviewUUID");
      Id cyl = child(end, "Cylinder");
      c.cylinder_node = cyl;
      c.radius = number(cyl, "radius");
      c.length = number(cyl, "length");
      c.center = xyz(cyl, "CenterX", "CenterY", "CenterZ");
      c.axis = xyz(cyl, "AxisX", "AxisY", "AxisZ");
      Id q = child(cyl, "FEQualityMetric");
      c.quality_node = q;
      c.mean_distance_deviation = number(q, "meanDistanceDeviation");
      c.standard_distance_deviation = number(q, "standardDistanceDeviation");
      c.mean_angle_deviation = number(q, "meanAngleDeviation");
      c.standard_angle_deviation = number(q, "standardAngleDeviation");
      c.coverage = number(q, "coverage");
    }
    return out;
  }
  void picks(RcpAnnotation &a, const Nodes &nodes) {
    constexpr Key names[][3] = {{"Pick1", "Pick1_25D", "Pick1_Angle"},
                                {"Pick2", "Pick2_25D", "Pick2_Angle"},
                                {"Pick3", "Pick3_25D", "Pick3_Angle"}};
    for (unsigned j = 0; j < 3; j++) {
      auto &n = names[j];
      Id p = get(nodes, n[0]), q = get(nodes, n[1]), r = get(nodes, n[2]);
      if (p == none && q == none && r == none)
        continue;
      a.picks.resize(j + 1);
      auto &pick = a.picks[j];
      pick.xml_node = p;
      pick.node_25d = q;
      pick.angle_node = r;
      pick.position = position(child(p, "Position"));
      pick.xyz = xyz(p, "x", "y", "z", pick.position.xml_node != none);
      pick.xyz_25d = xyz(q);
      pick.angle = angle(r);
    }
  }
  void mesh(RcpMarkupMesh &out, const Nodes &nodes) {
    auto list = [&](Key parent, Key entry, auto &values) {
      children(get(nodes, parent), [&](Id i, Key key) {
        take();
        if (key == entry)
          values.push_back(xyz(i));
        else
          issue(i, "unexpected markup vector entry");
      });
    };
    list("VertexList", "Vertex", out.vertices);
    list("NormalList", "Normal", out.normals);
    children(get(nodes, "TriangleMesh"), [&](Id i, Key key) {
      take();
      if (key != "Triangle") {
        issue(i, "unexpected markup triangle entry");
        return;
      }
      auto &row = out.triangles.emplace_back();
      auto a = integer(i, "V1"), b = integer(i, "V2"), c = integer(i, "V3");
      if (!a || !b || !c) {
        issue(i, "invalid markup triangle");
        return;
      }
      row = std::array{*a, *b, *c};
      for (auto v : *row)
        if (v < 0 || static_cast<size_t>(v) >= out.vertices.size() ||
            !out.vertices[v]) {
          issue(i,
                "markup triangle has no matching vertex at the stored index");
          break;
        }
    });
  }
  void read(Id i, Kind type) {
    auto &a = items.emplace_back();
    a.xml_node = i;
    a.kind = type;
    if (type == Kind::unknown) {
      issue(i, "unknown measurement element");
      return;
    }
    auto nodes = fields(i);
    auto node = [&](Key name) { return get(nodes, name); };
    auto rgb = [&](Key name) { return xyz(node(name), "r", "g", "b"); };
    a.guid = ref(node("GUID"));
    info(a.info, node("AnnotationInfo"));
    a.related_3d = {ref(node("Relate3DGUID")), {}};
    a.related_25d = {ref(node("Relate25DGUID")), {}};
    a.scan = type == Kind::markup && attr(i, "scanID") ? scan(i, "scanID")
                                                       : scan(node("ScanId"));
    a.name = attr(node("NodeName"));
    a.text = attr(node("Text"));
    a.description = attr(node("Description"));
    a.path = attr(node("Path"));
    a.visible = type == Kind::markup || type == Kind::attached_project
                    ? integer(i, "visible")
                    : integer(node("Visible"));
    a.precision = integer(node("Precision"));
    a.units = integer(node("Units"));
    a.source = integer(node("MeasurementSource"));
    a.converted = integer(node("HasConverted"));
    a.style =
        type == Kind::markup ? integer(i, "style") : integer(node("ShowStyle"));
    a.text_rgb = rgb("TextColor");
    a.line_rgb = rgb("LineColor");
    a.fill_rgb = rgb("FillColor");
    a.normal1 = xyz(node("Normal1"));
    a.normal2 = xyz(node("Normal2"));
    a.angle = angle(node("Pick_Angle"));
    a.position = position(node("Position"));
    picks(a, nodes);
    if (auto snap = node("OrthoSnap"); snap != none) {
      auto &s = a.snap.emplace();
      s.xml_node = snap;
      s.direction = attr(snap, "Direction");
      s.resolution_mode = attr(snap, "ResolutionMode");
      s.coordinate = xyz(child(snap, "SnapCoordinate"));
      s.frame_node = child(snap, "SnapFrame");
      s.fixed_node = child(s.frame_node, "SnapFrameFixed");
      s.global = integer(child(s.frame_node, "SnapFrameGlobal"));
      if (Id r = child(s.fixed_node, "R"); r != none) {
        try {
          s.fixed_rotation = rotation(xml, r);
        } catch (const Error &e) {
          issue(r, e.what());
        }
      }
    }
    if (type == Kind::markup)
      mesh(a.mesh.emplace(), nodes);
    if (type == Kind::attached_project) {
      auto file = node("FileReference");
      a.path = attr(file, "path");
      a.relative_path = attr(file, "relativePath");
    }
    const bool duplicate_identity =
        (nodes.contains("GUID") && node("GUID") == none) ||
        (nodes.contains("AnnotationInfo") && node("AnnotationInfo") == none);
    if (duplicate_identity) {
      children(i, [&](Id n, Key name) {
        if (name != "GUID" && name != "AnnotationInfo")
          return;
        auto field = attr(n, name == "GUID" ? "Value" : "ID");
        if (!field)
          return;
        auto id = detail::read_scan_guid(*field);
        if (id && *id != Guid{})
          lookup[*id] = none;
      });
    }
    identify(static_cast<Id>(items.size() - 1), duplicate_identity);
  }
  RcpAnnotationVisibility visibility(Id owner) {
    RcpAnnotationVisibility out;
    out.xml_node = child(owner, "VisibleAnnotations", &out.complete);
    children(out.xml_node, [&](Id i, Key name) {
      take();
      if (name != "GUID") {
        issue(i, "unexpected visible annotation entry");
        out.complete = false;
        return;
      }
      auto &entry = out.entries.emplace_back();
      static_cast<RcpAnnotationRef &>(entry) = ref(i);
      resolve(entry);
      if (entry.target.status != Status::unique)
        out.complete = false;
    });
    return out;
  }
  void views() {
    auto &doc = project.project();
    for (auto &view : doc.saved_view_states()) {
      take();
      visible.push_back(visibility(view.xml_node));
    }
    std::map<Key, Id> targets, entries;
    auto insert = [](auto &map, Field key, Id value) {
      if (key && !key->empty()) {
        auto [it, added] = map.emplace(*key, value);
        if (!added)
          it->second = none;
      }
    };
    children(child(xml.root(), "ViewStates25D"), [&](Id i, Key name) {
      take();
      if (name != "ViewState25D") {
        issue(i, "unexpected ViewStates25D element");
        return;
      }
      auto &view = saved.emplace_back();
      view.xml_node = i;
      view.id = attr(i, "ID");
      view.title = attr(i, "Title");
      view.scan = scan(i, "ScanID");
      view.direction = xyz(i, "DirectionX", "DirectionY", "DirectionZ", true);
      view.fov = number(i, "FOV");
      view.color_mode = integer(i, "ColorMode");
      view.visible_annotations = visibility(i);
      insert(targets, view.id, static_cast<Id>(saved.size() - 1));
    });
    auto group_entries = [&](Id i, Id parent) {
      children(i, [&](Id node, Key name) {
        if (name != "ViewState25D")
          return;
        take();
        auto &entry = navigator.emplace_back();
        entry.xml_node = node;
        entry.parent_group = parent;
        entry.id = attr(node, "ID");
        entry.title = attr(node, "Title");
        insert(entries, entry.id, node);
      });
    };
    auto states = child(child(xml.root(), "ProjectNavigator"), "States");
    if (states == none)
      return;
    group_entries(states, none);
    auto groups = doc.navigator_view_groups();
    for (Id j = 0; j < groups.size(); j++)
      group_entries(groups[j].xml_node, j);
    std::sort(navigator.begin(), navigator.end(),
              [](auto &a, auto &b) { return a.xml_node < b.xml_node; });
    for (auto &entry : navigator) {
      if (!entry.id || entry.id->empty())
        continue;
      auto it = targets.find(*entry.id);
      if (it == targets.end())
        entry.saved_view.status = Status::no_match;
      else if (it->second == none || entries.at(*entry.id) == none)
        entry.saved_view.status = Status::ambiguous;
      else
        entry.saved_view = {Status::unique, it->second};
    }
  }
  static std::span<const RcpAnnotationUse> uses(const Uses &table,
                                                const Guid &id) noexcept {
    auto it = table.find(id);
    if (it == table.end())
      return {};
    return it->second;
  }
  void reverse_links() {
    auto append = [](Uses &out, Id i, const auto &refs) {
      for (Id j = 0; j < refs.size(); ++j)
        if (refs[j].guid)
          out[*refs[j].guid].push_back({i, j});
    };
    for (Id i = 0; i < items.size(); ++i) {
      append(tags, i, items[i].info.tags);
      append(attachments, i, items[i].info.attachments);
    }
  }
  RcpAnnotationLink find_comment(Key id) const noexcept {
    if (id.empty())
      return {};
    auto it = comment_ids.find(id);
    if (it == comment_ids.end())
      return {Status::no_match};
    if (it->second == none)
      return {Status::ambiguous};
    return {Status::unique, it->second};
  }
  void discussion() {
    // Comment elements do not require a specific parent. Carry the enclosing
    // measurement through the walk without climbing the tree for each reply.
    struct Frame {
      Id next, owner;
    };
    const auto all = xml.nodes();
    std::vector<Frame> stack{{xml.root(), none}};
    Id next_item = 0;
    using K = RcpCommentField::Kind;
    while (!stack.empty()) {
      auto [i, owner] = stack.back();
      if (i == none) {
        stack.pop_back();
        continue;
      }
      const auto &n = all[i];
      stack.back().next = n.next_sibling;
      if (n.kind != RcpXmlNodeKind::element)
        continue;
      if (next_item < items.size() && items[next_item].xml_node == i) {
        if (items[next_item].kind != Kind::unknown)
          owner = next_item;
        ++next_item;
      }
      if (n.first_child != none)
        stack.push_back({n.first_child, owner});
      if (n.name == "Comment") {
        take();
        Id slot = static_cast<Id>(comments.size());
        auto &c = comments.emplace_back();
        c.xml_node = i;
        c.parent_node = n.parent;
        c.annotation = owner;
        c.id = attr(i, "ID");
        c.user = attr(i, "User");
        c.user_id = attr(i, "UserId");
        c.text = attr(i, "CommentText");
        c.time_created = attr(i, "TimeCreated");
        c.time_published = attr(i, "TimePublished");
        c.original_post = integer(i, "IsOriginalPost");
        c.published = integer(i, "IsPublished");
        if (c.id && !c.id->empty()) {
          auto [it, added] = comment_ids.emplace(*c.id, slot);
          if (!added) {
            it->second = none;
            issue(i, "duplicate RCP comment ID");
          }
        }
        continue;
      }
      K k;
      if (n.name == "CommentId")
        k = K::comment_id;
      else if (n.name == "HasUnreadItems")
        k = K::has_unread_items;
      else if (n.name == "IsResolved")
        k = K::is_resolved;
      else if (n.name == "ReplyCount")
        k = K::reply_count;
      else
        continue;
      take();
      auto &f = comment_fields.emplace_back();
      f.xml_node = i;
      f.parent_node = n.parent;
      f.annotation = owner;
      f.kind = k;
      f.value = attr(i);
      if (!f.value)
        issue(i, "missing RCP comment field value");
      else if (k != K::comment_id)
        f.integer = integer(i);
    }
    for (auto &f : comment_fields)
      if (f.kind == K::comment_id)
        f.comment = find_comment(f.value.value_or(""));
  }
  Impl(const RcpProjectReader &reader, uint64_t limit, uint32_t max_annotations)
      : project(reader), xml(project.project().xml()), remaining(limit) {
    auto records = project.project().shots();
    for (Id i = 0; i < records.size(); ++i) {
      take();
      auto id = detail::read_scan_guid(records[i].id.value_or(""));
      if (!id || *id == Guid{})
        continue;
      auto [it, added] = shots.emplace(*id, i);
      if (!added)
        it->second = none;
    }
    auto show = child(xml.root(), "ShowAnnotations");
    display = {show, integer(show, "ShowMeasurements"),
               integer(show, "ShowNotes"), integer(show, "ShowTags")};
    children(child(xml.root(), "Measurements"), [&](Id i, Key name) {
      take();
      if (discussion_field(name))
        return;
      require(items.size() < max_annotations, "RCP annotation count limit");
      read(i, kind(name));
    });
    for (auto &a : items) {
      resolve(a.related_3d);
      resolve(a.related_25d);
    }
    reverse_links();
    discussion();
    views();
  }
};
RcpAnnotationIndex::RcpAnnotationIndex(const RcpProjectReader &p,
                                       uint64_t limit, uint32_t max_annotations)
    : impl_(std::make_shared<Impl>(p, limit, max_annotations)) {}
const RcpProjectReader &RcpAnnotationIndex::project() const noexcept {
  return impl_->project;
}
const RcpAnnotationDisplay &RcpAnnotationIndex::display() const noexcept {
  return impl_->display;
}
std::span<const RcpAnnotation>
RcpAnnotationIndex::annotations() const noexcept {
  return impl_->items;
}
std::span<const RcpView25D> RcpAnnotationIndex::views_25d() const noexcept {
  return impl_->saved;
}
std::span<const RcpNavigatorView25D>
RcpAnnotationIndex::navigator_25d() const noexcept {
  return impl_->navigator;
}
RcpAnnotationLink RcpAnnotationIndex::find(const Guid &id) const noexcept {
  return impl_->find(id);
}
std::span<const RcpAnnotationUse>
RcpAnnotationIndex::tag_uses(const Guid &id) const noexcept {
  return Impl::uses(impl_->tags, id);
}
std::span<const RcpAnnotationUse>
RcpAnnotationIndex::attachment_uses(const Guid &id) const noexcept {
  return Impl::uses(impl_->attachments, id);
}
std::span<const RcpComment> RcpAnnotationIndex::comments() const noexcept {
  return impl_->comments;
}
std::span<const RcpCommentField>
RcpAnnotationIndex::comment_fields() const noexcept {
  return impl_->comment_fields;
}
RcpAnnotationLink RcpAnnotationIndex::find_comment(Key id) const noexcept {
  return impl_->find_comment(id);
}
const RcpAnnotationVisibility &
RcpAnnotationIndex::visible_annotations(Id id) const {
  require(id < impl_->visible.size(), "RCP annotation view out of range");
  return impl_->visible[id];
}
const RcpAnnotationVisibility &
RcpAnnotationIndex::visible_annotations(const RcpSavedViewQuery &view) const {
  require(&view.document().xml() == &impl_->xml,
          "RCP annotation view belongs to a different project");
  return visible_annotations(view.index());
}
std::span<const RcpViewIssue> RcpAnnotationIndex::issues() const noexcept {
  return impl_->errors;
}
} // namespace nwd
