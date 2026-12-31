#include "nwd/primitives.hpp"
#include "internal.hpp"
#include <cmath>
#include <numbers>
#include <limits>
namespace nwd {
using detail::require;
std::optional<uint32_t> CircularGeometry::first_segments() const noexcept {
  if (first_level > 6)
    return {};
  return 4u << first_level;
}
std::optional<uint32_t> CircularGeometry::second_segments() const noexcept {
  if (!second_level || *second_level > 6)
    return {};
  return 4u << *second_level;
}
std::optional<uint32_t> CircularGeometry::primitive_count() const noexcept {
  const auto n = first_segments();
  if (!second_origin || !n)
    return n;
  if (second_level != first_level)
    return {};
  return *n * 2;
}
bool CircularGeometry::zero_frame() const noexcept {
  constexpr std::array<float, 3> zero{};
  return x_axis == zero && y_axis == zero;
}
std::optional<CircularGeometry> circular_geometry(const Geometry &g) noexcept {
  if (g.type != 104 && g.type != 105)
    return {};
  const auto &p = g.parameters;
  auto vector = [&](size_t i) {
    return std::array<float, 3>{p[i], p[i + 1], p[i + 2]};
  };
  CircularGeometry result;
  result.origin = vector(0);
  if (g.type == 104) {
    result.x_axis = vector(3);
    result.y_axis = vector(6);
    result.radius = p[9];
    result.first_level = g.flags;
  } else {
    result.second_origin = vector(3);
    result.x_axis = vector(6);
    result.y_axis = vector(9);
    result.radius = p[12];
    result.first_level = g.flags & 0xffffu;
    result.second_level = static_cast<uint16_t>(g.flags >> 16);
  }
  return result;
}
namespace {
using Triple = std::array<float, 3>;
bool finite_vector(const auto &v) {
  return std::all_of(v.begin(), v.end(),
                     [](auto x) { return std::isfinite(x); });
}
std::array<float, 2> circle_sample(Id index) {
  // Reflect one quadrant. Keep the four cardinal points exact.
  static const auto quadrant = [] {
    std::array<std::array<float, 2>, 65> table{};
    table[0] = {1, 0};
    table[64] = {0, 1};
    constexpr double step = std::numbers::pi / 128;
    double angle = step;
    for (Id i = 1; i < 64; ++i, angle += step)
      table[i] = {float(std::cos(angle)), float(std::sin(angle))};
    return table;
  }();
  const Id t = index % 128;
  auto pair = quadrant[t > 64 ? 128 - t : t];
  if (index > 64 && index <= 192)
    pair[0] = -pair[0];
  if (index > 128)
    pair[1] = -pair[1];
  return pair;
}
} // namespace
std::optional<CircularRepresentation>
circular_representation(const CircularGeometry &g,
                        const CircularViewCriteria &view) noexcept {
  const bool cylinder = g.second_origin.has_value();
  if (cylinder != g.second_level.has_value() || !finite_vector(g.origin) ||
      (cylinder && !finite_vector(*g.second_origin)) ||
      !finite_vector(g.x_axis) || !finite_vector(g.y_axis) ||
      !std::isfinite(g.radius) || g.radius < 0 || !std::isfinite(view.scale) ||
      view.scale < 0)
    return {};
  CircularRepresentation r;
  r.radius_ = g.radius;
  r.x_ = g.x_axis;
  r.y_ = g.y_axis;
  for (unsigned i = 0; i < 3; ++i) {
    unsigned a = (i + 1) % 3, b = (i + 2) % 3;
    r.normal_[i] = r.x_[a] * r.y_[b] - r.x_[b] * r.y_[a];
  }
  r.degenerate_ = g.radius == 0 || r.normal_ == Triple{};
  if (!finite_vector(r.normal_))
    return {};
  // Reject unsafe float ranges before traversal, including either
  // intermediate radial sum and the final translated coordinate.
  for (unsigned i = 0; i < 3; ++i) {
    const double extent = std::abs(double(r.x_[i])) + std::abs(double(r.y_[i]));
    const double center =
        std::max(std::abs(g.origin[i]),
                 cylinder ? std::abs((*g.second_origin)[i]) : 0.f);
    if ((cylinder && extent > std::numeric_limits<float>::max()) ||
        center + double(g.radius) * extent > std::numeric_limits<float>::max())
      return {};
  }
  uint32_t first = g.first_level, last = g.second_level.value_or(0);
  if (view.scale != 0) {
    if (!finite_vector(view.eye) || !finite_vector(view.direction) ||
        view.direction == std::array<double, 3>{})
      return {};
    auto dot = [&](const auto &p) {
      return view.direction[0] * p[0] + view.direction[1] * p[1] +
             view.direction[2] * p[2];
    };
    const double eye = dot(view.eye);
    const double projected = view.scale * g.radius;
    if (!std::isfinite(eye) || !std::isfinite(projected))
      return {};
    auto level = [&](const Triple &p) -> uint32_t {
      const double depth = dot(p) - eye;
      if (!std::isfinite(depth))
        return 7;
      if (depth <= 0)
        return 6;
      constexpr std::array<double, 6> thresholds{3, 13, 52, 207, 830, 3320};
      return uint32_t(std::upper_bound(thresholds.begin(), thresholds.end(),
                                       projected / depth) -
                      thresholds.begin());
    };
    first = level(g.origin);
    if (cylinder)
      last = level(*g.second_origin);
    if (first > 6 || last > 6)
      return {};
  } else {
    if (first > (cylinder ? 0xffffu : 0x7fffffffu) || last > 0x7fff)
      return {};
    first = std::min(first, 6u);
    last = std::min(last, 6u);
  }
  if (!cylinder) {
    for (unsigned i = 0; i < 3; ++i) {
      r.x_[i] *= g.radius;
      r.y_[i] *= g.radius;
    }
    if (!finite_vector(r.x_) || !finite_vector(r.y_))
      return {};
    r.count_ = 4u << first;
    r.ring_count_ = 1;
    r.rings_[0] = {g.origin, 1, r.count_};
    return r;
  }
  Triple start = g.origin, end = *g.second_origin;
  r.degenerate_ |= start == end;
  if (first < last) {
    std::swap(first, last);
    std::swap(start, end);
    r.reversed_ = true;
  }
  const Id bands = std::max(1u, first - last);
  r.ring_count_ = bands + 1;
  r.rings_[0] = {start, 0, 4u << first};
  Triple step{};
  if (bands > 1)
    for (unsigned i = 0; i < 3; ++i)
      step[i] = (end[i] - start[i]) / float(bands);
  for (Id i = 1; i <= bands; ++i) {
    const auto &prev = r.rings_[i - 1];
    Triple center = end;
    if (i < bands) {
      for (unsigned k = 0; k < 3; ++k)
        center[k] = prev.origin[k] + step[k];
      if (!finite_vector(center))
        return {};
    }
    const Id n = i == bands ? 4u << last : prev.segments / 2;
    r.rings_[i] = {center, prev.first_slot + prev.segments, n};
    r.count_ += prev.segments + n;
  }
  return r;
}
CircularVertex CircularRepresentation::vertex(Id slot) const {
  require(slot < vertex_count(), "circular vertex outside representation");
  if (ring_count_ == 1 && slot == 0)
    return {rings_[0].origin, normal_};
  Id i = ring_count_ - 1;
  while (slot < rings_[i].first_slot)
    --i;
  const auto &ring = rings_[i];
  auto [c, s] = circle_sample((slot - ring.first_slot) * (256 / ring.segments));
  CircularVertex result;
  for (unsigned k = 0; k < 3; ++k) {
    float v = x_[k] * c + y_[k] * s;
    result.normal[k] = ring_count_ == 1 ? normal_[k] : v;
    result.position[k] = ring.origin[k] + (ring_count_ == 1 ? v : radius_ * v);
  }
  return result;
}
PrimitiveView::PrimitiveView(const Geometry &g)
    : type_(g.type), encoding_(g.strip_encoding), xyz_(g.coordinates),
      positions_(g.coordinate_indices), lengths_(g.strip_lengths),
      indices_(g.strip_indices) {
  validate(indices_.empty() && encoding_.implicit(), false);
  for (const auto &a : g.attributes)
    attach(a);
}
PrimitiveView::PrimitiveView(const GeometryObjectView &view) {
  require(view.primitive, "expected a primitive object");
  const auto &p = *view.primitive;
  type_ = p.type;
  encoding_ = p.strip_encoding;
  if (view.coordinates) {
    xyz_ = view.coordinates->values;
    require(p.vertex_count <= view.coordinates->indices.size(),
            "shared coordinate prefix outside array");
    positions_ = std::span(view.coordinates->indices).first(p.vertex_count);
  } else {
    require(!p.vertex_count, "missing shared coordinates");
  }
  lengths_ = p.lengths;
  if (!p.implicit_indices)
    indices_ = p.indices;
  validate(p.implicit_indices, true);
  for (auto a : view.attributes)
    if (a)
      attach(*a);
}
void PrimitiveView::attach(const AttributeArray &a) {
  require(a.indices.size() >= positions_.size(), "primitive attribute prefix");
  const AttributeArray **target = nullptr;
  switch (a.type) {
  case 61:
    target = &uv_;
    break;
  case 59:
  case 100:
    target = &normal_;
    break;
  case 56:
  case 57:
  case 58:
    target = &color_;
    break;
  default:
    throw Error("unexpected primitive attribute type");
  }
  require(!*target, "duplicate primitive attribute");
  *target = &a;
}
void PrimitiveView::validate(bool implicit, bool shared) {
  require(type_ >= 94 && type_ <= 96, "expected a triangle, line or point set");
  require(xyz_.size() % 3 == 0 && positions_.size() < none &&
              lengths_.size() < none,
          "invalid primitive dimensions");
  const auto palette = xyz_.size() / 3;
  for (Id index : positions_)
    require(index < palette, "primitive coordinate outside palette");
  if (type_ == 96) {
    require(lengths_.empty() && indices_.empty(), "unexpected point strips");
    count_ = static_cast<Id>(positions_.size());
    return;
  }
  const Id skip = type_ == 94 ? 2 : 1;
  uint64_t used = 0;
  for (Id n : lengths_) {
    used += n;
    require(used < none, "primitive strip index limit");
    if (n > skip)
      count_ += n - skip;
  }
  if (implicit) {
    require(used == positions_.size(), "implicit primitive length mismatch");
  } else {
    require(shared ? used <= indices_.size() : used == indices_.size(),
            "strip lengths do not cover indices");
    indices_ = indices_.first(static_cast<size_t>(used));
    for (Id index : indices_)
      require(index < positions_.size(), "primitive slot outside array");
  }
}
std::array<float, 3> PrimitiveView::position(Id slot) const {
  require(slot < positions_.size(), "primitive vertex slot outside array");
  const size_t offset = size_t(positions_[slot]) * 3;
  return {xyz_[offset], xyz_[offset + 1], xyz_[offset + 2]};
}
AttributeArray replay_uv_encoding(std::span<const std::array<float, 2>> slots,
                                  const GeometryCompression &compression,
                                  const Options &opts) {
  const size_t n = slots.size();
  const bool table = (compression.flags & 8) != 0;
  const uint8_t precision = compression.texture_coordinate_precision;
  // Include the index array, unique codes, output words and hash table.
  require(n <= opts.max_objects &&
              n <= opts.max_decoded_chunk / (table ? 96 : 12) &&
              n <= std::numeric_limits<int32_t>::max(),
          "UV replay resource limit");
  AttributeArray a;
  a.type = 61;
  a.bits = 32;
  a.raw = true;
  if (!n)
    return a;
  if (table && precision && precision <= 23) {
    const size_t savings = n * (96 - 2 * precision);
    require(savings <= std::numeric_limits<int32_t>::max(),
            "UV replay size overflow");
    a.raw = savings <= 160;
  }
  auto &bounds = a.quantization_bounds;
  if (!a.raw)
    bounds = {slots[0][0], slots[0][1], slots[0][0], slots[0][1]};
  for (auto uv : slots)
    for (unsigned j = 0; j < 2; ++j) {
      require(std::isfinite(uv[j]), "nonfinite UV replay input");
      if (!a.raw) {
        bounds[j] = std::min(bounds[j], uv[j]);
        bounds[j + 2] = std::max(bounds[j + 2], uv[j]);
      }
    }
  a.indices.resize(n);
  if (!table) {
    a.palette_count = static_cast<uint32_t>(n);
    a.packed_palette.resize(n * 8);
    std::memcpy(a.packed_palette.data(), slots.data(), n * 8);
    for (size_t i = 0; i < n; ++i)
      a.indices[i] = static_cast<int32_t>(i);
    return a;
  }
  const uint32_t mask = a.raw ? 0 : (1u << precision) - 1;
  // The width test uses the low word, while scaling uses the full mask.
  const uint16_t limit = static_cast<uint16_t>(mask);
  std::array<float, 2> scale{};
  if (!a.raw)
    for (unsigned j = 0; j < 2; ++j) {
      float extent = bounds[j + 2] - bounds[j];
      require(std::isfinite(extent), "UV replay extent overflow");
      if (extent >= 1e-20)
        scale[j] = static_cast<float>(mask) / extent;
    }
  // Assign IDs in first-use order before collapsing endpoint components.
  using Pair = std::array<uint32_t, 2>;
  std::vector<Pair> palette;
  palette.reserve(n);
  std::unordered_map<uint64_t, int32_t> lookup;
  lookup.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    Pair codes{};
    for (unsigned j = 0; j < 2; ++j) {
      if (a.raw) {
        codes[j] = std::bit_cast<uint32_t>(slots[i][j]);
        continue;
      }
      uint32_t q = static_cast<uint32_t>((slots[i][j] - bounds[j]) * scale[j]);
      auto &width = a.component_bits[j];
      if (q && q < limit)
        width = precision;
      else if (q == limit && !width)
        width = 1;
      codes[j] = q;
    }
    auto [it, fresh] = lookup.try_emplace(std::bit_cast<uint64_t>(codes),
                                          static_cast<int32_t>(palette.size()));
    if (fresh)
      palette.push_back(codes);
    a.indices[i] = it->second;
  }
  a.palette_count = static_cast<uint32_t>(palette.size());
  if (a.raw) {
    a.packed_palette.resize(palette.size() * 8);
    std::memcpy(a.packed_palette.data(), palette.data(), palette.size() * 8);
    return a;
  }
  const unsigned stride = a.component_bits[0] + a.component_bits[1];
  a.packed_palette.resize(4 * ((palette.size() * stride + 31) / 32));
  size_t offset = 0;
  uint64_t pending = 0;
  unsigned used = 0;
  auto emit = [&](uint32_t word) {
    std::memcpy(a.packed_palette.data() + offset, &word, 4);
    offset += 4;
  };
  for (const auto &pair : palette)
    for (unsigned j = 0; j < 2; ++j) {
      unsigned width = a.component_bits[j];
      if (!width)
        continue;
      auto value = width == 1 ? uint32_t(pair[j] != 0) : pair[j];
      require(value <= mask, "UV replay code overflow");
      pending = (pending << width) | value;
      used += width;
      if (used >= 32) {
        used -= 32;
        emit(static_cast<uint32_t>(pending >> used));
      }
    }
  if (used)
    emit(static_cast<uint32_t>(pending << (32 - used)));
  return a;
}
} // namespace nwd
