#pragma once
#include "nwd/reader.hpp"

namespace nwd {
// IDs are local to one FbxData. All views borrow storage from that source.
// Element IDs index elements, all other IDs index their named tables.
struct FbxProperty {
  enum class Type {
    unknown,
    boolean,
    integer,
    number,
    vector,
    color,
    rgba,
    string,
    date_time,
    translation,
    rotation,
    scaling,
    distance,
    compound,
    blob,
    reference
  };
  std::string_view name, text;
  Type type{};
  int64_t integer{};
  std::array<double, 4> numbers{};
  std::span<const uint8_t> bytes;
  bool user_defined{}, animated{}, synthetic{}, has_value{};
};
struct FbxElement {
  enum class Kind {
    other,
    node,
    mesh,
    light,
    camera,
    bone,
    material,
    texture,
    video,
    animation_stack,
    animation_layer,
    animation_value,
    animation_curve
  };
  Kind kind{};
  Id index = none; // type-local ID (e.g. meshes[index] for Kind::mesh)
  std::optional<int64_t> saved_id; // numeric object ID when present
  std::string_view name, record;
  std::vector<FbxProperty> properties; // local, excluding template defaults
};
struct FbxConnection {
  Id source, destination; // element IDs
  std::string_view source_property, destination_property;
};
struct FbxNode {
  Id element, parent, mesh;
  std::vector<Id> children, materials,
      attributes; // node, material, element IDs
  // Column-major in FBX units and axes. Geometry offsets do not affect
  // children.
  std::array<double, 16> to_parent, to_world, geometry_to_node,
      geometry_to_world;
  bool visible;
};
template <size_t N> struct FbxLayer {
  std::string_view name;
  Id set = none;
  std::vector<std::array<double, N>> values;
  std::span<const Id> indices; // polygon corner -> values
};
struct FbxFace {
  Id first, count, material_slot;
}; // slot in FbxNode::materials
struct FbxMesh {
  Id element;
  std::vector<std::array<double, 3>> positions;
  std::span<const Id> corners; // position indices, grouped by face
  std::vector<FbxFace> faces;
  FbxLayer<3> normals;
  std::vector<FbxLayer<2>> uvs;
  std::vector<FbxLayer<3>> tangents, bitangents;
  std::vector<FbxLayer<4>> colors;
  std::vector<Id> instances; // node IDs
};
struct FbxTextureLink {
  Id texture;
  std::string_view property, shader_property;
};
struct FbxMaterial {
  Id element;
  std::string_view shading_model;
  std::optional<std::array<double, 3>> diffuse;
  std::optional<double> diffuse_factor, transparency_factor;
  std::vector<FbxTextureLink> textures;
};
struct FbxVideo {
  enum class Status { missing, embedded, shared, ambiguous };
  Id element;
  std::string_view relative_path, absolute_path;
  Status status = Status::missing;
  Id content_owner = none; // video index, self for a local payload
  std::span<const uint8_t> content;
};
struct FbxTexture {
  Id element, video; // index in videos, none for an unlinked texture
  std::string_view relative_path, absolute_path, uv_set;
  std::span<const uint8_t> content;
  std::array<double, 16> uv_to_texture;
};
struct FbxAnimation {
  Id element;
  double start, end; // seconds
  std::vector<Id> layers;
};
struct FbxTrack {
  Id element, value_element;
  std::string_view property;
  std::array<double, 3> defaults;
  std::array<Id, 3> curves; // none for an unanimated component
};
struct FbxAnimationLayer {
  Id element;
  double weight;
  bool additive, blended;
  std::vector<FbxTrack> tracks;
};
struct FbxKey {
  enum class Interpolation { constant_previous, constant_next, linear, cubic };
  double time, value;
  Interpolation interpolation;
  std::array<float, 2> left, right; // tangent dx, dy
};
struct FbxCurve {
  Id element;
  std::vector<FbxKey> keys;
};
struct FbxWarning {
  Id element;
  size_t count;
  std::string_view description;
};
class FbxData {
  std::shared_ptr<const void> storage_;

public:
  explicit FbxData(const std::filesystem::path &, const Options & = {});
  uint32_t version;
  bool ascii;
  double meters_per_unit, frames_per_second;
  // Right, up, front (opposite forward), encoded as +/-1,2,3 for X,Y,Z.
  std::array<int, 3> axes;
  Id root;
  std::vector<FbxElement> elements;
  std::vector<FbxConnection> connections;
  std::vector<FbxNode> nodes; // includes the implicit root
  std::vector<FbxMesh> meshes;
  std::vector<FbxMaterial> materials;
  std::vector<FbxVideo> videos;
  std::vector<FbxTexture> textures;
  std::vector<FbxAnimation> animations;
  std::vector<FbxAnimationLayer> layers;
  std::vector<FbxCurve> curves;
  std::vector<FbxWarning> warnings;
};
} // namespace nwd
