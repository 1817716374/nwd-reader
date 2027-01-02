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
// Original FBX layer records. A Layer number and a type-specific index
// belong to separate namespaces. Missing or out-of-range IDs use none.
struct FbxLayerElement {
  Id typed_index = none;
  std::string_view type, name, mapping, reference;
};
struct FbxLayerBinding {
  Id layer = none, typed_index = none;
  std::string_view type;
};
enum class FbxUvSource { layer, xy, yz, xz };
// Static local control-point bounds, shared by all partitions of a mesh.
struct FbxProjectionBounds {
  std::array<double, 3> low{}, high{};
  std::optional<std::array<double, 2>>
  project(FbxUvSource, const std::array<double, 3> &point) const noexcept;
};
std::optional<FbxProjectionBounds>
    fbx_projection_bounds(std::span<const std::array<double, 3>>) noexcept;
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
  std::vector<FbxLayerElement> layer_elements;
  std::vector<FbxLayerBinding> layer_bindings;
  bool has_deformers = false;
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
  Id diffuse_texture = none; // decoded FBX diffuse color channel
  bool diffuse_texture_enabled = false;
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
  enum class Kind { file, layered, procedural, shader };
  struct Layer {
    Id texture;
    uint32_t blend_mode;
    double alpha;
  };
  enum class Image {
    none,
    embedded,
    shared,
    disabled,
    external,
    missing,
    ambiguous,
    read_error
  };
  Kind kind = Kind::file;
  bool clamp_u = false, clamp_v = false;
  std::vector<Layer> layers;     // bottom to top
  std::vector<Id> file_textures; // file leaves, self for a file
  Image image = Image::none;
  std::filesystem::path resolved_path;
  std::shared_ptr<const std::vector<uint8_t>> external;
  // Effective FBX properties including any template defaults.
  std::optional<int64_t> current_mapping_type;
  std::optional<bool> uv_swap;
  // Raw encoded data. content remains the original embedded view.
  std::span<const uint8_t> image_bytes() const noexcept {
    if (external)
      return *external;
    return content;
  }
};
// Independent lookups. 'named' requires one exact, nonempty UVSet match.
// 'declared' is the unambiguous supported UV set of the lowest numbered
// layer with a UV declaration. Both IDs index mesh.uvs.
struct FbxUvBinding {
  FbxUvSource source = FbxUvSource::layer;
  Id layer_number = none, declared = none, named = none;
  size_t name_matches = 0;
  bool ambiguous = false; // duplicate declarations, definitions or typed IDs
};
FbxUvBinding fbx_uv_binding(const FbxMesh &, const FbxTexture &) noexcept;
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
  double centimeters_per_unit; // original UnitScaleFactor, default 1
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

// Loader units are selected using the original UnitScaleFactor in cm.
// A nonstandard scale falls back to centimetres in the NWF FBX loader.
struct FbxLoaderUnits {
  uint32_t linear_units;
  double meters_per_unit;
  bool fallback;
};
FbxLoaderUnits fbx_loader_units(double centimeters_per_unit);

// FBX geometry-local to project metres, using the static node transform.
// For a direct FBX project the native scale applies. An NWF occurrence
// uses loader units, reference placement and all enclosing placements.
std::array<double, 16> project_fbx_world_matrix(const Project &, Id occurrence,
                                                Id fbx_node);

// Explicit comparison with a converted subtree, never a path-ID assignment.
// Results follow FBX node order. "path" is a structural candidate only.
// Face matches require one unique, cyclic, orientation-preserving triangle
// in each direction, after the caller's transform into Model units.
struct FbxConvertedFace {
  enum class Status { unmatched, matched, ambiguous, collapsed, non_triangle };
  Status status = Status::unmatched;
  Id instance = none,
     triangle = none;       // Model instance and PrimitiveElement ordinal
  uint8_t first_corner = 0; // converted corner corresponding to FBX corner zero
  double max_error = 0; // max component difference in Model units, matched only
};
struct FbxConvertedNode {
  Id path = none;
  std::vector<FbxConvertedFace>
      faces; // indexed by source mesh face at this occurrence
  size_t triangles = 0, matched = 0;
  bool children_aligned = false; // same ordered child names and count
  bool unsupported = false;      // includes any non-triangle fragment
};
std::vector<FbxConvertedNode>
match_fbx_partition(const FbxData &, const Model &, const ModelIndex &,
                    Id partition_path,
                    const std::array<double, 16> &fbx_world_to_model,
                    double tolerance, const Options & = {});

// A direct NWF reference compared with a separately loaded merged scene.
// The node table is also the input to compare_fbx_uvs. "complete" covers
// converted triangle occurrences only, not deformation, materials or UVs.
struct FbxConversion {
  enum class Status {
    unavailable,
    missing_file,
    ambiguous_file,
    partial,
    verified
  };
  Status status = Status::unavailable;
  Id node = none, model = none, file_path = none;
  std::array<double, 16> to_model{}; // FBX world to merged model units
  std::vector<FbxConvertedNode> nodes;
  struct Group {
    Id fbx_node = none, path = none; // source occurrence, merged path
    std::vector<Id> instances;       // direct fragments, in ModelIndex order
  };
  std::vector<Group> groups; // nonempty, verified conversion only
  // Rows for this occurrence's global NWF PathMap, sorted by link.
  // A resolved path is local to the merged model. Missing keys and
  // failed evidence never fall back to a different sibling or source.
  struct Link {
    enum class Status {
      unresolved_parent,
      unsupported,
      mismatch,
      ambiguous,
      resolved
    };
    Id link = none, path = none, fbx_node = none;
    Status status = Status::unresolved_parent;
  };
  std::vector<Link> links;
  const Link *find_link(Id link) const noexcept;
  uint64_t triangles = 0, matched = 0, collapsed = 0;
  bool complete() const noexcept { return status == Status::verified; }
  // Retain both inputs unchanged while using the conversion for queries.
  bool refers_to(const Project &, const Scene &) const noexcept;

private:
  const ProjectNode *occurrence_ = nullptr;
  const FbxData *source_ = nullptr;
  const Model *merged_ = nullptr;
  friend FbxConversion fbx_conversion(const Project &, Id, const Scene &, Id,
                                      double, const Options &);
};
// Uses the direct owner's coordinate frame and the merged model's units.
// Tolerance is in metres. A changed placement must pass the same oriented
// face comparison. For other frames use match_fbx_partition explicitly.
FbxConversion fbx_conversion(const Project &, Id node, const Scene &merged,
                             Id model, double tolerance_meters = 1e-6,
                             const Options & = {});

// One conversion per direct occurrence. Keep both inputs unchanged.
struct AnimatorFbx {
  const Scene *merged = nullptr;
  const FbxConversion *conversion = nullptr;
};

// Compare complete converted triangle occurrences with native UV layers.
// Passes count simulated encode/decode cycles, never a file save history.
struct FbxUvCandidate {
  enum class Mapping { direct, flip_v, swap_flip_u }; // (u,v), (u,1-v), (v,1-u)
  Id layer;                                           // mesh.uvs index
  Mapping mapping;
  uint32_t passes;
  FbxUvSource source = FbxUvSource::layer; // layer ID is none for a projection
};
struct FbxUvComparison {
  enum class Status {
    no_target,
    no_source,
    incomplete,
    unmatched,
    matched,
    ambiguous
  };
  Id node, instance;
  Status status = Status::incomplete;
  std::vector<FbxUvCandidate> candidates;
  // Applies to matched faces only, even with incomplete UV coverage.
  Id material_slot = none, material = none, diffuse_texture = none;
  bool mixed_slots = false;
  FbxUvBinding diffuse_uv;
  // Orientation if this texture drives conversion. Independent of matches.
  std::optional<FbxUvCandidate::Mapping> diffuse_mapping;
};
enum class FbxUvSearch { layers_only, declared_planes, all_static_planes };
// Pass the unmodified results of match_fbx_partition for this source and model.
// One entry per instance with at least one matched face. Use the model's
// compression record or supply explicit settings for a candidate conversion.
std::vector<FbxUvComparison>
compare_fbx_uvs(const FbxData &, const Model &,
                std::span<const FbxConvertedNode>, const GeometryCompression &,
                uint32_t max_passes, const Options & = {},
                FbxUvSearch = FbxUvSearch::declared_planes);

// Encoded image evidence for every material texture link and file leaf.
// 'targets' indexes Project::textures, including separate embedded and
// alias slots. Equal bytes alone cannot identify a shader parameter.
struct FbxImageComparison {
  enum class Status {
    no_file,
    no_source_bytes,
    no_target_bytes,
    different,
    identical
  };
  Id instance, material, link, texture; // link indexes material.textures
  ProjectAppearance selected;
  Id asset = none;
  Status status = Status::no_file;
  std::vector<Id> targets;
  // Project::texture_uses whose URI candidates or requests include a hit.
  // Inspect thumbnail, reachability and enabled_path on each use.
  std::vector<Id> uses;
};
// Use the original compare_fbx_uvs rows and the corresponding converted
// model occurrence. Only loaded bytes are compared. No files are opened.
std::vector<FbxImageComparison>
compare_fbx_images(const FbxData &, const Project &converted, Id model_node,
                   std::span<const FbxUvComparison>, const Options & = {});
} // namespace nwd
