#pragma once
#include <nwd/presenter.hpp>

namespace nwd {
// Material parameter values retain the wire tag. The normalized value is
// empty on an unhandled type or null. raw points to the archive field, if any.
struct PresenterMaterialArgument {
  Id slot = none,
     object = none; // Arg occurrence/definition or inline ordinal/none
  std::optional<std::string_view> name;
  uint32_t type = 0;
  InlineShaderValue value;
  const LightWorksField *raw = nullptr;
  Id resource = none;        // Project::presenter_resources
  Id inline_resource = none; // Project::inline_presenter_resources
  bool null_string = false, incomplete = false, conflicting = false;
};

struct PresenterMaterialInput {
  enum class Kind {
    absent,
    skipped,
    direct,
    nested,
    legacy,
    attribute,
    incomplete,
    conflicting
  };
  Kind kind = Kind::absent;
  Id slot = none, entity = none, shader = none; // archive IDs
  Id inline_slot = none; // Navisworks order for legacy or attribute shaders
  std::optional<std::string_view> type_name;
  std::vector<PresenterMaterialArgument> arguments;
  bool incomplete = false, conflicting = false;

  // A repeated name has no unique result. Inspect arguments for all slots.
  const PresenterMaterialArgument *find(std::string_view name) const & noexcept;
  const PresenterMaterialArgument *find(std::string_view) const && = delete;
  std::optional<double> number(std::string_view name) const noexcept;
  std::optional<std::array<double, 3>>
  colour(std::string_view name) const noexcept;
  std::optional<int32_t> integer(std::string_view name) const noexcept;
  std::optional<uint32_t> enumeration(std::string_view name) const noexcept;
  std::optional<bool> boolean(std::string_view name) const noexcept;
};

// ST coordinates are distinct from the model's texture-space mapping.
// All fields are optional and preserve the saved units and signs.
struct PresenterSTLayout {
  std::optional<double> s_scale, t_scale, s_offset, t_offset, rotation;
  std::optional<bool> offset_centre;
  std::optional<uint32_t> decal_mode, units_scale_mode;
};

// Absorption and refraction components are independent scalar arguments.
// A scalar refraction and RGB refraction can be distinguished.
struct PresenterReflectance {
  std::optional<double> ambient_factor, diffuse_factor, specular_factor,
      mirror_factor, transmission_factor, roughness, refraction;
  std::optional<std::array<double, 3>> specular_colour;
  std::array<std::optional<double>, 3> absorption_rgb, refraction_rgb;
};
struct PresenterDisplacement {
  std::optional<double> amplitude, casting_amplitude, dented_amplitude,
      dented_scale, dented_threshold, scale;
  std::optional<int32_t> detail, sharpness;
};

struct PresenterMaterialDefinition {
  enum class Storage { archive, legacy, attribute, stub };
  Storage storage = Storage::archive;
  Id source = none, model = none, block = none, material = none;
  Id archive = none, entity = none;
  ModelRecord record; // attribute only
  std::optional<std::string_view> name;
  std::optional<uint32_t> mode, material_flags, attribute_flags;
  std::optional<double> scale;
  std::array<PresenterMaterialInput, 5> channels; // LightWorks class order
  bool incomplete = false, conflicting = false;
  const PresenterMaterialInput *channel(PresenterShaderClass) const & noexcept;
  const PresenterMaterialInput *channel(PresenterShaderClass) const && = delete;
  std::optional<PresenterReflectance> reflectance() const noexcept;
  std::optional<PresenterDisplacement> displacement() const noexcept;
  std::optional<PresenterSTLayout> st_layout() const noexcept;
};

struct PresenterAttributeLayer {
  Id path = none, slot = none; // path_object(...).attributes[slot]
  Id previous = none;          // previous layer in the same model
  Id definition = none;        // PresenterMaterialLibrary::definitions()
};
struct PresenterAttributePath {
  Id layer = none;
  bool incomplete = false;
};
struct PresenterAttributeLayers {
  std::vector<PresenterAttributePath> paths;
  std::vector<PresenterAttributeLayer> layers;
};

struct PresenterMaterialFileUse {
  Id definition = none; // index into definitions()
  PresenterShaderClass role{};
  Id argument = none; // index into channel(role)->arguments
};

// Optional immutable index. Build once per Project. Definitions borrow text
// and raw values from the project. All returned pointers also borrow the index.
// Saved dictionary assignments and inline type 97 layers stay independent.
class PresenterMaterialLibrary {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit PresenterMaterialLibrary(const Project &,
                                    uint64_t max_work = 100000000,
                                    uint64_t max_materials = 1000000);
  PresenterMaterialLibrary(const Project &&, uint64_t = 0,
                           uint64_t = 0) = delete;
  std::span<const PresenterMaterialDefinition> definitions() const noexcept;
  const PresenterMaterialDefinition *saved(Id source, Id block,
                                           Id material) const noexcept;
  const PresenterMaterialDefinition *
  saved(const PresenterAssignment &) const noexcept;
  const PresenterMaterialDefinition *attribute(Id source, Id model,
                                               ModelRecord) const noexcept;
  // Keys are indices into Project::presenter_resources and
  // Project::inline_presenter_resources respectively. A shared Arg may
  // occur in several channels and several times in a single shader.
  std::span<const PresenterMaterialFileUse> uses(Id resource) const noexcept;
  std::span<const PresenterMaterialFileUse>
  inline_uses(Id inline_resource) const noexcept;
  // One linked layer per attachment. Shared paths keep distinct occurrences.
  PresenterAttributeLayers layers(Id source, Id model,
                                  uint64_t max_work = 20000000) const;
};
} // namespace nwd
