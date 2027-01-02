#pragma once
#include <nwd/reader.hpp>
#include <algorithm>
#include <utility>

namespace nwd {
// Types 104 and 105. All vectors and the radius retain their saved values
// in geometry space, even for non-orthogonal or zero frames.
struct CircularGeometry {
  std::array<float, 3> origin, x_axis, y_axis;
  std::optional<std::array<float, 3>> second_origin; // cylinder only
  float radius = 0;
  uint32_t first_level = 0; // circle: full word, cylinder: low 16 bits
  std::optional<uint16_t> second_level; // cylinder: high 16 bits
  // Saved detail levels 0..6 represent 4..256 segments per circumference.
  // These are not view-dependent counts or evaluated meshes.
  std::optional<uint32_t> first_segments() const noexcept;
  std::optional<uint32_t> second_segments() const noexcept;
  // Creator count for a circle or a cylinder with matching end levels.
  std::optional<uint32_t> primitive_count() const noexcept;
  bool zero_frame() const noexcept;
};
std::optional<CircularGeometry> circular_geometry(const Geometry &) noexcept;

// A saved element in a triangle strip, line strip or point set. Ordinals
// include repeated positions. Triangle slots already account for strip parity.
struct PrimitiveElement {
  Id ordinal = none, strip = none, offset = none;
  std::array<Id, 3> slots{none, none, none};
  uint8_t size = 0;
  bool repeated_slot = false, repeated_position_index = false;
};

// Optional, caller-supplied view criteria in local geometry coordinates.
// A zero scale selects the stored levels. No current camera is inferred.
struct CircularViewCriteria {
  std::array<double, 3> eye{}, direction{};
  double scale = 0;
};

struct CircularRing {
  std::array<float, 3> origin{};
  Id first_slot = 0, segments = 0;
};
struct CircularVertex {
  std::array<float, 3> position, normal;
};

// Self-contained representation of a disk or an uncapped cylinder.
// Slot identities are local to this representation. Seams share slot zero
// of each ring. A disk has one additional slot (0) at its center.
class CircularRepresentation {
  std::array<CircularRing, 7> rings_{};
  std::array<float, 3> x_, y_, normal_;
  float radius_;
  Id ring_count_ = 0, count_ = 0;
  bool reversed_ = false, degenerate_ = false;
  CircularRepresentation() = default;
  friend std::optional<CircularRepresentation>
  circular_representation(const CircularGeometry &,
                          const CircularViewCriteria &) noexcept;

public:
  Id size() const noexcept { return count_; }
  Id vertex_count() const noexcept {
    auto &r = rings_[ring_count_ - 1];
    return r.first_slot + r.segments;
  }
  // From finer to coarser, in saved order for equal end levels.
  std::span<const CircularRing> rings() const noexcept {
    return {rings_.data(), ring_count_};
  }
  // Zero radius, zero section cross product or coincident end origins.
  // Distinct slots are retained even when their positions coincide.
  bool degenerate() const noexcept { return degenerate_; }
  bool reversed() const noexcept { return reversed_; }
  CircularVertex vertex(Id slot) const;
  std::array<float, 3> position(Id slot) const { return vertex(slot).position; }

  // strip identifies the band and offset the triangle within that band.
  // Return false from the callback to stop early.
  template <class F> bool visit_while(F &&emit) const {
    PrimitiveElement e;
    e.size = 3;
    e.ordinal = 0;
    auto triangle = [&](Id a, Id b, Id c) {
      if (reversed_)
        std::swap(b, c);
      e.slots = {a, b, c};
      if (!emit(std::as_const(e)))
        return false;
      ++e.ordinal;
      ++e.offset;
      return true;
    };
    auto slot = [](const CircularRing &r, Id i) {
      return r.first_slot + (i == r.segments ? 0 : i);
    };
    if (ring_count_ == 1) {
      e.strip = e.offset = 0;
      const auto &r = rings_[0];
      for (Id i = 0; i < r.segments; ++i)
        if (!triangle(0, slot(r, i), slot(r, i + 1)))
          return false;
      return true;
    }
    for (Id band = 0; band + 1 < ring_count_; ++band) {
      e.strip = band;
      e.offset = 0;
      auto &fine = rings_[band];
      auto &coarse = rings_[band + 1];
      const Id ratio = fine.segments / coarse.segments;
      Id i = 0;
      for (Id j = 0; j < coarse.segments; ++j) {
        const Id base = slot(coarse, j);
        for (Id k = 0; k < ratio; ++k, ++i)
          if (!triangle(slot(fine, i), slot(fine, i + 1), base))
            return false;
        if (!triangle(base, slot(fine, i), slot(coarse, j + 1)))
          return false;
      }
    }
    return true;
  }
  template <class F> void visit(F &&emit) const {
    visit_while([&](const PrimitiveElement &e) {
      emit(e);
      return true;
    });
  }
};
// Nonfinite inputs and unsupported signed levels have no representation.
// The raw CircularGeometry is unchanged, including its creation count.
std::optional<CircularRepresentation>
circular_representation(const CircularGeometry &,
                        const CircularViewCriteria & = {}) noexcept;

// Checked, borrowed view. Construct once per shared primitive. Keep all
// source arrays alive and unchanged while using this view.
class PrimitiveView {
  uint32_t type_ = 0;
  Id count_ = 0;
  StripEncoding encoding_;
  std::span<const float> xyz_;
  std::span<const Id> positions_, lengths_, indices_;
  const AttributeArray *uv_ = nullptr, *normal_ = nullptr, *color_ = nullptr;
  void validate(bool implicit, bool shared);
  void attach(const AttributeArray &);

public:
  explicit PrimitiveView(const Geometry &);
  PrimitiveView(Geometry &&) = delete;
  explicit PrimitiveView(const GeometryObjectView &);
  uint32_t type() const noexcept { return type_; }
  Id size() const noexcept { return count_; }
  std::span<const float> coordinates() const noexcept { return xyz_; }
  std::span<const Id> coordinate_indices() const noexcept { return positions_; }
  std::span<const Id> strip_lengths() const noexcept { return lengths_; }
  StripEncoding strip_encoding() const noexcept { return encoding_; }
  // Implicit sources may have a compatibility vector or an empty span.
  // Shared suffixes are excluded. Use strip_encoding() for wire presence.
  std::span<const Id> strip_indices() const noexcept { return indices_; }
  const AttributeArray *uv() const noexcept { return uv_; }
  const AttributeArray *normal() const noexcept { return normal_; }
  const AttributeArray *color() const noexcept { return color_; }
  std::optional<VertexColorBinding> color_binding() const noexcept {
    return color_ ? color_->color_binding() : std::nullopt;
  }
  std::array<float, 3> position(Id slot) const;

  // No allocation. A callback receives each element by value or const
  // reference. Use attribute_value(*uv(), slot) etc. with the same slot as
  // position().
  template <class F> void visit(F &&emit) const {
    visit_while([&](const PrimitiveElement &e) {
      emit(e);
      return true;
    });
  }
  // Stop immediately when emit returns false. Returns true on exhaustion.
  template <class F> bool visit_while(F &&emit) const {
    PrimitiveElement e;
    if (type_ == 96) {
      e.size = 1;
      for (Id i = 0; i < count_; ++i) {
        e.ordinal = e.offset = e.slots[0] = i;
        if (!emit(std::as_const(e)))
          return false;
      }
      return true;
    }
    const bool triangles = type_ == 94;
    e.size = triangles ? 3 : 2;
    Id base = 0, ordinal = 0;
    const auto slot = [&](Id i) { return indices_.empty() ? i : indices_[i]; };
    for (Id strip = 0; strip < lengths_.size(); ++strip) {
      const Id length = lengths_[strip];
      e.strip = strip;
      for (Id end = e.size - 1; end < length; ++end) {
        e.ordinal = ordinal++;
        e.offset = end + 1 - e.size;
        Id a = slot(base + e.offset), b = slot(base + e.offset + 1);
        if (triangles && (e.offset & 1))
          std::swap(a, b);
        e.slots[0] = a;
        e.slots[1] = b;
        e.repeated_slot = a == b;
        e.repeated_position_index = positions_[a] == positions_[b];
        if (triangles) {
          Id c = slot(base + end);
          e.slots[2] = c;
          e.repeated_slot |= a == c || b == c;
          e.repeated_position_index |=
              positions_[a] == positions_[c] || positions_[b] == positions_[c];
        }
        if (!emit(std::as_const(e)))
          return false;
      }
      base += length;
    }
    return true;
  }
};

// One occurrence, not a deduplication key. Source/model/geometry identify
// shared data. The loaded appearance may belong to another source.
struct FragmentView {
  Id node = none, instance = none, source = none, model = none;
  Id path = none, geometry_reference = none, geometry = none;
  Reference path_object;
  const Instance *fragment = nullptr;
  const GeometryReference *reference = nullptr;
  const Geometry *data = nullptr;
  ProjectAppearance selected;
  const Appearance *appearance = nullptr;
  const Material *material = nullptr;
  const Asset *asset = nullptr;
  std::span<const TextureFile> textures;
  std::span<const AssetTextureUse> texture_uses;
};
// Borrows a loaded, unchanged project. No array expansion or transformation.
// Raw path IDs are retained even when the hierarchy was not stored or
// loaded. path_object is empty for an absent path, tree or root alias.
// An out-of-range ID in a loaded hierarchy throws.
FragmentView fragment_view(const Project &, Id node, Id instance);
FragmentView fragment_view(Project &&, Id, Id) = delete;
// Replay type 60 from geometry-local XYZ slots. The owner is none.
// Values and indices use the same layout as GeometryCoordinateObject.
// Quantized results also carry the exact packed palette and bounds.
GeometryCoordinateObject
replay_coordinate_encoding(std::span<const std::array<float, 3>> slots,
                           const GeometryCompression &, const Options & = {});
// Type 100 signed XYZ and type 58 RGBA, in geometry slot order. Supply
// original integer values, before compression. The color mode is the saved
// binding word. Results retain palette bytes, indices and axis shortcuts.
AttributeArray
replay_normal_encoding(std::span<const std::array<int16_t, 3>> slots,
                       const GeometryCompression &, const Options & = {});
AttributeArray
replay_color_encoding(std::span<const std::array<uint8_t, 4>> slots,
                      uint32_t mode, const GeometryCompression &,
                      const Options & = {});
// Reconstruct one type-61 attribute from finite, geometry-local UV slots.
// The compression settings select direct floats, a float palette or a
// packed palette. For another pass, decode each slot with attribute_value().
AttributeArray replay_uv_encoding(std::span<const std::array<float, 2>> slots,
                                  const GeometryCompression &,
                                  const Options & = {});

} // namespace nwd
