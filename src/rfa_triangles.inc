// Native family coordinates, in feet. A saved mesh vertex may be on
// a chord between edge samples even when it is off the analytic surface.
namespace {
namespace attribution {
using Vec = Point3;
using UV = std::array<double, 2>;
using K = RfaTopology::Index::Kind;
using S = RfaSurface::Kind;
using P = RfaProfile::Kind;
constexpr double tolerance = 1e-5;
double dot(const Vec &a, const Vec &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec minus(const Vec &a, const Vec &b) {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Vec scale(const Vec &a, double x) { return {a[0] * x, a[1] * x, a[2] * x}; }
Vec cross(const Vec &a, const Vec &b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
          a[0] * b[1] - a[1] * b[0]};
}
double squared(const Vec &v) { return dot(v, v); }
double length(const Vec &v) { return std::sqrt(squared(v)); }
bool unit(Vec &v) {
  double n = length(v);
  if (!(n > 1e-15 && std::isfinite(n)))
    return false;
  v = scale(v, 1 / n);
  return true;
}
bool basis(const Vec &x, const Vec &y) {
  return std::abs(squared(x) - 1) < 1e-8 && std::abs(squared(y) - 1) < 1e-8 &&
         std::abs(dot(x, y)) < 1e-8;
}
double unwrap(double a, double lo, double hi) {
  constexpr double period = 2 * std::numbers::pi;
  return a + period * std::round(((lo + hi) * .5 - a) / period);
}
struct Segment {
  Vec a, axis;
  UV from, to;
  double square;
  bool consecutive;
};
struct Sample {
  UV uv{};
  Vec normal{};
  bool valid = false, chord = false;
};
struct Box {
  Vec lo{}, hi{};
  bool empty = true;
  void include(const Vec &p) {
    for (unsigned k = 0; k < 3; k++) {
      if (empty || p[k] < lo[k])
        lo[k] = p[k];
      if (empty || p[k] > hi[k])
        hi[k] = p[k];
    }
    empty = false;
  }
  bool contains(const Vec &p) const {
    for (unsigned k = 0; k < 3; k++)
      if (p[k] < lo[k] - tolerance || p[k] > hi[k] + tolerance)
        return false;
    return !empty;
  }
  bool intersects(const Box &b) const {
    for (unsigned k = 0; k < 3; k++)
      if (b.lo[k] > hi[k] + tolerance || b.hi[k] < lo[k] - tolerance)
        return false;
    return !empty && !b.empty;
  }
};
struct Patch {
  const RfaTopology &top;
  const RfaFace &face;
  const RfaSurface &s;
  Id body;
  std::vector<Segment> segments;
  const RfaProfile *profile = nullptr;
  Box bounds{};
  static constexpr size_t block_size = 16;
  std::vector<Box> blocks{};
  void include_extent(const Vec &center, const Vec &axis, double radius) {
    Vec width{};
    for (unsigned j = 0; j < 3; j++)
      width[j] = std::abs(radius) * std::hypot(s.x_axis[j], s.y_axis[j]);
    auto point = minus(center, scale(axis, -1));
    bounds.include(minus(point, width));
    bounds.include(minus(point, scale(width, -1)));
  }
  bool prepare(Budget &budget) {
    if (!s.orientation || face.first_loop == none || !face.regions.empty())
      return false;
    auto [u0, v0, u1, v1] = s.envelope;
    if (!(u0 < u1 && v0 < v1))
      return false;
    for (double x : s.envelope)
      if (!std::isfinite(x))
        return false;
    auto curve = [&](Id id) -> const RfaProfile * {
      if (id == none)
        return nullptr;
      auto ref = top.by_object.at(id);
      return ref.kind == K::profile ? &top.profiles.at(ref.index) : nullptr;
    };
    if (s.kind == S::ruled) {
      auto a = curve(s.profiles[0]), b = curve(s.profiles[1]);
      if (!a || !b || a->kind != b->kind ||
          (a->kind != P::hermite && a->kind != P::ellipse))
        return false;
    } else {
      if (!basis(s.x_axis, s.y_axis))
        return false;
      if (s.kind != S::plane &&
          (dot(cross(s.x_axis, s.y_axis), s.z_axis) < 1 - 1e-8 ||
           !basis(s.x_axis, s.z_axis) || !basis(s.y_axis, s.z_axis) ||
           u1 - u0 > 2 * std::numbers::pi + 1e-8))
        return false;
      if (s.kind == S::cylinder && !(s.radius > 0))
        return false;
      if (s.kind == S::revolution) {
        profile = curve(s.profiles[0]);
        if (!profile || std::abs(profile->origin[1]) > 1e-8 ||
            std::abs(profile->x_axis[1]) > 1e-8)
          return false;
        if (profile->kind == P::line) {
          if (std::abs(squared(profile->x_axis) - 1) > 1e-8)
            return false;
        } else if (profile->kind != P::arc ||
                   !basis(profile->x_axis, profile->y_axis) ||
                   std::abs(profile->y_axis[1]) > 1e-8 ||
                   !(profile->radii[0] > 0) ||
                   std::abs(profile->radii[0] - profile->radii[1]) > 1e-8 ||
                   v1 - v0 > 2 * std::numbers::pi + 1e-8)
          return false;
      }
    }
    // Enclose the complete analytic envelope, including unsampled interior
    // extrema. Ruled patches below accept only recorded boundary chords.
    if (s.kind == S::plane) {
      for (double u : {u0, u1})
        for (double v : {v0, v1})
          bounds.include(surface_point(top, s, {u, v}));
    } else if (s.kind == S::cylinder) {
      for (double h : {v0, v1})
        include_extent(s.origin, scale(s.z_axis, h), s.radius);
    } else if (profile) {
      if (profile->kind == P::line) {
        for (double t : {v0, v1}) {
          auto p = profile_point(*profile, t);
          include_extent(s.origin, scale(s.z_axis, p[2]), p[0]);
        }
      } else {
        const auto &p = *profile;
        double r = std::abs(p.origin[0]) + std::hypot(p.x_axis[0] * p.radii[0],
                                                      p.y_axis[0] * p.radii[1]);
        double h =
            std::hypot(p.x_axis[2] * p.radii[0], p.y_axis[2] * p.radii[1]);
        for (double z : {p.origin[2] - h, p.origin[2] + h})
          include_extent(s.origin, scale(s.z_axis, z), r);
      }
    }
    size_t remaining = top.loops.size();
    for (Id link = face.first_loop; link != none;) {
      if (!remaining--)
        return false;
      auto idx = top.by_object.at(link);
      if (idx.kind != K::loop)
        return false;
      auto &loop = top.loops.at(idx.index);
      if (loop.face != face.object || loop.open || !loop.closed_chain)
        return false;
      for (auto [id, side] : loop.ordered) {
        auto &edge = top.edges.at(top.by_object.at(id).index);
        if (edge.faces[side] != face.object)
          return false;
        budget.take(edge.interior.size() + 2,
                    6 * sizeof(Segment) + sizeof(Box));
        // A short sliding window includes coarser chords of the same
        // native edge. Never cross a corner or join separate loops.
        std::array<Vec, 3> points{};
        auto uv = [&](size_t i) {
          return i == 0                     ? edge.endpoints[0][side]
                 : i > edge.interior.size() ? edge.endpoints[1][side]
                                            : edge.interior[i - 1][side];
        };
        for (size_t i = 0; i < edge.interior.size() + 2; ++i) {
          auto p = surface_point(top, s, uv(i));
          for (size_t j = 1; j <= 3 && j <= i; ++j) {
            auto &a = points[(i - j) % 3];
            if (segments.size() % block_size == 0)
              blocks.emplace_back();
            blocks.back().include(a);
            blocks.back().include(p);
            bounds.include(p);
            bounds.include(a);
            auto axis = minus(p, a);
            segments.push_back(
                {a, axis, uv(i - j), uv(i), squared(axis), j == 1});
          }
          points[i % 3] = p;
        }
      }
      link = loop.next_loop;
    }
    return !segments.empty();
  }
  bool inside(UV p) const {
    bool in = false;
    for (const auto &seg : segments)
      if (seg.consecutive) {
        auto &a = seg.from, &b = seg.to;
        if ((a[1] > p[1]) != (b[1] > p[1]) &&
            p[0] < a[0] + (p[1] - a[1]) * (b[0] - a[0]) / (b[1] - a[1]))
          in = !in;
      }
    return in;
  }
  bool boundary(const Vec &p, UV &uv) const {
    double best = tolerance * tolerance;
    bool found = false;
    for (size_t i = 0; i < segments.size();) {
      if (i % block_size == 0 && !blocks[i / block_size].contains(p)) {
        i += block_size;
        continue;
      }
      const auto &seg = segments[i++];
      auto q = minus(p, seg.a);
      double t = seg.square > 0
                     ? std::clamp(dot(q, seg.axis) / seg.square, 0., 1.)
                     : 0;
      double err = squared(minus(q, scale(seg.axis, t)));
      if (err < best) {
        found = true;
        best = err;
        for (int k = 0; k < 2; k++)
          uv[k] = seg.from[k] + t * (seg.to[k] - seg.from[k]);
      }
    }
    return found;
  }

  Sample project(const Vec &p) const {
    if (!bounds.contains(p))
      return {};
    Sample hit;
    auto &uv = hit.uv;
    auto [u0, v0, u1, v1] = s.envelope;
    if (s.kind == S::ruled) {
      if (!boundary(p, uv))
        return {};
      hit.chord = true;
    } else {
      auto delta = minus(p, s.origin);
      double x = dot(delta, s.x_axis), y = dot(delta, s.y_axis);
      if (s.kind == S::plane)
        uv = {x, y};
      else {
        double z = dot(delta, s.z_axis);
        uv = {unwrap(std::atan2(y, x), u0, u1), z};
        if (s.kind == S::revolution) {
          const auto &pr = *profile;
          auto q = minus({std::sqrt(x * x + y * y), 0, z}, pr.origin);
          double a = dot(q, pr.x_axis);
          uv[1] = pr.kind == P::line
                      ? a
                      : unwrap(std::atan2(dot(q, pr.y_axis), a), v0, v1);
        }
      }
      UV bounded{std::clamp(uv[0], u0, u1), std::clamp(uv[1], v0, v1)};
      if (squared(minus(p, surface_point(top, s, bounded))) >
          tolerance * tolerance) {
        if (s.kind == S::plane || !boundary(p, uv))
          return {};
        hit.chord = true;
      } else
        uv = bounded;
    }
    auto [u, v] = uv;
    if (s.kind == S::plane)
      hit.normal = cross(s.x_axis, s.y_axis);
    else if (s.kind == S::ruled) {
      // Derivatives of the same profile interpolation used for edge points.
      double du = 1e-5 * (u1 - u0);
      if (!(du > 0))
        return {};
      auto a = surface_point(top, s, {std::max(u0, u - du), v});
      auto b = surface_point(top, s, {std::min(u1, u + du), v});
      auto along =
          minus(surface_point(top, s, {u, 1}), surface_point(top, s, {u, 0}));
      hit.normal = cross(minus(b, a), along);
    } else {
      auto radial =
          minus(scale(s.x_axis, std::cos(u)), scale(s.y_axis, -std::sin(u)));
      hit.normal = radial;
      if (profile) {
        auto d = profile->x_axis;
        if (profile->kind == P::arc)
          d = minus(scale(profile->y_axis, std::cos(v)), scale(d, std::sin(v)));
        hit.normal = minus(scale(radial, d[2]), scale(s.z_axis, d[0]));
      }
    }
    // The face sense reverses the normal of the oriented surface.
    if (face.flags & 2)
      hit.normal = scale(hit.normal, -1);
    hit.valid = unit(hit.normal);
    return hit;
  }
};
struct Hit {
  Id triangle;
  RfaTriangleCandidate candidate;
};
struct Mesh {
  std::vector<Vec> points, normals;
  std::vector<Id> indices;
  const Geometry &g;
  std::vector<Sample> samples;
  std::vector<Hit> hits;
  Box bounds{};
  template <class B> bool load(const RfaMatrix &matrix, B &b) {
    const AttributeArray *attr = nullptr;
    for (const auto &a : g.attributes)
      if (a.type == 59 || a.type == 100) {
        if (attr)
          return false;
        attr = &a;
      }
    if (!attr || !attr->finite)
      return false;
    check(g.coordinates.size() % 3 == 0,
          "incomplete RFA conversion coordinate");
    b.take(g.coordinates.size() / 3, sizeof(Vec) + sizeof(Sample));
    b.take(g.coordinate_indices.size(), sizeof(Vec));
    b.take(g.strip_indices.empty() ? g.coordinate_indices.size()
                                   : g.strip_indices.size(),
           6 * sizeof(Id));
    points.reserve(g.coordinates.size() / 3);
    indices = triangle_indices(g);
    finite_matrix(matrix);
    for (size_t i = 0; i < g.coordinates.size(); i += 3) {
      Vec p{};
      for (unsigned j = 0; j < 3; ++j) {
        p[j] = matrix[12 + j];
        for (unsigned k = 0; k < 3; ++k)
          p[j] += matrix[4 * k + j] * g.coordinates[i + k];
        check(std::isfinite(p[j]), "nonfinite RFA conversion vertex");
      }
      bounds.include(p);
      points.push_back(p);
    }
    samples.resize(points.size());
    normals.resize(g.coordinate_indices.size());
    const auto inverse = detail::matrix4::inverse(matrix);
    for (auto i : indices) {
      auto &v = normals[i];
      if (v != Vec{})
        continue;
      auto n = attribute_value(*attr, i);
      for (unsigned j = 0; j < 3; ++j)
        for (unsigned k = 0; k < 3; ++k)
          v[j] += inverse[4 * j + k] * n[k];
      if (!unit(v))
        return false;
    }
    return true;
  }
  Id vertex(size_t i) const { return g.coordinate_indices[indices[i]]; }
  template <class B> void compare(const Patch &p, B &budget) {
    if (!bounds.intersects(p.bounds))
      return;
    budget.take(points.size() + indices.size() / 3);
    size_t valid = 0;
    for (size_t i = 0; i < points.size(); ++i) {
      samples[i] = p.project(points[i]);
      valid += samples[i].valid;
    }
    if (valid < 3)
      return;
    size_t charged = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
      UV center{};
      unsigned k = 0;
      uint8_t chord = 0;
      for (; k < 3; ++k) {
        const auto &h = samples[vertex(i + k)];
        if (!h.valid || dot(h.normal, normals[indices[i + k]]) < .95)
          break;
        for (unsigned j = 0; j < 2; ++j)
          center[j] += h.uv[j] / 3;
        chord += h.chord;
      }
      if (k < 3 || !p.inside(center))
        continue;
      if (!charged) {
        charged = std::min<size_t>(32, (indices.size() - i) / 3);
        budget.take(charged, 2 * sizeof(Hit) + sizeof(RfaTriangleCandidate));
      }
      --charged;
      hits.push_back(
          {static_cast<Id>(i / 3), {p.face.object, p.body, 0, chord}});
    }
  }
  // A planar cap and a tangent fillet can agree at every sample of
  // their shared curved edge. Only prefer the plane if a coplanar
  // component reaches a uniquely matched triangle through shared slots.
  template <class B>
  void planar_ties(const std::map<Id, Patch> &patches, RfaFragmentFaces &out,
                   B &budget) const {
    using T = RfaTriangleMatch::Status;
    if (std::none_of(out.triangles.begin(), out.triangles.end(),
                     [](auto &t) { return t.status == T::ambiguous; }))
      return;
    struct Edge {
      Id a, b, triangle;
    };
    budget.take(indices.size(), sizeof(Edge) + sizeof(Id));
    std::vector<Edge> edges;
    edges.reserve(indices.size());
    std::vector<Id> parent(out.triangles.size(), none), plane(parent);
    for (Id i = 0; i < out.triangles.size(); i++) {
      auto &t = out.triangles[i];
      if (t.status != T::ambiguous && t.status != T::unique)
        continue;
      Id id = none, other = none;
      if (t.status == T::unique)
        id = t.face;
      else if (t.count == 2) {
        auto &a = out.candidates[t.first], &b = out.candidates[t.first + 1];
        if (a.body == none || a.body != b.body || a.boundary_vertices != 3 ||
            b.boundary_vertices != 3)
          continue;
        id = a.face;
        other = b.face;
        if (patches.at(id).s.kind != S::plane)
          std::swap(id, other);
        if (patches.at(other).s.kind != S::revolution)
          continue;
      } else
        continue;
      const auto &patch = patches.at(id);
      if (patch.s.kind != S::plane)
        continue;
      if (other != none) {
        // Check a common native edge, not just overlapping envelopes.
        bool shared = false;
        for (Id l = patch.face.first_loop; l != none;) {
          auto &loop = patch.top.loops.at(patch.top.by_object.at(l).index);
          for (auto [edge, side] : loop.ordered) {
            auto &e = patch.top.edges.at(patch.top.by_object.at(edge).index);
            if (e.faces[1 - side] != other || e.interior.empty())
              continue;
            unsigned mask = 0;
            budget.take(e.interior.size() + 2);
            for (size_t k = 0; k < e.interior.size() + 2; ++k) {
              auto q = surface_point(patch.top, patch.s,
                                     k == 0 ? e.endpoints[0][side]
                                     : k > e.interior.size()
                                         ? e.endpoints[1][side]
                                         : e.interior[k - 1][side]);
              for (unsigned j = 0; j < 3; j++)
                if (squared(minus(q, points[vertex(i * 3ull + j)])) <
                    tolerance * tolerance)
                  mask |= 1u << j;
            }
            if (mask == 7)
              shared = true;
          }
          l = loop.next_loop;
        }
        if (!shared)
          continue;
      }
      plane[i] = id;
      parent[i] = i;
      for (unsigned j = 0; j < 3; j++) {
        Id a = indices[3ull * i + j], b = indices[3ull * i + (j + 1) % 3];
        edges.push_back({a, b, i});
      }
    }
    auto key = [](const Edge &e) { return std::minmax(e.a, e.b); };
    std::sort(edges.begin(), edges.end(),
              [&](auto &a, auto &b) { return key(a) < key(b); });
    auto root = [&](Id i) {
      while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
      }
      return i;
    };
    for (size_t i = 0, end; i < edges.size(); i = end) {
      for (end = i + 1; end < edges.size() && key(edges[i]) == key(edges[end]);
           ++end) {
      }
      if (end - i != 2 || edges[i].a != edges[i + 1].b)
        continue;
      Id a = root(edges[i].triangle), b = root(edges[i + 1].triangle);
      if (plane[a] != plane[b])
        continue;
      if (out.triangles[b].status == T::unique)
        std::swap(a, b);
      parent[b] = a;
    }
    for (Id i = 0; i < parent.size(); i++)
      if (parent[i] != none && out.triangles[i].status == T::ambiguous &&
          out.triangles[root(i)].status == T::unique) {
        out.triangles[i].status = T::planar;
        out.triangles[i].face = plane[i];
      }
  }
  template <class B>
  void finish(const std::map<Id, Patch> &patches, RfaFragmentFaces &out, B &b) {
    using T = RfaTriangleMatch::Status;
    b.take(indices.size() / 3, sizeof(RfaTriangleMatch));
    out.triangles.resize(indices.size() / 3);
    check(hits.size() < none, "RFA candidate index limit");
    out.candidates.resize(hits.size());
    for (auto &hit : hits)
      ++out.triangles[hit.triangle].count;
    Id offset = 0;
    for (auto &t : out.triangles) {
      t.first = offset;
      offset += t.count;
      t.count = 0;
    }
    for (auto &hit : hits) {
      auto &t = out.triangles[hit.triangle];
      out.candidates[t.first + t.count++] = hit.candidate;
    }
    for (size_t i = 0; i < out.triangles.size(); ++i) {
      auto &t = out.triangles[i];
      auto a = points[vertex(3 * i)], u = minus(points[vertex(3 * i + 1)], a),
           v = minus(points[vertex(3 * i + 2)], a);
      auto longest = std::max({squared(u), squared(v), squared(minus(u, v))});
      if (squared(cross(u, v)) <= longest * 1e-20) {
        t.status = T::degenerate;
        continue;
      }
      if (t.count == 0)
        continue;
      if (t.count == 1) {
        t.face = out.candidates[t.first].face;
        t.status = T::unique;
        continue;
      }
      t.status = T::ambiguous;
      Id preferred = none;
      unsigned n = 0;
      for (Id j = 0; j < t.count; j++) {
        auto &c = out.candidates[t.first + j];
        auto &patch = patches.at(c.face);
        UV uv{};
        for (unsigned k = 0; k < 3; k++)
          c.boundary_vertices += patch.boundary(points[vertex(3 * i + k)], uv);
        if (c.boundary_vertices == 3) {
          preferred = c.face;
          ++n;
        }
      }
      if (n == 1) {
        t.face = preferred;
        t.status = T::boundary;
      }
    }
    planar_ties(patches, out, b);
    out.status = RfaFragmentFaces::Status::evaluated;
  }
};

// The owning assemblies and the per-material patch sets stay immutable
// during projection. Each worker writes one disjoint fragment at a time.
struct Work {
  RfaMatrix inv;
  std::map<Id, Patch> patches;
  bool partial = false;
};
struct Jobs {
  std::vector<Work> work;
  std::vector<Id> assignments;
  void add(const RfaConversionGroup &group, Id group_id, const RfaTopology &top,
           const RfaMatrix &to_merged, std::vector<RfaFragmentFaces> &out,
           Budget &budget) {
    budget.take(1, 2 * sizeof(Work));
    auto &job = work.emplace_back();
    job.inv = detail::matrix4::inverse(to_merged);
    auto &patches = job.patches;
    std::map<Id, Id> bodies;
    for (auto &body : top.bodies) {
      budget.take(body.faces.size(), 64);
      for (Id face : body.faces) {
        auto [it, first] = bodies.emplace(face, body.object);
        if (!first)
          it->second = none;
      }
    }
    for (Id id : group.faces) {
      auto &face = top.faces.at(top.by_object.at(id).index);
      if (face.surface == none)
        continue;
      auto ref = top.by_object.at(face.surface);
      if (ref.kind != K::surface)
        continue;
      budget.take(1, sizeof(Patch) + 64);
      Patch patch{top,
                  face,
                  top.surfaces.at(ref.index),
                  bodies.contains(id) ? bodies.at(id) : none,
                  {}};
      if (patch.prepare(budget))
        patches.emplace(id, std::move(patch));
    }
    job.partial = patches.size() != group.faces.size();
    budget.take(group.instances.size(),
                2 * (sizeof(RfaFragmentFaces) + sizeof(Id)));
    for (Id id : group.instances) {
      assignments.push_back(static_cast<Id>(work.size() - 1));
      auto &result = out.emplace_back();
      result.instance = id;
      result.group = group_id;
      result.partial = job.partial;
    }
  }
  struct SharedBudget {
    Budget &total;
    std::mutex lock;
    void take(size_t count, size_t width = 1) {
      std::lock_guard guard(lock);
      total.take(count, width);
    }
  };
  void run(const Model &m, std::vector<RfaFragmentFaces> &out, Budget &total,
           unsigned threads) const {
    using Status = RfaFragmentFaces::Status;
    SharedBudget budget{total, {}};
    detail::parallel_for(out.size(), threads, [&](size_t index) {
      auto &result = out[index];
      const auto &job = work[assignments[index]];
      const auto &patches = job.patches;
      const auto &inv = job.inv;
      Id id = result.instance;
      auto &instance = m.instances.at(id);
      if (instance.geometry_reference >= m.geometry_references.size())
        return;
      Id geometry = m.geometry_references[instance.geometry_reference].geometry;
      if (geometry >= m.geometries.size())
        return;
      auto &g = m.geometries[geometry];
      if (g.type != 94 || patches.empty()) {
        result.status = Status::unsupported;
        return;
      }
      auto matrix = detail::matrix4::multiply(
          inv, metric_frame(world_matrix(m, instance), m.meters_per_unit));
      Mesh mesh{{}, {}, {}, g, {}, {}};
      if (!mesh.load(matrix, budget)) {
        result.status = Status::missing_normals;
        return;
      }
      for (auto &[face, patch] : patches)
        mesh.compare(patch, budget);
      mesh.finish(patches, result, budget);
    });
  }
};
} // namespace attribution
} // namespace
