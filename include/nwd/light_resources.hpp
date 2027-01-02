#pragma once
#include <nwd/reader.hpp>

namespace nwd {
struct LightResourceFile {
  Id slot = none; // saved 185 file ordinal or none for direct and Protein URIs
  Id embedded = none; // graph.embedded_files index
  std::string alias, requested_path, status, diagnostic;
  std::shared_ptr<const ProjectFileReference> reference;
  std::shared_ptr<const std::vector<uint8_t>> bytes;
};
struct LightResourceUse {
  enum class Role { other, profile, projection, shadow_color };
  Role role = Role::other;
  std::string property, value;
  // JSON node/parameter or Protein object/property. The ordinal is local
  // to the property's array. Multiple candidates remain unresolved.
  Id owner = none, parameter = none, ordinal = none;
  bool reachable = false, enabled_path = false;
  Id first = 0, count = 0; // range in LightResourceAsset::targets
};
struct LightResourceAsset {
  struct User {
    Id item = none;  // SavedItems index or none for model lights
    Id light = none; // object in the same graph as the asset
  };
  Id block = none; // ProductData block or none for a model graph
  Reference asset; // graph 0 in the block, or model-local graph
  bool protein = false;
  std::vector<User> users;
  std::vector<LightResourceFile> files;
  std::vector<LightResourceUse> uses;
  std::vector<Id> targets; // indices in files, shared across identical aliases
  std::string diagnostic;  // malformed or unsupported asset
};
struct LightResources {
  struct Scope {
    Id source = none, model = none;
    std::vector<Id> nodes; // occurrences share these assets
    std::vector<LightResourceAsset> assets;
  };
  std::vector<Scope> scopes; // scopes containing light assets only
};
} // namespace nwd
