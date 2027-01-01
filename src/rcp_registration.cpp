#include "nwd/rcp_registration.hpp"
#include "rcp_number.hpp"
#include <algorithm>
#include <map>

namespace nwd {
namespace {
using Key = std::string_view;
using Point = RcpSelectionPoint;
using Status = RcpIdentityLinkStatus;
using Lookup = std::map<Key, Id>;
using detail::require;
void insert(Lookup &index, RcpField id, Id i) {
  if (!id || id->empty())
    return;
  auto [it, added] = index.emplace(*id, i);
  if (!added)
    it->second = none;
}
RcpRegistrationLink resolve(const Lookup &from, const Lookup &to,
                            RcpField key) {
  if (!key || key->empty())
    return {};
  auto it = to.find(*key);
  if (it == to.end())
    return {Status::no_match};
  if (it->second == none || from.at(*key) == none)
    return {Status::ambiguous};
  return {Status::unique, it->second};
}
Point cross(Point a, Point b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
          a[0] * b[1] - a[1] * b[0]};
}
Point unit(Point v) {
  double n = std::hypot(v[0], v[1], v[2]);
  require(std::isfinite(n) && n > 0, "degenerate RCP box orientation");
  for (double &c : v)
    c /= n;
  return v;
}
RcpOrientedBox oriented_box(const RcpSavedTransform &t) {
  RcpOrientedBox b;
  b.center = t.translation.value_or(Point{});
  b.size = t.scale.value_or(Point{1, 1, 1});
  for (double c : b.size)
    require(c >= 0, "negative RCP box size");
  b.rotation = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  if (t.rotation) {
    // Reconstruct a right-handed frame from the first two saved columns.
    const auto &r = *t.rotation;
    Point x = unit({r[0], r[3], r[6]}), y = unit({r[1], r[4], r[7]});
    Point z = unit(cross(x, y));
    y = unit(cross(z, x));
    for (unsigned j = 0; j < 3; ++j) {
      b.rotation[3 * j] = x[j];
      b.rotation[3 * j + 1] = y[j];
      b.rotation[3 * j + 2] = z[j];
    }
  }
  constexpr unsigned masks[] = {2, 1, 4};
  b.minimum = b.maximum = b.center;
  for (unsigned i = 0; i < 8; ++i) {
    Point &p = b.corners[i];
    p = b.center;
    for (unsigned j = 0; j < 3; ++j) {
      for (unsigned axis = 0; axis < 3; ++axis)
        p[j] += b.rotation[j * 3 + axis] * b.size[axis] *
                ((i & masks[axis]) ? -0.5 : 0.5);
      require(std::isfinite(p[j]), "non-finite RCP box corner");
      b.minimum[j] = std::min(p[j], b.minimum[j]);
      b.maximum[j] = std::max(p[j], b.maximum[j]);
    }
  }
  return b;
}
} // namespace
bool RcpOrientedBox::contains(Point p) const noexcept {
  for (unsigned a = 0; a < 3; ++a) {
    double d = 0;
    for (unsigned j = 0; j < 3; ++j)
      d += (p[j] - center[j]) * rotation[j * 3 + a];
    if (!std::isfinite(d) || std::abs(d) > 0.5 * size[a])
      return false;
  }
  return true;
}

struct RcpRegistrationIndex::Impl {
  RcpProjectDocument doc;
  const RcpXmlDocument &xml;
  RcpRegistrationProject project;
  std::vector<RcpRegistrationShot> shots;
  std::vector<RcpRegistrationGroup> groups;
  std::vector<RcpRegistrationMap> maps;
  std::vector<RcpPairMatchResult> matches;
  std::vector<RcpViewIssue> issues;
  uint64_t remaining;
  void take() {
    require(remaining != 0, "RCP registration record limit");
    --remaining;
  }
  void issue(Id i, std::string msg) {
    take();
    issues.push_back({i, std::move(msg)});
  }
  RcpField field(Id i, Key name) const {
    return i == none ? RcpField{} : xml.attribute(i, name);
  }
  template <class F> void each(Id parent, Key name, F f) const {
    if (parent == none)
      return;
    auto nodes = xml.nodes();
    for (Id i = nodes[parent].first_child; i != none; i = nodes[i].next_sibling)
      if (nodes[i].kind == RcpXmlNodeKind::element && nodes[i].name == name)
        f(i);
  }
  Id child(Id parent, Key name) {
    Id result = none;
    bool duplicate = false;
    each(parent, name, [&](Id i) {
      if (result != none)
        duplicate = true;
      result = i;
    });
    if (duplicate) {
      issue(parent, "duplicate RCP element " + std::string(name));
      return none;
    }
    return result;
  }
  std::optional<int32_t> integer(Id i, Key name) {
    auto text = field(i, name);
    if (!text)
      return {};
    auto n = detail::rcp_integer(*text);
    if (!n)
      issue(i, "invalid integer " + std::string(name));
    return n;
  }
  std::optional<bool> flag(Id i, Key name) {
    if (auto v = integer(i, name))
      return *v != 0;
    return {};
  }
  std::optional<double> number(Id i, Key name) {
    auto text = field(i, name);
    if (!text)
      return {};
    try {
      return detail::rcp_number(text);
    } catch (const Error &) {
      issue(i, "invalid number " + std::string(name));
      return {};
    }
  }
  std::optional<RcpSavedTransform> transform(Id i) {
    Id node = child(i, "tform");
    if (node == none)
      return {};
    try {
      return rcp_saved_transform(doc, node);
    } catch (const Error &e) {
      issue(node, e.what());
      return {};
    }
  }
  RcpScanImport settings(Id i) {
    RcpScanImport s;
    s.xml_node = i;
    Id t = s.text_node = child(i, "ScanImportTextSettings");
    s.unit_scale = number(t, "unitScale");
    s.skip_lines = integer(t, "skipLines");
    s.separator = field(t, "separator");
    s.import_columns = field(t, "importColumns");
    each(t, "TextImportColumn", [&](Id col) {
      take();
      s.columns.push_back({col, integer(col, "index")});
    });
    Id f = s.filter_node = child(i, "ScanImportFilterSettings");
    s.noise_level = field(child(f, "NoiseFilter"), "level");
    Id range = child(f, "RangeClip"), intensity = child(f, "IntensityClip");
    s.range_min = number(range, "min");
    s.range_max = number(range, "max");
    s.intensity_min = number(intensity, "min");
    s.intensity_max = number(intensity, "max");
    Id a = s.advanced_node = child(i, "ScanImportAdvancedSettings");
    s.density = integer(a, "density");
    s.up_direction = field(a, "upDirection");
    s.original_cs = field(a, "originalCS");
    s.target_cs = field(a, "targetCS");
    s.original_vcs = field(a, "originalVCS");
    s.target_vcs = field(a, "targetVCS");
    return s;
  }
  void shot(Id i) {
    take();
    auto &s = shots.emplace_back();
    s.xml_node = i;
    s.has_rgb = flag(i, "HasRGB");
    s.has_intensity = flag(i, "HasIntensity");
    s.scale_adjustment = field(i, "scaleAdjustment");
    s.shot_guid = field(i, "shot360GUID");
    s.shot_version = field(i, "shot360GUIDver");
    s.thumbnail_guid = field(i, "thumbnail360GUID");
    s.thumbnail_version = field(i, "thumbnail360GUIDver");
    s.header_guid = field(i, "header360GUID");
    s.header_version = field(i, "header360GUIDver");
    s.hash = field(i, "hash");
    s.transform = transform(i);
    s.box_node = child(i, "OrientedBoundingBox");
    s.box_transform = transform(s.box_node);
    if (s.box_transform) {
      try {
        s.box = oriented_box(*s.box_transform);
      } catch (const Error &e) {
        issue(s.box_node, e.what());
      }
    }
    if (auto node = child(i, "ScanImportSettings"); node != none)
      s.settings = settings(node);
  }
  void map(Id i, Id owner) {
    take();
    auto &m = maps.emplace_back();
    m.xml_node = i;
    m.group = owner;
    m.id = field(i, "id");
    m.name = field(i, "name");
    m.guid = field(i, "map360GUID");
    m.version = field(i, "map360GUIDver");
    m.transform = transform(i);
    m.bounds_node = child(i, "bounds");
    if (m.bounds_node == none)
      return;
    constexpr Key names[] = {"minx", "miny", "minz", "maxx", "maxy", "maxz"};
    std::array<double, 6> values;
    try {
      for (unsigned j = 0; j < 6; ++j)
        values[j] = detail::rcp_number(field(m.bounds_node, names[j]));
      m.bounds = values;
    } catch (const Error &e) {
      issue(m.bounds_node, e.what());
    }
  }
  void group(Id i, Id parent) {
    take();
    auto &g = groups.emplace_back();
    g.xml_node = i;
    g.parent = parent;
    g.name = field(i, "name");
    g.id = field(i, "id");
    g.transform = transform(i);
    Id l = child(i, "LaserRegInfo");
    if (l != none) {
      auto &laser = g.laser.emplace();
      laser.xml_node = l;
      laser.registered = flag(l, "isReg");
      laser.bundle_adjusted = flag(l, "isBundleAdjusted");
      laser.level = field(l, "level");
      laser.status = field(l, "status");
      laser.overlap = number(l, "overlap");
      laser.quality = number(l, "quality");
      laser.orthonormality = number(l, "orthonormality");
      laser.adjustment_residual = number(l, "adjustmentResidual");
    }
  }
  void pairs(Id parent, std::vector<RcpRegistrationPair> &out) {
    each(parent, "IdPair", [&](Id i) {
      take();
      out.push_back({i, integer(i, "leftId"), integer(i, "rightId")});
    });
  }
  void result(Id node, Id owner) {
    take();
    auto &m = matches.emplace_back();
    m.xml_node = node;
    m.map_node = owner;
    pairs(node, m.pairs);
    each(node, "MatchingScan", [&](Id i) {
      take();
      auto &s = m.scans.emplace_back();
      s.xml_node = i;
      s.status = integer(i, "status");
      s.weight = number(i, "weight");
      s.transform = transform(i);
      pairs(i, s.pairs);
      Id j = s.metrics_node = child(i, "MatchingMetrics");
      s.match = integer(j, "match");
      s.no_match = integer(j, "noMatch");
      s.overlap = number(j, "overlap");
      s.balance = number(j, "balance");
      s.quality = number(j, "quality");
    });
  }
  Impl(const RcpProjectDocument &source, uint64_t limit)
      : doc(source), xml(doc.xml()), remaining(limit) {
    Id root = xml.root();
    each(root, "Project", [&](Id i) {
      if (project.xml_node == none)
        project.xml_node = i;
      else
        issue(i, "extra Project ignored");
    });
    Id p = project.xml_node;
    if (p == none)
      return;
    project.version = field(p, "ver");
    project.app = field(p, "app");
    project.path = field(p, "path");
    project.cache = field(p, "cache");
    Lookup by_shot, by_group;
    for (auto &s : doc.shots()) {
      insert(by_shot, s.id, static_cast<Id>(shots.size()));
      shot(s.xml_node);
    }
    // Walk group branches iteratively, including maps at their saved positions.
    auto nodes = xml.nodes();
    Id parent = none, i = nodes[p].first_child;
    while (i != none || parent != none) {
      if (i == none) {
        i = nodes[groups[parent].xml_node].next_sibling;
        parent = groups[parent].parent;
        continue;
      }
      const auto &n = nodes[i];
      if (n.kind == RcpXmlNodeKind::element) {
        if (n.name == "GroupInfo") {
          group(i, parent);
          parent = static_cast<Id>(groups.size() - 1);
          insert(by_group, groups.back().id, parent);
          i = n.first_child;
          continue;
        }
        if (n.name == "map")
          map(i, parent);
      }
      i = n.next_sibling;
    }
    for (size_t j = 0; j < shots.size(); ++j)
      shots[j].group = resolve(by_shot, by_group, doc.shots()[j].id);
    for (auto &g : groups)
      g.shot = resolve(by_group, by_shot, g.id);
    Id a = project.auto_registration_node = child(p, "AutoRegInfo");
    project.phase = integer(a, "Phase");
    each(a, "PairMatchMap", [&](Id owner) {
      each(owner, "PairMatchResult", [&](Id n) { result(n, owner); });
    });
  }
};
RcpRegistrationIndex::RcpRegistrationIndex(const RcpProjectDocument &doc,
                                           uint64_t max_records)
    : impl_(std::make_shared<Impl>(doc, max_records)) {}
const RcpProjectDocument &RcpRegistrationIndex::document() const noexcept {
  return impl_->doc;
}
const RcpRegistrationProject &RcpRegistrationIndex::project() const noexcept {
  return impl_->project;
}
std::span<const RcpRegistrationShot>
RcpRegistrationIndex::shots() const noexcept {
  return impl_->shots;
}
std::span<const RcpRegistrationGroup>
RcpRegistrationIndex::groups() const noexcept {
  return impl_->groups;
}
std::span<const RcpRegistrationMap>
RcpRegistrationIndex::maps() const noexcept {
  return impl_->maps;
}
std::span<const RcpPairMatchResult>
RcpRegistrationIndex::matches() const noexcept {
  return impl_->matches;
}
std::span<const RcpViewIssue> RcpRegistrationIndex::issues() const noexcept {
  return impl_->issues;
}
} // namespace nwd
