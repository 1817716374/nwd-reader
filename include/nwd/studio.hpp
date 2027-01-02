#pragma once
#include "reader.hpp"

namespace nwd {
// Source records for NWF references to 3D Studio meshes. Names retain
// the original single-byte spelling. IDs index the source's first Model.
// Material records retain both original color encodings. The scene
// projection prefers linear colors if available.
struct StudioColor {
  struct Sample {
    uint16_t encoding = 0;
    std::array<float, 3> rgb{}; // byte colors normalized to [0,1]
  };
  std::optional<Sample> display, linear;
};
struct StudioPercent {
  uint16_t encoding = 0; // 0030 signed integer percent or 0031 float ratio
  float ratio = 0;
};
struct StudioReflection {
  uint8_t shade = 0, antialias = 0;
  uint16_t flags = 0;
  uint32_t size = 0, interval = 0;
};
struct StudioMaterialExtra {
  uint16_t parent = 0, tag = 0;
  Id map = none; // index in StudioMaterial::maps, when nested in a map
  std::vector<uint8_t> bytes; // uninterpreted payload, excluding chunk header
};
struct StudioMap {
  uint16_t channel = 0, flags = 0;
  std::string file;
  float amount = 1, rotation = 0;
  std::array<float, 2> scale{1, 1}, offset{};
  enum class Role {
    texture,
    texture2,
    opacity,
    bump,
    specular,
    shininess,
    self_illumination,
    reflection
  };
  Role role = Role::texture;
  bool mask = false;
  Id paired_map =
      none; // unique map and mask for this role, in either direction
  Id asset_file = none; // index in the projected appearance's Asset::files
  std::optional<StudioPercent> amount_record;
  std::optional<int16_t> bump_percent; // raw A252, separate from amount
  std::optional<float> blur;
  // A360/A362 tint colors and A364/A366/A368 RGB replacements.
  std::optional<std::array<uint8_t, 3>> tint1, tint2, red, green, blue;
  enum Flag : uint16_t {
    decal = 1,
    mirror = 2,
    negate = 8,
    no_tile = 16,
    summed_area = 32,
    alpha_source = 64,
    tint = 128,
    ignore_alpha = 256,
    rgb_tint = 512
  };
  bool has(Flag flag) const { return (flags & flag) != 0; }
};
struct StudioMaterial {
  std::string name;
  Id appearance = none;
  uint16_t shading = 0;
  float strength = 0, self_illumination = 0;
  bool two_sided = false;
  std::vector<StudioMap> maps;
  StudioColor ambient, diffuse, specular;
  std::optional<StudioPercent> shininess, shininess_strength, transparency,
      transparency_falloff, reflection_blur, illumination;
  std::optional<float> wire_size;
  std::optional<StudioReflection> automatic_reflection;
  bool self_illuminated = false, decal = false, additive = false, wire = false,
       face_map = false;
  bool flag_a08a = false, soften = false, wire_absolute = false,
       use_falloff = false, use_reflection_blur = false;
  std::vector<StudioMaterialExtra> extra;
};
struct StudioPart {
  std::string material_name;
  Id material = none, geometry = none;
  // Original group, including redundant assignments. geometry contains
  // only faces not already claimed by a preceding identical assignment.
  std::vector<uint16_t> faces;
  // Geometry strip and palette slots back to source face and vertex IDs.
  std::vector<uint16_t> strip_faces, palette_vertices;
};
struct StudioMesh {
  std::string name;
  std::array<double, 16> frame{};
  std::vector<uint16_t> face_flags;
  std::vector<uint32_t> smoothing;
  std::vector<StudioPart> parts;
  // Complete source arrays, in file order, before inverse frame or
  // material splitting. Empty optional streams are absent from the mesh.
  std::vector<std::array<float, 3>> vertices;
  std::vector<std::array<uint16_t, 3>> faces;
  std::vector<std::array<float, 2>> uv;
  std::vector<uint16_t> vertex_flags;
  bool uncounted_vertex_flags = false; // exact 4111 payload without count
};
// Area-weighted normals in the same local frame as the projected geometry.
// One triple per source face in corner order. A zero vector denotes a
// degenerate face or cancelling normals. Computed on demand, per mesh.
using StudioCornerNormals = std::array<std::array<float, 3>, 3>;
std::vector<StudioCornerNormals> studio_corner_normals(const StudioMesh &);
struct StudioTrackHeader {
  uint16_t flags = 0;
  std::array<uint32_t, 2>
      words{}; // preserved without interpreting reserved fields
};
struct StudioKey {
  uint32_t frame = 0;
  uint16_t flags = 0;
  std::array<float, 5> spline{};
  std::array<float, 4> value{}; // xyz or rotation angle followed by axis
};
struct StudioExtra {
  uint16_t parent = 0, tag = 0;
  std::vector<uint8_t> bytes;
};
struct StudioMorphKey {
  StudioKey key; // frame, spline flags and values
  std::string name;
  Id mesh = none; // only a matching vertex count resolves the target
};
struct StudioLight {
  struct Shadow {
    float bias = 0, filter = 0;
    int16_t size = 0;
  };
  struct Spot {
    std::array<float, 3> target{};
    float hotspot = 0, falloff = 0;
    std::optional<float> roll, aspect, ray_bias;
    std::optional<std::string> projector;
    std::optional<Shadow> shadow;
    bool shadowed = false, ray_shadows = false, show_cone = false,
         rectangular = false, overshoot = false;
  };
  struct Exclusion {
    std::string name;
    Id mesh = none;
  };
  std::string name;
  std::array<float, 3> position{};
  StudioColor color;
  std::optional<float> inner_range, outer_range, multiplier;
  bool off = false, attenuate = false;
  std::optional<Spot> spot;
  std::vector<Exclusion> exclusions;
  std::vector<StudioExtra> extra;
};
struct StudioLightTrack {
  enum class Kind { ambient, point, target, spot };
  Kind kind = Kind::ambient;
  std::string name;
  Id id = none, parent = none;
  std::array<uint16_t, 2> flags{};
  std::vector<StudioKey> position, color, hotspot, falloff, roll;
  std::optional<StudioTrackHeader> position_header, color_header,
      hotspot_header, falloff_header, roll_header;
  Id light = none; // index in light_records for a unique compatible source
};
// File order across all keyframe node types. Parent and record are
// vector indices. The typed records retain the original B030/B010 IDs.
struct StudioKeyframeNode {
  uint16_t tag = 0; // B002 nodes, B003/B004 camera_tracks, others light_tracks
  Id record = none, parent = none;
  Id path = none; // projected model path if this node owns a geometry branch
  std::vector<StudioExtra> extra;
};
struct StudioNode {
  Id id = none, parent = none; // saved IDs, not vector offsets
  Id mesh = none, path = none;
  std::string name, instance;
  std::array<float, 3> pivot{};
  std::vector<StudioKey> position, rotation, scale;
  std::array<uint16_t, 2> flags{};
  std::optional<std::array<float, 6>> bounds; // B014, min then max
  std::optional<StudioTrackHeader> position_header, rotation_header,
      scale_header;
  std::optional<float> morph_smoothing;
  std::vector<StudioMorphKey> morph;
  std::vector<StudioKey> hide; // toggles, no numeric value
  std::optional<StudioTrackHeader> morph_header, hide_header;
  // Static projection uses the stored mesh frame when the source has
  // no object tracks or an ancestor outside the object hierarchy.
  bool uses_mesh_frame = false;
};
struct StudioCamera {
  std::string name;
  std::array<float, 3> position{}, target{};
  float bank = 0, lens = 0;
  std::optional<std::array<float, 2>> ranges;
  bool show_cone = false;
  std::vector<StudioExtra> extra;
};
struct StudioCameraTrack {
  std::string name;
  Id id = none, parent = none;
  bool target = false;
  std::vector<StudioKey> position, fov, roll;
  std::array<uint16_t, 2> flags{};
  std::optional<StudioTrackHeader> position_header, fov_header, roll_header;
  Id camera = none; // index in cameras for a unique name
};
struct StudioKeyframeHeader {
  uint16_t revision = 0;
  std::string file;
  uint32_t frames = 0;
};
struct StudioShape {
  Id path = none,
     instance = none;          // first Model, instance absent on empty groups
  Id node = none, part = none; // nodes index and part within that node's mesh
};
struct StudioData {
  float master_scale = 1;
  uint32_t current_frame = 0;
  std::vector<StudioMesh> meshes;
  std::vector<StudioMaterial> materials;
  std::vector<StudioNode> nodes;
  // Scene projection uses the first keys. Other keys stay available above.
  bool multiple_keys = false;
  std::vector<StudioCamera> cameras;
  std::vector<StudioCameraTrack> camera_tracks;
  uint32_t lights = 0;
  std::optional<uint32_t> file_version, mesh_version;
  std::optional<StudioKeyframeHeader> keyframe_header;
  std::optional<std::array<int32_t, 2>> segment;
  bool has_current_frame = false;
  std::vector<StudioShape> shapes; // sorted by model path, includes empty slots
  std::vector<StudioLight> light_records; // lights remains the count
  std::vector<StudioLightTrack> light_tracks;
  std::optional<StudioColor> ambient;
  std::vector<StudioExtra> ambient_extra;
  std::vector<StudioKeyframeNode> keyframe_nodes;
  bool implicit_node_ids = false; // no saved IDs, parents use file order
  const StudioShape *shape_at(Id path) const noexcept;
};
} // namespace nwd
