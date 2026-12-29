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
};
} // namespace nwd
