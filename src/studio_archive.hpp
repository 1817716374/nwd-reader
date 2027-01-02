#pragma once
#include "archive_checksum.hpp"
#include "internal.hpp"
#include "nwd/studio.hpp"
#include <algorithm>
#include <cmath>
#include <map>

namespace nwd::detail::studio_archive {
using Point = std::array<double, 3>;
inline Point difference(const Point &a, const Point &b) {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
inline Point cross(const Point &a, const Point &b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
          a[0] * b[1] - a[1] * b[0]};
}
inline double dot(const Point &a, const Point &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline bool normalize(Point &p) {
  const auto length = std::sqrt(dot(p, p));
  if (!(length > 0) || !std::isfinite(length))
    return false;
  for (auto &x : p)
    x /= length;
  return true;
}

// Keep doubles until after recentering. Reading the projected float palette
// here loses low bits in meshes with a large source translation.
inline bool positions(const StudioMesh &mesh, const StudioPart &part,
                      std::vector<Point> &points, Point &center) {
  const auto &m = mesh.frame;
  const Point a{m[0], m[1], m[2]}, b{m[4], m[5], m[6]}, c{m[8], m[9], m[10]},
      t{m[12], m[13], m[14]};
  Point axes[] = {cross(b, c), cross(c, a), cross(a, b)};
  const double det = dot(a, axes[0]);
  if (!det || !std::isfinite(det))
    return false;
  // A reflected mesh frame flips the local X basis before inversion.
  // Placement compensation belongs to the occurrence, not this key.
  if (det < 0)
    for (auto &x : axes[0])
      x = -x;
  Point shift{};
  for (unsigned i = 0; i < 3; ++i) {
    for (auto &x : axes[i])
      x /= det;
    shift[i] = dot(axes[i], t);
  }
  Point lo{}, hi{};
  for (auto id : part.palette_vertices) {
    const auto &v = mesh.vertices.at(id);
    const Point p{v[0], v[1], v[2]};
    Point q{};
    for (unsigned i = 0; i < 3; ++i) {
      q[i] = dot(axes[i], p) - shift[i];
      if (!std::isfinite(q[i]))
        return false;
      if (points.empty() || q[i] < lo[i])
        lo[i] = q[i];
      if (points.empty() || q[i] > hi[i])
        hi[i] = q[i];
    }
    points.push_back(q);
  }
  for (unsigned j = 0; j < 3; ++j)
    center[j] = (lo[j] + hi[j]) * 0.5;
  return true;
}

struct Face {
  Point normal{};
  std::array<Id, 3> adjacent{none, none, none};
  Id join = none;
  bool visited = false, emitted = false;
};

// One fragment with isolated triangles and two-triangle strips.
// Keep source indices for attributes even when two positions coincide.
// No split or ordering is inferred from the saved value.
inline std::optional<uint32_t> replay(const StudioMesh &mesh,
                                      const StudioPart &part, const Geometry &g,
                                      const Options &options) {
  const size_t count = part.strip_faces.size();
  if (!count || count > 512 || count > options.max_objects ||
      count > options.max_decoded_chunk / 1024 ||
      g.strip_indices.size() != 3 * count ||
      part.palette_vertices.size() > 3 * count ||
      (!part.faces.empty() && part.faces != part.strip_faces))
    return {};
  std::vector<Point> points;
  points.reserve(part.palette_vertices.size());
  Point center{};
  if (!positions(mesh, part, points, center))
    return {};
  std::vector<Face> faces(count);
  auto vertex = [&](Id i, Id e) { return g.strip_indices[3 * i + e % 3]; };
  // Only exact source aliases can share an edge. Keep duplicate corners
  // separate in the projected geometry and across texture seams.
  std::vector<Id> slots, canonical(points.size());
  slots.reserve(points.size());
  for (Id i = 0; i < points.size(); ++i)
    slots.push_back(i);
  auto raw = [&](Id i) -> const auto & {
    return mesh.vertices.at(part.palette_vertices[i]);
  };
  std::sort(slots.begin(), slots.end(),
            [&](Id a, Id b) { return raw(a) < raw(b); });
  for (size_t i = 0; i < slots.size(); ++i) {
    Id slot = slots[i];
    canonical[slot] =
        i && raw(slots[i - 1]) == raw(slot) ? canonical[slots[i - 1]] : slot;
  }
  auto position = [&](Id i, Id e) { return canonical[vertex(i, e)]; };
  // At most three source slots per face. Sort undirected edges once and
  // reject duplicate orientations and non-manifold runs before traversal.
  struct Edge {
    Id key, face, corner;
  };
  std::vector<Edge> edges;
  edges.reserve(3 * count);
  for (Id i = 0; i < count; ++i) {
    for (Id e = 0; e < 3; ++e) {
      if (vertex(i, e) >= points.size() || vertex(i, e + 1) >= points.size())
        return {};
      auto u = position(i, e), v = position(i, e + 1);
      if (u == v)
        return {};
      edges.push_back({(std::min(u, v) << 16) | std::max(u, v), i, e});
    }
    auto &n = faces[i].normal;
    const auto &a = points[vertex(i, 0)];
    n = cross(difference(points[vertex(i, 1)], a),
              difference(points[vertex(i, 2)], a));
    if (!normalize(n))
      return {};
  }
  std::sort(edges.begin(), edges.end(),
            [](const Edge &a, const Edge &b) { return a.key < b.key; });
  for (size_t i = 1; i < edges.size(); ++i) {
    auto a = edges[i - 1], b = edges[i];
    if (a.key != b.key)
      continue;
    if ((i + 1 < edges.size() && edges[i + 1].key == a.key) ||
        position(a.face, a.corner) == position(b.face, b.corner))
      return {};
    faces[a.face].adjacent[a.corner] = b.face;
    faces[b.face].adjacent[b.corner] = a.face;
  }
  // A crease at half a radian separates adjacent face normals. Reject a
  // longer smoothing chain until its full strip traversal is available.
  const double threshold = std::cos(0.5);
  for (Id i = 0; i < count; ++i) {
    auto &face = faces[i];
    for (Id e = 0; e < 3; ++e) {
      auto j = face.adjacent[e];
      if (j == none)
        continue;
      if (dot(face.normal, faces[j].normal) > threshold) {
        if (face.join != none)
          return {};
        face.join = e;
      }
    }
  }
  // Visit the most recently submitted face first. Mark on pop, so an
  // edge can bring an already queued face to the front of the traversal.
  std::vector<Id> order, stack;
  order.reserve(count);
  for (Id seed = static_cast<Id>(count); seed > 0; --seed) {
    if (faces[seed - 1].visited)
      continue;
    stack.push_back(seed - 1);
    while (!stack.empty()) {
      const auto i = stack.back();
      stack.pop_back();
      if (faces[i].visited)
        continue;
      faces[i].visited = true;
      order.push_back(i);
      for (auto j : faces[i].adjacent)
        if (j != none && !faces[j].visited)
          stack.push_back(j);
    }
  }
  std::vector<Id> lengths, indices;
  lengths.reserve(count);
  indices.reserve(3 * count);
  std::vector<std::array<float, 3>> normals;
  normals.reserve(3 * count);
  auto emit = [&](Id index, const Point &n) {
    indices.push_back(index);
    normals.push_back({float(n[0]), float(n[1]), float(n[2])});
  };
  for (bool paired : {false, true})
    for (auto i : order) {
      auto &f = faces[i];
      if (f.emitted || (f.join != none) != paired)
        continue;
      f.emitted = true;
      if (!paired) {
        for (Id j = 1; j <= 3; ++j)
          emit(vertex(i, j), f.normal);
        lengths.push_back(3);
        continue;
      }
      auto e = f.join;
      auto j = f.adjacent[e];
      auto &other = faces[j];
      if (other.emitted || other.join == none ||
          other.adjacent[other.join] != i)
        return {};
      if (!mesh.uv.empty()) {
        auto uv = [&](Id face, Id corner) {
          return mesh.uv.at(part.palette_vertices[vertex(face, corner)]);
        };
        if (uv(i, e) != uv(j, other.join + 1) ||
            uv(i, e + 1) != uv(j, other.join))
          return {};
      }
      other.emitted = true;
      Point avg{};
      for (unsigned k = 0; k < 3; ++k)
        avg[k] = f.normal[k] + other.normal[k];
      if (!normalize(avg))
        return {};
      emit(vertex(i, e + 2), f.normal);
      emit(vertex(i, e), avg);
      emit(vertex(i, e + 1), avg);
      emit(vertex(j, other.join + 2), other.normal);
      lengths.push_back(4);
    }
  // v72 uses float normals and 32-bit strip lengths. Source V is negated
  // only in this archive, including signed zero.
  ArchiveChecksum sink;
  const auto n = static_cast<Id>(indices.size());
  for (Id id : {100u, 94u, 101u, 60u, n})
    sink.word(id);
  for (auto id : indices) {
    const auto v = difference(points[id], center);
    const float xyz[] = {float(v[0]), float(v[1]), float(v[2])};
    for (auto x : xyz)
      if (!std::isfinite(x))
        return {};
    sink.append(xyz, sizeof(xyz));
  }
  Id next = 102;
  if (mesh.uv.empty())
    sink.word(0);
  else {
    sink.word(next++);
    sink.word(61);
    sink.word(n);
    for (auto id : indices) {
      const auto &v = mesh.uv.at(part.palette_vertices[id]);
      const float uv[] = {v[0], -v[1]};
      sink.append(uv, sizeof(uv));
    }
  }
  sink.word(next);
  sink.word(59);
  sink.word(n);
  static_assert(sizeof(normals.front()) == 3 * sizeof(float));
  sink.append(normals.data(), normals.size() * 3 * sizeof(float));
  sink.word(0);
  sink.word(static_cast<uint32_t>(lengths.size()));
  sink.append(lengths.data(), lengths.size() * sizeof(Id));
  sink.word(0);
  sink.align(8);
  return sink.sum;
}

class Cache {
  struct Task {
    const StudioMesh *mesh;
    const StudioPart *part;
    const Geometry *geometry;
    std::optional<uint32_t> *result;
  };
  std::map<const StudioPart *, std::optional<uint32_t>> keys;
  std::vector<Task> pending;

public:
  const std::optional<uint32_t> *request(const StudioData &data,
                                         const Model &model, Id path) {
    auto shape = data.shape_at(path);
    if (!shape || shape->instance == none || data.master_scale != 1)
      return {};
    const auto &mesh = data.meshes.at(data.nodes.at(shape->node).mesh);
    const auto &part = mesh.parts.at(shape->part);
    if (part.geometry == none)
      return {};
    if (part.material != none) {
      const auto &m = data.materials.at(part.material);
      if (m.shading == 2 || m.face_map)
        return {};
    }
    auto [it, fresh] = keys.try_emplace(&part);
    if (fresh)
      pending.push_back(
          {&mesh, &part, &model.geometries.at(part.geometry), &it->second});
    return &it->second;
  }
  void run(const Options &opts) {
    parallel_for(pending.size(), pending.size() < 32 ? 1 : opts.threads,
                 [&](size_t i) {
                   const auto &t = pending[i];
                   *t.result = replay(*t.mesh, *t.part, *t.geometry, opts);
                 });
    pending.clear();
  }
};
} // namespace nwd::detail::studio_archive
