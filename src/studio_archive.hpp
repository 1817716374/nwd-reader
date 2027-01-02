#pragma once
#include "archive_checksum.hpp"
#include "internal.hpp"
#include "nwd/studio.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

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
  Point a{m[0], m[1], m[2]};
  const Point b{m[4], m[5], m[6]}, c{m[8], m[9], m[10]}, t{m[12], m[13], m[14]};
  if (dot(a, cross(b, c)) < 0)
    for (auto &x : a)
      x = -x;
  // Separate positive and negative triple products before multiplying
  // cofactors by the reciprocal. Rounding affects vertex reuse.
  double pos = 0, neg = 0;
  for (double term :
       {a[0] * b[1] * c[2], a[1] * b[2] * c[0], a[2] * b[0] * c[1],
        -a[2] * b[1] * c[0], -a[1] * b[0] * c[2], -a[0] * b[2] * c[1]})
    (term < 0 ? neg : pos) += term;
  const double det = pos + neg;
  if (!(det > 0) || !std::isfinite(det))
    return false;
  const double inverse = 1.0 / det;
  Point axes[] = {cross(b, c), cross(c, a), cross(a, b)};
  Point shift{};
  for (unsigned i = 0; i < 3; ++i) {
    for (auto &x : axes[i])
      x *= inverse;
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

// A corner is also the directed edge from that corner to the next.
inline Id turn(Id c, Id step = 1) { return c - c % 3 + (c + step) % 3; }

struct Face {
  Point normal{};
  Id group = none;
  Id prev = none, next = none, degree = 0;
};
struct Corner {
  Id position = none;
  Id mate = none;
  std::array<Id, 2> smooth{none, none};
  Point normal{};
  bool visited = false;
};

struct Topology {
  std::vector<Face> faces;
  std::vector<Corner> corners;
  std::vector<Id> order;

  explicit Topology(size_t count) : faces(count), corners(3 * count) {}

  // Partition in reverse submission order, marking on pop. Each undirected edge
  // can have two members per group. Only one remaining candidate can
  // extend an unpaired edge, even when other groups share that edge.
  bool partition() {
    struct Edge {
      Id key, corner;
    };
    struct Range {
      Id begin, end;
    };
    std::vector<Edge> edges;
    edges.reserve(corners.size());
    for (Id i = 0; i < corners.size(); ++i) {
      auto u = corners[i].position, v = corners[turn(i)].position;
      if (u == v)
        return false;
      edges.push_back({(std::min(u, v) << 16) | std::max(u, v), i});
    }
    std::sort(edges.begin(), edges.end(), [](auto a, auto b) {
      return a.key != b.key ? a.key < b.key : a.corner < b.corner;
    });
    std::vector<Range> runs(corners.size());
    for (Id i = 0, j; i < edges.size(); i = j) {
      j = i + 1;
      while (j < edges.size() && edges[j].key == edges[i].key)
        ++j;
      if (j - i > 64)
        return false; // Bound work on coincident face stacks.
      for (Id k = i; k < j; ++k)
        runs[edges[k].corner] = {i, j};
    }
    std::vector<Id> stack, visited;
    std::vector<Range> open;
    visited.reserve(faces.size());
    order.reserve(faces.size());
    // Defer open components until closed ones have been removed.
    // Each pass prepends the deferred groups in reverse group order,
    // preserving the traversal inside each group.
    std::vector<Id> pending(faces.size());
    std::iota(pending.rbegin(), pending.rend(), 0u);
    bool defer = true;
    for (unsigned pass = 0; !pending.empty(); ++pass) {
      if (pass == 8)
        return false;
      auto accepted = order.size();
      open.clear();
      visited.clear();
      for (Id start : pending) {
        const Id seed = start + 1;
        if (faces[seed - 1].group != none)
          continue;
        const auto first = static_cast<Id>(visited.size());
        Id boundary = 0;
        stack.push_back(seed - 1);
        while (!stack.empty()) {
          auto i = stack.back();
          stack.pop_back();
          if (faces[i].group != none)
            continue;
          Id previous[3] = {none, none, none},
             candidate[3] = {none, none, none};
          bool fits = true;
          for (Id e = 0; e < 3; ++e) {
            auto r = runs[3 * i + e];
            Id available = 0;
            for (Id j = r.begin; j < r.end; ++j) {
              auto c = edges[j].corner;
              auto group = faces[c / 3].group;
              if (group == seed) {
                if (previous[e] != none)
                  fits = false;
                previous[e] = c;
              } else if (group == none && c / 3 != i) {
                ++available;
                candidate[e] = c / 3;
              }
            }
            if (available != 1)
              candidate[e] = none;
          }
          if (!fits)
            continue;
          visited.push_back(i);
          faces[i].group = seed;
          boundary += 3;
          for (Id e = 0; e < 3; ++e) {
            auto c = 3 * i + e, other = previous[e];
            if (other != none) {
              corners[c].mate = other;
              corners[other].mate = c;
              boundary -= 2;
            } else if (candidate[e] != none)
              stack.push_back(candidate[e]);
          }
        }
        if (defer && boundary)
          open.push_back({first, static_cast<Id>(visited.size())});
        else
          order.insert(order.end(), visited.begin() + first, visited.end());
      }
      defer = order.size() != accepted;
      pending.clear();
      for (auto i = open.rbegin(); i != open.rend(); ++i)
        pending.insert(pending.end(), visited.begin() + i->begin,
                       visited.begin() + i->end);
      for (auto i : pending) {
        faces[i].group = none;
        for (Id c = 3 * i; c < 3 * i + 3; ++c)
          corners[c].mate = none;
      }
    }
    // Visit edge runs by first corner, preserving the order of additions
    // within a smoothing fan. Same-direction mates affect traversal only.
    const auto threshold = std::cos(0.5);
    auto join = [&](Id a, Id b) {
      auto &s = corners[a].smooth;
      s[s[0] != none] = b;
    };
    for (Id i = 0; i < corners.size(); ++i) {
      auto r = runs[i];
      if (edges[r.begin].corner != i)
        continue;
      for (Id k = r.begin; k < r.end; ++k) {
        auto a = edges[k].corner, b = corners[a].mate;
        if (b == none || a > b)
          continue;
        if (corners[a].position == corners[b].position ||
            dot(faces[a / 3].normal, faces[b / 3].normal) <= threshold) {
          corners[a].mate = corners[b].mate = none;
          continue;
        }
        join(a, turn(b));
        join(turn(b), a);
        join(b, turn(a));
        join(turn(a), b);
      }
    }
    return order.size() == faces.size();
  }

  // Average the unit face normals per fan, without a second normalization.
  void smooth() {
    std::vector<Id> stack, fan;
    for (Id i = 0; i < corners.size(); ++i) {
      if (corners[i].visited)
        continue;
      stack.push_back(i);
      fan.clear();
      Point sum{};
      while (!stack.empty()) {
        auto c = stack.back();
        stack.pop_back();
        if (corners[c].visited)
          continue;
        corners[c].visited = true;
        auto &n = faces[c / 3].normal;
        if (fan.empty())
          sum = n;
        else
          for (unsigned k = 0; k < 3; ++k)
            sum[k] += n[k];
        fan.push_back(c);
        for (auto j : corners[c].smooth)
          if (j != none)
            stack.push_back(j);
      }
      for (auto &v : sum)
        v /= static_cast<double>(fan.size());
      for (auto c : fan)
        corners[c].normal = sum;
    }
  }

  // Degree buckets preserve traversal order until a face is removed.
  // A neighbor losing an edge moves to the front of its new bucket.
  std::array<Id, 4> heads{none, none, none, none};
  void prepend(Id i) {
    auto &f = faces[i];
    auto &h = heads[f.degree];
    f.prev = none;
    f.next = h;
    if (h != none)
      faces[h].prev = i;
    h = i;
  }
  void unlink(Id i) {
    auto &f = faces[i];
    if (f.prev == none)
      heads[f.degree] = f.next;
    else
      faces[f.prev].next = f.next;
    if (f.next != none)
      faces[f.next].prev = f.prev;
  }
  void remove(Id i) {
    unlink(i);
    for (Id c = 3 * i; c < 3 * i + 3; ++c) {
      auto b = corners[c].mate;
      if (b == none)
        continue;
      corners[c].mate = corners[b].mate = none;
      unlink(b / 3);
      --faces[b / 3].degree;
      prepend(b / 3);
    }
  }
  // Score at most three starts, looking up to four faces ahead.
  Id choose() const {
    if (heads[0] != none)
      return 3 * heads[0] + 2;
    Id best = none, longest = 0, tried = 0;
    for (Id degree = 1; degree <= 3; ++degree)
      for (Id i = heads[degree]; i != none; i = faces[i].next)
        for (Id e = 3; e > 0; --e) {
          auto start = 3 * i + e - 1;
          if (corners[start].mate == none)
            continue;
          Id size = 1, c = start;
          while (size < 4 && corners[c].mate != none) {
            c = turn(corners[c].mate, size % 2 ? 2 : 1);
            ++size;
          }
          if (size > longest) {
            best = start;
            longest = size;
          }
          if (++tried == 3 || size == 4)
            return best;
        }
    return best;
  }
  bool strips(std::vector<Id> &emitted, std::vector<Id> &lengths) {
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
      Id i = *it;
      for (Id c = 3 * i; c < 3 * i + 3; ++c)
        if (corners[c].mate != none)
          ++faces[i].degree;
      prepend(i);
    }
    for (Id c = choose(); c != none; c = choose()) {
      emitted.insert(emitted.end(), {turn(c, 2), c, turn(c)});
      Id size = 3;
      while (corners[c].mate != none) {
        auto b = corners[c].mate;
        emitted.push_back(turn(b, 2));
        remove(c / 3);
        c = turn(b, size % 2 ? 2 : 1);
        ++size;
      }
      remove(c / 3);
      lengths.push_back(size);
    }
    return emitted.size() == faces.size() + 2 * lengths.size();
  }
};

inline std::optional<uint32_t> replay(const StudioMesh &mesh,
                                      const StudioPart &part, const Geometry &g,
                                      const Options &options) {
  const auto &slots = g.strip_indices;
  const auto &palette = part.palette_vertices;
  const size_t count = part.strip_faces.size();
  if (!count || count > 2048 || count > options.max_objects ||
      count > options.max_decoded_chunk / 1024 || slots.size() != 3 * count ||
      palette.size() > 3 * count ||
      (!part.faces.empty() && part.faces != part.strip_faces))
    return {};
  for (auto i : palette)
    if (i >= mesh.vertices.size() || (!mesh.uv.empty() && i >= mesh.uv.size()))
      return {};
  std::vector<Point> points;
  points.reserve(palette.size());
  Point center{};
  if (!positions(mesh, part, points, center))
    return {};
  Topology graph(count);
  auto &corners = graph.corners;
  {
    std::vector<Id> sorted(points.size()), canonical(points.size());
    std::iota(sorted.begin(), sorted.end(), 0u);
    std::sort(sorted.begin(), sorted.end(),
              [&](Id a, Id b) { return points[a] < points[b]; });
    for (size_t i = 0; i < sorted.size(); ++i) {
      auto v = sorted[i];
      canonical[v] = i && points[sorted[i - 1]] == points[v]
                         ? canonical[sorted[i - 1]]
                         : v;
    }
    for (Id c = 0; c < slots.size(); ++c) {
      auto v = slots[c];
      if (v >= points.size())
        return {};
      corners[c].position = canonical[v];
    }
  }
  for (Id i = 0; i < count; ++i) {
    const auto &a = points[slots[3 * i]];
    auto &n = graph.faces[i].normal;
    n = cross(difference(points[slots[3 * i + 1]], a),
              difference(points[slots[3 * i + 2]], a));
    if (!normalize(n))
      return {};
  }
  if (!graph.partition())
    return {};
  graph.smooth();
  // UV seams break strips but leave the smoothing fan intact.
  auto uv = [&](Id c) {
    return mesh.uv.empty() ? std::array<float, 2>{}
                           : mesh.uv[palette[slots[c]]];
  };
  if (!mesh.uv.empty())
    for (Id c = 0; c < corners.size(); ++c) {
      auto b = corners[c].mate;
      if (b != none && c < b && (uv(c) != uv(turn(b)) || uv(turn(c)) != uv(b)))
        corners[c].mate = corners[b].mate = none;
    }
  std::vector<Id> emitted, lengths, indices, strip;
  emitted.reserve(slots.size());
  lengths.reserve(count);
  if (!graph.strips(emitted, lengths))
    return {};
  // Reuse is decided in double precision, before narrowing the archive.
  std::vector<std::array<float, 3>> normals;
  normals.reserve(emitted.size());
  indices.reserve(emitted.size());
  strip.reserve(emitted.size());
  {
    // Most positions have just one or two variants. Search only their
    // local chain and cap total comparisons on high-valence geometry.
    std::vector<Id> first(points.size(), none), previous;
    previous.reserve(emitted.size());
    size_t budget = 64 * emitted.size();
    for (auto c : emitted) {
      auto &v = corners[c];
      auto &n = v.normal;
      auto &head = first[v.position];
      Id id = head;
      for (; id != none; id = previous[id]) {
        if (!budget)
          return {};
        --budget;
        if (corners[emitted[id]].normal == n && uv(emitted[id]) == uv(c))
          break;
      }
      if (id == none) {
        id = static_cast<Id>(strip.size());
        previous.push_back(head);
        head = id;
        strip.push_back(static_cast<Id>(indices.size()));
        indices.push_back(slots[c]);
        normals.push_back({float(n[0]), float(n[1]), float(n[2])});
      } else {
        previous.push_back(none);
        strip.push_back(strip[id]);
      }
    }
    if (indices.size() == strip.size())
      strip.clear();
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
  sink.word(static_cast<uint32_t>(strip.size()));
  sink.append(strip.data(), strip.size() * sizeof(Id));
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
