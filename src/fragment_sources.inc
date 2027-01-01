#include <nwd/fragment_sources.hpp>
#include <nwd/attributes.hpp>
#include "matrix4.hpp"
#include "group_class.hpp"
#include <map>
#include <tuple>

namespace nwd {
namespace {
using detail::require;
using detail::matrix4::Matrix;
using Token = std::optional<std::string_view>;
using Label = std::tuple<Id, Id, detail::GroupClass, Token, Token, Token>;
using GuidBytes = std::array<uint8_t, 16>;
struct FilePath {
  Id label = none, offset = 0, count = 0;
  GuidBytes guid{};
};
struct FragmentBudget {
  uint64_t work, bytes, objects;
  void charge(uint64_t n) {
    require(n <= work, "fragment source work limit");
    work -= n;
  }
  void take(size_t count, size_t width) {
    require(count < none && count <= objects && count <= bytes / width,
            "fragment source table limit");
    bytes -= count * width;
  }
};
using Identity = std::pair<ExporterId::Kind, uint64_t>;
template <class Add>
void collect_exporter_ids(const Model &m, Id p, FragmentBudget &budget,
                          Add add) {
  using Kind = ExporterId::Kind;
  const auto &node = path_object(m, p);
  budget.charge(node.attributes.size());
  for (auto ref : node.attributes) {
    if (ref.object == none) {
      require(!m.paged_metadata || ref.graph < 2 ||
                  (ref.graph - 2 < m.paged_metadata->pages.size() &&
                   m.paged_metadata->pages[ref.graph - 2].status ==
                       PropertyPage::Status::decoded),
              "exporter IDs need an unavailable property page");
      continue;
    }
    auto &a = resolve_object(m, ref);
    if ((a.type != 66 && a.type != 84 && a.type != 86) || a.class_name == none)
      continue;
    auto &g = m.graphs[ref.graph];
    auto name = [&](Id id) {
      return id == none ? std::string_view{}
                        : metadata_name(g, id).internal.value_or("");
    };
    auto cls = name(a.class_name);
    if (a.type == 66) {
      Kind kind;
      if (cls == "LcRevitId")
        kind = Kind::revit;
      else if (cls == "LcRevitGeomId")
        kind = Kind::revit_geometry;
      else if (cls == "LcOpDwgEntityAttrib")
        kind = Kind::dwg_entity;
      else if (cls == "LcArGUID")
        kind = Kind::ar_guid;
      else
        continue;
      require(a.wide.size() == 1, "invalid exporter ID attribute");
      add(ExporterId{kind, a.wide.front(), ref});
      continue;
    }
    bool revit = cls == "LcRevitData_Element";
    if (!revit && cls != "LcRevitElementInternal")
      continue;
    require(a.properties.size() < none, "exporter property count");
    budget.charge(a.properties.size());
    for (Id j = 0; j < a.properties.size(); ++j) {
      auto &prop = a.properties[j];
      if (prop.value.tag != 2 ||
          name(prop.name) !=
              (revit ? "LcRevitPropertyElementId" : "LcIFCStepId"))
        continue;
      add(ExporterId{revit ? Kind::revit_element : Kind::ifc_step,
                     static_cast<uint64_t>(prop.value.integer), ref, j});
    }
  }
}
std::vector<FilePath> file_paths(const Scene &s, Id model, Id root,
                                 std::vector<Identity> &ids,
                                 std::map<Label, Id> &labels,
                                 FragmentBudget &budget) {
  auto &m = s.models.at(model);
  require(!m.missing_partition() && !m.inline_projection &&
              m.fragment_version >= 5 && root < m.paths.size() &&
              path_object(m, root).type == 32,
          "fragment source requires a separate model partition");
  require(!m.paged_metadata || m.paged_metadata->properties_complete(),
          "fragment source needs complete property pages");
  budget.take(s.models.size(), 128);
  if (s.products)
    budget.take(s.products->chunks.size(), 64);
  budget.take(m.paths.size(), sizeof(FilePath));
  std::vector<FilePath> paths(m.paths.size());
  NodeGuidIndex guids(s);
  paths[root].label = 0;
  for (Id p = 0; p < paths.size(); ++p) {
    auto parent = m.paths[p].parent;
    require(p ? parent < p : parent == none, "fragment source path order");
    if (p <= root || paths[parent].label == none)
      continue;
    auto ref = path_reference(m, p);
    auto &o = resolve_object(m, ref);
    if (o.type == 32)
      continue;
    auto &g = m.graphs.at(ref.graph);
    Token name;
    if (o.name != none)
      name = resolve_string(g, o.name);
    MetadataName cls;
    if (o.class_name != none)
      cls = metadata_name(g, o.class_name);
    budget.charge(1 + name.value_or("").size() +
                  cls.display.value_or("").size() +
                  cls.internal.value_or("").size());
    Label key{paths[parent].label,
              o.type,
              detail::group_class(o.flags, s.version),
              name,
              cls.display,
              cls.internal};
    auto [it, fresh] =
        labels.try_emplace(key, static_cast<Id>(labels.size() + 1));
    if (fresh)
      budget.take(1, sizeof(Label) + 64);
    require(labels.size() < none, "fragment source path labels");
    paths[p].label = it->second;
    auto &row = paths[p];
    row.offset = static_cast<Id>(ids.size());
    collect_exporter_ids(m, p, budget, [&](ExporterId x) {
      // Zero and negative property sentinels carry no positive identity.
      if (!x.value || (x.property != none && x.value > uint64_t(INT64_MAX)))
        return;
      require(ids.size() < std::min<uint64_t>(none - 1, budget.objects),
              "fragment identity count");
      budget.take(1, 2 * sizeof(Identity));
      ids.emplace_back(x.kind, x.value);
      ++row.count;
    });
    if (row.count > 1)
      std::sort(ids.begin() + row.offset, ids.end());
    if (auto id = guids.resolve(model, p).guid)
      paths[p].guid = *id;
  }
  return paths;
}
bool compatible_identities(std::span<const Identity> ids, Id &matched,
                           const Model &a, Id p, const std::vector<FilePath> &x,
                           const Model &b, Id q, const std::vector<FilePath> &y,
                           FragmentBudget &budget) {
  while (x[p].label) {
    budget.charge(1);
    auto &a_ids = x[p], &b_ids = y[q];
    if (a_ids.count != b_ids.count)
      return false;
    if (a_ids.count) {
      budget.charge(a_ids.count);
      auto l = ids.subspan(a_ids.offset, a_ids.count),
           r = ids.subspan(b_ids.offset, b_ids.count);
      if (!std::equal(l.begin(), l.end(), r.begin()))
        return false;
      matched += a_ids.count;
    }
    auto &u = x[p].guid, &v = y[q].guid;
    if (u != GuidBytes{} && v != GuidBytes{} && u != v)
      return false;
    p = a.paths[p].parent;
    q = b.paths[q].parent;
  }
  return true;
}
bool same_text(const Model &m, const Geometry &g, const Model &n,
               const Geometry &h, FragmentBudget &budget) {
  auto a = text_geometry(m, g), b = text_geometry(n, h);
  budget.charge(g.text.size() + h.text.size());
  if (!a || !b || a->text != b->text || a->bounds != b->bounds ||
      a->legacy_pair != b->legacy_pair ||
      a->resolution.status != b->resolution.status ||
      bool(a->style) != bool(b->style))
    return false;
  auto x = a->effective_transform(), y = b->effective_transform();
  if (!x || !y || x->scale != y->scale ||
      x->angle_radians != y->angle_radians || x->axis != y->axis)
    return false;
  if (!a->style)
    return a->resolution.status == TextStyleStatus::null_style;
  auto &u = *a->style, &v = *b->style;
  budget.charge(u.typeface.value_or("").size() +
                v.typeface.value_or("").size());
  return u.typeface == v.typeface && u.font_height == v.font_height &&
         u.point_size == v.point_size && u.weight == v.weight &&
         u.style_flags == v.style_flags && u.render_style == v.render_style;
}
bool supported_fragment(const Geometry &g) {
  return (g.type >= 94 && g.type <= 96) || (g.type >= 103 && g.type <= 105);
}
bool same_page(const Model &m, const Geometry &g, const Model &n,
               const Geometry &h, const FragmentSourceOptions &o,
               unsigned &passes, FragmentBudget &budget) {
  if (g.type != h.type)
    return false;
  if (g.type == 103)
    return same_text(m, g, n, h, budget);
  if (g.type == 104 || g.type == 105) {
    unsigned count = g.type == 104 ? 10 : 13;
    return g.flags == h.flags &&
           std::equal(g.parameters.begin(), g.parameters.begin() + count,
                      h.parameters.begin());
  }
  if (auto low = normal_page(g, false);
      low.normal && normal_page(h, true).normal) {
    Options limits = o.reader;
    limits.max_decoded_chunk = budget.bytes;
    return normal_pair(g, h, low, m.geometry_compression, limits,
                       o.max_uv_passes, passes, budget.work);
  }
  // Compare full-precision slots in order, independently of palette numbering.
  if (g.coordinate_quantization || h.coordinate_quantization ||
      g.attributes.size() != h.attributes.size() || g.attributes.size() > 3 ||
      g.coordinate_indices.empty() ||
      g.coordinate_indices.size() != h.coordinate_indices.size())
    return false;
  const auto count = g.coordinate_indices.size();
  if (g.type == 96 && g.flags != h.flags)
    return false;
  if (g.type != 96 && !same_strips(g, h, budget.work))
    return false;
  budget.charge(count);
  for (size_t i = 0; i < count; ++i) {
    size_t u = g.coordinate_indices[i], v = h.coordinate_indices[i];
    require(u < g.coordinates.size() / 3 && v < h.coordinates.size() / 3,
            "fragment source coordinate index");
    for (unsigned j = 0; j < 3; ++j) {
      float a = g.coordinates[3 * u + j];
      if (!std::isfinite(a) || a != h.coordinates[3 * v + j])
        return false;
    }
  }
  for (size_t k = 0; k < g.attributes.size(); ++k) {
    auto &a = g.attributes[k], &b = h.attributes[k];
    if (a.type != b.type || a.indices.size() != count ||
        b.indices.size() != count || !a.finite || !b.finite ||
        a.bits != b.bits || (a.type == 100 && a.bits != 16) ||
        (a.type == 61 && (!a.raw || !b.raw)) || (a.type == 58 && a.bits != 8) ||
        ((a.type == 59 || a.type == 57) && (!a.raw || !b.raw)))
      return false;
    if (auto binding = a.color_binding();
        binding && binding->mode != b.color_binding()->mode)
      return false;
    budget.charge(count);
    for (size_t i = 0; i < count; ++i)
      if (attribute_value(a, i) != attribute_value(b, i))
        return false;
  }
  return true;
}

std::optional<double> frame_difference(const Matrix &a, const Matrix &b,
                                       bool exact) {
  double error = 0;
  for (size_t i = 0; i < 16; ++i) {
    if (!std::isfinite(a[i]) || !std::isfinite(b[i]))
      return {};
    auto d = std::abs(a[i] - b[i]);
    auto limit = exact ? 0.
                       : 32 * std::numeric_limits<double>::epsilon() *
                             std::max({1., std::abs(a[i]), std::abs(b[i])});
    if (d > limit)
      return {};
    error = std::max(d, error);
  }
  return error;
}
std::optional<bool> compare_material(const Model &m, const Instance &a,
                                     const Model &n, const Instance &b) {
  auto plain = [](const Model &model, Id id) -> const Material * {
    if (id == none)
      return nullptr;
    auto &app = model.appearances.at(id);
    if (app.flags != 1 || app.asset != none || app.material == none)
      return nullptr;
    return &model.materials.at(app.material);
  };
  auto x = plain(m, a.appearance), y = plain(n, b.appearance);
  if (!x || !y)
    return {};
  for (size_t i = 0; i < x->values.size(); ++i)
    if (!std::isfinite(x->values[i]) || !std::isfinite(y->values[i]))
      return {};
  return x->values == y->values;
}
struct SourceSlot {
  Id label, key, instance;
  auto bucket() const { return std::pair{label, key}; }
};
struct PageResult {
  bool match = false;
  unsigned passes = 0;
};
} // namespace
std::span<const FragmentSourceCandidate>
FragmentSourceMap::find(Id instance) const & {
  auto &r = rows.at(instance);
  require(r.offset <= candidates.size() &&
              r.count <= candidates.size() - r.offset,
          "fragment source range");
  return std::span<const FragmentSourceCandidate>(candidates)
      .subspan(r.offset, r.count);
}
std::vector<ExporterId> exporter_ids(const Model &m, Id p, const Options &o) {
  FragmentBudget budget{o.max_objects, o.max_decoded_chunk, o.max_objects};
  std::vector<ExporterId> ids;
  collect_exporter_ids(m, p, budget, [&](ExporterId x) {
    budget.take(1, 2 * sizeof(ExporterId));
    require(ids.size() < o.max_objects, "exporter ID limit");
    ids.push_back(x);
  });
  return ids;
}
FragmentSourceMap match_fragment_sources(const Scene &source, Id sm,
                                         const Scene &target, Id tm, Id root,
                                         const FragmentSourceOptions &o) {
  using Status = FragmentSourceRow::Status;
  auto &n = source.models.at(sm), &m = target.models.at(tm);
  FragmentBudget budget{o.max_work, o.reader.max_decoded_chunk,
                        o.reader.max_objects};
  budget.take(m.instances.size(), sizeof(FragmentSourceRow));
  budget.take(n.instances.size(), sizeof(Id) + sizeof(SourceSlot));
  using Key = std::optional<uint32_t>;
  budget.take(n.geometries.size(), sizeof(Key) + 1);
  std::map<Label, Id> labels;
  std::vector<Identity> ids;
  auto src = file_paths(source, sm, 0, ids, labels, budget),
       dst = file_paths(target, tm, root, ids, labels, budget);
  labels.clear();
  FragmentSourceMap out;
  out.source_model = sm;
  out.target_model = tm;
  out.target_partition = root;
  out.same_model_units =
      m.linear_units >= 0 && m.linear_units == n.linear_units;
  for (Id p = root; p != none; p = m.paths[p].parent)
    budget.take(1, 256);
  out.placement =
      fragment_partition_placement(m, root, n, o.reader.max_objects);
  std::vector<Key> keys(n.geometries.size());
  std::vector<uint8_t> used(keys.size());
  out.rows.resize(m.instances.size());
  out.source_counts.resize(n.instances.size());
  std::vector<SourceSlot> slots;
  slots.reserve(n.instances.size());
  for (Id i = 0; i < n.instances.size(); ++i) {
    auto &u = n.instances[i];
    auto id = src.at(u.path).label;
    if (id == none || u.geometry_reference == none)
      continue;
    auto &ref = n.geometry_references.at(u.geometry_reference);
    if (!ref.checksum || ref.geometry >= n.geometries.size() ||
        !finite_frame(ref) || !supported_fragment(n.geometries[ref.geometry]))
      continue;
    used[ref.geometry] = 1;
    slots.push_back({id, ref.checksum, i});
  }
  // Only replay referenced source pages. Repeated occurrences share a key.
  detail::parallel_for(keys.size(), o.reader.threads, [&](size_t i) {
    if (used[i])
      keys[i] = page_keys(n, n.geometries[i], o.reader, {}, false).direct;
  });
  std::erase_if(slots, [&](const SourceSlot &slot) {
    auto &u = n.instances[slot.instance];
    auto &key = keys[n.geometry_references[u.geometry_reference].geometry];
    return !key ||
           (o.policy == NormalSourcePolicy::direct_only && *key != slot.key);
  });
  std::sort(slots.begin(), slots.end(), [](auto &a, auto &b) {
    return a.bucket() == b.bucket() ? a.instance < b.instance
                                    : a.bucket() < b.bucket();
  });
  std::unordered_map<uint64_t, PageResult> pages;
  for (Id i = 0; i < m.instances.size(); ++i) {
    auto &row = out.rows[i];
    auto &v = m.instances[i];
    auto label = dst.at(v.path).label;
    if (label == none)
      continue;
    row.status = Status::unsupported;
    if (v.geometry_reference == none)
      continue;
    auto &r = m.geometry_references.at(v.geometry_reference);
    if (r.geometry >= m.geometries.size() ||
        !supported_fragment(m.geometries[r.geometry]) || !finite_frame(r))
      continue;
    if (!r.checksum) {
      row.status = Status::missing_key;
      continue;
    }
    row.status = Status::no_candidate;
    auto bucket = std::pair{label, r.checksum};
    auto first =
        std::lower_bound(slots.begin(), slots.end(), bucket,
                         [](auto &item, auto k) { return item.bucket() < k; });
    row.offset = static_cast<Id>(out.candidates.size());
    if (first == slots.end() || first->bucket() != bucket)
      continue;
    auto w = world_matrix(m, v);
    for (auto it = first; it != slots.end() && it->bucket() == bucket; ++it) {
      budget.charge(1);
      auto &u = n.instances[it->instance];
      auto &t = n.geometry_references[u.geometry_reference];
      if (v.primitive_count != u.primitive_count ||
          primitive_types(m, v).mask != primitive_types(n, u).mask ||
          r.bounds != t.bounds || r.origin != t.origin ||
          r.tolerance != t.tolerance)
        continue;
      auto error = frame_difference(
          w, detail::matrix4::multiply(out.placement, world_matrix(n, u)),
          o.exact_matrix);
      if (!error)
        continue;
      auto key = (uint64_t(r.geometry) << 32) | t.geometry;
      auto [entry, fresh] = pages.try_emplace(key);
      if (fresh) {
        budget.take(1, 64);
        entry->second.match =
            same_page(m, m.geometries[r.geometry], n, n.geometries[t.geometry],
                      o, entry->second.passes, budget);
      }
      if (!entry->second.match)
        continue;
      Id matched = 0;
      if (!compatible_identities(ids, matched, m, v.path, dst, n, u.path, src,
                                 budget)) {
        ++row.rejected_identity;
        continue;
      }
      auto material = compare_material(m, v, n, u);
      if (o.require_same_material && material != true)
        continue;
      require(out.candidates.size() <
                  std::min<uint64_t>(o.max_candidates, none - 1),
              "fragment candidate limit");
      budget.take(1, 2 * sizeof(FragmentSourceCandidate));
      auto &guid = dst[v.path].guid;
      out.candidates.push_back({it->instance, keys[t.geometry] == t.checksum,
                                guid != GuidBytes{} && guid == src[u.path].guid,
                                matched, entry->second.passes, *error,
                                material});
      ++row.count;
      ++out.source_counts[it->instance];
    }
    if (row.count)
      row.status = Status::ambiguous;
    else if (row.rejected_identity)
      row.status = Status::identity_conflict;
  }
  for (auto &row : out.rows)
    if (row.count == 1 &&
        out.source_counts[out.candidates[row.offset].instance] == 1)
      row.status = Status::unique;
  return out;
}
} // namespace nwd
