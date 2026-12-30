#pragma once
#include <nwd/reader.hpp>
#include <cstddef>

namespace nwd {
// Stored components, with no clamping or color-space conversion.
struct AssetRgba {
  double r, g, b, a;
};
// monostate denotes an unprojected element. The original parameter array
// or single value is still available in AssetParameter::values_json.
using AssetValue = std::variant<std::monostate, std::nullptr_t, bool, int64_t,
                                uint64_t, double, std::string, AssetRgba>;
struct AssetValueRange {
  enum class Form { absent, single, array };
  Id first = 0, count = 0;
  Form form = Form::absent;
};
struct AssetValueNode {
  Id first = 0, count = 0; // parameters for the corresponding graph node
};
struct AssetValues {
  AssetGraph graph;
  std::vector<AssetValueNode> nodes; // parallel to graph.description.nodes
  std::vector<AssetValueRange> parameters;
  std::vector<AssetValue> values;
  const AssetValueRange &range(Id owner, Id parameter) const;
  std::span<const AssetValue> elements(Id owner, Id parameter) const;
  // Exact category and name within one node. Returns none if not found.
  Id find(Id owner, std::string_view category, std::string_view name) const;
  // Convert a finite numeric scalar with an explicit supported length unit.
  std::optional<double> meters(Id owner, Id parameter, Id ordinal = 0) const;
};
// Parse version 2 material JSON once, including the complete AssetGraph.
// The record budget also counts individual value elements.
AssetValues asset_values(const Asset &, uint64_t max_records = 4000000);

struct AssetIdentifier {
  enum class Status { absent, empty, non_string, multiple, text, zero, guid };
  Status status = Status::absent;
  Id parameter = none; // none for InstanceIdentifier or an absent parameter
  // Windows GUID byte order, available only for a nonzero GUID.
  std::optional<std::array<uint8_t, 16>> guid;
};
struct AssetIdentifiers {
  AssetIdentifier instance, version, exchange, library;
};
// Independent fields. No assumption of equality or global uniqueness.
AssetIdentifiers asset_identifiers(const AssetValues &, Id owner);

struct AssetTextureMapping {
  // Each entry uses its own saved unit. Unrecognized units remain unset.
  std::array<std::optional<double>, 3> offset_meters;
  std::array<std::optional<double>, 2> scale_meters;
  std::optional<double> u_offset, v_offset, u_scale, v_scale, uv_scale, w_angle;
  std::optional<bool> u_repeat, v_repeat, offset_lock, scale_lock, linked;
  std::optional<int64_t> channel, advanced_id, advanced_uvw_source;
  // Three-component procedural fields in stored order, without conversion.
  std::optional<std::array<double, 3>> angle, offset, tiling;
  std::optional<bool> invert;
  std::optional<int64_t> filtering, bump_type;
  std::optional<double> blur, blur_offset, rgb_amount, bump_depth_meters,
      normal_scale;
};
// No renderer defaults. Empty optionals retain the distinction from zero.
// Returns nullopt for a node with no recognized mapping or bitmap fields.
std::optional<AssetTextureMapping> texture_mapping(const AssetValues &,
                                                   Id owner);
} // namespace nwd
