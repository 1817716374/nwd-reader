#pragma once
#include <nwd/reader.hpp>
#include <iterator>

namespace nwd {
// These codes belong to Presenter, not TextureMapping in NWF scene sets.
enum class PresenterMapping : uint32_t {
  box, plane, cylinder, sphere, unknown_4, explicit_uv
};
inline constexpr std::string_view presenter_mapping_property =
    "LcOaPresenterTextureSpaceMapping";
std::string_view presenter_mapping_key(PresenterMapping mapping) noexcept;

// Borrowed view of an inline material (97) or texture space (98).
// Texture space shaders have their own slot and are not material shaders.
struct PresenterAttribute {
  Id owner = none;
  uint32_t flags = 0;
  bool internal() const noexcept { return (flags & 0x20000u) != 0; }
  std::array<const Shader *, 5> material{};
  std::optional<PresenterMapping> mapping;
  const Shader *texture = nullptr;
};
std::optional<PresenterAttribute> presenter_attribute(const ObjectGraph &, Id);
std::optional<PresenterAttribute> presenter_attribute(const ObjectGraph &&,
                                                      Id) = delete;

// Tags 7, 8 and 9 retain their original code alongside the three components.
// Strings borrow the source. A null graph string uses monostate.
using InlineShaderValue =
    std::variant<std::monostate, int32_t, uint32_t, double, bool,
                 std::array<double, 3>, std::string_view>;
InlineShaderValue inline_shader_value(const ObjectGraph &, const ShaderArgument &);
InlineShaderValue inline_shader_value(const ObjectGraph &&,
                                      const ShaderArgument &) = delete;
InlineShaderValue inline_shader_value(const LegacyShaderArgument &);
InlineShaderValue inline_shader_value(const LegacyShaderArgument &&) = delete;

// LightWorks class codes. A shader's class describes its channel. The
// type_name and argument name describe the specific operation and input.
enum class PresenterShaderClass : uint32_t {
  colour = 0x50001,
  reflectance,
  transparency,
  displacement,
  texture_space,
  foreground,
  background,
  light,
  reflectance_use,
  filter,
  all,
  tone,
  dictionary,
  pipeline,
  vertex,
  interface_shader = 0x8c0001
};
std::string_view presenter_shader_class_name(uint32_t code) noexcept;
// Type 97 and legacy_material_shaders use the Navisworks slot order.
// LightWorks MaterialEntity uses its own class order in the flag word.
constexpr std::optional<PresenterShaderClass>
presenter_inline_class(Id slot) noexcept {
  using C = PresenterShaderClass;
  constexpr C order[]{C::colour, C::displacement, C::reflectance,
                      C::texture_space, C::transparency};
  if (slot >= std::size(order))
    return {};
  return order[slot];
}
constexpr Id presenter_inline_slot(PresenterShaderClass channel) noexcept {
  for (Id i = 0; i < 5; ++i)
    if (presenter_inline_class(i) == channel)
      return i;
  return none;
}

// Source, block and archive IDs come from the same Project, including
// PresenterResourceReference. No filename matching or cross-source fallback.
const LightWorksArchive *presenter_archive(const Project &, Id source, Id block,
                                           Id archive) noexcept;

struct PresenterShader {
  Id object = none; // definition in LightWorksArchive::objects
  std::optional<uint32_t> class_code;
  std::optional<std::string_view> type_name;
  bool conflicting_fields = false;
  std::string_view class_name() const noexcept {
    return class_code ? presenter_shader_class_name(*class_code)
                      : std::string_view{};
  }
};
struct PresenterArgument {
  Id slot = none, object = none; // object is none on a null Arg slot
  std::optional<std::string_view> name;
  const LightWorksField *value = nullptr;
  bool conflicting_fields = false;
};
// Each range borrows the index. Keep the source archive alive and unchanged.
// Shared shader definitions retain all slots, including the defining slot.
// A shared argument can have several owners. No recursive graph expansion.
class PresenterShaderIndex {
  struct Node {
    Id target = none, shader = none, argument = none;
  };
  struct Entry {
    PresenterShader shader;
    std::vector<Id> slots;
    std::vector<PresenterArgument> arguments;
  };
  std::vector<Node> nodes_;
  std::vector<Entry> entries_;
  struct Parameter {
    PresenterArgument argument;
    std::vector<Id> owners;
  };
  std::vector<Parameter> parameters_;

public:
  explicit PresenterShaderIndex(const LightWorksArchive &,
                                uint64_t max_objects = 1000000);
  size_t size() const noexcept { return entries_.size(); }
  const PresenterShader &at(size_t i) const { return entries_.at(i).shader; }
  // All these lookups take an archive object ID, including a reference slot.
  const PresenterShader *shader(Id object) const noexcept;
  std::span<const Id> slots(Id shader) const noexcept;
  std::span<const PresenterArgument> arguments(Id shader) const noexcept;
  // Direct shader definitions containing the argument. Repetitions in a
  // single shader are visible in arguments(), with distinct slot IDs.
  std::span<const Id> owners(Id argument) const noexcept;
};

// Direct child of a shader argument with a structured value (class 68).
// Keep the signed zone as saved. No UTC conversion or daylight-saving guess.
struct PresenterTimeDate {
  int32_t year = 0, zone = 0;
  uint32_t month = 0, day = 0, hour = 0, minute = 0, second = 0;
  bool valid() const noexcept;
};
std::optional<PresenterTimeDate> presenter_time_date(const LightWorksObject &);

enum class PresenterChannelStatus {
  absent, direct, nested, skipped, incomplete, conflicting
};
struct PresenterMaterialChannel {
  PresenterChannelStatus status = PresenterChannelStatus::absent;
  Id slot = none;   // material child, including an Entity or Shader reference
  Id entity = none; // nested entity definition, if any
  Id shader = none; // resolved Shader definition for either representation
};
// All IDs are local to this LightWorksArchive. A material's channel array
// follows colour, reflectance, transparency, displacement, texture space.
struct PresenterArchiveEntity {
  Id object = none, item = none, payload = none;
  std::optional<std::string_view> name, class_name;
  std::optional<uint32_t> flags, id, user_spec, version;
  std::optional<uint32_t> material_flags, texture_flags, light_flags,
      light_usage, style_flags;
  std::optional<double> scale;
  std::optional<bool> user_image;
  std::array<PresenterMaterialChannel, 5> channels{};
  bool incomplete = false, conflicting = false;
  // The raw name never changes. Only a known packed default has a display alias.
  std::optional<std::string_view> display_name() const noexcept;
  bool packed_texture_name = false;
  // item and payload are definitions. Each slot belongs to its immediate
  // parent definition, so a shared item has one physical payload slot.
  Id item_slot = none, payload_slot = none;
  const PresenterMaterialChannel *channel(PresenterShaderClass c) const & noexcept {
    const auto i = static_cast<uint32_t>(c) -
                   static_cast<uint32_t>(PresenterShaderClass::colour);
    return material_flags && i < channels.size() ? &channels[i] : nullptr;
  }
  const PresenterMaterialChannel *channel(PresenterShaderClass) const && = delete;
  // Bit 28 explicitly disables material units scaling. A clear bit leaves
  // the setting unspecified in this record.
  bool disables_units_scale() const noexcept {
    return material_flags && (*material_flags & 0x10000000u);
  }
};

// Slots preserve physical occurrences. Objects are archive-local definitions.
// A flagged link without a usable definition is incomplete. An unflagged
// child or multiple children of the same role indicate a conflict.
struct PresenterLightLink {
  Id slot = none, object = none;
  bool expected = false, conflicting = false;
};
struct PresenterLight {
  Id entity = none, shader = none;
  std::optional<std::string_view> type_name;
  std::optional<uint32_t> flags, usage, mode, shadow_type;
  std::optional<bool> shadows;
  std::optional<std::array<double, 3>> location, to, colour;
  std::optional<double> intensity, cone_angle, altitude, azimuth,
      latitude, longitude;
  std::optional<PresenterTimeDate> time;
  PresenterLightLink transform, primitive;
  bool incomplete = false, conflicting = false;
  // Unknown names stay in the original shader. No renderer defaults.
  size_t other_arguments = 0;
};
PresenterLight presenter_legacy_light(const LegacyShader &);
PresenterLight presenter_legacy_light(const LegacyShader &&) = delete;

// One saved product block, before application-level display overrides.
// Text borrows the immutable Project. IDs into the archive use its object table.
struct PresenterSceneSettings {
  enum class Storage { absent, stub, legacy, archive };
  Storage storage = Storage::absent;
  PresenterResourceOwnerKind kind = PresenterResourceOwnerKind::background;
  Id source = none, block = none, model = none, archive = none;
  Id entity = none, shader_slot = none, shader = none;
  Id descriptor_slot = none;
  std::optional<uint32_t> mode, saved_style, style_flags, shader_class;
  std::optional<bool> enabled, auto_exposure, user_image;
  std::optional<std::string_view> name, type_name;
  std::optional<std::array<double, 3>> colour, top_colour, bottom_colour;
  std::optional<bool> anti_aliasing, anti_alias_edges, anti_alias_reflections,
      anti_alias_shadows;
  std::optional<double> min_refraction_ray_contribution;
  std::optional<uint32_t> texture_quality;
  std::optional<uint32_t> environment_flags, resolution;
  std::optional<double> size;
  std::optional<std::array<double, 3>> centre;
  // Legacy: argument index and Project::inline_presenter_resources.
  // Archive: Arg definition and Project::presenter_resources.
  std::optional<std::string_view> file_name;
  Id file_argument = none, resource = none, inline_resource = none;
  bool null_file = false;
  bool incomplete = false, conflicting = false;
  size_t other_arguments = 0;
};
// Accepts PresenterData (background), PresenterForeground,
// PresenterEnvironment and RenderStyleData. A file need not be loaded.
std::optional<PresenterSceneSettings>
presenter_scene_settings(const Project &, Id source, Id block,
                         uint64_t max_objects = 1000000);
std::optional<PresenterSceneSettings>
presenter_scene_settings(const Project &&, Id, Id, uint64_t = 0) = delete;

struct PresenterTransform {
  Id object = none, payload = none, matrix_slot = none;
  std::optional<uint32_t> flags;
  // Native order. Translation components occupy indices 12 to 14.
  std::span<const double> matrix;
  // Physical child slots of TransformList. References may form cycles.
  std::span<const Id> members;
  bool incomplete = false, conflicting = false;
};
struct PresenterPrimitive {
  Id object = none;
  std::optional<uint32_t> flags;
  std::optional<uint32_t> kind() const noexcept {
    if (flags)
      return *flags & 15u;
    return {};
  }
  std::string_view kind_name() const noexcept;
  std::optional<bool> casts_shadows() const noexcept;
  std::optional<bool> receives_shadows() const noexcept;
  std::optional<bool> backdrop() const noexcept;
  std::optional<bool> sidedness() const noexcept;
  // Property descriptors, not the property values themselves.
  std::optional<std::span<const uint32_t>> properties;
  bool incomplete = false, conflicting = false;
};
// Groups 1 to 4 are primitive, polygon, edge and vertex respectively.
// The lookup returns an empty view for unrecognized property codes.
std::string_view presenter_property_name(uint32_t code) noexcept;
struct PresenterPropertyCode {
  uint32_t group, index;
};
constexpr PresenterPropertyCode presenter_property_code(uint32_t code) noexcept {
  return {(code >> 8) & 7u, code & 255u};
}

// Ordered property arrays attached to PrimVerts, PrimPolys or PrimEdges.
// A batch is interpreted in its enclosing primitive's property context.
struct PresenterPropertyArray {
  Id slot = none, object = none;
  uint32_t code = 0, components = 0;
  std::span<const double> reals;
  std::span<const uint32_t> words;
};
struct PresenterPrimitiveBatch {
  Id slot = none, object = none;
  std::optional<uint32_t> count, coverts;
  std::span<const Id> elements;
  std::vector<PresenterPropertyArray> arrays;
  // The first count entries are the main sequence. Remaining entries form
  // ordered (vertex, covert) pairs and are not extra rows in the arrays.
  std::span<const Id> primary_elements() const noexcept {
    return count && *count <= elements.size() ? elements.first(*count)
                                               : std::span<const Id>{};
  }
  std::span<const Id> covert_slots() const noexcept {
    return count && *count <= elements.size() ? elements.subspan(*count)
                                               : std::span<const Id>{};
  }
  bool incomplete = false, conflicting = false;
};

// Physical slot and archive-local definition. A null slot retains its ID.
struct PresenterLink {
  Id slot = none, object = none;
};
// ShaderDesc owns one shader and may also assign entities to parameters.
// The saved index is a prototype key, not a position in the argument list.
struct PresenterShaderDescriptor {
  Id slot = none, object = none;
  std::optional<uint32_t> version;
  PresenterLink shader;
  bool incomplete = false, conflicting = false;
};
struct PresenterShaderEntityArgument {
  Id slot = none, object = none;
  std::optional<uint32_t> index;
  std::optional<std::string_view> name; // takes precedence if both were saved
  PresenterLink entity;
  bool incomplete = false, conflicting = false;
};

struct PresenterPrimitiveReferences {
  Id object = none;
  std::span<const Id> slots; // Prim children, including repeated references
  Id embedded = none;       // optional opaque EmbeddedLOB occurrence
  bool incomplete = false, conflicting = false;
};

struct PresenterVertexLoop {
  enum class Status { closed, broken, foreign_cycle, conflicting, limit };
  Status status = Status::broken;
  bool linked = false;
  // One entry per vertex occurrence. Linked nodes have separate Vref IDs.
  struct Entry {
    PresenterLink reference, vertex;
  };
  std::vector<Entry> entries;
};

struct PresenterAdjacency {
  Id object = none;
  std::array<PresenterLink, 2> neighbours{};
  bool polygons = false; // EdgePolys if true, EdgeEdges otherwise
  bool incomplete = false, conflicting = false;
};

struct PresenterElementProperty {
  uint32_t code = 0;
  PresenterLink link;
  // Points to the saved scalar/array on a value object. Reference properties
  // (including nulls) use link instead. No inferred or computed values.
  const LightWorksField *value = nullptr;
};
struct PresenterElement {
  Id object = none, primitive = none;
  std::vector<PresenterElementProperty> properties;
  bool incomplete = false, conflicting = false;
  const PresenterElementProperty *find(uint32_t code) const & noexcept;
  const PresenterElementProperty *find(uint32_t) const && = delete;
  std::optional<bool> visible() const noexcept;
};

// Borrows one immutable archive. Child lists preserve wire slots, including
// nulls and references. Query a reference to inspect its definition's children.
class PresenterArchiveIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit PresenterArchiveIndex(const LightWorksArchive &,
                                 uint64_t max_objects = 1000000);
  PresenterArchiveIndex(const LightWorksArchive &&, uint64_t = 0) = delete;
  const PresenterShaderIndex &shaders() const noexcept;
  std::span<const PresenterArchiveEntity> entities() const noexcept;
  const PresenterArchiveEntity *entity(Id slot) const noexcept;
  // Nearest enclosing entity of the physical slot, excluding the slot itself.
  const PresenterArchiveEntity *owner(Id slot) const noexcept;
  Id definition(Id slot) const noexcept;
  std::span<const Id> children(Id slot) const noexcept;
  std::span<const Id> images(Id entity) const noexcept;
  // Shader slots on this payload or its ShaderDesc, excluding nested entities.
  std::span<const Id> shader_slots(Id entity) const noexcept;
  // Queries are shallow and resolve a reference before reading its fields.
  std::optional<PresenterShaderDescriptor> shader_descriptor(Id slot) const;
  std::optional<PresenterShaderEntityArgument>
  shader_entity_argument(Id slot) const;
  std::optional<PresenterLight> light(Id entity) const;
  std::optional<PresenterTransform> transform(Id slot) const;
  std::optional<PresenterPrimitive> primitive(Id slot) const;
  std::optional<PresenterPrimitiveBatch> primitive_batch(Id slot) const;
  // Property roles come from the primitive containing the definition.
  // Inspect the physical slot separately for use-site identity.
  std::optional<PresenterElement> element(Id slot) const;
  std::optional<PresenterPrimitiveReferences> primitive_references(Id slot) const;
  std::optional<PresenterVertexLoop> vertex_loop(
      Id slot, uint64_t max_vertices = 1000000) const;
  std::optional<PresenterAdjacency> adjacency(Id slot) const;
};

struct PresenterStudioCandidate {
  Id slot = none;    // index in the saved selector's paths
  Id binding = none; // index in Project::studio_bindings
};
// A saved assignment and its target in one project occurrence. Root, cloud
// and unresolved selectors keep their distinct ProductBinding status.
struct PresenterAssignment {
  Id source = none; // source owning the Presenter block
  Id product_binding =
      none;              // Project::product_bindings for NWF, none for Scene
  ProductBinding target; // owner is the NWF or scene model occurrence
  // Range in PresenterBindingIndex::candidates(). Structural matches
  // do not by themselves change target.status.
  size_t first_candidate = 0, candidate_count = 0;
  Id material = none, archive = none; // archive may be absent on legacy shaders
  std::optional<bool> enabled;        // block switch, absent for early versions
};
class PresenterBindingIndex {
  std::vector<PresenterAssignment> rows_;
  std::vector<PresenterStudioCandidate> candidates_;

public:
  explicit PresenterBindingIndex(const Project &, uint64_t max_rows = 20000000,
                                 uint64_t max_candidates = 20000000);
  std::span<const PresenterStudioCandidate> candidates() const noexcept {
    return candidates_;
  }
  std::span<const PresenterStudioCandidate>
  candidates(const PresenterAssignment &) const;
  std::span<const PresenterAssignment> assignments() const noexcept {
    return rows_;
  }
  // Pass a record from PresenterResourceReference::binding_records.
  // For material resources use presenter_material, for a texture binding
  // use presenter_texture. The returned span borrows the index.
  std::span<const PresenterAssignment>
  find(Id source, Id block, ProductBindingKind kind, Id record) const noexcept;
};

// Saved user-material dictionary, independent of appearance overrides and
// inline model attributes. An incomplete context may hide another assignment.
enum class PresenterMaterialStatus {
  unassigned, matched, incomplete, ambiguous, disabled_context, stub, unknown_mode
};
struct PresenterMaterialMatch {
  PresenterMaterialStatus status = PresenterMaterialStatus::unassigned;
  Id node = none, path = none; // winning level, path == none for generated roots
  const PresenterAssignment *assignment = nullptr; // borrows the index
};
struct PresenterMaterialFiles {
  std::span<const Id> resources; // Project::presenter_resources
  std::span<const Id> inline_resources; // Project::inline_presenter_resources
};
// Borrows an immutable Project loaded with reader.products enabled.
// Build once, then share across readers. Results borrow the index.
class PresenterMaterialIndex {
  friend class PresenterTextureIndex;
  friend class PresenterMaterialPlacements;
  const Project &project() const noexcept;
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit PresenterMaterialIndex(const Project &, uint64_t max_rows = 20000000,
                                  uint64_t max_candidates = 20000000,
                                  uint64_t max_files = 20000000);
  PresenterMaterialIndex(const Project &&, uint64_t = 0, uint64_t = 0,
                         uint64_t = 0) = delete;
  const PresenterBindingIndex &bindings() const noexcept;
  // Indices into bindings().assignments(), outer owner first, latest
  // record first within a block. Includes nulls and overridden records.
  // Pass path == none only for a generated NWF partition occurrence.
  std::span<const Id> exact(Id node, Id path, bool node_scope) const;
  PresenterMaterialMatch resolve(Id node, Id path) const;
  // One entry per Model::paths slot in parent-before-child order.
  std::vector<PresenterMaterialMatch> paths(Id node,
                                            uint64_t max_paths = 20000000) const;
  PresenterMaterialFiles files(const PresenterAssignment &) const noexcept;
};

// Low bits reported by GetVertexProps. A channel with a clear known bit
// cannot be determined from the available geometry or style record.
struct PresenterVertexProperties {
  static constexpr uint32_t normal = 1, colour = 2, uv = 4;
  uint32_t mask = 0, known = 0;
};
PresenterVertexProperties presenter_vertex_properties(const Model &,
                                                       const Geometry &);

enum class PresenterTextureStatus {
  bound, inferred, incomplete, ambiguous, disabled_context, unknown_mapping
};
struct PresenterTextureMatch {
  PresenterTextureStatus status = PresenterTextureStatus::incomplete;
  std::optional<PresenterMapping> mapping;
  const PresenterAssignment *assignment = nullptr; // null for fallback
  const PresenterTextureBinding *binding = nullptr; // includes raw mapping
  Id first_path = none; // first occurrence of the shared node in this model
  // Implicit fragment count under first_path. Zero with explicit_uv is the
  // empty-set default, not evidence of a saved coordinate array.
  uint64_t fragments = 0;
};
enum class PresenterFragmentSpace {
  unavailable, saved_mapping, vertex_uv, local_auto_axis
};
struct PresenterFragmentTexture {
  PresenterTextureMatch node_mapping;
  Id path = none, geometry = none;
  std::optional<bool> has_uv;
  PresenterFragmentSpace space = PresenterFragmentSpace::unavailable;
  // Raw path IDs can be present even without a hierarchy. In that case
  // geometry and vertex properties are independent of any mapping.
  bool path_bound = false;
  PresenterVertexProperties properties;
};
// Original units and directions, without normalization or shader defaults.
// Tag 9 is a point and tag 8 a direction for these named arguments only.
struct PresenterTextureParameters {
  using Triple = std::array<double, 3>;
  std::optional<PresenterMapping> mapping;
  std::optional<Triple> origin, centre_point, normal_vector, up, axis_direction;
  std::optional<double> scale, aspect_ratio, scale_around_axis, scale_along_axis,
      latitude_scale, longitude_scale;
  Id shader = none; // archive object, if present
  bool conflict = false; // wrong type, duplicate argument or inconsistent shader
  bool incomplete = false; // missing or partial source
};
struct PresenterInlineSpace {
  Id slot = none; // path_object(...).attributes
  Reference attribute;
  PresenterTextureParameters parameters;
};
struct PresenterTextureSources {
  PresenterTextureMatch match;
  std::optional<PresenterTextureParameters> saved; // binding entity
  std::vector<PresenterInlineSpace> attributes; // type 98, in attachment order
  bool missing_attributes = false;
};
// Node-only Presenter dictionary and implicit fragment fallback (2013).
// Borrows the immutable project. A material index can share its bindings.
class PresenterTextureIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit PresenterTextureIndex(const Project &, uint64_t max_work = 100000000,
                                 uint64_t max_rows = 20000000,
                                 uint64_t max_candidates = 20000000,
                                 uint64_t max_files = 20000000);
  PresenterTextureIndex(const Project &&, uint64_t = 0, uint64_t = 0,
                        uint64_t = 0, uint64_t = 0) = delete;
  explicit PresenterTextureIndex(const PresenterMaterialIndex &,
                                 uint64_t max_work = 100000000,
                                 uint64_t max_files = 20000000);
  const PresenterBindingIndex &bindings() const noexcept;
  // Saved keys only, including path entries ignored by resolve().
  std::span<const Id> exact(Id node, Id path, bool node_scope) const;
  PresenterTextureMatch resolve(Id node, Id path) const;
  // Fragment fallback checks its own geometry, even when its node mixes
  // several vertex formats. A saved mapping says nothing about shader success.
  PresenterFragmentTexture fragment(Id node, Id instance) const;
  // On demand. Keeps archive/legacy and inline arguments separate.
  PresenterTextureSources parameters(Id node, Id path,
                                     uint64_t max_work = 1000000) const;
  std::vector<PresenterTextureMatch> paths(Id node,
                                           uint64_t max_paths = 20000000) const;
  PresenterMaterialFiles files(const PresenterAssignment &) const noexcept;
};

// Evidence for an inline material on one exact project occurrence.
// An embedded leaf match alone does not prove byte identity. No candidate
// changes the saved path, resolution status or bytes of the inline record.
enum class PresenterPathEvidence {
  same_path, embedded_leaf, different_path, unavailable
};
struct PresenterImageCandidate {
  Id resource = none; // Project::presenter_resources
  Id binding = none;  // node-scoped PresenterData::material_bindings
  Id shader = none, argument_slot = none; // LightWorks object IDs
  PresenterPathEvidence evidence = PresenterPathEvidence::unavailable;
};
struct PresenterImageUse {
  Id resource = none; // Project::inline_presenter_resources
  Id node = none, path = none; // project occurrence, model path
  Id attribute_slot = none; // index in path_object(model, path).attributes
  size_t first_candidate = 0, candidate_count = 0;
};
class PresenterImageIndex {
  std::vector<PresenterImageUse> uses_;
  std::vector<PresenterImageCandidate> candidates_;

public:
  // Index direct model attachments only. For legacy block resources use
  // binding_records with PresenterBindingIndex. max_work bounds joins.
  explicit PresenterImageIndex(const Project &, uint64_t max_rows = 20000000,
                               uint64_t max_work = 100000000);
  std::span<const PresenterImageUse> uses() const noexcept { return uses_; }
  std::span<const PresenterImageUse> find(Id inline_resource) const noexcept;
  std::span<const PresenterImageCandidate>
  candidates(const PresenterImageUse &) const;
};
} // namespace nwd
