#include "geometry_stream.hpp"
#include <nwd/plot.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <tuple>

namespace nwd {
std::optional<PlotSegmentKind> plot_segment_kind(uint32_t t) noexcept {
  using K = PlotSegmentKind;
  switch (t) {
  case 111:
    return K::arc;
  case 114:
    return K::circle;
  case 116:
    return K::ellipse;
  case 132:
    return K::point_list;
  case 133:
    return K::cubic_bezier;
  case 134:
    return K::polyline;
  case 135:
    return K::quadratic_bezier;
  case 136:
    return K::triangles;
  default:
    return {};
  }
}
std::optional<PlotBrushKind> plot_brush_kind(uint32_t t) noexcept {
  using K = PlotBrushKind;
  switch (t) {
  case 119:
    return K::geometry;
  case 121:
    return K::hatch;
  case 122:
    return K::image;
  case 124:
    return K::linear_gradient;
  case 137:
    return K::radial_gradient;
  case 139:
    return K::solid;
  case 148:
    return K::vertex_color;
  default:
    return {};
  }
}
std::optional<PlotContentKind> plot_representation_kind(uint32_t t) noexcept {
  if (t == 172)
    return PlotContentKind::path;
  if (t == 175)
    return PlotContentKind::text;
  return {};
}
std::optional<PlotContentKind> plot_appearance_kind(uint32_t t) noexcept {
  if (t == 176)
    return PlotContentKind::path;
  if (t == 177)
    return PlotContentKind::text;
  return {};
}
namespace {
constexpr double turn = 2 * std::numbers::pi;
std::optional<std::array<double, 2>> arc_angles(const PlotConic &p) noexcept {
  if (!p.start_angle || !p.end_angle || !p.sweep_direction)
    return {};
  auto wrap = [](double x) {
    double y = x < 0 ? x + turn : x;
    return y >= turn ? x - turn : y;
  };
  double a = wrap(*p.start_angle), b = wrap(*p.end_angle);
  if (!(a >= 0 && a < turn && b >= 0 && b < turn))
    return {};
  return std::array<double, 2>{a, b};
}
} // namespace
std::optional<PlotArc> plot_arc(const PlotConic &p) noexcept {
  auto angles = arc_angles(p);
  if (!angles || *p.sweep_direction > 1 || !p.rotation || !p.minor_radius ||
      !std::isfinite(*p.rotation))
    return {};
  auto [a, b] = *angles;
  double sweep = b - a;
  if (*p.sweep_direction == 1) {
    if (sweep <= 0)
      sweep += turn;
  } else if (sweep >= 0)
    sweep -= turn;
  double c = std::cos(*p.rotation), s = std::sin(*p.rotation);
  auto point = [&](double angle) {
    double x = p.radius * std::cos(angle),
           y = *p.minor_radius * std::sin(angle);
    return std::array<double, 2>{p.center[0] + x * c - y * s,
                                 p.center[1] + x * s + y * c};
  };
  PlotArc r{point(*p.start_angle), point(*p.end_angle), sweep};
  for (auto pair : {r.start, r.end})
    if (!std::isfinite(pair[0]) || !std::isfinite(pair[1]))
      return {};
  return r;
}

std::optional<uint32_t>
plot_segment_complexity(const ObjectGraph &g, Id id,
                        PlotComplexityProfile profile) noexcept {
  if (id >= g.objects.size())
    return {};
  const auto t = g.objects[id].type;
  if (!plot_segment_kind(t))
    return {};
  if (t >= 132) {
    auto p = plot_fields<PlotPointSegment>(g, id);
    if (!p)
      return {};
    uint64_t n = p->points.size();
    if (n > INT32_MAX)
      return {};
    if (t == 133 || t == 135) {
      const uint64_t degree = t == 133 ? 3 : 2;
      const uint64_t skip =
          profile == PlotComplexityProfile::reader_2013 ? degree + 1 : 1;
      n = n > skip ? (n - skip) / degree * 32 : 0;
    }
    if (n > INT32_MAX)
      return {};
    return static_cast<uint32_t>(n);
  }
  auto p = plot_fields<PlotConic>(g, id);
  if (!p)
    return {};
  if (t != 111)
    return 32;
  const auto angles = arc_angles(*p);
  if (!angles)
    return {};
  auto [a, b] = *angles;
  bool increasing = *p->sweep_direction == 1;
  double fraction = std::abs(a - b) / turn;
  if (!(increasing ? b > a : a > b))
    fraction = 1 - fraction;
  return static_cast<uint32_t>(fraction * 32 + 1);
}

namespace {
using Scope = ModelRecordScope;
using Role = PlotEdgeRole;
using Status = PlotLinkStatus;
using Key = std::tuple<Scope, Id, Id>;
Key key(ModelRecord r) { return {r.scope, r.index, r.object}; }
void charge_plot(uint64_t &work, size_t n = 1) {
  detail::require(n <= work, "drawing index work limit");
  work -= n;
}
const Model &plot_model(const Project &p, Id source, Id model) {
  detail::require(source < p.sources.size() && p.sources[source].scene &&
                      model < p.sources[source].scene->models.size(),
                  "drawing model");
  return p.sources[source].scene->models[model];
}
} // namespace

struct PlotIndex::Impl {
  const Model &model;
  std::vector<PlotDefinition> definitions;
  std::map<Key, Id> by_record;
  std::vector<PlotEdge> edges;
  std::map<Key, std::vector<Id>> reverse;
  std::map<Id, Id> resources;
  std::map<Id, Id> geometries;
  struct Range {
    Id first = 0, count = 0;
  };
  std::map<Key, Range> ranges;
  std::vector<PlotAttachment> attachments;
  std::map<Key, std::vector<Id>> attached;

  const PlotDefinition *find(ModelRecord r) const noexcept {
    auto it = by_record.find(key(r));
    return it == by_record.end() ? nullptr : &definitions[it->second];
  }
  void connect(const ObjectGraph &g, ModelRecord r, uint64_t &work) {
    auto first = static_cast<Id>(edges.size());
    auto append = [&](PlotEdge e) {
      charge_plot(work);
      detail::require(edges.size() < none - 1, "drawing edge limit");
      if (e.status == Status::resolved)
        reverse[key(e.to)].push_back(static_cast<Id>(edges.size()));
      edges.push_back(e);
    };
    auto link = [&](Role role, const PlotLink &v) {
      const auto hit = resolve_plot_link(model, g, v);
      auto dest = v.shared_index ? ModelRecord{Scope::shared_nodes} : r;
      dest.object = v.shared_index ? hit.owner : v.local.object;
      append({r, dest, role, none, v.shared_index, hit.status});
    };
    auto local = [&](Role role, Reference v, Id slot = none) {
      auto dest = r;
      dest.object = v.object;
      auto state = v.object == none              ? Status::null_value
                   : v.object < g.objects.size() ? Status::resolved
                                                 : Status::unavailable;
      append({r, dest, role, slot, {}, state});
    };
    auto list = [&](Role role, const auto &refs) {
      detail::require(refs.size() < none, "drawing list limit");
      for (Id i = 0; i < refs.size(); ++i)
        local(role, refs[i], i);
    };
    auto style = [&](const PlotStyle &s) {
      local(Role::opacity_mask, s.opacity_mask);
      list(Role::clip, s.clip);
    };
    const auto *d = find(r);
    if (!d) {
      auto view = geometry_object_view(g, r.object);
      if (view.special && view.special->billboard)
        local(Role::billboard_child, view.special->billboard->child);
    } else {
      const auto &f = d->payload->fields;
      if (auto a = std::get_if<PlotAttribute>(&f))
        list(Role::shape, a->shapes);
      if (auto a = std::get_if<PlotShape>(&f)) {
        local(Role::transform, a->transform);
        local(Role::geometry, a->geometry);
      }
      if (auto a = std::get_if<PlotRepresentation>(&f)) {
        local(Role::appearance, a->appearance);
        list(d->type == 172 ? Role::figure : Role::text_line, a->elements);
      }
      if (auto a = std::get_if<PlotAppearance>(&f)) {
        local(Role::viewport, a->viewport);
        local(Role::canvas, a->canvas);
        local(Role::style, a->style);
        if (d->type == 177)
          local(Role::font, a->font);
      }
      if (auto a = std::get_if<PlotFigure>(&f)) {
        link(Role::figure_style, a->style);
        list(Role::segment, a->segments);
      }
      if (auto a = std::get_if<PlotPathStyle>(&f)) {
        link(Role::fill, a->fill);
        link(Role::stroke, a->stroke);
        style(a->style);
      }
      if (auto a = std::get_if<PlotTextStyle>(&f)) {
        link(Role::text_brush, a->brush);
        style(a->style);
      }
      if (auto a = std::get_if<PlotCanvas>(&f))
        style(a->style);
      if (auto a = std::get_if<PlotViewport>(&f))
        list(Role::clip, a->clip);
      if (auto a = std::get_if<PlotFont>(&f); a && a->embedded)
        link(Role::embedded_font, *a->embedded);
      if (auto a = std::get_if<PlotStroke>(&f))
        local(Role::stroke_brush, a->brush);
      if (auto a = std::get_if<PlotHatch>(&f))
        list(Role::pattern, a->patterns);
      if (auto a = std::get_if<PlotGeometryBrush>(&f))
        local(Role::resource, a->resource);
      if (auto a = std::get_if<PlotResource>(&f))
        list(Role::shape, a->shapes);
      if (auto a = std::get_if<PlotImageBrush>(&f))
        local(Role::image_header, a->header);
    }
    if (edges.size() != first)
      ranges.emplace(key(r),
                     Range{first, static_cast<Id>(edges.size() - first)});
  }

  Impl(const Project &p, Id source, Id mid, uint64_t work)
      : model(plot_model(p, source, mid)) {
    using detail::require;
    charge_plot(work, model.geometries.size());
    charge_plot(work, model.graphs.size());
    auto visit = [&](const ObjectGraph &g, ModelRecord r) {
      if (g.plot_records.empty())
        return;
      charge_plot(work, g.plot_records.size());
      size_t begin = definitions.size();
      for (const auto &payload : g.plot_records) {
        r.object = payload.owner;
        require(r.object < g.objects.size() && definitions.size() < none - 1,
                "drawing object limit");
        const auto type = g.objects[r.object].type;
        auto id = static_cast<Id>(definitions.size());
        require(by_record.emplace(key(r), id).second,
                "duplicate drawing record");
        auto &d = definitions.emplace_back();
        d.record = r;
        d.type = type;
        d.payload = &payload;
        d.point_complexity = plot_segment_complexity(g, r.object);
        d.point_complexity_2013 =
            type == 133 || type == 135
                ? plot_segment_complexity(g, r.object,
                                          PlotComplexityProfile::reader_2013)
                : d.point_complexity;
        if (auto t = std::get_if<PlotTextLine>(&payload.fields);
            t && t->text < g.strings.size()) {
          std::string_view text = g.strings[t->text];
          charge_plot(work, text.size());
          if (auto u = detail::search_utf16(text, INT32_MAX))
            d.text_complexity = static_cast<uint32_t>(u->size());
        }
      }
      for (size_t i = begin; i < definitions.size(); ++i) {
        auto &d = definitions[i];
        connect(g, d.record, work);
        if (auto fig = std::get_if<PlotFigure>(&d.payload->fields)) {
          uint64_t sum = 0, older = 0;
          for (auto segment : fig->segments) {
            r.object = segment.object;
            auto s = find(r);
            if (!s || !plot_segment_kind(s->type) || !s->point_complexity ||
                !s->point_complexity_2013) {
              sum = older = none;
              break;
            }
            sum += *s->point_complexity;
            older += *s->point_complexity_2013;
          }
          if (sum <= INT32_MAX)
            d.point_complexity = static_cast<uint32_t>(sum);
          if (older <= INT32_MAX)
            d.point_complexity_2013 = static_cast<uint32_t>(older);
        }
      }
      if (g.geometry_arena) {
        charge_plot(work, g.geometry_arena->special.size());
        for (const auto &item : g.geometry_arena->special)
          if (item.data.type == 101) {
            r.object = item.owner;
            connect(g, r, work);
          }
      }
    };
    detail::visit_model_graphs(model, visit, [](auto, auto, const auto &) {});
    require(p.plot_resources.size() < none, "drawing resource count");
    charge_plot(work, p.plot_resources.size());
    for (Id i = 0; i < p.plot_resources.size(); ++i) {
      auto &f = p.plot_resources[i];
      if (f.source != source || f.model != mid)
        continue;
      auto it = by_record.find(key(f.record));
      require(it != by_record.end(), "missing drawing resource record");
      auto &d = definitions[it->second];
      require(d.resource == none &&
                  d.type ==
                      (f.kind == PlotResourceFile::Kind::font ? 117u : 122u),
              "drawing resource identity");
      d.resource = i;
      resources.emplace(i, it->second);
    }
    if (definitions.empty())
      return;
    if (std::any_of(definitions.begin(), definitions.end(), [](const auto &d) {
          return d.type == 106 && d.record.scope == Scope::metadata;
        })) {
      require(model.paths.size() < none, "drawing path count");
      charge_plot(work, model.paths.size());
      for (Id i = 0; i < model.paths.size(); ++i) {
        if (!i && model.missing_partition() &&
            model.hierarchy_root_alias == none)
          continue;
        auto &attrs = path_object(model, i).attributes;
        require(attrs.size() < none, "drawing attribute slots");
        charge_plot(work, attrs.size());
        for (Id slot = 0; slot < attrs.size(); ++slot) {
          auto a = attrs[slot];
          ModelRecord r{Scope::metadata, a.graph, a.object};
          if (auto d = find(r); d && d->type == 106) {
            require(attachments.size() < none - 1, "drawing occurrence limit");
            attached[key(r)].push_back(static_cast<Id>(attachments.size()));
            attachments.push_back({i, slot, r});
          }
        }
      }
    }
    // Page-local references can have graph number zero, just like partition
    // references. Resolve their owning graph before using the object ID.
    for (Id i = 0; i < model.geometries.size(); ++i) {
      auto &geo = model.geometries[i];
      if (!geo.plot && !geo.billboard)
        continue;
      ModelRecord r;
      auto ref = geo.plot ? geo.plot->representation : geo.billboard->child;
      if (detail::page_graph(geo))
        r = {Scope::geometry_page, i, ref.object};
      else if (ref.graph == none)
        r = {Scope::shared_nodes, none, ref.object};
      else
        r = {Scope::metadata, ref.graph, ref.object};
      auto graph = record_graph(model, r);
      if (!graph)
        continue;
      size_t hops = 0;
      while (r.object < graph->objects.size() &&
             graph->objects[r.object].type == 101) {
        charge_plot(work);
        require(++hops <= graph->objects.size(), "drawing billboard cycle");
        auto view = geometry_object_view(*graph, r.object);
        require(view.special && view.special->billboard,
                "drawing billboard record");
        r.object = view.special->billboard->child.object;
      }
      auto it = by_record.find(key(r));
      if (it != by_record.end() &&
          plot_representation_kind(definitions[it->second].type))
        geometries.emplace(i, it->second);
    }
  }
};

PlotIndex::PlotIndex(const Project &p, Id source, Id model, uint64_t work)
    : impl_(std::make_shared<Impl>(p, source, model, work)) {}
std::span<const PlotDefinition> PlotIndex::definitions() const noexcept {
  return impl_->definitions;
}
const PlotDefinition *PlotIndex::find(ModelRecord r) const noexcept {
  return impl_->find(r);
}
const PlotDefinition *PlotIndex::geometry(Id id) const {
  detail::require(id < impl_->model.geometries.size(),
                  "drawing geometry index");
  auto it = impl_->geometries.find(id);
  return it == impl_->geometries.end() ? nullptr
                                       : &impl_->definitions[it->second];
}
const PlotDefinition *PlotIndex::resource(Id id) const noexcept {
  auto it = impl_->resources.find(id);
  return it == impl_->resources.end() ? nullptr
                                      : &impl_->definitions[it->second];
}
std::span<const PlotAttachment> PlotIndex::attachments() const noexcept {
  return impl_->attachments;
}
std::span<const PlotAttachment> PlotIndex::path(Id path) const {
  detail::require(path < impl_->model.paths.size(), "drawing path index");
  auto rows = attachments();
  auto first = std::lower_bound(rows.begin(), rows.end(), path,
                                [](const auto &a, Id p) { return a.path < p; });
  auto last = std::upper_bound(first, rows.end(), path,
                               [](Id p, const auto &a) { return p < a.path; });
  return {first, last};
}
std::span<const Id> PlotIndex::attached(ModelRecord r) const noexcept {
  auto it = impl_->attached.find(key(r));
  if (it == impl_->attached.end())
    return {};
  return it->second;
}
std::span<const PlotEdge> PlotIndex::outgoing(ModelRecord r) const noexcept {
  auto it = impl_->ranges.find(key(r));
  if (it == impl_->ranges.end())
    return {};
  return edges().subspan(it->second.first, it->second.count);
}
std::span<const Id> PlotIndex::incoming(ModelRecord r) const noexcept {
  auto it = impl_->reverse.find(key(r));
  if (it == impl_->reverse.end())
    return {};
  return it->second;
}
std::span<const PlotEdge> PlotIndex::edges() const noexcept {
  return impl_->edges;
}
} // namespace nwd
