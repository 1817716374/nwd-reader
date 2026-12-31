#pragma once
#include <nwd/primitives.hpp>
#include <bitset>
#include <cmath>
#include <limits>

namespace nwd::detail {
// At most two 256-slot rings or a descending sequence 256..4.
// Keep only the slots touched by this test, with no per-instance heap data.
struct CircularZoneView {
  const CircularRepresentation &source;
  mutable std::array<std::array<float, 3>, 512> positions;
  mutable std::bitset<512> ready;
  explicit CircularZoneView(const CircularRepresentation &r) : source(r) {}
  Id size() const noexcept { return source.size(); }
  std::array<float, 3> position(Id slot) const {
    if (!ready[slot]) {
      positions[slot] = source.position(slot);
      ready.set(slot);
    }
    return positions[slot];
  }
  template <class F> bool visit_while(F &&emit) const {
    return source.visit_while(std::forward<F>(emit));
  }
};

// Closed cuboid in its local coordinates. The three rows below are the
// inverse of the basis stored in the zone, without its translation.
struct ZoneFrame {
  using Point = std::array<double, 3>;
  Point lo, hi, origin;
  std::array<Point, 3> rows;
  static double dot(const Point &a, const Point &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  }
  static Point cross(const Point &a, const Point &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]};
  }
  static std::optional<ZoneFrame> make(const ZoneCuboid &box) {
    if (!box.corners())
      return {};
    ZoneFrame f{};
    f.lo = box.minimum;
    f.hi = box.maximum;
    Point length{};
    std::array<Point, 3> unit{};
    for (unsigned i = 0; i < 3; ++i) {
      f.origin[i] = box.affine[9 + i];
      auto &v = unit[i];
      for (unsigned j = 0; j < 3; ++j)
        v[j] = box.affine[3 * i + j];
      length[i] = std::hypot(v[0], v[1], v[2]);
      if (!std::isfinite(length[i]) || length[i] == 0)
        return {};
      for (auto &x : v)
        x /= length[i];
    }
    auto det = dot(unit[0], cross(unit[1], unit[2]));
    if (std::abs(det) <= 64 * std::numeric_limits<double>::epsilon())
      return {};
    for (unsigned i = 0; i < 3; ++i) {
      f.rows[i] = cross(unit[(i + 1) % 3], unit[(i + 2) % 3]);
      for (auto &x : f.rows[i]) {
        x = (x / det) / length[i];
        if (!std::isfinite(x))
          return {};
      }
    }
    return f;
  }

  // Clip the triangle or line against all six planes. Testing just the
  // vertices misses crossings with every endpoint outside the box.
  using Polygon = std::array<Point, 12>;
  std::optional<bool> intersects(Polygon &vertices, size_t n) const {
    Polygon temp;
    auto *a = &vertices, *b = &temp;
    for (unsigned plane = 0; plane < 6; ++plane) {
      const unsigned axis = plane / 2;
      const bool upper = (plane & 1) != 0;
      const double edge = upper ? hi[axis] : lo[axis];
      auto inside = [&](const Point &v) {
        return upper ? v[axis] <= edge : v[axis] >= edge;
      };
      size_t used = 0;
      auto add = [&](const Point &p) {
        if (used == b->size())
          return false;
        (*b)[used++] = p;
        return true;
      };
      for (size_t i = 0; i < n; ++i) {
        auto &p = (*a)[i ? i - 1 : n - 1], &q = (*a)[i];
        bool in = inside(q);
        if (inside(p) != in && p[axis] != edge && q[axis] != edge) {
          double delta = q[axis] - p[axis];
          if (!std::isfinite(delta))
            return {};
          double t = (edge - p[axis]) / delta;
          Point cut;
          for (unsigned k = 0; k < 3; ++k)
            cut[k] = std::lerp(p[k], q[k], t);
          cut[axis] = edge;
          if (!add(cut))
            return {};
        }
        if (in && !add(q))
          return {};
      }
      if (!used)
        return false;
      n = used;
      std::swap(a, b);
    }
    return true;
  }

  template <class View>
  std::optional<bool> test(const View &view, const std::array<double, 16> &mat,
                           bool contained) const {
    if (view.size() == 0 || mat[3] != 0 || mat[7] != 0 || mat[11] != 0 ||
        mat[15] != 1)
      return {};
    std::array<Point, 4> basis;
    for (unsigned i = 0; i < 4; ++i) {
      Point col{mat[4 * i], mat[4 * i + 1], mat[4 * i + 2]};
      if (i == 3)
        for (unsigned j = 0; j < 3; ++j)
          col[j] -= origin[j];
      for (unsigned j = 0; j < 3; ++j)
        basis[i][j] = dot(rows[j], col);
    }
    bool unknown = false;
    bool exhausted = view.visit_while([&](const PrimitiveElement &e) {
      Polygon vertices;
      unsigned common = 63, any = 0;
      for (unsigned i = 0; i < e.size; ++i) {
        auto xyz = view.position(e.slots[i]);
        unsigned outside = 0;
        for (unsigned j = 0; j < 3; ++j) {
          auto &v = vertices[i][j];
          v = basis[3][j] + basis[0][j] * xyz[0] + basis[1][j] * xyz[1] +
              basis[2][j] * xyz[2];
          if (!std::isfinite(v)) {
            unknown = true;
            return true;
          }
          if (v < lo[j])
            outside |= 1u << (j * 2);
          if (v > hi[j])
            outside |= 2u << (j * 2);
        }
        common &= outside;
        any |= outside;
        // One outside vertex disproves containment. One inside vertex
        // proves intersection. In both cases skip the rest of the strip.
        if (contained ? outside != 0 : outside == 0)
          return false;
      }
      if (!contained && !common && any) {
        auto hit = intersects(vertices, e.size);
        if (!hit)
          unknown = true;
        else if (*hit)
          return false;
      }
      return true;
    });
    if (!exhausted)
      return !contained;
    if (unknown)
      return {};
    return contained;
  }
};
} // namespace nwd::detail
