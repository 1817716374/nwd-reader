#pragma once
#include "reader.hpp"

namespace nwd {
// Source records for NWF references to 3D Studio meshes. Names retain
// the original single-byte spelling. IDs index the source's first Model.
struct StudioMap {
  uint16_t channel = 0, flags = 0;
  std::string file;
  float amount = 1, rotation = 0;
  std::array<float, 2> scale{1, 1}, offset{};
};
struct StudioMaterial {
  std::string name;
  Id appearance = none;
  uint16_t shading = 0;
  float strength = 0, self_illumination = 0;
  bool two_sided = false;
  std::vector<StudioMap> maps;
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
};
struct StudioCamera {
  std::string name;
  std::array<float, 3> position{}, target{};
  float bank = 0, lens = 0;
  std::optional<std::array<float, 2>> ranges;
};
struct StudioCameraTrack {
  std::string name;
  Id id = none, parent = none;
  bool target = false;
  std::vector<StudioKey> position, fov, roll;
  std::array<uint16_t, 2> flags{};
  std::optional<StudioTrackHeader> position_header, fov_header, roll_header;
};
struct StudioKeyframeHeader {
  uint16_t revision = 0;
  std::string file;
  uint32_t frames = 0;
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
};
} // namespace nwd
