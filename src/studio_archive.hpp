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
  template <class UV> bool partition(const UV &uv) {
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
    if (order.size() != faces.size())
      return false;
    // Only a unique neighbor can continue a smoothing fan. The manifold
    // pass may have paired faces on a busier edge within one group.
    const auto threshold = std::cos(0.5);
    auto join = [&](Id a, Id b) {
      auto &s = corners[a].smooth;
      s[s[0] != none] = b;
    };
    for (Id i = 0; i < corners.size(); ++i) {
      auto r = runs[i];
      if (r.end - r.begin != 2 || edges[r.begin].corner != i)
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
    smooth();
    // Strips have their own adjacency. Match both endpoint attributes
    // against all remaining reversed edges, including across groups.
    for (auto &v : corners)
      v.mate = none;
    auto same = [&](Id a, Id b) {
      return corners[a].normal == corners[b].normal && uv(a) == uv(b);
    };
    for (auto face : order)
      for (Id a = 3 * face; a < 3 * face + 3; ++a) {
        if (corners[a].mate != none)
          continue;
        const auto r = runs[a];
        for (Id j = r.end; j > r.begin; --j) {
          const auto b = edges[j - 1].corner;
          if (corners[b].mate != none ||
              corners[a].position == corners[b].position)
            continue;
          if (same(a, turn(b)) && same(turn(a), b)) {
            corners[a].mate = b;
            corners[b].mate = a;
            break;
          }
        }
      }
    return true;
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
  bool strips(std::span<const Id> batch, std::vector<Id> &emitted,
              std::vector<Id> &lengths) {
    for (auto it = batch.rbegin(); it != batch.rend(); ++it) {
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
    return emitted.size() == batch.size() + 2 * lengths.size();
  }
};

// Legacy v72 splits a manifold along the longest viable box axis.
// Preserve the original traversal within both halves and the frame of
// the whole mesh. A crossing triangle belongs to its larger area side.
struct Bounds {
  Point lo, hi;
  void extend(const Point &p) {
    for (unsigned i = 0; i < 3; ++i) {
      lo[i] = std::min(lo[i], p[i]);
      hi[i] = std::max(hi[i], p[i]);
    }
  }
  Bounds united(const Bounds &b) const {
    Bounds result = *this;
    result.extend(b.lo);
    result.extend(b.hi);
    return result;
  }
  double diagonal2() const {
    auto d = difference(hi, lo);
    return dot(d, d);
  }
  double midpoint(unsigned axis) const { return (lo[axis] + hi[axis]) * .5; }
};

inline bool positive_side(std::array<double, 3> t) {
  const int above = (t[0] >= 0) + (t[1] >= 0) + (t[2] >= 0);
  if (above == 0 || above == 3)
    return above == 3;
  for (unsigned i = 1; i < 3; ++i)
    if ((t[i] >= 0) == (above == 1)) {
      std::swap(t[0], t[i]);
      break;
    }
  return (2 * t[0] * t[0] > (t[0] - t[1]) * (t[0] - t[2])) == (above == 1);
}

struct Fragment {
  Bounds box;
  size_t count;
  std::vector<Id> vertices, lengths, strip;
  void append(const Fragment &other) {
    const auto base = static_cast<Id>(vertices.size());
    for (auto id : other.strip)
      strip.push_back(id + base);
    vertices.insert(vertices.end(), other.vertices.begin(),
                    other.vertices.end());
    lengths.insert(lengths.end(), other.lengths.begin(), other.lengths.end());
    count += other.count;
    box = box.united(other.box);
  }
};

using Faces = std::span<const Id>;
struct SpatialSplit {
  const std::vector<Point> &points;
  const std::vector<Id> &slots;
  std::vector<Id> order;
  std::vector<Fragment> fragments;

  bool split(Faces ids, unsigned depth = 0) {
    if (depth > 32 || ids.empty())
      return false;
    const Point &first = points[slots[3 * ids.front()]];
    Bounds box{first, first};
    for (auto f : ids)
      for (Id c = 3 * f; c < 3 * f + 3; ++c)
        box.extend(points[slots[c]]);
    if (ids.size() >= 1500) {
      auto size = difference(box.hi, box.lo);
      std::array<unsigned, 3> axes{0, 1, 2};
      std::sort(axes.begin(), axes.end(), [&](auto a, auto b) {
        return size[a] == size[b] ? a < b : size[a] > size[b];
      });
      std::vector<Id> high, low;
      const auto minimum = std::min<size_t>(ids.size() / 10, 1500);
      for (auto axis : axes) {
        high.clear();
        low.clear();
        const auto mid = box.midpoint(axis);
        for (Id f : ids) {
          std::array<double, 3> distance;
          for (Id j = 0; j < 3; ++j)
            distance[j] = points[slots[3 * f + j]][axis] - mid;
          (positive_side(distance) ? high : low).push_back(f);
        }
        if (high.size() > minimum && low.size() > minimum)
          return split(high, depth + 1) && split(low, depth + 1);
      }
    }
    order.insert(order.end(), ids.begin(), ids.end());
    fragments.push_back({box, ids.size(), {}, {}, {}});
    return true;
  }
};

// A v72 merge concatenates encoded strips without sharing vertices
// between inputs. Keep the first best pair and fill its vacated slot
// from the tail. Both choices affect the saved fragment sequence.
inline void merge_batch(std::span<Fragment> batch, std::vector<Fragment> &out) {
  while (batch.size() > 1) {
    size_t a = 0, b = 0;
    double best = 0;
    for (size_t i = 0; i < batch.size(); ++i) {
      const auto &x = batch[i];
      if (x.count >= 500)
        continue;
      const auto d = x.box.diagonal2();
      for (size_t j = i + 1; j < batch.size(); ++j) {
        const auto &y = batch[j];
        if (y.count >= 500 || x.strip.empty() != y.strip.empty())
          continue;
        const double score =
            x.box.united(y.box).diagonal2() - std::min(d, y.box.diagonal2());
        if (!b || score < best) {
          a = i;
          b = j;
          best = score;
        }
      }
    }
    if (!b)
      break;
    batch[a].append(batch[b]);
    if (b != batch.size() - 1)
      batch[b] = std::move(batch.back());
    batch = batch.first(batch.size() - 1);
  }
  for (auto &f : batch)
    out.push_back(std::move(f));
}

// Bisect on the most balanced axis. The two-ended partition determines
// the initial order for each independent merge batch.
inline bool partition_merge(std::span<Fragment> batch,
                            std::vector<Fragment> &out, unsigned depth = 0) {
  if (depth > 32)
    return false;
  if (batch.size() <= 50) {
    merge_batch(batch, out);
    return true;
  }
  Bounds box = batch.front().box;
  for (const auto &f : batch)
    box = box.united(f.box);
  size_t balance = 0;
  unsigned axis = 0;
  auto below = [&](const Fragment &f, unsigned a) {
    return f.box.midpoint(a) < box.midpoint(a);
  };
  for (unsigned a = 0; a < 3; ++a) {
    size_t n = 0;
    for (const auto &f : batch)
      n += below(f, a);
    const auto score = std::min(n, batch.size() - n);
    if (score > balance) {
      balance = score;
      axis = a;
    }
  }
  if (!balance)
    return false;
  size_t l = 0, r = batch.size();
  while (l < r) {
    if (below(batch[l], axis))
      ++l;
    else {
      do {
        --r;
      } while (l < r && !below(batch[r], axis));
      if (l < r)
        std::swap(batch[l++], batch[r]);
    }
  }
  return partition_merge(batch.first(l), out, depth + 1) &&
         partition_merge(batch.subspan(l), out, depth + 1);
}

using Sequence = std::shared_ptr<const std::vector<uint32_t>>;
struct Replay {
  std::optional<uint32_t> single;
  Sequence multiple;
};

inline Replay reconstruct(const StudioMesh &mesh, const StudioPart &part,
                          const Geometry &g, const Options &options,
                          bool multi) {
  const auto &source = g.strip_indices;
  const auto &palette = part.palette_vertices;
  const size_t count = part.strip_faces.size();
  if (!count || count > (multi ? 65535u : 2048u) ||
      count > options.max_objects || count > options.max_decoded_chunk / 1024 ||
      source.size() != 3 * count || palette.size() > 3 * count ||
      palette.size() > 65535 ||
      (!part.faces.empty() && part.faces != part.strip_faces))
    return {};
  for (auto i : palette)
    if (i >= mesh.vertices.size() ||
        (!mesh.uv.empty() &&
         (i >= mesh.uv.size() || !std::isfinite(mesh.uv[i][0]) ||
          !std::isfinite(mesh.uv[i][1]))))
      return {};
  std::vector<Point> points;
  points.reserve(palette.size());
  Point center{};
  if (!positions(mesh, part, points, center))
    return {};
  auto texture = [&](Id v) {
    return mesh.uv.empty() ? std::array<float, 2>{} : mesh.uv[palette[v]];
  };
  std::vector<Id> slots, canonical(points.size());
  slots.reserve(source.size());
  {
    std::vector<Id> sorted(points.size());
    std::iota(sorted.begin(), sorted.end(), 0u);
    std::sort(sorted.begin(), sorted.end(),
              [&](Id a, Id b) { return points[a] < points[b]; });
    for (size_t i = 0; i < sorted.size(); ++i) {
      auto v = sorted[i];
      canonical[v] = i && points[sorted[i - 1]] == points[v]
                         ? canonical[sorted[i - 1]]
                         : v;
    }
    // The archive visits source faces newest first. Keep the last face
    // for each unordered set of position/UV pairs. Never edit source IDs.
    std::vector<Id> head(2 * count, none), previous(count, none);
    std::vector<std::array<Id, 3>> keys(count);
    size_t budget = 64 * count;
    for (size_t i = count; i > 0; --i) {
      auto &key = keys[i - 1];
      for (Id j = 0; j < 3; ++j) {
        key[j] = source[3 * (i - 1) + j];
        if (key[j] >= points.size())
          return {};
      }
      std::sort(key.begin(), key.end(),
                [&](Id a, Id b) { return canonical[a] < canonical[b]; });
      if (canonical[key[0]] == canonical[key[1]] ||
          canonical[key[1]] == canonical[key[2]])
        continue;
      const auto hash = canonical[key[0]] * 73856093u ^
                        canonical[key[1]] * 19349663u ^
                        canonical[key[2]] * 83492791u;
      auto &first = head[hash % head.size()];
      bool duplicate = false;
      for (auto j = first; j != none; j = previous[j]) {
        if (!budget)
          return {};
        --budget;
        const auto &other = keys[j];
        if (canonical[key[0]] == canonical[other[0]] &&
            canonical[key[1]] == canonical[other[1]] &&
            canonical[key[2]] == canonical[other[2]] &&
            texture(key[0]) == texture(other[0]) &&
            texture(key[1]) == texture(other[1]) &&
            texture(key[2]) == texture(other[2])) {
          duplicate = true;
          break;
        }
      }
      if (duplicate)
        continue;
      previous[i - 1] = first;
      first = static_cast<Id>(i - 1);
      for (Id j = 1; j <= 3; ++j)
        slots.push_back(source[3 * i - j]);
    }
  }
  if (slots.empty())
    return {};
  std::reverse(slots.begin(), slots.end());
  Topology graph(slots.size() / 3);
  auto &corners = graph.corners;
  for (Id c = 0; c < slots.size(); ++c)
    corners[c].position = canonical[slots[c]];
  for (Id i = 0; i < graph.faces.size(); ++i) {
    const auto &a = points[slots[3 * i]];
    auto &n = graph.faces[i].normal;
    n = cross(difference(points[slots[3 * i + 1]], a),
              difference(points[slots[3 * i + 2]], a));
    // Three distinct collinear points survive with a zero normal.
    if (n == Point{})
      n = {};
    else if (!normalize(n))
      return {};
  }
  auto uv = [&](Id c) { return texture(slots[c]); };
  if (!graph.partition(uv))
    return {};
  // Build normals on the unsplit mesh. A boundary cuts strip adjacency
  // only. Each leaf gets its own vertex table even if merged later.
  SpatialSplit plan{points, slots, {}, {}};
  if (multi) {
    if (graph.faces.size() < 500)
      return {};
    plan.order.reserve(graph.faces.size());
    for (size_t i = 0, j; i < graph.order.size(); i = j) {
      auto group = graph.faces[graph.order[i]].group;
      j = i + 1;
      while (j < graph.order.size() &&
             graph.faces[graph.order[j]].group == group)
        ++j;
      if (!plan.split(Faces(graph.order).subspan(i, j - i)))
        return {};
    }
    if (plan.fragments.size() < 2)
      return {};
    graph.order.swap(plan.order);
    size_t offset = 0;
    for (Id i = 0; i < plan.fragments.size(); ++i)
      for (size_t j = 0; j < plan.fragments[i].count; ++j)
        graph.faces[graph.order[offset++]].group = i;
    for (Id i = 0; i < corners.size(); ++i) {
      auto &mate = corners[i].mate;
      if (mate != none &&
          graph.faces[i / 3].group != graph.faces[mate / 3].group)
        mate = none;
    }
  } else {
    plan.fragments.push_back({{}, graph.order.size(), {}, {}, {}});
  }
  std::vector<Id> emitted, previous, first(points.size(), none);
  size_t offset = 0;
  for (auto &frag : plan.fragments) {
    auto &indices = frag.vertices;
    auto &strip = frag.strip;
    emitted.clear();
    previous.clear();
    auto ids = Faces(graph.order).subspan(offset, frag.count);
    offset += frag.count;
    if (!graph.strips(ids, emitted, frag.lengths))
      return {};
    // Reuse is decided in double precision, before narrowing the archive.
    indices.reserve(emitted.size());
    strip.reserve(emitted.size());
    previous.reserve(emitted.size());
    size_t budget = 64 * emitted.size();
    for (auto c : emitted) {
      auto &head = first[corners[c].position];
      Id id = head;
      for (; id != none; id = previous[id]) {
        if (!budget)
          return {};
        --budget;
        if (corners[emitted[id]].normal == corners[c].normal &&
            uv(emitted[id]) == uv(c))
          break;
      }
      if (id == none) {
        id = static_cast<Id>(strip.size());
        previous.push_back(head);
        head = id;
        strip.push_back(static_cast<Id>(indices.size()));
        indices.push_back(c);
      } else {
        previous.push_back(none);
        strip.push_back(strip[id]);
      }
    }
    if (indices.size() == strip.size())
      strip.clear();
    for (auto c : indices)
      first[corners[c].position] = none;
  }
  // If there is only one small fragment it keeps its original slot.
  // Otherwise untouched fragments precede the merged batches.
  if (multi &&
      std::count_if(plan.fragments.begin(), plan.fragments.end(),
                    [](const Fragment &f) { return f.count < 500; }) > 1) {
    std::vector<Fragment> small, combined;
    for (auto &f : plan.fragments)
      (f.count < 500 ? small : combined).push_back(std::move(f));
    if (!partition_merge(small, combined) || combined.size() < 2)
      return {};
    plan.fragments.swap(combined);
  }
  std::vector<std::array<float, 3>> normals;
  auto encode = [&](const Fragment &frag) -> std::optional<uint32_t> {
    const auto &indices = frag.vertices;
    const auto &lengths = frag.lengths;
    const auto &strip = frag.strip;
    // v72 uses float normals and 32-bit strip lengths. Source V is negated
    // only in this archive, including signed zero.
    ArchiveChecksum sink;
    const auto n = static_cast<Id>(indices.size());
    for (Id id : {100u, 94u, 101u, 60u, n})
      sink.word(id);
    for (auto id : indices) {
      const auto v = difference(points[slots[id]], center);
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
        const auto &v = mesh.uv.at(part.palette_vertices[slots[id]]);
        const float uv[] = {v[0], -v[1]};
        sink.append(uv, sizeof(uv));
      }
    }
    sink.word(next);
    sink.word(59);
    sink.word(n);
    normals.clear();
    normals.reserve(indices.size());
    for (auto id : indices) {
      const auto &v = corners[id].normal;
      normals.push_back({float(v[0]), float(v[1]), float(v[2])});
    }
    static_assert(sizeof(normals.front()) == 3 * sizeof(float));
    sink.append(normals.data(), normals.size() * 3 * sizeof(float));
    sink.word(0);
    sink.word(static_cast<uint32_t>(lengths.size()));
    sink.append(lengths.data(), lengths.size() * sizeof(Id));
    sink.word(static_cast<uint32_t>(strip.size()));
    sink.append(strip.data(), strip.size() * sizeof(Id));
    sink.align(8);
    return sink.sum;
  };
  if (!multi)
    return {encode(plan.fragments.front()), {}};
  auto keys = std::make_shared<std::vector<uint32_t>>();
  keys->reserve(plan.fragments.size());
  for (const auto &f : plan.fragments) {
    auto key = encode(f);
    if (!key)
      return {};
    keys->push_back(*key);
  }
  return {{}, std::move(keys)};
}

// A 3DS material group can be present even when it owns no triangles.
// Require the original group, not a projection emptied by face filtering.
// The caller already checked the unique hierarchical path and direct box.
inline bool empty_group(const StudioData &data, Id path, const NwfPath &key,
                        const NwfPath &parent) {
  if (!key.terminal || key.flags != (1 | 2 | 4 | 16 | 64 | 256) ||
      key.type != 22 || key.class_name != "Mesh" || key.sibling < 0 ||
      !key.fragment_checksums.empty() || !key.bounds_bit16 ||
      *key.bounds_bit16 != std::array<double, 6>{1, 1, 1, 0, 0, 0} ||
      parent.type != 53 || parent.class_name != "Mesh Set" ||
      !(parent.flags & 4))
    return false;
  const auto *shape = data.shape_at(path);
  if (!shape || shape->instance != none ||
      shape->part != static_cast<Id>(key.sibling))
    return false;
  const auto &mesh = data.meshes.at(data.nodes.at(shape->node).mesh);
  if (mesh.parts.size() < 2 || mesh.name != parent.name)
    return false;
  const auto &part = mesh.parts.at(shape->part);
  return part.geometry == none && part.faces.empty() &&
         part.strip_faces.empty() && part.palette_vertices.empty() &&
         part.material < data.materials.size() && !key.name.empty() &&
         key.name == part.material_name &&
         key.name == data.materials[part.material].name;
}

class Cache {
  struct Task {
    const StudioMesh *mesh;
    const StudioPart *part;
    const Geometry *geometry;
    Replay *result;
    bool multi;
  };
  std::map<const StudioPart *, Replay> singles, multiples;
  std::vector<Task> pending;

public:
  const Replay *request(const StudioData &data, const Model &model, Id path,
                        bool multi) {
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
    auto [it, fresh] = (multi ? multiples : singles).try_emplace(&part);
    if (fresh)
      pending.push_back({&mesh, &part, &model.geometries.at(part.geometry),
                         &it->second, multi});
    return &it->second;
  }
  void run(const Options &opts) {
    // A single multi-fragment part can outweigh hundreds of simple meshes.
    // Schedule the largest first, outside the regular 16-part batches.
    auto mid = std::partition(pending.begin(), pending.end(),
                              [](const Task &t) { return t.multi; });
    std::sort(pending.begin(), mid, [](const Task &a, const Task &b) {
      return a.part->strip_faces.size() > b.part->strip_faces.size();
    });
    const size_t large = static_cast<size_t>(mid - pending.begin());
    const size_t grain = pending.size() >= 1024 ? 16 : 1;
    const size_t jobs = large + (pending.size() - large + grain - 1) / grain;
    auto threads = !large && pending.size() < 32 ? 1u : opts.threads;
    parallel_for(jobs, threads, [&](size_t job) {
      const auto first = job < large ? job : large + (job - large) * grain;
      const auto end = job < large ? first + 1
                                   : std::min(pending.size(), first + grain);
      for (size_t i = first; i < end; ++i) {
        const auto &t = pending[i];
        *t.result = reconstruct(*t.mesh, *t.part, *t.geometry, opts, t.multi);
      }
    });
    pending.clear();
  }
};
} // namespace nwd::detail::studio_archive
