#include "nwd/primitives.hpp"
#include "internal.hpp"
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
PrimitiveView::PrimitiveView(const Geometry &g)
    : type_(g.type), encoding_(g.strip_encoding), xyz_(g.coordinates),
      positions_(g.coordinate_indices),
      lengths_(g.strip_lengths), indices_(g.strip_indices) {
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
} // namespace nwd
