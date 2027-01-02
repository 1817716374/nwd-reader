#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <variant>
#include <optional>
#include <functional>
namespace nwd {
using Id = uint32_t;
inline constexpr Id none = UINT32_MAX;
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// Display settings used when an early file is reserialized for NWF keys.
// These do not change the original attribute data or file compression.
struct InlineDisplayOptions {
  bool short_normals = false;
  bool byte_colors = false;
  constexpr unsigned index() const {
    return unsigned(short_normals) | (unsigned(byte_colors) << 1);
  }
};
enum class MetadataRegistry { freedom_2013, exporter_2017, manage_2026, freedom_2027 };
struct Options {
  unsigned threads = 0;
  unsigned normal_bits =
      0; // 0: use saved model compression; if absent,
         // inspect candidates with complete record validation.
  bool metadata = true;
  bool viewpoints =
      false; // optional product data must not block core model processing
  bool resources = false; // load embedded image/LWI bytes only on request
  bool products =
      false; // read additional document records with per-block status
  bool intern_transforms = true; // exact representation comparison, never
                                 // approximate spatial merging.
  uint64_t max_decoded_chunk = 2ull << 30;
  uint64_t max_objects = 20000000;
  // Unknown by default. Test one consistent combination per NWF path.
  std::optional<InlineDisplayOptions> inline_display;
  // Keep the compatibility index vector by default. When false, omit
  // derived 0..n-1 strip indices. Explicit indices are always retained.
  bool expand_implicit_strip_indices = true;
  // Optional known registration table for empty cache classes 87/186/187.
  // Leave unset when the writer's class table is unknown.
  std::optional<MetadataRegistry> cache_node_registry;
  // Keep independently decoded pages and the logical hierarchy when
  // property data is missing or corrupt. Strict by default.
  bool recover_property_pages = false;
};
struct Chunk {
  std::string name;
  uint32_t flags = 0, prefix_bytes = 0, index_bytes = 0;
  uint64_t offset = 0, size = 0;
};
struct Reference {
  Id graph = none, object = none;
};
struct Value {
  uint32_t tag = 0;
  Id string = none;
  Reference reference;
  int64_t integer = 0;
  std::array<double, 3> number{};
  // Tags14/16 retain unsigned integer bits without increasing Value's size.
  uint64_t unsigned_integer() const noexcept {
    return static_cast<uint64_t>(integer);
  }
};
struct Property {
  Id name = none;
  Value value;
};
struct ShaderArgument {
  Id name = none;
  Value value;
};
struct Shader {
  Id name = none;
  uint32_t slot = 0;
  std::vector<ShaderArgument> arguments;
};
struct ProteinProperty {
  uint32_t type = 0, flags = 0, count = 0;
  Id name = none;
  bool enabled = false;
  std::vector<Reference> connections;
  std::vector<Id> strings;
  std::vector<int32_t> integers;
  std::vector<double> numbers;
  std::vector<uint8_t> bytes;
  std::vector<Id> embedded_files; // owning ObjectGraph.embedded_files indices
};
// Immutable arenas: object IDs are local to each graph, never guessed across
// pages.
// Geometry leaves share the node layout, but their wire classes are distinct.
constexpr bool geometry_node_type(uint32_t type) noexcept {
  return type == 22 || type == 99;
}
constexpr bool logical_node_type(uint32_t type) noexcept {
  return geometry_node_type(type) || type == 25 || type == 32 || type == 53;
}
struct Object {
  uint32_t type = 0, flags = 0;
  Id name = none, class_name = none;
  uint64_t stream_offset = 0;
  std::vector<Id> children, strings, integers;
  std::vector<Reference> attributes, references;
  std::vector<double> numbers;
  std::vector<uint64_t> wide;
  std::vector<Property> properties;
  std::vector<ProteinProperty> protein_properties;
  std::vector<Shader> shaders;
  std::vector<uint8_t> bytes;
};
// These are registration slots. Two names occur at multiple indices.
// An empty view means this entry is outside the verified range.
std::span<const std::string_view> metadata_registry(MetadataRegistry) noexcept;
// First exact match, as in the fixed portion of RegisterPersistentClass.
// Unknown/dynamic classes return none.
Id metadata_type_id(std::string_view name, MetadataRegistry) noexcept;
// The version-independent range is the shared prefix (0..183).
std::string_view metadata_type_name(uint32_t type,
                                    uint32_t container_version = 0) noexcept;
// LcOaExPublishAttribute string IDs are local to the owning ObjectGraph.
// Preserve both time words even when the expiry option is disabled.
struct MetadataPublishFields {
  uint32_t flags = 0, unknown_flags = 0;
  Id title = none, author = none, subject = none, publisher = none;
  Id copyright = none, published_for = none, comments = none, keywords = none;
  uint64_t publish_date = 0, expiry_date = 0;
  bool has_password = false, display_on_open = false, has_expiry_date = false;
  bool has_been_resaved = false, allow_resave = false;
  bool display_at_password = false, embed_textures = false;
  bool embed_database_properties = false;
  bool prevent_object_property_export = false;
  int64_t published_unix_seconds() const noexcept {
    return std::bit_cast<int64_t>(publish_date);
  }
  std::optional<int64_t> expiry_unix_seconds() const noexcept {
    if (!has_expiry_date)
      return {};
    return std::bit_cast<int64_t>(expiry_date);
  }
};
// Returns empty for the wrong type or field counts, or an invalid
// version-dependent attribute flag. Pass the source wire version.
std::optional<MetadataPublishFields>
metadata_publish_fields(const Object &, uint32_t container_version) noexcept;
// Named numeric fields from the verified LcOaDistantLight serializer.
struct MetadataDistantLightFields {
  std::array<double, 3> ambient_color{}, diffuse_color{}, specular_color{};
  std::array<double, 3> direction{};
};
// Decodes only type 27 with its verified 12-number layout. Returns empty for
// other types or counts; Object::numbers retains the original order.
std::optional<MetadataDistantLightFields>
metadata_distant_light_fields(const Object &) noexcept;
// Type 27/28/29 lights store the raw on value in integers[0]. From v5,
// flags is the eye/shadow word. Earlier streams store the separate eye
// Boolean in integers[1] and expose its normalized bit in flags.
struct MetadataLightStateFields {
  uint32_t on_value = 0, state_word = 0, unknown_state_bits = 0;
  bool on = false, eye = false, cast_shadow = false;
};
// Pre-v5 state_word is the normalized eye bit. No shadow bit was stored.
std::optional<MetadataLightStateFields>
metadata_light_state_fields(const Object &) noexcept;
// Native LcPlPaperStyle payload carried by product object type 125. The
// four color bytes and unit enum remain in their serialized form.
struct MetadataPaperStyleFields {
  bool visible = false;
  std::array<uint8_t, 4> color{};
  uint32_t units = 0;
  std::array<double, 2> size{};
  std::array<double, 4> clip{};
  std::optional<std::array<double, 9>> transform;
};
// Returns fields only for a fully decoded type-125 object with a recognized
// six-number or six-plus-nine-number payload.
std::optional<MetadataPaperStyleFields>
metadata_paper_style_fields(const Object &) noexcept;
// Named numeric fields from the verified LcOaExMaterial serializer.
struct MetadataMaterialFields {
  std::array<double, 3> ambient_color{}, diffuse_color{}, specular_color{},
      emissive_color{};
  double shininess = 0, transparency = 0;
};
// Decodes only type 31 with its verified 14-number layout. Returns empty for
// other types or counts; Object::numbers retains the original order.
std::optional<MetadataMaterialFields>
metadata_material_fields(const Object &) noexcept;
// Type 200 ProteinMaterialAttribute stores one version-scoped Protein asset
// reference (type 182 before wire version 443, type 185 from 443). This
// returns the exact graph/object pair, including a saved null reference; it
// does not resolve names or decide whether an appearance is active.
std::optional<Reference>
metadata_protein_material_asset_reference(const Object &) noexcept;
// Named numeric fields from native LcOaPointLight/LcOaSpotLight payloads.
// Optional fields are absent when that serializer version did not write them.
struct MetadataLightFields {
  std::array<double, 3> ambient_color{}, diffuse_color{}, specular_color{};
  std::array<double, 3> position{}, attenuation{};
  std::optional<std::array<double, 3>> direction;
  std::optional<double> radius_of_influence, drop_off_rate, cutoff_angle;
};
// Interprets the known 15/16-number point-light and 20/21-number spot-light
// layouts. Version 5 adds the radius and changes the spot direction slot.
// The raw values remain available in Object::numbers.
std::optional<MetadataLightFields>
metadata_light_fields(const Object &) noexcept;
struct PartitionOrientation {
  std::array<double, 3> up{}, north{};
  // Not serialized before wire version109. A present zero vector is retained.
  std::optional<std::array<double, 3>> front;
};
// Interpret a decoded type32 partition (including an inline partition).
// Numeric layout from version53 onward; whole-file compatibility is separate.
// Use the containing Scene/Document version, not the product's marketing year.
// No normalization, generated defaults or reference/SceneSet overrides. Values
// including nonfinite numbers are preserved. The hierarchy's synthetic root
// has no partition payload and is rejected, as are inconsistent field arrays.
// Fixed-size result, no allocation; use path_object(model,0) for the file root.
PartitionOrientation partition_orientation_fields(const Object &,
                                                  uint32_t wire_version);
struct EmbeddedAssetFile {
  Id owner = none; // graph-local object ID; none for Asset::embedded_files
  uint32_t ordinal =
      0; // original file-list position, including external entries
  std::string name, prefix, suffix;
  std::vector<uint8_t> bytes;
};
// Inline spatial records from partition object types 1/2, wire version 28+.
// Tags 1/4 carry a Nat32 indexing a root-partition fragment slot for accepted
// records; keep the wire value unchanged. It is distinct from GraphReader IDs.
// Child links index ObjectGraph::spatial_child_edges.
struct SpatialChildOccurrence {
  uint32_t tag = 0;
  std::optional<uint32_t> stream_table_index;
  // Proven by native fragment write/read order; empty for non-reference tags.
  std::optional<uint32_t> partition_fragment_slot() const noexcept {
    return stream_table_index;
  }
  uint32_t first_child = 0, child_count = 0;
};
struct SpatialChildList {
  Id owner = none; // owning graph object, type 1 or 2
  uint32_t first_child = 0, child_count = 0;
};
struct AnimationObject;
struct LegacyNodeRecord {
  Id owner = none;
  Reference modified;                      // version0 NodeModified18; nullable
  std::optional<Reference> group_modified; // groups only, GroupModified19
};
// Raw extra records in wire0..27 partitions. Kept outside Object so modern
// metadata objects incur no per-object storage cost. Spatial objects use their
// own type1/2 child lists, separate from a partition's logical children.
struct LegacyPartitionRecord {
  Id owner = none;
  Reference spatial_root;
  std::vector<Reference> shapes; // original order, including null references
  uint32_t flag = 0; // raw CompactFragsOnce word, present with shapes
  std::optional<bool> compact_frags_once() const {
    if (!shapes_present)
      return std::nullopt;
    return flag != 0;
  }
  // Derived stream position immediately before the spatial root. At the
  // stream's root partition this is when native logical links become ready.
  std::optional<uint64_t> path_links_ready_offset;
  bool shapes_present = false; // array and flag saved only in versions1..27
  // Versions2..21 save two strings instead of the common scene header.
  // The first also supplies Object.name. Native loading discards the second
  // and generates a fixed class name; no Name object is serialized here.
  std::optional<std::array<Id, 2>> legacy_names;
};
struct GeometryObjectArena;
struct SchemaPropertyAttribute;
struct ObjectGraph;
// Drawing objects use the containing graph's object and string tables.
// Only ReadSharedNode fields can switch to signed indices in shared_nodes.roots.
enum class PlotTarget { brush, figure_style, stroke, embedded_font };
struct PlotLink {
  PlotTarget expected = PlotTarget::brush;
  Reference local;
  std::optional<int32_t> shared_index;
};
enum class PlotLinkStatus { null_value, unavailable, wrong_type, resolved };
struct PlotLinkView {
  PlotLinkStatus status = PlotLinkStatus::null_value;
  const ObjectGraph *graph = nullptr;
  Id owner = none;
};
using PlotPairs = std::vector<std::array<float, 2>>;
using PlotColor = std::array<uint8_t, 4>;
struct PlotMatrix {
  uint32_t present = 0;
  std::array<double, 9> values{}; // saved order, valid only when present
};
struct PlotAttribute {
  uint32_t draw_order = 0;
  double reserved = 0;
  PlotPairs snap_points;
  std::vector<Reference> shapes;
};
struct PlotTransform {
  std::array<double, 4> linear{};
  std::array<double, 2> translation{};
  std::array<double, 2> point(std::array<double, 2>) const noexcept;
  std::array<double, 2> vector(std::array<double, 2>) const noexcept;
};
struct PlotShape {
  uint32_t flag = 0;
  Reference transform, geometry;
  bool is_transparent() const noexcept { return flag != 0; }
};
struct PlotRepresentation {
  Reference appearance;
  std::vector<Reference> elements; // 172 figures, 175 text lines
};
struct PlotAppearance {
  Reference viewport, canvas, style, font; // font only for 177
  std::optional<uint32_t> path_mode;
  std::optional<uint32_t> fill_rule() const noexcept { return path_mode; }
};
struct PlotFigure {
  PlotLink style;
  std::vector<Reference> segments;
};
struct PlotFigureStyle {
  uint32_t flag = 0, filled = 0, polyline_connect_rule = 0;
  bool is_closed() const noexcept { return flag != 0; }
  bool is_filled() const noexcept { return filled != 0; }
};
struct PlotPathGeometry {
  uint32_t fill_rule = 0;
  PlotMatrix transform;
};
struct PlotConic {
  std::array<double, 2> center{};
  double radius = 0; // major radius for ellipses and arcs
  // Arc start/end angles and conic rotation are in radians.
  std::optional<double> minor_radius, start_angle, end_angle, rotation;
  std::optional<uint32_t> sweep_direction;
  uint32_t stroked = 0;
};
struct PlotPointSegment {
  uint32_t stroked = 0;
  PlotPairs points;
  std::vector<PlotColor> colors;
};
struct PlotTextLine {
  std::array<double, 2> origin{};
  std::optional<std::array<double, 2>> legacy_size;
  std::optional<uint32_t> has_corners;
  std::array<double, 8> corners{};
  Id text = none;
};
struct PlotStyle {
  PlotMatrix transform;
  double opacity = 0;
  Reference opacity_mask;
  std::optional<std::array<Id, 2>> legacy_strings;
  std::vector<Reference> clip;
};
struct PlotTextStyle {
  std::array<double, 2> dimensions{};
  std::optional<double> rotation;
  uint32_t horizontal_alignment = 0, vertical_alignment = 0;
  PlotLink brush;
  uint32_t sideways = 0, right_to_left = 0;
  std::optional<uint32_t> outline;
  PlotStyle style;
  double em_height() const noexcept { return dimensions[0]; }
  double character_spacing() const noexcept { return dimensions[1]; }
};
struct PlotPathStyle {
  PlotLink fill, stroke;
  PlotStyle style;
};
struct PlotCanvas {
  uint32_t flag = 0;
  PlotStyle style;
  bool anti_alias_edges() const noexcept { return flag != 0; }
};
struct PlotViewport {
  PlotMatrix transform;
  std::vector<Reference> clip;
};
struct PlotFont {
  Id name = none;
  int32_t parameter = 0, traits = 0;
  uint32_t weight = 0, charset = 0, pitch = 0, family = 0;
  std::optional<PlotLink> embedded;
  int32_t point_size() const noexcept { return parameter; }
};
struct PlotEmbeddedFont {
  std::vector<uint8_t> bytes;
  std::array<Id, 4> strings{none, none, none, none}; // wire order
  std::array<uint32_t, 3> parameters{};
  // Before 219 the leading wide string was tested as a media type.
  // The modern identifier is absent in those records.
  bool legacy_layout = false;
  Id font_type() const noexcept { return strings[legacy_layout ? 1 : 0]; }
  Id identifier() const noexcept { return legacy_layout ? none : strings[1]; }
  Id legacy_media_type() const noexcept {
    return legacy_layout ? strings[0] : none;
  }
  Id canonical_name() const noexcept { return strings[2]; }
  Id log_font_name() const noexcept { return strings[3]; }
  uint32_t request_type() const noexcept { return parameters[0]; }
  uint32_t privilege() const noexcept { return parameters[1]; }
  uint32_t character_set_type() const noexcept { return parameters[2]; }
};
struct PlotStroke {
  Reference brush;
  uint8_t caps = 0, join = 0, line_pattern = 0;
  // Caps from low to high, two bits each: dash end, dash start, end, start.
  std::array<double, 4> parameters{};
  PlotPairs dashes, variable_thickness;
  uint32_t adaptive_patterns = 0;
  double pattern_scale = 0;
  uint8_t dash_end_cap() const noexcept { return caps & 3; }
  uint8_t dash_start_cap() const noexcept { return (caps >> 2) & 3; }
  uint8_t end_cap() const noexcept { return (caps >> 4) & 3; }
  uint8_t start_cap() const noexcept { return caps >> 6; }
  double dash_offset() const noexcept { return parameters[0]; }
  double join_miter_limit() const noexcept { return parameters[1]; }
  double join_miter_angle() const noexcept { return parameters[2]; }
  double consistent_thickness() const noexcept { return parameters[3]; }
  bool is_thickness_variable() const noexcept {
    return !variable_thickness.empty();
  }
};
struct PlotSolidBrush { PlotColor rgba{}; };
struct PlotVertexColorBrush {};
struct PlotGradientStop {
  double offset = 0;
  PlotColor rgba{};
};
struct PlotGradient {
  PlotMatrix transform;
  double opacity = 0;
  // Linear: start XY, end XY. Radial: center XY, gradient origin XY.
  std::array<double, 4> points{};
  std::optional<std::array<double, 2>> radii; // radial major, minor
  std::vector<PlotGradientStop> stops;
  uint32_t spread = 0;
};
struct PlotHatch {
  std::array<double, 2> size{};
  std::vector<Reference> patterns;
  std::vector<double> parameters;
};
struct PlotHatchPattern {
  std::array<double, 5> parameters{}; // spacing at index 3
  PlotPairs dashes;
  std::array<double, 2> origin() const noexcept {
    return {parameters[0], parameters[1]};
  }
  double angle() const noexcept { return parameters[2]; }
  double spacing() const noexcept { return parameters[3]; }
  double skew() const noexcept { return parameters[4]; }
};
struct PlotTile {
  PlotMatrix transform;
  double opacity = 0;
  // Both source and destination store origin XY followed by size XY.
  std::array<double, 4> destination{};
  uint32_t mode = 0;
  double offset = 0;
};
struct PlotGeometryBrush {
  PlotTile tile;
  std::array<double, 4> source{};
  Reference resource;
};
struct PlotResource {
  double parameter = 0; // reserved value retained verbatim
  PlotPairs points;
  std::vector<Reference> shapes;
  const PlotPairs &snap_points() const noexcept { return points; }
};
struct PlotImageHeader {
  uint32_t rows = 0, columns = 0, format = 0;
};
struct PlotImageBrush {
  PlotTile tile;
  std::array<int32_t, 4> source{};
  Id legacy_filename = none, embedded_file = none; // graph.embedded_files
  std::optional<uint32_t> has_file;
  Reference header;
  std::vector<uint8_t> pixels; // retain pre-236 row padding
};
using PlotPayload = std::variant<
    std::monostate, PlotAttribute, PlotTransform, PlotShape, PlotRepresentation,
    PlotAppearance, PlotFigure, PlotFigureStyle, PlotPathGeometry, PlotConic,
    PlotPointSegment, PlotTextLine, PlotTextStyle, PlotPathStyle, PlotCanvas,
    PlotViewport, PlotFont, PlotEmbeddedFont, PlotStroke, PlotSolidBrush,
    PlotVertexColorBrush, PlotGradient, PlotHatch, PlotHatchPattern,
    PlotGeometryBrush, PlotResource, PlotImageHeader, PlotImageBrush>;
struct PlotRecord {
  Id owner = none;
  PlotPayload fields;
};
const PlotRecord *plot_record(const ObjectGraph &, Id owner) noexcept;
template <class T>
const T *plot_fields(const ObjectGraph &graph, Id owner) noexcept {
  auto *p = plot_record(graph, owner);
  return p ? std::get_if<T>(&p->fields) : nullptr;
}
// Inline (wire 0..27) spatial references use graph-local Object IDs.
// For direct shapes, owner names the saved group, not its implicit leaf.
struct LegacySpatialConflict {
  Id object = none, first_owner = none, owner = none;
  Id child = none; // index in owner.children, or none for a partition root
  uint64_t stream_offset = 0; // object token in the decoded containing stream
};
struct LegacySpatialAttachments {
  // Completed attachments before the first failed parent check. A delayed
  // attachment may reuse an object checked before its first parent was set.
  uint64_t distinct_objects = 0, delayed_reuses = 0;
  std::optional<LegacySpatialConflict> first_conflict;
};
struct LegacyElementCopy;
struct ObjectGraph {
  std::vector<std::string> strings;
  std::vector<Object> objects;
  std::vector<Id> roots;
  std::vector<EmbeddedAssetFile>
      embedded_files; // sparse arena, no per-object overhead
  std::vector<SpatialChildOccurrence> spatial_children;
  std::vector<Id> spatial_child_edges; // indices into spatial_children
  std::vector<SpatialChildList> spatial_child_lists; // sparse per-object roots
  std::vector<AnimationObject> animation_objects; // sparse, ordered by owner ID
  std::vector<LegacyPartitionRecord> legacy_partitions; // associate by owner ID
  std::shared_ptr<GeometryObjectArena>
      geometry_arena;                         // absent in ordinary graphs
  std::vector<SchemaPropertyAttribute> schema_attributes; // in owner ID order
  std::vector<LegacyNodeRecord> legacy_nodes; // version0, associate by owner ID
  std::vector<PlotRecord> plot_records; // sparse, ordered by owner ID
  std::vector<LegacyElementCopy> legacy_element_copies; // sorted by owner
  // Present when the reader encountered an inline spatial list or root.
  // An attachment conflict does not remove records or change object IDs.
  std::optional<LegacySpatialAttachments> legacy_spatial_attachments;
  // Sparse object IDs with inline Presenter file-name arguments.
  std::vector<Id> presenter_file_owners;
};
struct Path {
  Id parent = none, object = none;
};
enum class VertexColorMaterial : uint32_t {
  disabled = 0,
  ambient = 0x1200,
  diffuse = 0x1201,
  specular = 0x1202,
  emission = 0x1600,
  ambient_and_diffuse = 0x1602
};
struct VertexColorBinding {
  static constexpr uint32_t legacy_default =
      static_cast<uint32_t>(VertexColorMaterial::ambient_and_diffuse);
  uint32_t mode;
  unsigned components;
  bool from_legacy_default;
  // Unknown modes remain accessible through mode. Zero is explicitly off.
  constexpr std::optional<VertexColorMaterial> material() const noexcept {
    switch (static_cast<VertexColorMaterial>(mode)) {
    case VertexColorMaterial::disabled:
    case VertexColorMaterial::ambient:
    case VertexColorMaterial::diffuse:
    case VertexColorMaterial::specular:
    case VertexColorMaterial::emission:
    case VertexColorMaterial::ambient_and_diffuse:
      return static_cast<VertexColorMaterial>(mode);
    default:
      return {};
    }
  }
};
struct AttributeArray {
  bool raw = false;
  bool finite = true; // nonfinite source values/decoded results are retained,
                      // not repaired
  std::array<float, 4> quantization_bounds{};
  std::array<uint8_t, 4> component_bits{};
  uint32_t type = 0, flag = 0, bits = 0, palette_count = 0;
  std::vector<uint8_t> packed_palette;
  std::vector<int32_t> indices;
  bool legacy_color_default = false; // cs types 8/9 have no saved mode
  constexpr std::optional<VertexColorBinding> color_binding() const noexcept {
    if (type < 56 || type > 58)
      return {};
    return VertexColorBinding{
        legacy_color_default ? VertexColorBinding::legacy_default : flag,
        type == 56 ? 3u : 4u, legacy_color_default};
  }
};
struct SchemaValue {
  uint32_t type =
      20; // 0 double, 1 GUID, 2 int32, 3 bool, 4 string, 20 struct, 21 vector
  double number = 0;
  int32_t integer = 0; // type 3 retains the raw word. Nonzero instances are true.
  std::string text;
  std::array<uint8_t, 16> guid{};
  std::vector<SchemaValue> children; // ordered fields or vector elements
  bool text_is_null = false; // type 4, distinct from an empty string
};
struct SchemaField {
  uint32_t type = 20, qualifier = 0;
  std::string name, display_name, qualifier_name;
  std::vector<std::string> concepts;
  SchemaValue default_value;
  std::vector<SchemaField> children;
  // Saved strings remain separate from the ID used for property lookup.
  bool name_is_null = false, display_name_is_null = false;
  bool qualifier_name_is_null = false;
  std::optional<std::string_view> display_id(uint32_t version) const noexcept {
    const bool old = version < 419;
    if (old ? name_is_null : display_name_is_null)
      return {};
    return old ? std::string_view(name) : std::string_view(display_name);
  }
  std::optional<uint32_t> unit_group(uint32_t version) const noexcept {
    if (type == 0 && version >= 418)
      return qualifier;
    return {};
  }
  std::optional<uint32_t> ownership_semantics() const noexcept {
    if (type == 1)
      return qualifier;
    return {};
  }
  std::optional<std::string_view> target_concept() const noexcept {
    if (type == 1 && !qualifier_name_is_null)
      return qualifier_name;
    return {};
  }
};
struct SchemaDefinition {
  std::vector<std::string> names;
  SchemaField root;
};
struct SchemaInstance {
  Id schema = none;
  SchemaValue value;
};
struct SchemaPropertyAttribute {
  Id owner = none;
  SchemaInstance instance;
};
// Borrowed from the graph. A stored null instance has schema == none.
const SchemaInstance *schema_attribute(const ObjectGraph &, Id owner);
struct SchemaValueStep {
  const SchemaField *field;
  const SchemaValue *value;
  Id index; // zero-based field or element within the parent, none at the root
};
using SchemaValueVisitor = std::function<bool(std::span<const SchemaValueStep>)>;
// Preorder including containers. The path is valid during the callback only.
// False stops traversal. A null instance produces no callbacks.
bool visit_schema_values(const SchemaInstance &, std::span<const SchemaDefinition>,
                         const SchemaValueVisitor &);
bool visit_schema_values(const SchemaField &, const SchemaValue &,
                         const SchemaValueVisitor &);
std::vector<SchemaDefinition> decode_schemas(std::span<const uint8_t>,
                                             uint32_t version);
struct ExternalGeometry {
  std::string loader, format, source_path;
  uint64_t payload_record_offset = 0;
  std::vector<uint8_t> unparsed_payload; // legacy raw payload, retained even
                                         // when payload_decoded
  bool payload_decoded = false;
  Id schema = none; // index into Scene.schemas
  SchemaValue properties;
  uint32_t flags = 0, flags2 = 0, geometry_kind = 0;
  std::array<float, 6> bounds{};
  std::array<bool, 3> null_strings{}; // loader, format, saved source path
};
// Scalar projection in saved traversal order. All views, including generated
// GUID text and the path, are valid only during the current callback.
struct SchemaPropertyView {
  Id ordinal;
  std::span<const SchemaValueStep> path;
  std::optional<std::string_view> display_id; // before resource localization
  uint32_t tag; // Value tag. Read numbers from value(), text from text.
  std::optional<std::string_view> text; // tag 4, null distinct from empty
  const SchemaField &field() const noexcept { return *path.back().field; }
  const SchemaValue &value() const noexcept { return *path.back().value; }
};
using SchemaPropertyVisitor = std::function<bool(const SchemaPropertyView &)>;
// The version and table must come from the same file as the instance.
// A stored null instance has no leaves. Returning false stops traversal.
bool visit_schema_properties(const SchemaInstance &,
                             std::span<const SchemaDefinition>, uint32_t version,
                             const SchemaPropertyVisitor &);
bool visit_schema_properties(const ExternalGeometry &,
                             std::span<const SchemaDefinition>, uint32_t version,
                             const SchemaPropertyVisitor &);
// Read-only index for Autodesk Reality Capture Scan (RCS) files. The parsed
// descriptor retains all wire fields, including values not yet semantically
// identified.
struct RcsChunk {
  uint32_t id = 0, flags = 0;
  uint64_t offset = 0, size = 0;
};
struct RcsVoxelDescriptor {
  static constexpr size_t wire_size = 0x170;
  static constexpr size_t auxiliary_table_count = 24;
  std::array<double, 6> primary_bounds{}; // min XYZ, max XYZ
  std::array<double, 6> secondary_bounds{}; // source values, semantics partial
  uint32_t unknown_word_60 = 0; // saved level count in the voxel tree layout
  uint32_t point_count = 0; // sum of the 32 saved LOD counts
  uint32_t data_span_bytes = 0;
  std::array<uint32_t, auxiliary_table_count> auxiliary_counts{}; // raw table at +0x6c
  std::array<uint32_t, 32> lod_point_counts{}; // raw table at +0xcc
  std::array<uint32_t, 9> unknown_tail{}; // raw table at +0x14c
  uint64_t record_offset = 0; // file offset
  uint64_t point_data_offset = 0; // file offset of 16-byte raw points
  uint64_t timestamp_data_offset = 0; // file offset of point-aligned doubles
  uint64_t native_timestamp_data_offset = 0; // native point-count-strided view
};
enum class RcsOtherDataValueKind : uint8_t {
  opaque,
  boolean,
  float32,
  int32,
  boolean_array_256,
  float64
};
enum class RcsOtherDataSemantic : uint8_t {
  unknown,
  normalize_intensity,
  max_intensity,
  min_intensity,
  range_image_width,
  range_image_height,
  range_image_horizontal_start_angle,
  range_image_horizontal_end_angle,
  range_image_vertical_start_angle,
  range_image_vertical_end_angle,
  lidar_classification_type_bitmap,
  has_classification_list_in_terrestrial_scan
};
struct RcsOtherDataField {
  int32_t code = 0;
  uint32_t payload_size = 0;
  uint64_t record_offset = 0;
  uint64_t payload_offset = 0;
  RcsOtherDataSemantic semantic = RcsOtherDataSemantic::unknown;
  RcsOtherDataValueKind native_value_kind = RcsOtherDataValueKind::opaque;
  uint32_t native_value_size = 0; // fixed native read width; 0 for unknown codes
  uint32_t native_object_offset = 0; // Freedom 2026 target member; 0 if unknown
  bool payload_size_matches_native = false;
};
using RcsOtherDataValue =
    std::variant<bool, float, int32_t, double, std::span<const uint8_t>>;
struct RcsRawPoint {
  std::array<double, 3> position{};
  // Saved byte order is retained verbatim; native RGBA output swaps lanes 1/2.
  std::array<uint8_t, 4> rgba{};
  uint8_t lidar_classification = 0;
  bool deleted = false;
  uint16_t normal = 0; // packed 14-bit NormalUtils table index
  uint8_t primitive_classification = 0;
  uint64_t raw_position_word = 0, raw_attribute_word = 0;

  // Native intensity output uses this saved byte unchanged when enabled.
  uint8_t raw_intensity() const noexcept { return rgba[3]; }
  std::array<uint8_t, 4> color_rgba() const noexcept {
    return {rgba[0], rgba[2], rgba[1], rgba[3]};
  }
};
// Stored header values. No registration or coordinate conversion is applied.
struct RcsScanHeader {
  std::array<double, 3> translation{}, rotation{}, scale{}, vector_58{};
  std::array<double, 6> svo_bounds{}, secondary_bounds{};
  uint32_t octree_flags = 0, scan_provider = 0; // raw RCScanProvider
  // The header and voxel table can report different totals.
  uint64_t declared_points = 0, indexed_points = 0;
  uint8_t has_rgb = 0, has_normals = 0, has_intensity = 0;
  std::array<uint8_t, 32> coordinate_system_bytes{};
  // Nonempty printable ASCII prefix ending at NUL or the field boundary.
  std::optional<std::string_view> coordinate_system() const noexcept;
};
struct RcsFileIndex {
  static constexpr size_t umbrella_octree_level_count = 32;
  static constexpr size_t umbrella_octree_record_size = 0x48;
  uint32_t version_major = 0, version_minor = 0;
  std::vector<RcsChunk> chunks; // order and duplicate IDs preserved
  std::vector<RcsVoxelDescriptor> voxels;
  std::array<uint32_t, umbrella_octree_level_count> umbrella_octree_counts{};
  uint64_t umbrella_octree_records_offset = 0; // first record, after 32 counts
  uint64_t umbrella_octree_record_count = 0;
  bool has_timestamp_chunk = false;
  uint64_t timestamp_count =
      0; // raw chunk 13 header; native ignores it when placing values
  bool timestamp_count_matches_points = false;
  uint64_t timestamp_payload_bytes = 0; // available after the chunk header
  uint64_t timestamp_expected_bytes = 0; // sum(point_count * sizeof(double))
  bool timestamp_values_complete = false;
  bool timestamp_native_values_available = false;
  uint64_t timestamp_native_bytes_outside_chunk = 0;
  bool has_other_data_chunk = false;
  int32_t other_data_count = 0; // raw chunk header, signed natively
  uint64_t other_data_records_end_offset = 0;
  std::vector<RcsOtherDataField> other_data_fields;
  // Fixed-width header field. A scan ID can be absent or malformed.
  std::array<char, 38> scan_id{};
  std::optional<std::array<uint8_t, 16>> scan_guid;
  RcsScanHeader header;
};
struct RcsScanView {
  std::optional<std::array<uint8_t, 16>> guid;
  uint64_t voxel_count = 0;
};
enum class VxlStatus {
  not_applicable, invalid_schema, negative_scan, scan_unavailable,
  guid_mismatch, invalid_voxel, resolved, ambiguous_scan
};
struct VxlBinding {
  VxlStatus status = VxlStatus::not_applicable;
  // Saved selectors are available once the v1 schema is validated.
  int32_t saved_scan = 0, saved_voxel = 0;
  std::array<uint8_t, 16> saved_guid{};
  Id scan = none; // supplied scan list position or verified RCP runtime index
  Id voxel = none; // only when resolved
  bool guid_fallback = false;
};
// Supply scans in source order. Nonzero GUID fallback selects the first
// equal scan only after testing the saved position. Never matches by filename.
VxlBinding resolve_vxl(const ExternalGeometry &,
                       std::span<const SchemaDefinition>,
                       std::span<const RcsScanView>);
struct RcsUmbrellaChildCandidate {
  uint8_t presence_bit = 0;
  uint8_t child_ordinal = 0;
  int32_t child_base = 0;
  int64_t bounds_record_slot = 0;
};
// Zero-copy view of one 0x48-byte Freedom 2026 UmbrellaOctreeData record.
// Unidentified words stay explicitly raw; field meanings are limited to
// native traversal evidence and a populated RCS 3.2 sample.
struct RcsUmbrellaOctreeRecordView {
  static constexpr size_t wire_size = RcsFileIndex::umbrella_octree_record_size;
  std::span<const uint8_t, wire_size> bytes;

  std::array<uint8_t, 4> vector4_u8() const noexcept;
  uint16_t opaque_word_04() const noexcept;
  uint16_t native_flags_06() const noexcept;
  uint8_t child_presence_mask() const noexcept;
  std::array<double, 6> box_min_max() const noexcept;
  int32_t opaque_word_38() const noexcept;
  int32_t native_intersection_index() const noexcept;
  int32_t native_tree_index() const noexcept;
  // Candidate mapping before the native query-box intersection test.
  std::array<std::optional<RcsUmbrellaChildCandidate>, 8>
  native_child_candidates() const noexcept;
  std::array<uint8_t, 4> trailing_raw_44() const noexcept;
  bool has_default_empty_box() const noexcept;
};
RcsFileIndex read_rcs_index(std::span<const uint8_t> file,
                            uint64_t max_voxels = 1000000,
                            uint64_t max_other_data_fields = 1000000);
// Decode the packed 14-bit RCS normal table index. Freedom 2026 has 16,224
// entries; larger values return the native zero-vector fallback.
std::array<float, 3> decode_rcs_normal(uint16_t normal_index);
RcsRawPoint decode_rcs_point(std::span<const uint8_t> file,
                             const RcsVoxelDescriptor &voxel,
                             uint32_t point_index);
// One little-endian word in the per-voxel sparse octree (chunk 1).
struct RcsVoxelNode {
  uint32_t raw = 0;
  constexpr bool is_leaf() const noexcept { return (raw & 0x08000000u) != 0; }
  constexpr uint8_t child_mask() const noexcept { return uint8_t(raw >> 19); }
  constexpr uint8_t upper_bits() const noexcept { return uint8_t(raw >> 28); }
  // Branch: first record in the next level. Leaf: voxel-local point index.
  constexpr uint32_t index() const noexcept { return raw & 0x7ffffu; }
};
struct RcsVoxelLevel {
  std::span<const uint8_t> bytes;
  uint32_t branch_count = 0, leaf_count = 0;
  size_t size() const noexcept { return bytes.size() / 4; }
  RcsVoxelNode node(uint32_t record) const;
};
enum class RcsVoxelVisit { descend, skip_children, stop };
struct RcsVoxelCell {
  uint32_t level = 0, record = 0;
  RcsVoxelNode node;
  // Subdivision of primary_bounds before point quantization.
  std::array<double, 6> bounds{};
};
using RcsVoxelVisitor = std::function<RcsVoxelVisit(const RcsVoxelCell &)>;
class RcsVoxelTree {
  static constexpr size_t capacity = RcsVoxelDescriptor::auxiliary_table_count;
  std::array<RcsVoxelLevel, capacity> levels_{};
  std::array<double, 6> bounds_{};
  uint32_t depth_ = 0, points_ = 0;
  RcsVoxelTree() = default;
  friend class RcsReader;

public:
  // Borrowed views require the source RcsReader or a copy to stay alive.
  std::span<const RcsVoxelLevel> levels() const noexcept {
    return {levels_.data(), depth_};
  }
  // Octant bits 0, 1, 2 select the upper X, Y, Z half respectively.
  std::optional<uint32_t> child(uint32_t level, uint32_t record,
                                uint8_t octant) const;
  // Linear check of counts, child runs and one-to-one leaf/point identity.
  void validate() const;
  // Depth-first, ascending octants. Returns false when stopped by the visitor.
  // For untrusted input call validate() first to check the entire topology.
  bool visit(const RcsVoxelVisitor &visitor) const;
};
class RcsReader {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcsReader(const std::filesystem::path &,
                     uint64_t max_voxels = 1000000,
                     uint64_t max_other_data_fields = 1000000);
  const RcsFileIndex &index() const noexcept;
  // Borrowed bytes remain valid while this reader (or a copy) is alive.
  // Select by table index to keep duplicate IDs distinct and preserve fields
  // the reader does not decode.
  std::span<const uint8_t> raw_chunk(uint32_t chunk_index) const;
  // Borrowed bytes remain valid while this reader (or a copy) is alive.
  std::span<const uint8_t> raw_points(uint32_t voxel_index) const;
  // Complete prefix of interleaved branch and leaf words before raw_points.
  std::span<const uint8_t> raw_voxel_tree(uint32_t voxel_index) const;
  // Constant-space level index. Checks the descriptor layout without scanning
  // node words. Call validate() on the result for a complete structural check.
  RcsVoxelTree voxel_tree(uint32_t voxel_index) const;
  // Legacy slices sized by branch counts alone. These omit part of the prefix
  // and do not delimit tree levels. Use voxel_tree() for traversal.
  std::array<std::span<const uint8_t>,
             RcsVoxelDescriptor::auxiliary_table_count>
  raw_auxiliary_tables(uint32_t voxel_index) const;
  // Borrowed opaque 72-byte records grouped by the 32 saved octree levels.
  // Returns empty spans when chunk 3 is absent; no records are copied.
  std::array<std::span<const uint8_t>,
             RcsFileIndex::umbrella_octree_level_count>
  raw_umbrella_octree_levels() const;
  // Zero-copy view of one level-local record. The borrowed bytes remain valid
  // while this reader (or a copy) is alive.
  RcsUmbrellaOctreeRecordView umbrella_octree_record(uint32_t level,
                                                      uint32_t record_index) const;
  // Resolve one child bit to the borrowed 72-byte record in the next saved
  // level. The child mapping follows the Freedom 2026 traversal and is
  // verified on a populated RCS 3.2 tree. Empty means absent or terminal.
  std::optional<std::span<const uint8_t>>
  umbrella_child_record(uint32_t parent_level, uint32_t parent_record_index,
                        uint8_t presence_bit) const;
  // Point-aligned raw IEEE-754 doubles from chunk 13; units/context are not
  // inferred. Returns empty when absent and throws when the chunk does not
  // contain a complete point-aligned payload. Incomplete raw bytes remain
  // available through raw_chunk().
  std::span<const uint8_t> raw_timestamps(uint32_t voxel_index) const;
  double timestamp(uint32_t voxel_index, uint32_t point_index) const;
  // Complete point-count-strided timestamp spans from the saved payload.
  // These can extend beyond chunk 13 only when the complete native span is
  // physically present before the next chunk; the declared chunk size remains
  // separately visible in RcsFileIndex and raw_chunk().
  std::span<const uint8_t>
  native_raw_timestamps(uint32_t voxel_index) const;
  double native_timestamp(uint32_t voxel_index, uint32_t point_index) const;
  // Borrowed chunk 11 bytes and field payloads. Unknown data remains raw.
  std::span<const uint8_t> raw_other_data_chunk() const;
  std::span<const uint8_t>
  raw_other_data_payload(uint32_t field_index) const;
  // Code 302 returns a borrowed span of 256 saved bytes; unknown codes and
  // mismatched native widths throw for typed access.
  RcsOtherDataValue other_data_value(uint32_t field_index) const;
  RcsRawPoint point(uint32_t voxel_index, uint32_t point_index) const;
};
// RCP files observed so far are ZIP containers. This reader preserves central
// directory order and duplicate member names; raw_compressed_entry() is a
// borrowed view of the exact member payload, while read_entry() validates and
// decodes stored/DEFLATE members on demand. Unsupported compression methods
// remain available as raw bytes.
enum class RcpTextEncoding {
  cp437,
  utf8_flag,
  unicode_path_extra,
  unicode_comment_extra,
  unknown_legacy_encoding,
  unicode_extra_conflict,
  invalid_unicode_extra
};
// Kept as an alias for source compatibility with the filename-only API.
using RcpNameEncoding = RcpTextEncoding;
struct RcpArchiveEntry {
  std::string name; // decoded UTF-8 filename used for lookup
  std::vector<uint8_t> raw_name; // exact bytes saved in local/central headers
  RcpTextEncoding name_encoding = RcpTextEncoding::cp437;
  std::string comment; // decoded UTF-8 central-directory comment
  RcpTextEncoding comment_encoding = RcpTextEncoding::cp437;
  uint16_t version_made_by = 0, version_needed = 0;
  uint16_t flags = 0, compression_method = 0;
  uint32_t crc32 = 0;
  uint64_t compressed_size = 0, uncompressed_size = 0;
  uint64_t local_header_offset = 0, payload_offset = 0;
  uint32_t disk_number_start = 0, external_attributes = 0;
  bool zip64_sizes = false, zip64_offset = false, directory = false;
  std::vector<uint8_t> central_extra, central_comment, local_extra;
};
struct RcpArchiveOptions {
  uint64_t max_entries = 100000;
  uint64_t max_entry_bytes = 1ull << 30;
  uint64_t max_total_uncompressed_bytes = 4ull << 30;
};
class RcpReader {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpReader(const std::filesystem::path &,
                     RcpArchiveOptions = {});
  std::span<const uint8_t> raw_archive() const noexcept;
  std::span<const RcpArchiveEntry> entries() const noexcept;
  std::span<const uint8_t> raw_compressed_entry(uint32_t entry_index) const;
  std::vector<uint8_t> read_entry(uint32_t entry_index) const;
};
enum class RcpXmlNodeKind { element, text, comment, instruction };
struct RcpXmlAttribute {
  std::string name, value;
};
struct RcpXmlNode {
  RcpXmlNodeKind kind = RcpXmlNodeKind::element;
  Id parent = none, first_child = none, next_sibling = none;
  uint64_t byte_offset = 0;
  std::string name, value;
  std::vector<RcpXmlAttribute> attributes;
};
struct RcpXmlOptions {
  uint64_t max_bytes = 64ull << 20, max_text_bytes = 256ull << 20;
  uint32_t max_nodes = 2000000, max_attributes = 2000000,
           max_depth = 512;
};
// Bounded, non-validating XML view for RCP project members. The ordered tree
// retains unknown names, attributes, comments and processing instructions.
// DTDs/external entities are not loaded. Element names and values are exact
// decoded UTF-8; this class does not infer project semantics.
class RcpXmlDocument {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpXmlDocument(std::span<const uint8_t>, RcpXmlOptions = {});
  std::span<const RcpXmlNode> nodes() const noexcept;
  Id root() const noexcept;
  std::optional<std::string_view> attribute(Id element,
                                            std::string_view name) const;
  std::vector<Id> elements_named(std::string_view name) const;
  std::string text_content(Id element, uint64_t max_bytes = 16ull << 20) const;
};
enum class RcpIdentityLinkStatus { missing_id, no_match, unique, ambiguous };
struct RcpProjectVoxelTreeRuntime {
  Id xml_node = none;
  std::optional<std::string_view> id, node_name, group, path, relative_path,
      num_points;
  std::array<std::optional<std::string_view>, 3> translation, rotation, scale;
  RcpIdentityLinkStatus scan_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> scan_index;
  std::optional<std::string_view> visible, registered, selected,
      has_rgb, has_normals, has_intensity, normalize_intensity,
      max_intensity, min_intensity, range_image_width, range_image_height,
      is_lidar_data, lidar_classification;
  // XML Color preserves both attribute spellings without rescaling.
  std::array<std::optional<std::string_view>, 3> color_rgb{}, color_RGB{};
};
struct RcpProjectScanGroup {
  Id xml_node = none, parent_group = none;
  std::optional<std::string_view> id, title, visible, isolate_visible;
};
struct RcpProjectScan {
  Id xml_node = none;
  std::optional<std::string_view> id, title, virtual_scan, visible,
      isolate_visible;
  RcpIdentityLinkStatus runtime_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> voxel_tree_runtime_index;
  Id parent_group = none; // scan_groups(), independent of registration groups
};
struct RcpProjectGroup {
  Id xml_node = none;
  std::optional<std::string_view> id;
};
struct RcpProjectShot {
  Id xml_node = none;
  std::optional<std::string_view> id, name, point_cloud_id, has_intensity,
      path, relative_path, raw_scan_path, relative_raw_scan_path, type;
  RcpIdentityLinkStatus runtime_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> voxel_tree_runtime_index;
  RcpIdentityLinkStatus group_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> group_index;
};
struct RcpProjectViewGroup {
  Id xml_node = none, parent_group = none;
  std::optional<std::string_view> id, title;
};
struct RcpProjectViewState {
  Id xml_node = none;
  std::optional<std::string_view> id, title;
  RcpIdentityLinkStatus saved_view_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> saved_view_index;
  Id parent_group = none; // index into navigator_view_groups()
};
struct RcpProjectViewScanStatus {
  Id xml_node = none;
  std::optional<std::string_view> id, visible;
  RcpIdentityLinkStatus scan_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> scan_index;
};
struct RcpProjectVector3 {
  std::array<std::optional<std::string_view>, 3> lowercase_xyz{},
      uppercase_xyz{};
};
struct RcpProjectColor3 {
  std::array<std::optional<std::string_view>, 3> rgb{};
};
struct RcpProjectRegionLayer {
  Id xml_node = none;
  std::optional<std::string_view> id, name, index, visible, locked, removed;
  bool default_layer = false;
  RcpProjectColor3 color;
  RcpProjectVector3 selection_bounds_min, selection_bounds_max;
  Id color_node = none, selection_bounds_node = none;
};
struct RcpProjectSpatialFilter {
  Id xml_node = none, operation_flag_node = none,
     all_spatial_filters_node = none;
  std::optional<std::string_view> operation_flag;
};
struct RcpProjectRegionStatus {
  Id xml_node = none;
  std::optional<std::string_view> id, visible;
  RcpIdentityLinkStatus region_link = RcpIdentityLinkStatus::missing_id;
  std::optional<uint32_t> region_layer_index;
};
struct RcpProjectSavedView {
  Id xml_node = none;
  std::optional<std::string_view> id, title, fov, point_size, shading_mode;
  RcpProjectVector3 camera_eye, camera_center, camera_up;
  std::optional<std::string_view> limit_box_visible, limit_box_node_name,
      limit_box_first_time;
  std::vector<RcpProjectVector3> limit_box_vertices;
  std::optional<std::string_view> clipping_operation_flag;
  Id clipping_operation_flag_node = none,
     clipping_all_spatial_filters_node = none;
  std::optional<std::string_view> regions_isolated;
  Id camera_node = none, limit_box_node = none, clipping_boundaries_node = none,
     regions_node = none, default_region_status_node = none,
     scan_locations_node = none, background_color_node = none;
  std::vector<RcpProjectViewScanStatus> scan_locations;
  std::vector<RcpProjectRegionStatus> default_region_status, regions;
};
struct RcpProjectCoordinates {
  std::optional<std::string_view> coordinate_system, unit_type, survey_mode,
      unit_precision, auto_unit_adapt;
  RcpProjectVector3 geo_reference, grid_origin, last_active_geo_reference,
      coordinate_labels;
  // m11, m12, ... m44 in attribute-name order, preserving absent entries.
  std::array<std::optional<std::string_view>, 16> global_transformation{};
};
// Source-named project records are projections of the generic XML tree: raw
// field strings are preserved without numeric/unit normalization. Exact IDs
// link runtime/Scan, shot/runtime, shot/group and navigator/saved-view records
// only when unique. Saved-view scan statuses link to Scan records by unique ID.
// Other project fields remain accessible from xml() by node.
class RcpProjectDocument {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpProjectDocument(std::span<const uint8_t>,
                               RcpXmlOptions = {});
  const RcpXmlDocument &xml() const noexcept;
  std::optional<std::string_view> project_uuid() const noexcept;
  const RcpProjectCoordinates &coordinates() const noexcept;
  std::span<const RcpProjectVoxelTreeRuntime>
  voxel_tree_runtime() const noexcept;
  // Navigator order, including scans inside nested ScanGroup elements.
  std::span<const RcpProjectScan> scans() const noexcept;
  std::span<const RcpProjectScanGroup> scan_groups() const noexcept;
  std::span<const RcpProjectShot> shots() const noexcept;
  std::span<const RcpProjectGroup> groups() const noexcept;
  std::span<const RcpProjectRegionLayer> region_layers() const noexcept;
  std::span<const RcpProjectSpatialFilter> clip_filters() const noexcept;
  // Depth-first XML order. Groups and entries share the XML node order.
  std::span<const RcpProjectViewGroup> navigator_view_groups() const noexcept;
  std::span<const RcpProjectViewState> navigator_view_states() const noexcept;
  std::span<const RcpProjectSavedView> saved_view_states() const noexcept;
};
struct RcpPathRemap {
  std::string saved_path; // exact XML path text; no case/path normalization
  std::filesystem::path local_path;
};
struct RcpProjectOptions {
  RcpArchiveOptions archive;
  RcpXmlOptions xml;
  std::optional<uint32_t> xml_member_index; // required if XML member is ambiguous
  std::vector<std::filesystem::path> search_paths;
  std::vector<RcpPathRemap> remaps;
  bool load_external_rcs = true;
  uint64_t max_rcs_voxels = 1000000;
  uint64_t max_rcs_other_data_fields = 1000000;
  uint32_t max_runtime_records = 1000000;
};
enum class RcpExternalRcsStatus {
  disabled,
  missing_path,
  missing,
  ambiguous,
  loaded,
  invalid
};
struct RcpExternalRcsFile {
  uint32_t runtime_index = 0;
  RcpExternalRcsStatus status = RcpExternalRcsStatus::missing_path;
  std::optional<std::string_view> saved_relative_path, saved_path;
  std::filesystem::path resolved_path; // candidate retained even if RCS is invalid
  std::string diagnostic;
  std::shared_ptr<const RcsReader> rcs; // shared mapping for duplicate references
  // File availability and scan identity are independent.
  std::optional<std::array<uint8_t, 16>> runtime_guid;
  std::optional<bool> scan_guid_matches; // empty if either ID cannot be checked
};
struct RcpScanMatch {
  enum class Status { missing, ambiguous, unavailable, mismatch, matched };
  Status status = Status::missing;
  // A unique XML record retains its index even if RCS verification fails.
  Id runtime = none;
};
namespace detail { struct RcpProjectLoader; }
// Loads one RCP project XML and resolves its external RCS paths. Explicit
// remaps win; otherwise RelativePath is tested beside the RCP, then saved
// absolute Path, then caller search directories. Search collisions are
// ambiguous. Each runtime occurrence remains distinct; identical resolved
// files share the same RcsReader mapping.
class RcpProjectReader {
  friend struct detail::RcpProjectLoader;
  struct Impl;
  explicit RcpProjectReader(std::shared_ptr<const Impl>);
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpProjectReader(const std::filesystem::path &,
                            RcpProjectOptions = {});
  const RcpReader &archive() const noexcept;
  const std::filesystem::path &source_path() const noexcept;
  const RcpProjectDocument &project() const noexcept;
  std::span<const RcpExternalRcsFile> external_rcs_files() const noexcept;
  // Uses the same GUID index as VXL. Never selects a duplicate by order.
  RcpScanMatch find_scan(const std::array<uint8_t, 16> &guid) const;
  // Require a unique nonzero XML runtime GUID and matching RCS header.
  // saved_scan is retained, never interpreted as an XML ordinal.
  VxlBinding resolve_vxl(const ExternalGeometry &,
                         std::span<const SchemaDefinition>) const;
};
struct CoordinateQuantization {
  float saved_precision = 0;
  std::array<float, 6> bounds{}; // lower XYZ, upper XYZ, without repair
  std::array<uint8_t, 4>
      component_bits{}; // fourth byte retained, unused in XYZ
  uint32_t palette_count = 0;
  std::vector<uint8_t> packed_palette; // little-endian words, MSB-first fields
  bool finite = true; // saved floats and decoded coordinates are all finite
};
struct TextGeometryFields {
  uint32_t parameter_count = 0; // 8 before wire version103, otherwise12
  bool uses_shared_nodes = false;
  int32_t shared_node_index =
      -1;                 // saved signed value, including invalid values
  Reference inline_style; // graph-local raw reference, even for a wrong class
  // Only a standalone page with inline objects owns a separate graph here.
  // Model graph objects leave this empty, so ownership cannot form a cycle.
  std::shared_ptr<const ObjectGraph> record_graph;
  bool text_is_null = false; // distinguish a saved null string from empty text
};
struct PlotGeometryFields {
  Reference representation;
  std::shared_ptr<const ObjectGraph> record_graph; // owning page root only
};
struct BillboardFields {
  Reference child; // nullable geometry object, not a GeomRef or page index
  std::array<double, 3> up{}, right{}; // saved vectors, no normalization
  // Only standalone page roots own this graph. Nested objects borrow it.
  std::shared_ptr<const ObjectGraph> record_graph;
};
// Original strip framing, independent of the projected index vector.
struct StripEncoding {
  enum class Lengths : uint8_t { absent, int32, uint16, packed };
  enum class Indices : uint8_t { absent, int32, uint16, commands };
  Lengths lengths = Lengths::absent;
  Indices indices = Indices::absent;
  uint8_t packed_length_bits = 0;
  bool negative_length_count = false;
  uint32_t packed_length_count = 0; // includes unused packed entries
  int32_t saved_index_count = 0; // signed wire value, before prefix selection
  constexpr bool implicit() const noexcept {
    return lengths != Lengths::absent && saved_index_count == 0;
  }
};
struct Geometry {
  uint32_t type = 0, flags = 0;
  std::string text;
  Id text_style = none; // raw shared-table index bits; inline uses text_fields
  std::array<float, 13> parameters{};
  std::vector<float> coordinates;
  std::vector<uint32_t> coordinate_indices, strip_lengths, strip_indices;
  std::vector<AttributeArray> attributes;
  std::shared_ptr<const ExternalGeometry>
      external; // descriptor, not an embedded mesh
  std::shared_ptr<const CoordinateQuantization> coordinate_quantization;
  std::shared_ptr<const TextGeometryFields> text_fields;
  std::shared_ptr<const BillboardFields> billboard; // type 101
  std::shared_ptr<const PlotGeometryFields> plot; // types 172 and 175
  StripEncoding strip_encoding;
};
struct GeometrySpecialObject {
  Id owner = none;
  Geometry data; // 101, 103..105, drawing 172/175 or external 181
};
// Shared object records keep graph-local identity; no copied per-primitive
// coordinate or attribute arrays. Owners and references index ObjectGraph.
struct GeometryCoordinateObject {
  Id owner = none;
  std::vector<float> values;
  std::vector<uint32_t> indices;
  std::shared_ptr<const CoordinateQuantization> quantization;
};
struct GeometryAttributeObject {
  Id owner = none;
  AttributeArray data;
};
struct GeometryPrimitiveObject {
  Id owner = none, coordinates = none;
  uint32_t type = 0, flags = 0, vertex_count = 0;
  std::array<Id, 3> attributes{none, none,
                               none}; // serialized UV, normal, color
  std::vector<uint32_t> lengths, indices;
  bool implicit_indices = true;
  StripEncoding strip_encoding;
};
struct GeometryReferenceObject;
struct GeometryShapeObject;
struct GeometryAuxiliaryObject;
struct GeometryLegacyShapeFields {
  Id owner = none;
  std::array<double, 6> initial_bounds{}, geometry_bounds{};
  double geometry_tolerance = 0;
  uint32_t geometry_present_word = 0;
};
struct LegacyMaterialObject;
struct LegacyAppearanceObject;
struct LegacyGeometryObject {
  Id owner = none;
  std::array<uint32_t, 5> enums{}; // four header enums, then trailing enum
  int32_t saved_integer = 0;
  std::array<Id, 8> references{none, none, none, none, none, none, none, none};
  std::vector<int32_t>
      saved_lengths; // retain values before native uint16 narrowing
  GeometryPrimitiveObject
      primitive; // implicit, shares graph arrays; not a new wire object
};
struct GeometryObjectArena {
  // Each sparse table is ordered by owner. Graph references retain identity
  // even when numeric payloads happen to be equal.
  std::vector<GeometryCoordinateObject> coordinates;
  std::vector<GeometryAttributeObject> attributes;
  std::vector<GeometryPrimitiveObject> primitives;
  std::vector<GeometryReferenceObject> references;
  std::vector<GeometryShapeObject> shapes;
  std::vector<GeometryAuxiliaryObject> auxiliary_transforms;
  std::vector<GeometryLegacyShapeFields> legacy_shapes;
  std::vector<LegacyMaterialObject> legacy_materials;
  std::vector<LegacyAppearanceObject> legacy_appearances;
  std::vector<LegacyGeometryObject> legacy_geometries;
  std::vector<GeometrySpecialObject> special;
};
struct Transform {
  uint32_t type = 0;
  std::array<double, 16> values{};
};
struct GeometryReference {
  std::array<float, 6> bounds{};
  std::array<double, 3> origin{};
  float tolerance = 0;
  uint32_t checksum = 0;
  Id geometry = none;
};
struct GeometryReferenceObject {
  Id owner = none, inline_geometry = none;
  uint32_t data_id = 0; // raw page-record identity, never a graph object ID
  bool uses_store = false, store_range_checked = false;
  bool user_fields_present = false, checksum_present = false;
  GeometryReference fields; // geometry stays none until a Model table is bound
};
struct Material {
  std::array<float, 14> values{};
  std::span<const float, 3> ambient() const {
    return std::span<const float, 3>(values.data(), 3);
  }
  std::span<const float, 3> diffuse() const {
    return std::span<const float, 3>(values.data() + 3, 3);
  }
  std::span<const float, 3> specular() const {
    return std::span<const float, 3>(values.data() + 6, 3);
  }
  std::span<const float, 3> emissive() const {
    return std::span<const float, 3>(values.data() + 9, 3);
  }
  float shininess() const { return values[12]; }
  float transparency() const { return values[13]; }
};
struct LegacyMaterialObject {
  Id owner = none;
  float saved_prefix = 0;
  std::array<int16_t, 3> saved_modes{};
  Material fields;
};
struct ProteinAssetReference {
  Id graph = none, object = none; // graph indexes Model.graphs when no arena
  std::shared_ptr<const ObjectGraph>
      record_graph; // fragment-local shared arena
};
struct Asset {
  std::string json, extra;
  std::vector<std::pair<std::string, std::string>> files;
  std::vector<EmbeddedAssetFile> embedded_files;
  std::optional<ProteinAssetReference> protein; // pre443 original type182 graph
};
// Values retain source JSON types; connection IDs preserve the material graph.
struct AssetParameter {
  std::string category, name, values_json;
  std::vector<std::string> connections;
  bool connections_enabled = true;
  std::optional<std::string> units; // present empty strings remain distinct
  bool has_connection_flag = false;
};
struct AssetPropertyExtra {
  std::string category;
  std::optional<std::string> name; // absent for a non-object category
  std::string json;
};
struct AssetNode {
  std::string id, definition, name;
  std::vector<AssetParameter> parameters;
  std::optional<std::string> instance_identifier;
  using Labels = std::variant<std::monostate, std::string, std::vector<std::string>>;
  Labels keywords, categories;
  std::vector<AssetPropertyExtra> extra;
};
struct AssetUri {
  std::string node, property, value;
  bool thumbnail = false;
  Id owner = none, parameter = none, ordinal = none;
};
struct AssetDescription {
  std::vector<std::string> roots;
  std::vector<AssetNode> nodes;
  std::vector<AssetUri> uris;
};
AssetDescription describe_asset(const Asset &);
struct AssetConnection {
  Id owner = none, parameter = none, ordinal = none;
  Id target = none; // exact material ID in description.nodes, none if missing
  bool enabled = false;
};
struct AssetNodeLinks {
  Id first = 0, count = 0; // outgoing connections
  bool reachable = false, enabled_path = false; // from any userassets root
};
struct AssetFileSlot {
  // Exactly one index is set, into Asset::files or Asset::embedded_files.
  Id file = none, embedded = none;
};
struct AssetUriMatch {
  enum class Status { empty, missing, external, embedded, ambiguous };
  Status status = Status::empty;
  Id first = 0, count = 0; // range in AssetGraph::candidates
};
struct AssetGraph {
  AssetDescription description;
  std::vector<Id> roots; // parallel to description.roots, none if missing
  std::vector<AssetNodeLinks> nodes; // parallel to description.nodes
  std::vector<AssetConnection> connections;
  std::vector<AssetFileSlot> files; // original interleaved file order
  std::vector<Id> candidates; // indices into files, shared for equal aliases
  std::vector<AssetUriMatch> uris; // parallel to description.uris
};
// Structural links only. An external file match does not imply a usable path.
AssetGraph asset_graph(const Asset &, uint64_t max_records = 4000000);
struct ProteinConnection {
  Id owner = none, property = none, ordinal = none, target = none;
  Id native_ordinal = none; // null saved entries are absent from native vector
  bool enabled = false; // property connection flag, not literal-value enable
};
struct ProteinUriSlot {
  Id owner = none, property = none, ordinal = none;
  Id string = none, embedded_file = none;
};
struct ProteinReachableAsset {
  Id object = none;
  bool enabled_path = false; // at least one path of enabled connections
};
struct ProteinAssetFields {
  Id library_id = none, definition_id = none;
  std::optional<Reference> schema; // absent before254; present may be null
  std::optional<std::array<uint8_t, 16>> guid; // saved bytes only, from411
  std::optional<std::span<const Id>> thumbnails, categories,
      keywords;                                               // from415
  std::optional<Id> ui_name, default_preview_id, description; // 417/429/430
};
struct ProteinSchemaFields {
  Id identifier = none, asset_type = none;
  std::span<const uint8_t> data;
  Reference parent;
};
// Borrow the immutable graph. IDs refer to its strings/objects; optional Id
// distinguishes absent fields from a saved null string (present, value none).
ProteinAssetFields protein_asset_fields(const ObjectGraph &, Id owner,
                                        uint32_t wire_version, Id graph_id = 0);
ProteinSchemaFields protein_schema_fields(const ObjectGraph &, Id owner,
                                          Id graph_id = 0);
enum class ProteinSchemaNodeKind { element, text, comment, instruction };
struct ProteinSchemaXmlAttribute {
  std::string name, value;
};
struct ProteinSchemaXmlNode {
  ProteinSchemaNodeKind kind = ProteinSchemaNodeKind::element;
  Id parent = none, first_child = none, next_sibling = none;
  uint64_t byte_offset = 0; // original XML byte offset, including BOM
  std::string name, value; // decoded UTF-8; text/PI/comment use value
  std::vector<ProteinSchemaXmlAttribute> attributes; // original order
};
struct ProteinSchemaXmlOptions {
  uint64_t max_bytes = 16ull << 20, max_text_bytes = 64ull << 20;
  uint32_t max_nodes = 1000000, max_attributes = 1000000, max_depth = 256;
};
struct ProteinSchemaEntryFields {
  std::string_view kind;
  std::optional<std::string_view> id, value, type, label, unit, alias, file;
  std::array<std::optional<std::string_view>, 4> rgba;
  std::array<std::optional<std::string_view>, 3> xyz;
  // Schema declaration flags, not ProteinProperty::flags or active values.
  // public=1, readonly=2, multiple values=4, definition iterator data=8,
  // local=16, single/multiple connections=32/64, metadata=2048.
  uint32_t declaration_flags = 1;
};
enum class ProteinSchemaNumberStatus {
  defaulted, exact, prefix, empty, invalid, out_of_range
};
struct ProteinSchemaNumber {
  std::string text; // unescaped token, or unsplit constraint attribute
  std::optional<double> value;
  ProteinSchemaNumberStatus status = ProteinSchemaNumberStatus::defaulted;
  uint64_t consumed = 0; // bytes through decimal prefix, including leading space
};
struct ProteinSchemaValueOptions {
  uint32_t max_values = 1000000; // total tokens + normalized components per call
};
struct ProteinSchemaDefaults {
  std::string_view effective_id; // borrows document, except fixed "assettype"
  std::vector<std::string> tokens; // val split on unescaped ',' or '|'
  std::optional<ProteinSchemaNumber> scalar; // Float/Distance or int32 Integer
  std::optional<bool> boolean_value, texture_reference;
  // Color: RGBA, equal lengths with 0/0/0/1 padding. Vector3: XYZ, length 1.
  // valX/Y/Z alias valR/G/B; X/Y/Z win if both aliases are present.
  std::array<std::vector<ProteinSchemaNumber>, 4> components;
};
struct ProteinSchemaConstraintFields {
  std::optional<ProteinSchemaNumber> minimum, maximum;
  ProteinSchemaNumber increment; // 1 when incrementsize is absent
  bool minimum_inclusive = true, maximum_inclusive = true, percentage = false;
};
enum class ProteinSchemaConstraintStatus { absent, ready, discarded, unresolved };
struct ProteinSchemaNumericRange {
  std::optional<double> minimum, maximum;
  double increment = 1;
  bool minimum_inclusive = true, maximum_inclusive = true, percentage = false;
};
struct ProteinSchemaResolvedConstraint {
  Id source = none; // last numeric-constraint candidate in this declaration
  ProteinSchemaConstraintStatus status = ProteinSchemaConstraintStatus::absent;
  std::optional<ProteinSchemaNumericRange> range; // present only when ready
  // Cached final candidate fields, including unresolved conversions. Empty
  // only when absent; preserves inactive-bound storage and comparison flags.
  std::shared_ptr<const ProteinSchemaConstraintFields> fields;
};
enum class ProteinSchemaNumericStatus { ready, rejected, unresolved, unsupported };
struct ProteinSchemaNumericDefaults {
  ProteinSchemaNumericStatus status = ProteinSchemaNumericStatus::unsupported;
  uint32_t value_type = 0, components = 0; // declaration code; 1, 3 (XYZ), 4 (RGBA)
  bool multiple = false;
  // Only scalar Float/Distance consumes a nonempty unit. No conversion is
  // applied. unit_code is the native code for a known length name. Other names
  // need the unresolved unit-provider lookup; they do not become code zero.
  std::string unit;
  std::optional<uint32_t> unit_code;
  // Bits: 1=first value outside range, 2=fractional Integer bounds,
  // 4=first Color outside RGB [0,255] or alpha [0,1].
  uint32_t rejections = 0;
  // Only Integer/Float/Distance consult a numeric constraint. An unresolved
  // increment alone does not prevent the value projection being ready.
  ProteinSchemaResolvedConstraint constraint;
  // Row-major candidate components, complete/accepted only when ready.
  // Rejected/unsupported projections have no candidates. Unresolved numeric
  // text keeps its conversion status; it never becomes a fabricated zero.
  std::vector<ProteinSchemaNumber> candidates;
};
enum class ProteinSchemaTextStatus { ready, rejected, unsupported };
struct ProteinSchemaTextDefaults {
  ProteinSchemaTextStatus status = ProteinSchemaTextStatus::unsupported;
  uint32_t value_type = 0; // factory type: String=2, DateTime=3, URL=4, Uuid=11
  uint32_t flags = 0; // after XML declaration preprocessing
  bool multiple = false;
  // A scalar without a val token leaves its newly constructed value untouched.
  // Supported scalar text factories construct an empty internal string.
  // This marker distinguishes keeping that value from assigning an empty
  // token; values below still describe explicit factory assignments only.
  bool uses_type_default = false;
  // Explicit text assignments in factory order. Scalar: at most one. Array:
  // all tokens, including duplicates/empty tokens. Owns the returned strings.
  std::vector<std::string> values;
};
enum class ProteinSchemaConstructedKind {
  unsupported, empty_binary, empty_reference_array, empty_texture_link
};
struct ProteinSchemaConstructedDefaults {
  ProteinSchemaConstructedKind kind = ProteinSchemaConstructedKind::unsupported;
  uint32_t flags = 0; // XML-preprocessed declaration flags
};
enum class ProteinSchemaIdentityKind { unsupported, uid, base_schema };
enum class ProteinSchemaIdentityStatus {
  unsupported, ready, invalid_value, redefined
};
struct ProteinSchemaIdentityAssignment {
  ProteinSchemaIdentityKind kind = ProteinSchemaIdentityKind::unsupported;
  ProteinSchemaIdentityStatus status = ProteinSchemaIdentityStatus::unsupported;
  std::string value; // owns the assigned token; ready UID can assign empty text
  // A ready Base assigns a String property with ID BaseSchema and flags8.
  // UID assigns definition metadata, not a property, and leaves flags zero.
  uint32_t flags = 0;
};
// Schema XML declaration type codes (not ProteinProperty's wire discriminant):
// binary=1, string=2, datetime=3, URL=4, boolean=5, int32=6, real=7,
// color=8, texture=9, choice=10, UUID=11, reference=12. Exact case required.
// Mapping a name does not assert a supported factory or inherited definition.
std::optional<uint32_t> protein_schema_value_type(std::string_view) noexcept;
// Native declaration flag validation, before type-specific flag rewriting.
// Conflict bits: 1=flags outside 12 bits, 2=readonly + definition iterator,
// 4=unsupported multiple values, 8=distance on non-real type,
// 16=UI/implementation/texture-URI role on non-URL type,
// 32=both connection modes, or a texture/reference with neither mode.
// Zero only means no flag conflict; IDs, aliases and factories are separate.
uint32_t protein_schema_flag_conflicts(uint32_t value_type,
                                      uint32_t declaration_flags) noexcept;
struct ProteinSchemaPreparedFields {
  std::string_view label; // borrows fields.label or effective_id
  uint32_t flags = 0;
};
// XML declaration preprocessing after ID/flag validation, before its factory.
// Supply the working ID (defaults().effective_id for ordinary declarations).
// Raw fields remain unchanged. Base/UID/PropertyAlias handlers, acceptance,
// property values and inheritance are separate; this is not a validity check.
// Applies type roles and the native exact-case length-unit flag, no conversion.
ProteinSchemaPreparedFields protein_schema_prepare_fields(
    const ProteinSchemaEntryFields &, std::string_view effective_id) noexcept;
// On-demand XML decoding of type183 data. Owns immutable decoded strings and
// ordered nodes; copies share storage, independent reads are thread-safe.
// Preserves unknown declarations/attributes, duplicate IDs, choice children,
// text, comments and processing instructions. A valid AssetSchema root is
// required. DTDs are explicitly unsupported; no external resources are read.
// XML names and values are case-sensitive. Raw fields are never normalized.
// Optional default/constraint accessors interpret finite decimal values without
// locale or shared mutable state; status distinguishes missing defaults, numeric
// prefixes and unresolved numeric input (empty/invalid/out_of_range => no value).
// This does not emulate every MSVC stream failure/overflow edge, resolve inherited
// defaults or library identities, apply constraints, or create runtime materials.
class ProteinSchemaDocument {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  explicit ProteinSchemaDocument(std::span<const uint8_t>,
                                  ProteinSchemaXmlOptions = {});
  std::span<const ProteinSchemaXmlNode> nodes() const;
  Id root() const;
  std::span<const Id> entries() const; // immediate element children of root
  ProteinSchemaEntryFields entry_fields(Id) const;
  ProteinSchemaDefaults defaults(Id, ProteinSchemaValueOptions = {}) const;
  // Nested elements visited by the native numeric-constraint reader, in source
  // order. ChoiceValue descendants of a Choice declaration use another reader.
  // Keep all candidates: this is not a resolved runtime constraint selection.
  std::vector<Id> constraint_nodes(Id entry) const;
  ProteinSchemaConstraintFields constraint_fields(Id node) const;
  // Selects the last candidate, including a rejected candidate that clears a
  // preceding range. Percentage forces inclusive [0,1] with increment 1.
  // Unresolved numeric conversion stays explicit. This resolves the local
  // constraint object, not factory acceptance or inherited property values.
  ProteinSchemaResolvedConstraint resolved_constraint(Id entry) const;
  // XML value factory phase for Integer, Float, Distance, Color and Vector3.
  // Checks the first value before array conversion, preserves empty arrays,
  // and applies Vector3's scalar rewrite. This does not validate declaration
  // flags/IDs, merge inherited fields or register the resulting property.
  ProteinSchemaNumericDefaults numeric_defaults(Id entry,
                                                ProteinSchemaValueOptions = {}) const;
  // XML text assignments for String, DateTime, Uuid, URL, TextureURI, ui,
  // implementation, type, localtype and localname. DateTime rejects multiple;
  // Uuid and the three special string factories always select one token.
  // type/localtype/localname reject an absent or empty original val, before
  // unescaping. Their ID rewriting is available through defaults().effective_id.
  // UI/implementation preserve raw val as one string. No URL normalization,
  // UUID decoding or date parsing occurs in this factory phase. Ready does not
  // validate declaration flags/IDs or downstream formats and registrations.
  // All input tokens count against max_values, including ignored scalar tails.
  ProteinSchemaTextDefaults text_defaults(Id entry,
                                         ProteinSchemaValueOptions = {}) const;
  // Binary and Reference factories leave their newly constructed data intact:
  // empty bytes, an empty connection array, or a default texture symbol link.
  // Reference type="texture" selects the latter (exact case). val does not
  // supply bytes or target identities. Its tokens still count against the
  // budget, without materializing ignored strings. This describes local XML
  // factory defaults, not declaration validity, inherited values or graph links.
  ProteinSchemaConstructedDefaults constructed_defaults(
      Id entry, ProteinSchemaValueOptions = {}) const;
  // Local UID/Base assignment gate against the caller's current value. Both
  // require exactly one token. UID tests the original val for nonemptiness;
  // Base tests the decoded token. Invalid value precedes redefinition checks.
  // A nonempty current_value rejects redefinition. Does not update state,
  // resolve aliases/inheritance, load Base's file or register a definition.
  // All input tokens count against max_values; only the first is materialized.
  ProteinSchemaIdentityAssignment identity_assignment(
      Id entry, std::string_view current_value = {},
      ProteinSchemaValueOptions = {}) const;
};
enum class ProteinSchemaChoiceStatus {
  accepted,
  empty_id,
  negative_value,
  duplicate_id,
  duplicate_value,
  unresolved_attributes,
  unresolved_value,
  unresolved_previous
};
struct ProteinSchemaChoiceEntry {
  Id source = none;
  std::optional<std::string_view> id, label, raw_value;
  ProteinSchemaNumber value;
  ProteinSchemaChoiceStatus status = ProteinSchemaChoiceStatus::unresolved_value;
  Id conflict = none; // earlier accepted entry index, not an XML node ID
};
enum class ProteinSchemaChoiceLookupStatus { found, missing, unresolved };
struct ProteinSchemaChoiceLookup {
  ProteinSchemaChoiceLookupStatus status = ProteinSchemaChoiceLookupStatus::missing;
  Id entry = none; // index into entries(), present only when found
};
enum class ProteinSchemaChoiceDefaultStatus { ready, missing_first, unresolved };
enum class ProteinSchemaChoiceTokenStatus { matched, missing, unresolved, ignored };
struct ProteinSchemaChoiceDefaultToken {
  std::string text;
  ProteinSchemaChoiceTokenStatus status = ProteinSchemaChoiceTokenStatus::ignored;
  Id entry = none; // Choice index entry, present only when matched
};
struct ProteinSchemaChoiceDefaults {
  ProteinSchemaChoiceDefaultStatus status = ProteinSchemaChoiceDefaultStatus::missing_first;
  bool multiple = false;
  std::vector<ProteinSchemaChoiceDefaultToken> tokens;
  std::vector<int32_t> values; // complete values only when status is ready
};
// Builds one immutable Choice declaration table; owns a shared document copy.
// Preserves all ChoiceValue nodes in preorder, including rejected/uncertain ones.
// Nonempty IDs and nonnegative int32 values must both be unique; first accepted
// entries win. Uncertain preceding entries cannot silently become absent.
// O(n log n) construction and O(log n) allocation-free ID lookup. Independent
// reads are thread-safe. This does not assert factory/default-value acceptance.
class ProteinSchemaChoiceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;
public:
  ProteinSchemaChoiceIndex(const ProteinSchemaDocument &, Id entry,
                           ProteinSchemaValueOptions = {});
  std::span<const ProteinSchemaChoiceEntry> entries() const noexcept;
  bool complete() const noexcept;
  ProteinSchemaChoiceLookup find_id(std::string_view) const;
  // XML factory value projection: scalar uses the first token; arrays keep
  // matched tokens in order, including repeats, and skip later missing IDs.
  // A missing first ID is not replaced with a fabricated default. Raw tokens
  // and matched entry identities remain available even when the result is
  // unresolved. Does not validate declaration flags/IDs or register properties.
  ProteinSchemaChoiceDefaults defaults(ProteinSchemaValueOptions = {}) const;
};
enum class ProteinSchemaAliasStatus {
  accepted, empty_name, empty_target, duplicate_name, duplicate_local_target
};
struct ProteinSchemaAliasBinding {
  const ProteinSchemaDocument *document = nullptr; // borrowed from owning index
  Id source = none; // XML PropertyAlias node in document
  std::string_view target; // exact property ID; no recursive alias expansion
};
struct ProteinSchemaAliasEntry {
  Id source = none;
  std::optional<std::string_view> name, target;
  ProteinSchemaAliasStatus status = ProteinSchemaAliasStatus::empty_name;
  std::optional<ProteinSchemaAliasBinding> conflict;
  const ProteinSchemaDocument *document = nullptr; // attempt provenance
};
struct ProteinSchemaNamedAlias {
  std::string_view name;
  ProteinSchemaAliasBinding binding;
};
struct ProteinSchemaAliasOptions {
  uint32_t max_aliases = 1000000, max_visible_aliases = 1000000;
  uint32_t max_scope_depth = 256; // bounds retained parent/history ownership
  uint32_t max_parent_changes = 256; // constructor event array limit
  uint32_t max_enumerated_aliases = 1000000; // includes shadowed parent entries
};
class ProteinSchemaAliasIndex;
struct ProteinSchemaAliasParentChange {
  Id before_entry = none; // immediate XML child; events in strict source order
  const ProteinSchemaAliasIndex *parent = nullptr; // nullptr detaches the parent
};
// Immutable PropertyAlias registration and scoped lookup, sharing documents.
// Names must be unique across currently visible parent aliases; targets need
// only be unique locally and need not name an existing property. Retains all
// local attempts in source order. Alias lookup returns exactly one target;
// property lookup must check actual properties first, then that direct target.
// Optional parent_changes take effect before specified immediate XML entries,
// allowing Base/file loading to change visibility during declaration input.
// Does not accept properties, choose a parent, merge values or register schemas.
// Copies the visible parent table at each binding; lookup is O(log visible).
// Returned document pointers/views live as long as the index (or its copies).
class ProteinSchemaAliasIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaAliasIndex(std::shared_ptr<const Impl>);
  std::optional<ProteinSchemaAliasBinding> find_before(
      Id source, std::string_view name) const;
  friend class ProteinSchemaDefinitionIndex;
  friend class ProteinSchemaDefinitionState;
  friend struct ProteinSchemaReconciliationAccess;
public:
  explicit ProteinSchemaAliasIndex(const ProteinSchemaDocument &,
      const ProteinSchemaAliasIndex *visible_parent = nullptr,
      ProteinSchemaAliasOptions = {},
      std::span<const ProteinSchemaAliasParentChange> parent_changes = {});
  const ProteinSchemaDocument &document() const noexcept;
  std::span<const ProteinSchemaAliasEntry> entries() const noexcept;
  std::optional<ProteinSchemaAliasBinding> find(std::string_view name) const;
  std::span<const ProteinSchemaNamedAlias> local_aliases() const noexcept;
  std::optional<ProteinSchemaAliasBinding> find_local(std::string_view name) const;
  // Bind/replace a parent after local registration. Existing accepted/rejected
  // attempts keep their outcomes and provenance; they are not re-registered.
  // Local accepted names shadow the newly visible parent. This preserves the
  // distinction between a parent visible during XML input and a deferred one.
  ProteinSchemaAliasIndex with_parent_aliases(const ProteinSchemaAliasIndex &,
      ProteinSchemaAliasOptions = {}) const;
  // Accepted local entries in registration order, then each parent's local
  // entries. Includes shadowed parent names; this is not the visible-name map.
  std::vector<ProteinSchemaNamedAlias> enumerate(uint32_t max_aliases = 1000000) const;
  // Snapshot source enumeration once and register each pair locally in order.
  // Retains attempts/provenance, including rejections; accepted data is shared.
  ProteinSchemaAliasIndex copy_aliases_from(const ProteinSchemaAliasIndex &,
      ProteinSchemaAliasOptions = {}) const;
};

enum class ProteinSchemaDefinitionStatus { ready, unsupported, unresolved };
enum class ProteinSchemaDeclarationStatus {
  property, metadata, alias, rejected, unsupported, unresolved, unprocessed
};
enum class ProteinSchemaDeclarationGate {
  not_evaluated, accepted, empty_id, existing_property, flag_conflicts
};
enum class ProteinSchemaPropertyContainer : uint32_t {
  ordinary = 0, iterator_data = 1, readonly_data = 2
};
struct ProteinSchemaDefinitionChoice {
  ProteinSchemaChoiceIndex index;
  ProteinSchemaChoiceDefaults defaults;
};
using ProteinSchemaDefinitionValue = std::variant<
    bool, ProteinSchemaTextDefaults, ProteinSchemaNumericDefaults,
    ProteinSchemaConstructedDefaults, ProteinSchemaDefinitionChoice>;
struct ProteinSchemaRuntimeBinding {
  std::string_view type_name, data_type; // static registered names; no DLL needed
};
// Identifies the concrete factory layout of a cached projection, independently
// of later inherited flags. Does not assert acceptance, a resolved value, unit
// conversion or link resolution. Unknown/unsupported layouts return nullopt.
std::optional<ProteinSchemaRuntimeBinding> protein_schema_runtime_binding(
    const ProteinSchemaDefinitionValue &) noexcept;
enum class ProteinSchemaPropertyOrigin { xml_declaration, load_default, load_rewrite, registration_create };
struct ProteinSchemaDefinitionProperty {
  const ProteinSchemaDocument *document = nullptr;
  Id source = none; // XML context; none for a generated load default
  ProteinSchemaPropertyOrigin origin = ProteinSchemaPropertyOrigin::xml_declaration;
  std::string_view id, label;
  uint32_t value_type = 0, flags = 0;
  ProteinSchemaPropertyContainer container = ProteinSchemaPropertyContainer::ordinary;
  bool active = true;
  Id previous = none, replaced = none; // history indexes in this snapshot
  const ProteinSchemaDocument *flags_document = nullptr;
  Id flags_source = none; // most recent flags supplier; value origin stays above
  std::shared_ptr<const ProteinSchemaDefinitionValue> value;
  // Reflected generated wrapper class, independent of its current data. Its
  // unobserved constructor payload has value=null; use the owning scope's
  // property(row).data()/binding() for current values and the fixed class.
  std::optional<ProteinSchemaRuntimeBinding> constructed_binding = std::nullopt;
};
enum class ProteinSchemaComparisonStatus { equal, different, unresolved };
enum class ProteinSchemaComparisonIssue {
  none, missing_value, unknown_layout, unavailable_projection, unknown_number,
  unknown_unit, unassigned_type_default, incomplete_choice,
  short_choice_table, inconsistent_shape, unknown_constraint,
  null_left_constraint, raw_layout_required, unsafe_raw_access
};
struct ProteinSchemaComparisonResult {
  ProteinSchemaComparisonStatus status = ProteinSchemaComparisonStatus::unresolved;
  ProteinSchemaComparisonIssue issue = ProteinSchemaComparisonIssue::none;
  uint64_t ordinal = 0; // value element or accepted Choice-table ordinal
};
struct ProteinSchemaComparisonOptions {
  uint64_t max_values = 1000000, max_text_bytes = 64ull << 20;
};
// Native compatibility predicates over immutable cached factory projections.
// equal is a native zero/true result, not a deduplication or identity relation:
// scalar NaN can compare equal and Reference/Texture compare concrete classes.
// Choice table comparison is directional. Unsafe/unknown inputs are explicit;
// budget exhaustion throws Error. No parsing, IO or product DLL execution.
ProteinSchemaComparisonResult protein_schema_compare_values(
    const ProteinSchemaDefinitionValue &, const ProteinSchemaDefinitionValue &,
    ProteinSchemaComparisonOptions = {});
// Directional comparison of XML-created Choice tables (empty native header
// string), before selected values. Known rejected entries are skipped; uncertain
// prefixes and a short right table remain explicit unresolved states.
ProteinSchemaComparisonResult protein_schema_compare_choice_tables(
    const ProteinSchemaChoiceIndex &, const ProteinSchemaChoiceIndex &,
    ProteinSchemaComparisonOptions = {});
// A null property differs even from null. Checks type, then skip_type (which
// bypasses all remaining checks), type6/7 bounds or type10 Choice table, then
// the concrete values. Does not compare flags, labels, IDs or aliases, perform
// version/URI upgrades, copy anything or register definitions.
ProteinSchemaComparisonResult protein_schema_compare_properties(
    const ProteinSchemaDefinitionProperty *, const ProteinSchemaDefinitionProperty *,
    uint32_t skip_type = 0, ProteinSchemaComparisonOptions = {});
struct ProteinSchemaDefinitionDeclaration {
  Id source = none;
  std::string_view effective_id;
  ProteinSchemaDeclarationStatus status = ProteinSchemaDeclarationStatus::unprocessed;
  ProteinSchemaDeclarationGate gate = ProteinSchemaDeclarationGate::not_evaluated;
  uint32_t flag_conflicts = 0;
  Id property = none, gate_conflict = none, alias = none;
  std::optional<ProteinSchemaIdentityAssignment> identity;
  // Retained factory projection, including rejected/unresolved candidates.
  std::shared_ptr<const ProteinSchemaDefinitionValue> candidate;
};
enum class ProteinSchemaDefinitionLookupStatus { found, missing, unresolved };
struct ProteinSchemaDefinitionLookup {
  ProteinSchemaDefinitionLookupStatus status = ProteinSchemaDefinitionLookupStatus::missing;
  Id property = none; // properties() history index, only when found
};
struct ProteinSchemaDefinitionOptions {
  uint32_t max_declarations = 1000000, max_property_history = 1000000;
  uint64_t max_cached_values = 1000000; // aggregate retained local values/choice rows
  uint32_t max_inheritance_depth = 256;
  ProteinSchemaValueOptions values;
  ProteinSchemaAliasOptions aliases;
};
// Algorithm profiles for observed native property iteration, not file-year
// detection. The older profile orders name bytes as signed char; the newer
// profile uses unsigned bytes. Equal names retain the current merge group.
enum class ProteinSchemaIterationProfile { reader_2017, reader_2026 };
struct ProteinSchemaIterationOptions {
  ProteinSchemaIterationProfile profile = ProteinSchemaIterationProfile::reader_2026;
  bool public_only = false, reverse = false;
};
// Immutable local XML acceptance and explicit parent-property merge. Reuses
// the value/identity/alias readers; owns document views and shares cached values.
// Actual property lookup scans ordinary/iterator/readonly containers, then
// expands one alias target. Replacements/moves retain inactive history rows.
// ready describes known declaration acceptance, not resolved numeric text or
// downstream DateTime/UUID/URL formats. Candidate projections retain their own
// conversion states. An uncertain acceptance stops inference; later XML stays
// available as unprocessed rows. Missing queries then return unresolved.
// Unknown factories are explicit unsupported rows and do not silently become
// complete definitions. Known diagnostic rejection paths allow later rows.
// No external IO, Base-name dependency solving, postload SchemaVersion or global
// registration is implied. Parent alias visibility during XML input is explicit;
// parent property copying happens only through with_inherited_parent().
class ProteinSchemaDefinitionIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaDefinitionIndex(std::shared_ptr<const Impl>);
  friend class ProteinSchemaDefinitionLoadIndex;
  friend class ProteinSchemaDefinitionState;
  friend struct ProteinSchemaReconciliationAccess;
public:
  explicit ProteinSchemaDefinitionIndex(const ProteinSchemaDocument &,
      const ProteinSchemaAliasIndex *visible_alias_parent = nullptr,
      ProteinSchemaDefinitionOptions = {},
      std::span<const ProteinSchemaAliasParentChange> parent_changes = {});
  const ProteinSchemaDocument &document() const noexcept;
  ProteinSchemaDefinitionStatus status() const noexcept;
  std::span<const ProteinSchemaDefinitionDeclaration> declarations() const noexcept;
  std::span<const ProteinSchemaAliasEntry> aliases() const noexcept;
  std::optional<ProteinSchemaAliasBinding> find_alias(std::string_view) const;
  std::vector<ProteinSchemaNamedAlias> enumerate_aliases(uint32_t max_aliases = 1000000) const;
  std::string_view uid() const noexcept;
  Id uid_source() const noexcept; // none if no successful UID assignment
  std::span<const ProteinSchemaDefinitionProperty> properties() const noexcept;
  // Active indexes in lexicographic ID order; not a claim of native iteration order.
  std::span<const Id> container(ProteinSchemaPropertyContainer) const;
  // Active actual-property history indexes in native merge order. Preserves
  // cross-container duplicates, excludes aliases and filters public flags only
  // after advancing the unfiltered merge. Reverse iteration has its own tie
  // order and is not simply a reversed forward result. No values are copied.
  // For a non-ready definition, this is its accepted prefix; consult status()
  // before treating the sequence as complete. The index owns referenced data.
  std::vector<Id> iteration(ProteinSchemaIterationOptions = {}) const;
  ProteinSchemaDefinitionLookup find(std::string_view) const;
  // Core direct-name lookup, without the public interface's one alias hop.
  ProteinSchemaDefinitionLookup find_actual(std::string_view) const;
  // Requires known acceptance in both indexes. Shares values/origins; retains
  // child values and merges flags as parent | (child & 0x180), even if flags now
  // describe a different value shape. Does not repeat local alias registration.
  ProteinSchemaDefinitionIndex with_inherited_parent(
      const ProteinSchemaDefinitionIndex &, ProteinSchemaDefinitionOptions = {}) const;
};

enum class ProteinSchemaPropertyField {
  identity, data, flags, label, constraint, choice, control
};
struct ProteinSchemaPropertyFieldSource {
  const ProteinSchemaDefinitionIndex *definition = nullptr;
  Id property = none;
};
struct ProteinSchemaPropertyTextValue {
  std::string_view value;
  ProteinSchemaPropertyFieldSource supplier;
  size_t ordinal = 0; // ordinal in the supplier's original factory projection
  // Present after a URI write: only this prefix of the original value is used.
  std::optional<size_t> prefix_length = std::nullopt;
};
struct ProteinSchemaPodPatch {
  size_t byte_offset = 0;
  uint32_t bits = 0; // explicit four-byte write, no indexed-row supplier
};
struct ProteinSchemaPodRead {
  std::optional<uint64_t> bits = std::nullopt;
  ProteinSchemaComparisonIssue issue = ProteinSchemaComparisonIssue::none;
};
enum class ProteinSchemaReferencePresence { absent, present, unresolved };
enum class ProteinSchemaPropertyCopyIssue {
  none, missing_value, unknown_layout, raw_layout_required, unknown_constraint
};
struct ProteinSchemaPropertyCopyResult;

// Immutable property state with separate target identity and data/metadata
// suppliers. Owns the indexed rows and their document views. Copying shares
// immutable payloads and flattens field ownership; it retains no state chains.
// Target class/ID/context stay fixed. Source flags/label replace the target;
// source bounds/Choice replace only when present, otherwise target refs remain.
// Array data carries the source's actual element type, even across array classes.
// Arbitrary cross-POD byte reinterpretation stays unresolved, never converted or
// reported as native rejection. This is a logical state operation, not product
// allocation/exception emulation, namespace registration or an index mutation.
class ProteinSchemaPropertyState {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaPropertyState(std::shared_ptr<const Impl>);
  friend struct ProteinSchemaStateAccess;
  friend struct ProteinSchemaReconciliationAccess;
public:
  explicit ProteinSchemaPropertyState(const ProteinSchemaDefinitionIndex &, Id property);
  // Initial target row, including its original flags/container/label. Use the
  // state accessors for current data/metadata. Includes inactive history rows.
  const ProteinSchemaDefinitionProperty &target() const noexcept;
  std::optional<ProteinSchemaRuntimeBinding> binding() const noexcept;
  // Supplier's factory projection, including its original class/default markers
  // and diagnostics. Its metadata is not the current state metadata. Consult
  // data_binding() for the actual layout, binding() for the fixed target class.
  // After URI/POD writes this remains the backing projection; text_value() and
  // pod_bits() return current values. Pointer equality alone is insufficient.
  const std::shared_ptr<const ProteinSchemaDefinitionValue> &data() const noexcept;
  std::optional<ProteinSchemaRuntimeBinding> data_binding() const noexcept;
  // Current string/string-Array values, including unassigned scalar empty
  // defaults. Null count means unavailable/nontext data, not an empty array.
  // Values and suppliers borrow this state's lifetime. Sparse URI overrides
  // share original strings and retain flat origins, never prior state chains.
  std::optional<size_t> text_value_count() const noexcept;
  std::optional<ProteinSchemaPropertyTextValue> text_value(size_t ordinal) const noexcept;
  bool has_text_overrides() const noexcept;
  // Current little-endian int32/double/color4 storage, including sparse writes.
  // Read 1..8 bytes; unknown/unsafe/non-POD requests retain an explicit issue.
  // Patches are flat explicit writes, not source XML rows. The backing supplier
  // describes original unmodified bytes; data() remains its factory projection.
  ProteinSchemaPodRead pod_bits(size_t byte_offset, uint32_t bytes) const;
  std::span<const ProteinSchemaPodPatch> pod_patches() const noexcept;
  ProteinSchemaPropertyFieldSource backing_supplier() const noexcept;
  // Opaque PropertyBase runtime control byte; all 21 known factory classes
  // initialize it to 1, including lists. It is not the array flag. Its full
  // semantic name is unresolved; this is not a file offset or a data conversion.
  std::optional<uint8_t> control_byte() const noexcept;
  // Mirrors the observed raw-byte setter without changing class, data or
  // metadata. Requires a known control layout; throws Error otherwise. Explicit
  // mutations have no indexed-row supplier. 2..255 retain raw instruction
  // inputs, not a claim that they are valid native C++ bool arguments.
  ProteinSchemaPropertyState with_control_byte(uint8_t) const;
  uint32_t flags() const noexcept;
  // Raw PropertyBase flags setter; retains class/data/control and does not
  // reshape Array storage or notify product owners. No indexed flags supplier
  // after an explicit write. Requires a known property layout, otherwise Error.
  ProteinSchemaPropertyState with_flags(uint32_t) const;
  std::string_view label() const noexcept;
  ProteinSchemaReferencePresence constraint_presence() const noexcept;
  // Candidate is also available when presence is unresolved; null when absent.
  const ProteinSchemaResolvedConstraint *constraint() const noexcept;
  const ProteinSchemaChoiceIndex *choice_table() const noexcept;
  // A supplier is an indexed row in this retained scope, not a global NWD ID.
  // Absent references, explicit flags writes and data with URI/POD overrides
  // have no single supplier. Consult text_value()/backing_supplier()/patches.
  // Flags rows without explicit writes can carry a
  // different flags_document/flags_source after inheritance.
  ProteinSchemaPropertyFieldSource supplier(ProteinSchemaPropertyField) const;
  ProteinSchemaPropertyCopyResult copied_from(const ProteinSchemaPropertyState &) const;
};
struct ProteinSchemaPropertyCopyResult {
  ProteinSchemaPropertyCopyIssue issue = ProteinSchemaPropertyCopyIssue::none;
  // Present only when all field rules can be applied. Unresolved conversion
  // diagnostics within a shared payload remain intact. No input is changed.
  std::optional<ProteinSchemaPropertyState> state;
};

struct ProteinSchemaSourceContext {
  ProteinSchemaReferencePresence presence = ProteinSchemaReferencePresence::absent;
  std::optional<uint64_t> word_d0 = std::nullopt, word_d8 = std::nullopt;
};
enum class ProteinSchemaFlagsRepairIssue { none, unknown_context, unknown_layout };
struct ProteinSchemaFlagsRepairResult {
  ProteinSchemaPropertyState source;
  ProteinSchemaFlagsRepairIssue issue = ProteinSchemaFlagsRepairIssue::none;
  bool written = false;
};
// Ordinary-source step after SchemaVersion skip: clears only0x800 for exact
// raw context words (0x100000003,3). No file-year or SchemaVersion inference.
ProteinSchemaFlagsRepairResult protein_schema_repair_source_flags(
    const ProteinSchemaPropertyState &, ProteinSchemaSourceContext);

enum class ProteinSchemaIntegerStatus { ready, rejected, unresolved };
enum class ProteinSchemaIntegerIssue {
  none, wrong_interface, unknown_layout, ordinal_out_of_range,
  raw_layout_required, unknown_value, unknown_choice, choice_value_missing
};
struct ProteinSchemaIntegerRead {
  ProteinSchemaIntegerStatus status = ProteinSchemaIntegerStatus::unresolved;
  ProteinSchemaIntegerIssue issue = ProteinSchemaIntegerIssue::none;
  // Rejected ordinal has the native nonthrowing-diagnostic default0. Null is
  // unresolved, never an implicit default. Bits preserve signed int32 exactly.
  std::optional<uint32_t> bits = std::nullopt;
};
struct ProteinSchemaIntegerWrite {
  ProteinSchemaPropertyState target;
  ProteinSchemaIntegerStatus status = ProteinSchemaIntegerStatus::unresolved;
  ProteinSchemaIntegerIssue issue = ProteinSchemaIntegerIssue::none;
  bool written = false;
};
// Typed Integer/Choice interfaces only, regardless of copied actual data Type.
// Arrays use actual element stride and the first4 bytes of stable POD storage;
// writes preserve remaining bytes/type/count. Choice validates its current table.
// No Array expansion, numeric conversion or product callbacks/exception replay.
ProteinSchemaIntegerRead protein_schema_get_integer(
    const ProteinSchemaPropertyState &, uint64_t ordinal = 0,
    ProteinSchemaComparisonOptions = {});
ProteinSchemaIntegerWrite protein_schema_set_integer(
    const ProteinSchemaPropertyState &, uint32_t bits, uint64_t ordinal = 0,
    ProteinSchemaComparisonOptions = {});

// wrong_name is retained for source compatibility; resolved aliases may have a
// different actual ID, so version helpers no longer emit it.
enum class ProteinSchemaVersionAccessIssue { none, lookup_unresolved, wrong_name, integer_unresolved };
struct ProteinSchemaVersionRead {
  std::optional<uint32_t> value = std::nullopt;
  ProteinSchemaVersionAccessIssue issue = ProteinSchemaVersionAccessIssue::none;
  bool defaulted = false;
  std::optional<ProteinSchemaIntegerRead> integer = std::nullopt;
};
// Caller supplies the result of the SchemaVersion interface lookup (actual
// property first, then one alias target). Its actual ID can differ. Null means
// known absent (default1), not an uncertain lookup or wrong typed interface.
ProteinSchemaVersionRead protein_schema_read_version(
    const ProteinSchemaPropertyState *, bool lookup_complete = true,
    ProteinSchemaComparisonOptions = {});
struct ProteinSchemaVersionCreation {
  std::string_view id = "SchemaVersion", label = "";
  uint32_t flags = 2, value_bits = 0;
};
enum class ProteinSchemaVersionFinalStatus { unchanged, finished, creation_required, unresolved };
struct ProteinSchemaVersionFinalResult {
  std::optional<ProteinSchemaPropertyState> target = std::nullopt;
  ProteinSchemaVersionFinalStatus status = ProteinSchemaVersionFinalStatus::unresolved;
  ProteinSchemaVersionAccessIssue issue = ProteinSchemaVersionAccessIssue::none;
  std::optional<ProteinSchemaIntegerWrite> integer = std::nullopt;
  std::optional<ProteinSchemaVersionCreation> creation = std::nullopt;
  bool write_requested = false, written = false;
};
// Final local step only when compatible && uint32 sourceVersion>targetVersion.
// Setter rejection does not revoke compatibility: finished can have written=false.
// Missing target returns an exact creation request; no property/namespace is
// created here. Actual creation/adoption still needs a scoped registry.
ProteinSchemaVersionFinalResult protein_schema_finalize_version(
    const ProteinSchemaPropertyState *, uint32_t source_version, uint32_t target_version,
    bool compatible = true, bool lookup_complete = true,
    ProteinSchemaComparisonOptions = {});

struct ProteinSchemaScopedVersionResult;
struct ProteinSchemaReflectedCreationResult;
struct ProteinSchemaMergeTailOptions;
struct ProteinSchemaMergeTailResult;
struct ProteinSchemaReflectedCreationOptions {
  ProteinSchemaDefinitionOptions definition;
  uint64_t max_generated_text_bytes = 64ull << 20; // retained ID/label history
};
// Immutable local definition state. Retains original indexed property identities
// and shares their cached payloads; sparse updates do not copy whole arrays or
// definitions. Container membership follows registration, not later flags writes.
// This is not a global registry or a namespace/descendant adoption operation.
class ProteinSchemaDefinitionState {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaDefinitionState(std::shared_ptr<const Impl>);
  friend class ProteinSchemaDefinitionGraph;
  friend struct ProteinSchemaReconciliationAccess;
  friend ProteinSchemaMergeTailResult protein_schema_finish_merge(
      const ProteinSchemaDefinitionState &, const ProteinSchemaDefinitionState &,
      uint32_t, uint32_t, bool, ProteinSchemaMergeTailOptions);
public:
  explicit ProteinSchemaDefinitionState(const ProteinSchemaDefinitionIndex &);
  // Copies and immutable updates preserve this scope identity. A fresh state
  // constructor creates a distinct scope even if its XML/cache is shared.
  bool same_identity(const ProteinSchemaDefinitionState &) const noexcept;
  // Opaque definition +b9 byte. XML alone does not establish its value. A
  // target-only property in finish_merge sets the SOURCE byte to1.
  std::optional<uint8_t> merge_marker_byte() const noexcept;
  ProteinSchemaDefinitionState with_merge_marker_byte(uint8_t) const;
  // Metadata snapshot including locally generated rows; property() supplies
  // current fields. Existing rows keep their original identity after creation.
  const ProteinSchemaDefinitionIndex &definition() const noexcept;
  ProteinSchemaDefinitionLookup find_actual(std::string_view) const;
  ProteinSchemaDefinitionLookup find(std::string_view) const;
  ProteinSchemaPropertyState property(Id row) const;
  // Applies the indexed container/alias inheritance rules, then carries each
  // active parent's and child's current property state onto the resulting row.
  // Preserves this scope identity and shared field suppliers/overlays; requires
  // both definitions to be ready. Flags on same-name child rows use the native
  // parent | (child & 0x180) merge.
  ProteinSchemaDefinitionState with_inherited_parent(
      const ProteinSchemaDefinitionState &,
      ProteinSchemaDefinitionOptions = {}) const;
  // Requires the same target identity at row, not a same-name foreign property.
  ProteinSchemaDefinitionState with_property(Id row, const ProteinSchemaPropertyState &) const;
  ProteinSchemaVersionRead read_version(ProteinSchemaComparisonOptions = {}) const;
  // On known absence, creates a distinct local scalar Integer: flags2, empty
  // label, exact int32 bits, no constraint/Choice, registration_create origin.
  // No XML synthesis or input mutation. Bounds limit generated history/value
  // growth; unknown lookup cannot create. Other property factories and global
  // propagation are outside this operation.
  ProteinSchemaScopedVersionResult finalize_version(
      uint32_t source_version, uint32_t target_version, bool compatible = true,
      ProteinSchemaComparisonOptions = {}, ProteinSchemaDefinitionOptions = {}) const;
  // Explicit ordered ordinary reflection insertions, not a declaration gate.
  // Uses each source's fixed class, current flags/data/field suppliers, target
  // scope context and default control1. Replaces only the selected container's
  // same-name row; aliases/other containers do not prevent creation. Unknown
  // copy layout/presence stops at a known completed prefix, not native rejection.
  // Metadata is built once per batch; values and flat overrides stay shared.
  // Caller handles source repair/SchemaVersion skip and receiver propagation.
  ProteinSchemaReflectedCreationResult create_reflected_properties(
      std::span<const ProteinSchemaPropertyState>,
      ProteinSchemaReflectedCreationOptions = {}) const;
  // Explicit local alias propagation only; no property/version/UID gates.
  ProteinSchemaDefinitionState copy_aliases_from(const ProteinSchemaDefinitionState &,
      ProteinSchemaAliasOptions = {}) const;
  // Local XML and runtime alias attempts, including rejected copied entries.
  std::span<const ProteinSchemaAliasEntry> alias_attempts() const noexcept;
};
struct ProteinSchemaScopedVersionResult {
  ProteinSchemaDefinitionState state;
  ProteinSchemaVersionFinalResult step;
  Id property = none; // lookup row, or new row; none if gate skipped/missing
  // Creation consumes step.creation and returns finished, written=true, and
  // target. integer stays absent because initialization is not a setter call.
  bool created = false;
};
struct ProteinSchemaReflectedCreation {
  size_t source_ordinal = 0;
  Id property = none, replaced = none;
  ProteinSchemaPropertyContainer container = ProteinSchemaPropertyContainer::ordinary;
};
struct ProteinSchemaReflectedCreationResult {
  ProteinSchemaDefinitionState state;
  std::vector<ProteinSchemaReflectedCreation> properties;
  // First unresolved source, or input size after complete application. No
  // constructor/data value is fabricated for this unprocessed source. Resource
  // exhaustion throws Error; this API does not emulate product exception unwind.
  size_t next_source = 0;
  ProteinSchemaPropertyCopyIssue issue = ProteinSchemaPropertyCopyIssue::none;
};

enum class ProteinSchemaMergeTailIssue {
  none, version_unresolved, target_iteration_unresolved, source_lookup_unresolved,
  aliases_unresolved
};
struct ProteinSchemaMergeTailOptions {
  ProteinSchemaIterationProfile profile = ProteinSchemaIterationProfile::reader_2026;
  ProteinSchemaComparisonOptions comparison;
  ProteinSchemaDefinitionOptions definition;
  ProteinSchemaAliasOptions aliases;
  uint32_t max_target_properties = 1000000;
};
struct ProteinSchemaMergeTailResult {
  ProteinSchemaDefinitionState source, target;
  ProteinSchemaVersionFinalResult version;
  Id version_property = none, first_target_only = none;
  uint64_t checked_target_properties = 0, alias_attempts = 0;
  bool compatible = true, version_created = false;
  ProteinSchemaMergeTailIssue issue = ProteinSchemaMergeTailIssue::none;
};
// Final local tail AFTER ordinary source-property processing: conditional
// target version write/create, first target-only name marking on source, then
// source->target aliases. 2017 scan allows one source alias hop; 2026 is direct.
// Setter/alias rejection does not revoke compatibility. Unresolved returns the
// established prefix; limits throw Error without mutating either input. Caller
// supplies original unsigned versions and prior compatibility. This does not
// perform full registration, source iteration, propagation or wire association.
ProteinSchemaMergeTailResult protein_schema_finish_merge(
    const ProteinSchemaDefinitionState &source, const ProteinSchemaDefinitionState &target,
    uint32_t source_version, uint32_t target_version, bool compatible = true,
    ProteinSchemaMergeTailOptions = {});

struct ProteinSchemaDefinitionRelation {
  Id parent = none;
  bool parent_known = true; // known none differs from an unresolved parent
  std::optional<uint64_t> order_key = std::nullopt;
};
struct ProteinSchemaDefinitionGraphNode {
  ProteinSchemaDefinitionState state;
  ProteinSchemaDefinitionRelation relation;
};
// Observed helper algorithms, not saved-file-year detection or a claim about
// the older global registrar. local_target does not enumerate a namespace.
enum class ProteinSchemaReceiverProfile { namespace_ancestors, local_target };
enum class ProteinSchemaReceiverOrder { unsigned_keys, graph_row };
struct ProteinSchemaReceiverOptions {
  ProteinSchemaReceiverProfile profile = ProteinSchemaReceiverProfile::namespace_ancestors;
  ProteinSchemaReceiverOrder order = ProteinSchemaReceiverOrder::unsigned_keys;
  bool namespace_complete = true;
  uint32_t max_namespace_entries = 1000000;
  uint64_t max_parent_edges = 1000000; // optimized unique edge reads, not DLL calls
};
enum class ProteinSchemaReceiverIssue {
  none, invalid_target, missing_node, unknown_parent, parent_cycle,
  namespace_unresolved, missing_order_key, duplicate_order_key
};
struct ProteinSchemaReceiverSelection {
  // Complete ordered selection only when issue==none. Otherwise these are
  // positively known receivers in graph-row order, not a native event prefix.
  std::vector<Id> receivers;
  ProteinSchemaReceiverIssue issue = ProteinSchemaReceiverIssue::none;
  Id issue_node = none, namespace_ordinal = none;
  uint64_t parent_edges = 0;
};
struct ProteinSchemaDefinitionPropagationOptions {
  ProteinSchemaReceiverOptions receivers;
  ProteinSchemaReflectedCreationOptions creation; // limits per receiver scope
  // Shared incremental limits for this propagation, in addition to scope limits.
  uint64_t max_new_properties = 1000000, max_new_cached_values = 1000000;
  uint64_t max_new_text_bytes = 64ull << 20;
  uint64_t max_receiver_history = 1000000; // copied old + new rows over receivers
};
struct ProteinSchemaDefinitionPropagationResult;
struct ProteinSchemaReconciliationOptions;
struct ProteinSchemaReconciliationResult;
enum class ProteinSchemaGraphAliasIssue {
  none, invalid_scope, scope_unresolved, missing_node, unknown_parent, parent_cycle
};
struct ProteinSchemaGraphAliasOptions {
  uint64_t max_parent_edges = 1000000; // logical reads; cached hits do not reread
  uint32_t max_aliases = 1000000;
  uint32_t max_cached_queries = 65536; // per composed operation; no global cache
};
struct ProteinSchemaGraphAliasLookup {
  std::optional<ProteinSchemaAliasBinding> binding = std::nullopt;
  Id scope = none, issue_scope = none; // owner is none in indexed snapshot mode
  ProteinSchemaGraphAliasIssue issue = ProteinSchemaGraphAliasIssue::none;
  uint64_t parent_edges = 0;
};
struct ProteinSchemaGraphPropertyLookup {
  ProteinSchemaDefinitionLookup property;
  ProteinSchemaGraphAliasLookup alias;
  bool alias_consulted = false;
};
struct ProteinSchemaScopedAlias {
  Id scope = none; // none when an indexed snapshot has no graph association
  ProteinSchemaNamedAlias alias;
};
struct ProteinSchemaGraphAliasEnumeration {
  // On an issue these are positively known entries, not a copyable native
  // enumeration: the native count has not completed.
  std::vector<ProteinSchemaScopedAlias> aliases;
  std::vector<Id> scopes = {}; // verified local-to-parent walk, including empty scopes
  ProteinSchemaGraphAliasIssue issue = ProteinSchemaGraphAliasIssue::none;
  Id issue_scope = none;
  uint64_t parent_edges = 0;
};
struct ProteinSchemaGraphAliasTransferOptions {
  ProteinSchemaGraphAliasOptions graph;
  ProteinSchemaAliasOptions aliases;
  uint64_t max_metadata_history = 1000000;
};
struct ProteinSchemaGraphAliasTransferResult;
// One row per scope identity; repeated enumeration uses the same graph-local Id.
// Equal UID/XML/name/cache never merges scopes. Topology is immutable and current
// definitions use sparse updates. Row IDs are meaningful only in this graph's
// identity lineage, never global NWD IDs or guessed native pointer addresses.
class ProteinSchemaDefinitionGraph {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaDefinitionGraph(std::shared_ptr<const Impl>);
public:
  explicit ProteinSchemaDefinitionGraph(
      std::span<const ProteinSchemaDefinitionGraphNode>, uint32_t max_nodes = 1000000);
  bool same_identity(const ProteinSchemaDefinitionGraph &) const noexcept;
  size_t node_count() const noexcept;
  ProteinSchemaDefinitionRelation relation(Id) const;
  const ProteinSchemaDefinitionState &definition(Id) const;
  ProteinSchemaDefinitionGraph with_definition(Id, const ProteinSchemaDefinitionState &) const;
  // Explicit graph-parent aliases; no inherited value copy or local replay.
  // definition(row) stays an indexed snapshot. Use the graph queries below
  // for runtime aliases. Immutable old graphs keep their former parent tables.
  bool aliases_follow_parents() const noexcept;
  ProteinSchemaDefinitionGraph with_alias_parents(bool enabled = true) const;
  ProteinSchemaGraphAliasLookup find_alias(Id, std::string_view,
      ProteinSchemaGraphAliasOptions = {}) const;
  ProteinSchemaGraphPropertyLookup find(Id, std::string_view,
      ProteinSchemaGraphAliasOptions = {}) const;
  ProteinSchemaGraphAliasEnumeration enumerate_aliases(Id,
      ProteinSchemaGraphAliasOptions = {}) const;
  ProteinSchemaGraphAliasTransferResult copy_aliases(
      Id source, Id target, ProteinSchemaGraphAliasTransferOptions = {}) const;
  // Includes target plus chains of enumerated descendants, including unenumerated
  // intermediate ancestors. Memoizes immutable parent walks; unrelated cycles
  // are not traversed. Null enumeration entries use none. Missing information
  // stays unresolved. unsigned_keys requires distinct supplied keys for multi-
  // receiver order; graph_row is an explicit deterministic library policy.
  ProteinSchemaReceiverSelection select_receivers(
      Id target, std::span<const Id> namespace_entries,
      ProteinSchemaReceiverOptions = {}) const;
  // Explicit reflected propagation over this fixed topology. Caller handles
  // ordinary missing-root lookup, SchemaVersion skip/source repair and complete
  // registrar gates. Groups sources per receiver so each metadata index is built
  // once, then returns source-major/receiver-order events. Known source prefixes
  // survive unresolved copies; uncertain selection applies nothing. Error budgets
  // leave input unchanged and do not emulate product exception unwind.
  ProteinSchemaDefinitionPropagationResult create_reflected_properties(
      Id target, std::span<const Id> namespace_entries,
      std::span<const ProteinSchemaPropertyState>,
      ProteinSchemaDefinitionPropagationOptions = {}) const;
  // Full local source-property loop and ordered tail on explicitly supplied
  // scope identities/topology. Global registry/adoption and wire mapping are
  // separate. See options/result below for unresolved boundaries and budgets.
  ProteinSchemaReconciliationResult reconcile_definition(
      Id source, Id target, std::span<const Id> namespace_entries,
      const ProteinSchemaReconciliationOptions &) const;
};
struct ProteinSchemaPropagatedProperty {
  size_t source_ordinal = 0;
  Id receiver = none, property = none, replaced = none;
  ProteinSchemaPropertyContainer container = ProteinSchemaPropertyContainer::ordinary;
};
enum class ProteinSchemaPropagationIssue { none, selection_unresolved, copy_unresolved };
struct ProteinSchemaDefinitionPropagationResult {
  ProteinSchemaDefinitionGraph graph;
  ProteinSchemaReceiverSelection selection;
  std::vector<ProteinSchemaPropagatedProperty> properties;
  ProteinSchemaPropagationIssue issue = ProteinSchemaPropagationIssue::none;
  ProteinSchemaPropertyCopyIssue copy_issue = ProteinSchemaPropertyCopyIssue::none;
  bool selection_evaluated = false;
  size_t next_source = 0;
  uint64_t new_cached_values = 0, new_text_bytes = 0;
  uint64_t receiver_history = 0;
};
struct ProteinSchemaGraphAliasTransferResult {
  ProteinSchemaDefinitionGraph graph;
  ProteinSchemaGraphAliasEnumeration source;
  ProteinSchemaGraphAliasLookup blocked;
  ProteinSchemaGraphAliasIssue issue = ProteinSchemaGraphAliasIssue::none;
  size_t next_alias = 0; // completed attempts; the unresolved one is absent
  uint64_t parent_edges = 0, metadata_history = 0;
  // source is the initial count/inventory; inputs are the actual completed
  // ordinal reads. They differ when appending to an ancestor shifts enumeration.
  std::vector<ProteinSchemaScopedAlias> inputs = {};
  std::optional<ProteinSchemaScopedAlias> blocked_input = std::nullopt;
};

// Native property compatibility over current state fields. Checks target type
// and skip_type, current bounds/Choice, raw control byte, fixed concrete class,
// then actual data. The control gate also applies to Reference/Texture.
// Arrays dispatch the left actual element comparator and use the right actual
// stride. Stable int32/double/color4 layouts are read lazily as little endian
// POD bytes; unsafe reads and mixed string ABI layouts stay unresolved. Does
// not compare flags/labels/IDs, register anything or treat equality as identity.
ProteinSchemaComparisonResult protein_schema_compare_property_states(
    const ProteinSchemaPropertyState *, const ProteinSchemaPropertyState *,
    uint32_t skip_type = 0, ProteinSchemaComparisonOptions = {});

enum class ProteinSchemaPropertyVersionStatus { compatible, incompatible, unresolved };
enum class ProteinSchemaPropertyVersionIssue {
  none, special_branch_required, type_mismatch, flags_mismatch, unit_mismatch,
  unknown_unit, unknown_layout, comparison_different, comparison_unresolved,
  copy_unresolved
};
struct ProteinSchemaPropertyVersionResult {
  // Known target state, including a control write before an unresolved step.
  // Inputs remain immutable; no guessed data copy is applied.
  ProteinSchemaPropertyState target;
  ProteinSchemaPropertyVersionStatus status = ProteinSchemaPropertyVersionStatus::unresolved;
  ProteinSchemaPropertyVersionIssue issue = ProteinSchemaPropertyVersionIssue::none;
  std::optional<ProteinSchemaComparisonResult> comparison = std::nullopt;
  ProteinSchemaPropertyCopyIssue copy_issue = ProteinSchemaPropertyCopyIssue::none;
  bool control_written = false, copy_attempted = false, copied = false;
};
// The ordinary existing-property version branch, after parent-override handling
// and context-specific source metadata repair. Explicit uint32 versions are
// supplied by the caller; this does not resolve definitions or read versions.
// Equal versions compare current states; different versions require type,
// full flags and (type7) raw unit-code equality, not component-count equality.
// An older source then preserves the target without comparing its data. A newer
// source syncs the raw control byte, compares and copies only if different.
// Special SchemaVersion/BaseSchema names and a URI target require their own
// branches and return unresolved. No lookup, URI upgrade, creation, propagation,
// namespace registration or product allocation/exception emulation is implied.
// Comparison budgets throw Error; unresolved results retain the known prefix.
ProteinSchemaPropertyVersionResult protein_schema_apply_ordinary_version(
    const ProteinSchemaPropertyState &source, const ProteinSchemaPropertyState &target,
    uint32_t source_version, uint32_t target_version,
    ProteinSchemaComparisonOptions = {});

// BaseSchema's target-first predicate: type, raw control, flags except bit8,
// then const-value dispatch. Ignores property bounds, still checks a Choice
// value's own table after its concrete class. Null differs even from null.
ProteinSchemaComparisonResult protein_schema_compare_base_properties(
    const ProteinSchemaPropertyState *target, const ProteinSchemaPropertyState *source,
    ProteinSchemaComparisonOptions = {});

enum class ProteinSchemaUriStatus { compatible, incompatible, unresolved };
enum class ProteinSchemaUriIssue {
  none, type_mismatch, unknown_context, flags_mismatch, unknown_layout,
  control_mismatch, count_mismatch, unavailable_value, raw_layout_required
};
struct ProteinSchemaUriContext {
  // Null word means known absent source context. False means not yet known;
  // only the flags-0x200 route needs it. Raw +d0 is not a SchemaVersion/year.
  bool source_context_complete = true;
  std::optional<uint64_t> source_context_word = std::nullopt;
};
struct ProteinSchemaUriResult {
  ProteinSchemaPropertyState target;
  ProteinSchemaUriStatus status = ProteinSchemaUriStatus::unresolved;
  ProteinSchemaUriIssue issue = ProteinSchemaUriIssue::none;
  uint64_t ordinal = 0; // first unresolved ordinal, or visited count on success
  std::vector<uint64_t> replaced_ordinals = {};
};
// Target-first URI workflow for nonnull current properties: type4, conditional
// context flags, control and count gates, then C-string prefix comparison.
// Equal prefixes retain full target storage; only nonrelative target/relative
// source writes the source prefix. Empty is nonrelative in both known profiles.
// Does not normalize paths, require equal concrete classes, copy metadata or
// invoke live product-owner notifications. Nonempty foreign string ABI stays
// unresolved; empty Arrays can finish without element access. Inputs immutable.
ProteinSchemaUriResult protein_schema_apply_uri(
    const ProteinSchemaPropertyState &source, const ProteinSchemaPropertyState &target,
    ProteinSchemaUriContext = {}, ProteinSchemaComparisonOptions = {});

enum class ProteinSchemaExistingPropertyStatus { compatible, incompatible, unresolved };
enum class ProteinSchemaExistingPropertyRoute {
  none, parent_check, parent_override, base_schema, ordinary_version,
  uri, schema_version_required,
  uri_required = uri, // retained enum spelling; URI is now an implemented route
  source_repair = 7
};
enum class ProteinSchemaExistingPropertyIssue {
  none, schema_version_required, parent_lookup_unresolved,
  parent_comparison_unresolved, parent_copy_unresolved, base_comparison_different,
  base_comparison_unresolved, uri_branch_required, unknown_version,
  ordinary_version_incompatible, ordinary_version_unresolved,
  uri_incompatible, uri_unresolved, source_repair_unresolved
};
struct ProteinSchemaExistingPropertyContext {
  // Borrowed for this call. Null means known absent, not an uncertain lookup.
  const ProteinSchemaPropertyState *source_parent_property = nullptr;
  bool parent_lookup_complete = true;
  // Needed only when the ordinary branch is reached. No implicit version1.
  std::optional<uint32_t> source_version = std::nullopt, target_version = std::nullopt;
  ProteinSchemaUriContext uri_context;
  // Omitted means caller already handled repair, preserving the separate URI
  // context contract. When supplied, repairs source and also supplies URI d0.
  std::optional<ProteinSchemaSourceContext> source_context = std::nullopt;
};
struct ProteinSchemaExistingPropertyResult {
  ProteinSchemaPropertyState target;
  ProteinSchemaExistingPropertyStatus status = ProteinSchemaExistingPropertyStatus::unresolved;
  ProteinSchemaExistingPropertyRoute route = ProteinSchemaExistingPropertyRoute::none;
  ProteinSchemaExistingPropertyIssue issue = ProteinSchemaExistingPropertyIssue::none;
  std::optional<ProteinSchemaComparisonResult> parent_comparison = std::nullopt;
  std::optional<ProteinSchemaComparisonResult> base_comparison = std::nullopt;
  std::optional<ProteinSchemaPropertyVersionResult> version = std::nullopt;
  std::optional<ProteinSchemaUriResult> uri = std::nullopt;
  std::optional<ProteinSchemaPropertyState> source = std::nullopt;
  std::optional<ProteinSchemaFlagsRepairResult> source_repair = std::nullopt;
  ProteinSchemaPropertyCopyIssue copy_issue = ProteinSchemaPropertyCopyIssue::none;
  bool copy_attempted = false, copied = false;
};
// Existing-property routing for actual-name properties. Skips SchemaVersion,
// optionally repairs source flags, then compares target to source's parent.
// Equal parent comparison copies current source to target before Base/URI/version
// routing. Otherwise BaseSchema and URI use their target-first workflows;
// ordinary properties use the version branch. Unknown parent lookup/comparison
// stops inference. Result owns its state and retains comparison/copy diagnostics.
// One aggregate comparison budget covers the parent and the subsequent branch.
// No lookup, final SchemaVersion write, property creation,
// propagation or complete namespace registration is implied.
ProteinSchemaExistingPropertyResult protein_schema_reconcile_existing_property(
    const ProteinSchemaPropertyState &source, const ProteinSchemaPropertyState &target,
    ProteinSchemaExistingPropertyContext = {}, ProteinSchemaComparisonOptions = {});

struct ProteinSchemaReconciliationOptions {
  ProteinSchemaIterationProfile profile = ProteinSchemaIterationProfile::reader_2026;
  ProteinSchemaSourceContext source_context;
  ProteinSchemaComparisonOptions comparison;
  ProteinSchemaDefinitionPropagationOptions propagation;
  ProteinSchemaAliasOptions aliases;
  ProteinSchemaGraphAliasOptions graph_aliases;
  uint32_t max_source_properties = 1000000, max_target_properties = 1000000;
  uint64_t max_events = 2000000;
  // All cloned metadata rows + generated rows, and sparse old/new update rows,
  // across affected scopes. Each scope is cloned/frozen at most once per call.
  uint64_t max_metadata_history = 1000000, max_state_history = 1000000;
};
enum class ProteinSchemaReconciliationStatus { compatible, incompatible, unresolved };
enum class ProteinSchemaReconciliationIssue {
  none, invalid_source, invalid_target, uid_unresolved, uid_mismatch,
  initial_version_unresolved, source_iteration_unresolved, source_repair_unresolved,
  target_lookup_unresolved, source_parent_unresolved, existing_unresolved,
  receiver_unresolved, copy_unresolved, source_receiver_overlap, tail_unresolved
};
enum class ProteinSchemaReconciliationRoute { schema_version_skip, existing, reflected };
struct ProteinSchemaReconciliationEvent {
  Id source_property = none, target_property = none;
  ProteinSchemaReconciliationRoute route = ProteinSchemaReconciliationRoute::existing;
  bool source_flags_written = false;
  std::optional<ProteinSchemaExistingPropertyResult> existing;
};
struct ProteinSchemaReconciliationResult {
  ProteinSchemaDefinitionGraph graph;
  ProteinSchemaReconciliationStatus status = ProteinSchemaReconciliationStatus::unresolved;
  ProteinSchemaReconciliationIssue issue = ProteinSchemaReconciliationIssue::none;
  std::optional<uint32_t> source_version, target_version; // initial tail versions
  std::vector<ProteinSchemaReconciliationEvent> events;
  std::vector<ProteinSchemaPropagatedProperty> created;
  std::optional<ProteinSchemaReceiverSelection> selection;
  std::optional<ProteinSchemaMergeTailResult> tail;
  ProteinSchemaPropertyCopyIssue copy_issue = ProteinSchemaPropertyCopyIssue::none;
  size_t next_source = 0; // completed prefix in the original source iteration
  uint64_t comparison_values = 0, comparison_text_bytes = 0;
  uint64_t metadata_history = 0, state_history = 0;
  uint64_t reflected_receiver_history = 0;
  uint64_t new_properties = 0, new_cached_values = 0, new_text_bytes = 0;
  uint64_t alias_parent_edges = 0;
  ProteinSchemaGraphAliasIssue alias_issue = ProteinSchemaGraphAliasIssue::none;
  Id alias_issue_scope = none;
  std::vector<ProteinSchemaScopedAlias> alias_inputs = {};
  std::optional<ProteinSchemaScopedAlias> alias_blocked_input = std::nullopt;
  // For source_receiver_overlap, created retains completed receivers before
  // this scope. Its replacement was not attempted; no merge tail was run.
  Id blocked_receiver = none;
};

enum class ProteinSchemaDefinitionLoadStatus {
  dependencies_resolved, pending_dependencies, unresolved
};
enum class ProteinSchemaDefinitionLoadRecordStatus {
  resolved, pending, duplicate, rejected, unresolved, unprocessed
};
enum class ProteinSchemaDefinitionLoadIssue {
  none, empty_base, uncertain_local_definition, incompatible_base,
  incompatible_version, uncertain_version, missing_common_text,
  incompatible_common_text
};
struct ProteinSchemaDefinitionLoadRecord {
  std::string_view uid, base;
  ProteinSchemaDefinitionLoadRecordStatus status = ProteinSchemaDefinitionLoadRecordStatus::unprocessed;
  ProteinSchemaDefinitionLoadIssue issue = ProteinSchemaDefinitionLoadIssue::none;
  Id canonical = none, parent = none, waiting_on = none, cycle = none;
  Id issue_property = none; // property history index in definition(), if known
  bool duplicate_was_pending = false, version_dimension_invalid = false;
  std::optional<int32_t> common_version; // ordinal0 read only by the root branch
};
enum class ProteinSchemaDefinitionLoadEventKind {
  default_property, rewrite_property, version_invalid_dimension,
  queued, resolved, duplicate, rejected, unresolved
};
struct ProteinSchemaDefinitionLoadEvent {
  ProteinSchemaDefinitionLoadEventKind kind = ProteinSchemaDefinitionLoadEventKind::unresolved;
  Id record = none, property = none, previous = none, related = none;
  std::string_view name; // requested name, possibly an alias of actual property
};
struct ProteinSchemaDefinitionLoadCycle {
  std::vector<Id> records; // cycle members in Base-following order; no closing repeat
};
enum class ProteinSchemaCommonRequirementStatus {
  matched,
  missing,
  flags_mismatch,
  unresolved
};
struct ProteinSchemaCommonRequirement {
  Id record = none, property = none;
  std::string_view name;
  uint32_t required_flags = 0; // compare actual flags & 0xe; not a type check
  ProteinSchemaCommonRequirementStatus status = ProteinSchemaCommonRequirementStatus::missing;
};
enum class ProteinSchemaDefinitionLoadLookupStatus { found, pending, missing, unresolved };
struct ProteinSchemaDefinitionLoadLookup {
  ProteinSchemaDefinitionLoadLookupStatus status = ProteinSchemaDefinitionLoadLookupStatus::missing;
  Id record = none; // canonical input index, only for found/pending
};
struct ProteinSchemaDefinitionLoadOptions {
  uint32_t max_sources = 100000, max_events = 1000000;
  uint64_t max_total_declarations = 1000000, max_total_property_history = 2000000;
  uint64_t max_total_cached_values = 1000000;
  ProteinSchemaDefinitionOptions definition;
};
// One explicit batch namespace. Inputs are cached local XML definition indexes,
// before explicit inheritance or a previous load's generated/rewritten values.
// Copies share their values/documents; input order controls admission. UID keys
// are exact strings. Both ready and pending duplicates retain the first identity;
// definition(duplicate) follows that canonical object's final snapshot.
// Applies post-XML SchemaVersion/CommonSchema values before named inheritance.
// Pending promotions preserve the native smallest-ready-UID order using reverse
// dependencies, without repeated whole-table scans. Cycles are derived diagnostics.
// Known empty-Base rejection continues admission. Uncertain semantics retain the
// processed prefix and stop later admission; input() still exposes every input.
// dependencies_resolved can coexist with rejected rows; inspect record statuses.
// Dependency readiness and the 17 direct-name CommonSchema flag checks do not
// assert global registration/compatibility. No file IO, cross-batch UID merging,
// automatic model/library scope construction or product callbacks are performed.
// Aggregate limits charge logical input rows and distinct output snapshots;
// inherited values are shared rather than charged as new cache allocations.
// All returned views/pointers live with this immutable index or its copies.
class ProteinSchemaDefinitionLoadIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;
public:
  explicit ProteinSchemaDefinitionLoadIndex(
      std::span<const ProteinSchemaDefinitionIndex>, ProteinSchemaDefinitionLoadOptions = {});
  ProteinSchemaDefinitionLoadStatus status() const noexcept;
  std::span<const ProteinSchemaDefinitionLoadRecord> records() const noexcept;
  const ProteinSchemaDefinitionIndex &input(Id record) const;
  // nullptr means this input was not admitted. Rejected/unresolved inputs may
  // expose a partial snapshot. Check records()[record].status before use.
  const ProteinSchemaDefinitionIndex *definition(Id record) const;
  ProteinSchemaDefinitionLoadLookup find_uid(std::string_view) const;
  std::span<const ProteinSchemaDefinitionLoadEvent> events() const noexcept;
  std::span<const Id> pending() const noexcept; // ordered by UID, not source ordinal
  std::span<const ProteinSchemaDefinitionLoadCycle> cycles() const noexcept;
  // Empty unless the canonical CommonSchema reached the ready namespace.
  std::span<const ProteinSchemaCommonRequirement> common_requirements() const noexcept;
};
// The global registrar's CommonSchema gate reads current property flags. It is
// separate from the load-time requirements snapshot and does not imply that the
// definition was accepted by the remaining recursive registration steps.
struct ProteinSchemaCommonRegistrationCheck {
  bool applicable = false; // UID must exactly equal "CommonSchema"
  std::vector<ProteinSchemaCommonRequirement> requirements;
  bool accepted = false; // true only when all 17 current-state checks match
};
ProteinSchemaCommonRegistrationCheck protein_schema_check_common_registration(
    const ProteinSchemaDefinitionState &);
enum class ProteinSchemaGlobalCoreStatus { present, null_core, unresolved };
struct ProteinSchemaGlobalNamespaceEntry {
  std::string_view uid;
  Id object = none; // manager/object identity supplied by the owning reader
  ProteinSchemaGlobalCoreStatus core = ProteinSchemaGlobalCoreStatus::unresolved;
  Id definition = none; // caller's schema-scope identity when known
};
enum class ProteinSchemaGlobalCreatorStatus { owns_object, empty, unresolved };
struct ProteinSchemaGlobalPendingCreatorEntry {
  std::string_view uid;
  Id creator = none; // creator identity; distinct from object and UID
  ProteinSchemaGlobalCreatorStatus state =
      ProteinSchemaGlobalCreatorStatus::unresolved;
  Id object = none;
  ProteinSchemaGlobalCoreStatus core = ProteinSchemaGlobalCoreStatus::unresolved;
  Id definition = none;
};
struct ProteinSchemaGlobalRegistryInput {
  Id manager = none;
  Id name_space = none;
  ProteinSchemaIterationProfile profile =
      ProteinSchemaIterationProfile::reader_2026;
  std::span<const ProteinSchemaGlobalNamespaceEntry> namespace_entries;
  std::span<const ProteinSchemaGlobalPendingCreatorEntry> pending_creators;
  bool namespace_complete = true, pending_complete = true;
};
struct ProteinSchemaGlobalRegistryOptions {
  uint32_t max_entries = 1000000;
  uint64_t max_uid_bytes = 64ull << 20;
};
enum class ProteinSchemaGlobalLookupStatus {
  namespace_object,
  namespace_null_core,
  pending_object,
  pending_empty_creator,
  pending_null_core,
  missing,
  unresolved
};
struct ProteinSchemaGlobalLookup {
  ProteinSchemaGlobalLookupStatus status =
      ProteinSchemaGlobalLookupStatus::unresolved;
  Id manager = none, name_space = none;
  Id entry = none, creator = none, object = none, definition = none;
};
enum class ProteinSchemaGlobalRegistryUpdateStatus {
  adopted,
  disposed,
  already_in_namespace,
  creator_missing,
  identity_mismatch,
  unresolved
};
struct ProteinSchemaGlobalRegistryUpdateResult;
// Immutable per-manager view. Namespace and pending-creator indexes remain
// separate; a namespace hit with null Core suppresses pending fallback. Input
// UID bytes are copied, including embedded NULs. Lookup is O(log N), preserving
// the selected reader's UTF-8 byte comparator; IDs are opaque caller identities.
class ProteinSchemaGlobalRegistry {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  explicit ProteinSchemaGlobalRegistry(std::shared_ptr<const Impl>);
public:
  explicit ProteinSchemaGlobalRegistry(
      const ProteinSchemaGlobalRegistryInput &,
      ProteinSchemaGlobalRegistryOptions = {});
  Id manager_identity() const noexcept;
  Id namespace_identity() const noexcept;
  ProteinSchemaGlobalLookup lookup(std::string_view uid) const;
  // Moves only the named, known pending creator/object into this manager's
  // complete Namespace. All supplied identities must match the pending row.
  ProteinSchemaGlobalRegistryUpdateResult adopt_pending(
      std::string_view uid, Id creator, Id object, Id definition) const;
  // Disposes only the named creator identity. Namespace lookup shadowing does
  // not redirect disposal to another object with the same UID.
  ProteinSchemaGlobalRegistryUpdateResult dispose_pending(
      std::string_view uid, Id creator) const;
};
struct ProteinSchemaGlobalRegistryUpdateResult {
  std::optional<ProteinSchemaGlobalRegistry> registry;
  ProteinSchemaGlobalRegistryUpdateStatus status =
      ProteinSchemaGlobalRegistryUpdateStatus::unresolved;
  Id manager = none, name_space = none, creator = none, object = none,
     definition = none;
  bool namespace_inserted = false, creator_consumed = false,
       owner_released = false;
};
// Index one immutable graph once. It must outlive the index and returned views.
// Connection slots and URI ordinals retain their original property scope.
// No shader-role inference or runtime conversion to JSON is performed.
class ProteinGraphIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  explicit ProteinGraphIndex(const ObjectGraph &, Id graph_id = 0);
  const ObjectGraph &graph() const;
  std::span<const ProteinConnection> connections(Id owner) const;
  std::span<const ProteinUriSlot> uris(Id owner) const;
  const ProteinUriSlot &uri(Id owner, Id property, Id ordinal) const;
  std::vector<ProteinReachableAsset> reachable(Id root) const;
};
struct Appearance {
  uint32_t flags = 0;
  Id material = none, asset = none;
  std::array<uint32_t, 4> overrides{};
  std::optional<uint32_t> legacy_discarded_enum; // pre405 bit2 without bit8
  bool legacy_face_mode_default =
      false; // pre405 bit8 without bit2: native 0x1b01
  // Raw flags and words above remain available, including unknown bits.
  constexpr uint32_t loaded_flags() const {
    return flags & ~(material == none ? 1u : 0u) & ~(asset == none ? 32u : 0u);
  }
  constexpr std::optional<bool> protein_transparent() const {
    if (flags & 64) return overrides[0] != 0;
    return {};
  }
  constexpr std::optional<bool> lighting_enabled() const {
    if (flags & 2) return overrides[1] != 0;
    return {};
  }
  constexpr std::optional<uint32_t> shade_model() const {
    if (flags & 4) return overrides[2];
    return {};
  }
  constexpr std::optional<uint32_t> polygon_mode() const {
    if (flags & 8) return legacy_face_mode_default ? 0x1b01u : overrides[3];
    return {};
  }
  constexpr bool no_vertex_color() const { return flags & 16; }
  constexpr bool not_physical() const { return flags & 128; }
};
struct LegacyAppearanceObject {
  Id owner = none;
  uint64_t excluded_fields = UINT64_MAX; // zero bits select serialized fields
  std::array<Id, 2> materials{none, none};
  std::optional<uint32_t> saved_boolean, saved_enum;
};
// Decoded shape word at read time. Both instance and shape flags retain
// the serialized word. Instance::bits is a separate field.
struct FragmentFlags {
  uint32_t value = 0;
  constexpr bool solid() const { return value & 2u; }
  constexpr bool geometry_unnormalized() const { return value & 4u; }
  constexpr bool geometry_reversed() const { return value & 0x10u; }
  constexpr bool transform_reverses() const { return value & 0x20u; }
  constexpr bool highlighted() const { return value & 0x40u; }
  constexpr bool fragment_internal() const { return value & 0x80u; }
  constexpr bool item_internal() const { return value & 0x20000u; }
  constexpr bool has_internal_frame() const {
    return fragment_internal() || item_internal();
  }
  constexpr bool has_auxiliary_transform() const {
    return fragment_internal() && item_internal();
  }
  // Packed appearance index, distinct from Instance::appearance.
  constexpr uint32_t appearance_index() const { return (value >> 18) & 1023u; }
  // Only used when there is no explicit run transform.
  constexpr bool origin_fallback() const { return value & 0x40000000u; }
};
constexpr FragmentFlags fragment_flags(uint32_t raw, uint32_t version) {
  uint32_t flags;
  if (version < 88) {
    // The old four-bit appearance field occupied bits 24..27.
    flags = raw & (version < 69 ? 0x40043fffu : 0x60003f6fu);
    flags |= ((raw >> 24) & 15u) << 18;
    if (version < 27)
      flags &= ~0x40000000u;
    if (version < 65)
      flags &= ~2u;
  } else {
    flags = raw & 0x6ffd3fffu;
    if (version < 243)
      flags &= ~0x80u;
  }
  if (flags & 0x20000000u)
    flags = (flags & ~0x20000000u) | 0x20000u;
  return {flags};
}
struct Instance {
  Id path = none, geometry_reference = none, transform = none,
     appearance = none, auxiliary_transform = none;
  uint32_t flags = 0, primitive_count = 0, bits = 0;
  double precision = 0;
};
// Direct fragment classification. The saved bitfield is independent of
// the shape flag word and can describe several primitive types at once.
struct PrimitiveTypes {
  uint8_t mask = 0;
  constexpr bool surfaces() const { return mask & 1; }
  constexpr bool lines() const { return mask & 2; }
  constexpr bool points() const { return mask & 4; }
  constexpr bool snap_points() const { return mask & 8; }
  constexpr bool text() const { return mask & 16; }
};
constexpr PrimitiveTypes primitive_types(uint32_t bits, uint32_t version) {
  if (version < 10)
    return {1}; // legacy default, not inferred from the geometry object
  const auto text = version >= 96 ? ((bits >> 3) & 16u) : 0u;
  return {static_cast<uint8_t>(((bits >> 2) & 15u) | text)};
}
struct LegacyGeometryNodeFields {
  std::array<double, 6> bounds{};
  uint32_t primitive_count = 0;
};
// Saved previous box and count on type 22/99 nodes before version 31.
std::optional<LegacyGeometryNodeFields>
legacy_geometry_node_fields(const Object &) noexcept;
struct MetadataGeometryResult {
  Reference geometry_reference; // nullable, local to the containing graph
  std::array<double, 6> bounds{};
  uint32_t primitive_count = 0, flags = 0;
  std::optional<uint32_t> checksum_present_word; // before version 79
  uint32_t primitive_types_word = 0;
  constexpr PrimitiveTypes types() const {
    return {static_cast<uint8_t>(primitive_types_word)};
  }
};
// Type 71 (ExGeometryAttribute). Never rewrites the referenced checksum.
std::optional<MetadataGeometryResult>
metadata_geometry_result(const Object &) noexcept;
struct AuxiliaryTransform {
  uint32_t type =
      0; // 0 affine + orientation, 1 translation, 2 translation + XYZW
  std::array<double, 12> values{}; // native order, unused entries zero
  bool orientation = false;        // type 0 reverses the orientation when true
  uint32_t orientation_word = 0;   // original Boolean word, type 0 only
};
enum class GeometryShapePath { object, ordinal, link };
struct GeometryShapeObject {
  Id owner = none, path_object = none, transform = none, appearance = none,
     geometry_reference = none, auxiliary_transform = none;
  GeometryShapePath path_encoding = GeometryShapePath::object;
  uint32_t path_reference = UINT32_MAX; // raw ordinal/link, not a resolved path
  uint32_t primitive_count = 0, bits = 0, flags = 0;
  double precision = 0;
};
struct GeometryAuxiliaryObject {
  Id owner = none; // shape owner; table index is distinct from graph object ID
  AuxiliaryTransform fields;
};
enum class InlinePathStatus { empty, no_exact_match, unique, ambiguous };
struct InlinePathBinding {
  Id owner = none; // Path44/RunPath73 object in partition graph0
  InlinePathStatus status = InlinePathStatus::empty;
  uint32_t offset = 0, count = 0; // range in path_candidates
};
enum class InlineShapePathStatus {
  null_path,
  empty_path,
  different_root,
  non_geometry_terminal,
  no_link,
  context_required,
  links_not_ready,
  resolved
};
struct InlineShapeBinding {
  Id owner = none, path_binding = none; // null saved path stays none
  Id path = none; // resolved Model.paths ID, never a spatial occurrence ID
  InlineShapePathStatus status = InlineShapePathStatus::null_path;
};
struct InlineSpatialRoot {
  Id partition = none, occurrence = none; // null spatial root stays none
};
struct InlinePartitionIndex {
  // Candidate IDs index Model.paths. Equal node sequences may describe more
  // than one occurrence; no arbitrary winner is selected. Ranges are shared.
  // Exact complete root-to-node sequences only, not native FindLink's runtime
  // search/fallback policy. No-exact-match does not establish a corrupt path.
  std::vector<Id> path_candidates;
  std::vector<InlinePathBinding> path_bindings;
  // Read-time shape binding has a root/geometry-terminal gate. For a valid
  // full path, native link search selects its first preorder occurrence;
  // candidates remain available even when more than one occurrence matches.
  std::vector<InlineShapeBinding> shape_bindings;
  // Separate occurrence domain, preserving spatial child slots and DAG reuse.
  // Path.object indexes graph0; Path.parent indexes spatial_occurrences.
  std::vector<Path> spatial_occurrences;
  std::vector<InlineSpatialRoot> spatial_roots;
};
struct InlineObjectBinding {
  Id owner = none, value = none; // graph0 identity -> corresponding Model table
};
struct InlineFragmentSlot {
  Id source_slot = none; // LegacyPartitionRecord::shapes, before skipping nulls
  Id instance = none;    // Model::instances, none for an unbound shape
};
struct InlineModelProjection {
  std::vector<InlineObjectBinding> geometries, geometry_references, transforms,
      materials, appearances, assets, instances;
  // These old appearance fields remain in graph0's geometry arena rather
  // than being guessed into modern appearance flags/overrides.
  std::vector<Id> legacy_appearance_fields;
  // Ranges in legacy_partitions order. Repeated shape references keep slots.
  std::vector<uint32_t> fragment_offsets;
  std::vector<InlineFragmentSlot> fragment_slots;
  // Parallel to spatial_occurrences, none for a group or an unbound shape.
  std::vector<Id> spatial_instances;
  // Before stream 5, indexed by Model::geometries. Empty if unknown or
  // dependent on unspecified display options. Zero is a valid key.
  std::vector<std::optional<uint32_t>> runtime_checksums;
  // Before stream 5, indexed by Model::paths. First runtime instance,
  // or none when the path is empty or its first fragment is uncertain.
  std::vector<Id> first_instances;
  // Allocated only for display-dependent models with unspecified options.
  // For each geometry, index by InlineDisplayOptions::index(). An invariant
  // key in runtime_checksums takes precedence over these alternatives.
  using DisplayKeys = std::array<std::optional<uint32_t>, 4>;
  std::vector<DisplayKeys> display_checksums;
  std::optional<InlineDisplayOptions> selected_display;
  std::optional<uint32_t> checksum(Id geometry,
                                   InlineDisplayOptions display) const {
    if ((selected_display && display.index() != selected_display->index()) ||
        geometry >= runtime_checksums.size())
      return {};
    if (runtime_checksums[geometry] || geometry >= display_checksums.size())
      return runtime_checksums[geometry];
    return display_checksums[geometry][display.index()];
  }
};
// Separate fragment streams in versions 28..31 use ordinal IDs. Each
// candidate is a Model.paths occurrence, never an object or wire ID.
struct FragmentOrdinal {
  uint32_t offset = 0, count = 0; // range in path_candidates
};
struct LegacyFragmentTable {
  std::vector<Id> instance_ordinals; // in instance slot order, even without metadata
  std::vector<FragmentOrdinal> ordinals;
  std::vector<Id> path_candidates; // shared ranges, first in source child order
  // Version 28 explicit paths in hierarchy graph object IDs, including root.
  std::vector<uint32_t> node_offsets; // one more offset than paths
  std::vector<Id> nodes;
  uint32_t first_array_size = 0; // serialized count, including nulls
  std::optional<uint32_t> compact_frags_once_word; // v28, nonzero means true
  bool has_second_array = false; // a zero count may also represent padding
  bool hierarchy_loaded = false;
  bool run_paths_present = false;
};
struct GeometryCompression {
  uint32_t flags = 0;
  uint8_t normal_precision = 0, color_precision = 0,
          texture_coordinate_precision = 0;
  float coordinate_precision = 0;
  // Raw byte at offset 7 in version-26+ compression records. Native code
  // consumes it as reserved; its value is retained without interpretation.
  std::optional<uint8_t> reserved_byte;
};
// Separate fragment arrays only. Repeated references have their own
// Model.instances IDs but share the defining instance and object number.
struct FragmentAlias {
  Id instance = none, definition = none;
};
struct FragmentSource {
  Id wire_id = none;    // object number in this fragment stream
  Id definition = none; // Model.instances index of the original definition
  Id position = none;   // serialized position, including nulls across arrays
  Id array = 0, index = none; // zero-based array and position within it
};
// One entry per logical page declared by the hierarchy. Page i owns
// graph 2+i even if its payload cannot be read.
struct PropertyPage {
  enum class Status { unavailable, decoded, unsupported, failed };
  Id count = 0; // attribute slots, including nulls and repeated references
  uint64_t offset = 0, compressed_bytes = 0, decoded_bytes = 0;
  Status status = Status::unavailable;
  std::string diagnostic;
};
struct PagedMetadata {
  Id hierarchy_block = none, properties_block = none;
  uint32_t root_wire_id = 0; // original hierarchy object number
  std::optional<uint32_t> run_paths_word; // stored from version 30
  std::optional<uint32_t> property_prefix; // raw four-byte prefix, not a count
  std::vector<PropertyPage> pages;
  bool missing_partition = false;
  uint64_t unavailable_slots = 0;
  uint32_t failed_pages = 0;
  std::string property_diagnostic; // missing or invalid page directory
  bool properties_complete() const noexcept {
    return property_diagnostic.empty() && unavailable_slots == 0 &&
           failed_pages == 0;
  }
};
struct Model {
  std::string name;
  std::vector<Id> schema_references; // Scene.schemas indices; none for null
  std::vector<Geometry> geometries;
  std::vector<GeometryReference> geometry_references;
  std::vector<Transform> transforms;
  std::vector<AuxiliaryTransform> auxiliary_transforms;
  std::vector<Material> materials;
  std::vector<Asset> assets;
  std::vector<Appearance> appearances;
  std::vector<Instance>
      instances; // modern fragment slots (including repeats); old inline models
                 // project each bound shape object once; see inline_projection
  std::vector<ObjectGraph>
      graphs; // 0 partition, 1 hierarchy, 2+ property pages
  std::vector<Path> paths;
  Id hierarchy_graph = 1; // inline old logical nodes share partition graph0
  std::shared_ptr<const InlinePartitionIndex> inline_partition;
  std::shared_ptr<const InlineModelProjection> inline_projection;
  ObjectGraph
      shared_nodes; // text styles and other shared resources, own ID space
  uint64_t property_attribute_count = 0, source_transform_count = 0;
  int linear_units = -1;
  double meters_per_unit = 0;
  bool raw_coordinates = false;
  unsigned normal_bits = 0;
  // Saved source configuration; absent when this model has no config block.
  // The standalone raw_coordinates/normal_bits fields retain their existing
  // decoded/override behavior.
  std::optional<GeometryCompression> geometry_compression;
  std::shared_ptr<const LegacyFragmentTable> legacy_fragments;
  // Separate streams (28+). Sorted zero-based positions in the serialized
  // arrays, concatenated before nulls are skipped for the native slot table.
  std::vector<Id> null_fragment_positions;
  uint32_t fragment_version = 448; // source format, modern for synthetic models
  // Object in the separate hierarchy graph referencing the partition root.
  Id hierarchy_root_alias = none;
  std::vector<Id> fragment_wire_ids; // parallel to separate-stream instances
  std::vector<FragmentAlias> fragment_aliases; // sorted by instance
  // No value for inline/generated models or out-of-range IDs. Null array
  // entries have positions but no corresponding instance.
  std::optional<FragmentSource> fragment_source(Id instance) const;
  std::optional<Id> instance_at_fragment_position(Id position) const;
  // Present after decoding a separate logical hierarchy, including partial
  // metadata. With no partition, path 0 names only the hierarchy root slot.
  std::shared_ptr<const PagedMetadata> paged_metadata;
  bool missing_partition() const noexcept {
    return paged_metadata && paged_metadata->missing_partition;
  }
};
constexpr FragmentFlags fragment_flags(const Model &model, const Instance &i) {
  return fragment_flags(i.flags, model.fragment_version);
}
constexpr PrimitiveTypes primitive_types(const Model &model, const Instance &i) {
  return primitive_types(i.bits, model.fragment_version);
}
enum class MetadataProteinMaterialAssetMatchKind {
  graph_object_identity,
  exact_json_content
};
// A type-200 Protein material attribute may point to a legacy type-182 object
// or a current type-185 JSON object. This view reports exact graph/object
// identity candidates for 182 and exact JSON-content candidates for 185;
// equal JSON does not establish shared object identity. Candidate order
// follows Model::assets and duplicates are kept.
struct MetadataProteinMaterialAssetCandidates {
  Reference attribute; // graph/object containing the type-200 attribute
  Reference serialized_asset; // original version-scoped target
  MetadataProteinMaterialAssetMatchKind match_kind =
      MetadataProteinMaterialAssetMatchKind::exact_json_content;
  std::vector<Id> assets; // candidate indices in Model::assets; may be empty
  struct Owner {
    Reference object; // object whose attributes contain this material attribute
    Id attribute_ordinal = none;
    std::vector<Id> paths; // Model.paths IDs for hierarchy-graph owners
  };
  std::vector<Owner> owners; // one entry per direct attribute edge
};
// Batch-indexes core asset JSON once, then scans the metadata graphs. Returns
// one record per non-null type-200 reference to a valid version-scoped type-182
// or type-185 object. Type 182 uses exact graph/object identity only when that
// identity is also present in Asset::protein; type 185 uses exact JSON content.
// Unmatched targets remain available in the raw graph. Direct owner edges and
// matching hierarchy path IDs are retained; instances remain in Model.instances
// and refer to those paths without being copied.
std::vector<MetadataProteinMaterialAssetCandidates>
metadata_protein_material_asset_candidates(const Model &);
struct Timing {
  double container_ms = 0, geometry_ms = 0, instances_ms = 0, metadata_ms = 0,
         viewpoints_ms = 0, resources_ms = 0, total_ms = 0;
};
struct Camera {
  uint32_t projection = 0; // 0=perspective, 1=orthographic
  std::array<double, 3> position{};
  std::array<double, 4> orientation{}; // XYZW
  // Aspect, height/angle, near, far, then version >=425 up/right offset
  // factors.
  std::array<double, 6> parameters{};
  bool offset_factors_present = false;
  double aspect_ratio() const noexcept { return parameters[0]; }
  // Full vertical angle in radians for perspective; full height for
  // orthographic.
  double height_field() const noexcept { return parameters[1]; }
  double near_distance() const noexcept { return parameters[2]; }
  double far_distance() const noexcept { return parameters[3]; }
  // Fractions of the vertical/horizontal extent, respectively. Absence is
  // different from a stored zero. Raw parameters remain available unchanged.
  std::optional<double> up_offset_factor() const noexcept {
    return offset_factors_present ? std::optional<double>(parameters[4])
                                  : std::nullopt;
  }
  std::optional<double> right_offset_factor() const noexcept {
    return offset_factors_present ? std::optional<double>(parameters[5])
                                  : std::nullopt;
  }
};
// Returns a transformed copy using a caller-supplied column-major affine matrix
// in the camera's coordinate units. The stored XYZW components are used as-is;
// the composed pose is decomposed into a proper rotation. Orthographic height,
// near and far distances use the mean absolute principal scale; perspective
// parameters, aspect and offset-factor presence/values are retained. Throws
// Error for nonfinite matrix/pose components, non-affine matrices, singular or
// numerically unreliable poses, or nonfinite transformed distances. Does not
// infer NWF/world placement.
Camera transformed_camera(const Camera &, const std::array<double, 16> &);
// Secondary fields retain their serialization order; see docs/FORMAT.md.
struct ViewFields {
  std::vector<uint32_t> integers;
  std::vector<double> numbers;
  std::vector<std::string> strings;
};
struct ViewpointRenderSettings {
  // Saved viewpoint settings, separate from the Camera near/far parameters.
  double near_distance = 0, far_distance = 0;
  // Distance types: 0=fixed, 1=constrained, 2=automatic.
  uint32_t near_distance_type = 0, far_distance_type = 0;
  // 0=mask, 1=fill, 2=preserve vertical, 3=preserve horizontal, 4=overscan.
  uint32_t image_fit = 0;
  double horizontal_scale = 0, aperture_diameter = 0, shutter_speed = 0;
};
struct ViewpointState {
  std::optional<std::array<double, 3>> world_up;
  std::optional<double> focal_distance, linear_speed, angular_speed;
  // tool preserves modern identifiers and converts pre-120 identifiers.
  std::optional<uint32_t> serialized_tool, tool;
  std::optional<std::array<double, 2>> tilt_limits;
  std::optional<uint32_t> lighting;
  // 0=full, 1=preview, 2=shaded, 3=wireframe, 4=hidden line.
  std::optional<uint32_t> render_style;
  std::optional<uint32_t> primitives;
  std::optional<double> preferred_fov;
  // Always serialized from version425, independently of the parts mask.
  std::optional<ViewpointRenderSettings> render_settings;
};
struct ViewerState {
  double radius = 0, height = 0, actual_height = 0, eye_height_offset = 0;
  // Borrowed from CurrentView::viewer; invalidated by mutation/destruction.
  // nullopt is a stored NULL; an empty string_view is a stored empty string.
  std::optional<std::string_view> avatar;
  uint32_t camera_mode =
      0; // 0=first person, 1=third person; retains unknown codes
  double first_to_third_angle = 0, first_to_third_distance = 0;
  double first_to_third_param = 0; // multiplier of first_to_third_distance
  bool first_to_third_correction = false, collision_detection = false,
       gravity = false;
  // Stored from version50 and version55, respectively; never invented defaults.
  std::optional<double> gravity_value, terminal_velocity;
  std::optional<bool> auto_crouch;
  // Applies an explicit signed scale to dimensions, third-person distance,
  // gravity value and terminal velocity. Angles and the multiplier stay intact.
  // Preserves missing fields; does not infer a project transform or run
  // physics.
  ViewerState scaled(double factor) const noexcept;
};
struct LegacyClipPlane {
  bool enabled = false;
  double distance = 0;
  std::array<double, 3> normal{};
  double legacy_value = 0; // retained field discarded by investigated loaders
};
struct ClipPlaneFrame {
  uint32_t state =
      0; // 0=default, 1=enabled, 2=disabled; preserves unknown codes
  std::array<double, 3> location{}, direction{}, x_direction{};
};
struct ClipPlane {
  uint32_t alignment = 0; // raw alignment identifier
  // Version116 replaces the legacy plane equation with a surface frame.
  // Vectors are saved values, without loader normalization or
  // orthogonalization.
  std::variant<LegacyClipPlane, ClipPlaneFrame> value;
};
struct ClipBounds {
  std::array<double, 3> min{}, max{};
};
struct ClipSettings {
  bool linked = false;
  int32_t current_plane = 0;
  ClipBounds range; // Empty default before version 18, separate from the box.
  // Stored from version107, independent of the selected mode.
  std::optional<uint32_t> mode; // 0=planes, 1=box; preserves unknown codes
  std::optional<bool> enabled;
  std::optional<ClipBounds> box;
  // Stored from version118. XYZW, not normalized or replaced with identity.
  std::optional<std::array<double, 4>> box_orientation;
  bool selection_present = true; // linked and current_plane from version 5
  bool range_present = true;     // range from version 18
};
// Interpret saved clip arrays, including those on AnimationKeyFrame.
// No allocation or normalization; inconsistent arrays throw Error.
ClipPlane clip_plane_fields(const ViewFields &, uint32_t wire_version);
ClipSettings clip_settings_fields(const ViewFields &, uint32_t wire_version);
// Loaded geometry, separate from the serialized ClipPlaneFrame and optional
// ClipSettings. All axes are retained, including degenerate/left-handed frames.
struct SurfaceFrame {
  std::array<double, 3> location{}, x{}, y{}, z{};
};
struct ClipBoxState {
  ClipBounds box, range;
  std::array<double, 4> orientation{0, 0, 0, 1};
};
// Explicit implementation generation, not inferred from the saved wire version.
enum class ClipLoadProfile { reader_2017, reader_2026 };
struct LoadedClipPlane {
  uint32_t state = 0, alignment = 0;
  SurfaceFrame frame;
};
struct LoadedClipSet {
  std::array<LoadedClipPlane, 6> planes;
  bool linked = false, enabled = false;
  int32_t current_plane = 0;
  uint32_t mode = 0;
  ClipBoxState bounds;
  std::array<double, 16> box_transform{1, 0, 0, 0, 0, 1, 0, 0,
                                       0, 0, 1, 0, 0, 0, 0, 1};
  // Provenance of loading repairs/defaults, retained through transformations.
  ClipLoadProfile profile = ClipLoadProfile::reader_2017;
  uint32_t wire_version = 0;
  bool box_reset = false, orientation_defaulted = false,
       orientation_nan_reset = false;
  bool box_defaulted = false;
  // Implicitly one in versions 0..4. From version 5, the actual count word.
  uint32_t serialized_plane_count = 6;
};
struct ClipPlaneEquation {
  std::array<double, 3> normal{};
  double distance = 0; // dot(normal, position) = distance
  uint32_t slot = 0; // source plane index or box-face index, never compacted ID
};
struct ActiveClipPlanes {
  std::array<ClipPlaneEquation, 6> planes;
  uint32_t count = 0;
};
// Fresh load with an explicit implementation profile (not a file-year guess).
// Versions 0..4 require one plane and nullopt. From 5 supply the saved count.
// A completely absent set returns nullopt; inconsistent/unsupported fields,
// unknown profiles and invalid numerical operations throw Error. The input is
// unchanged, including nonfinite saved fields repaired by the selected profile.
// Fixed-size result and scratch storage; no allocation on the successful path.
std::optional<LoadedClipSet>
loaded_clip_set(std::span<const ViewFields> planes, const ViewFields &settings,
                std::optional<uint32_t> declared_count, uint32_t wire_version,
                ClipLoadProfile profile);
// Reads the loaded snapshot. Disabled/unknown-mode sets and empty boxes yield
// count0. Plane mode includes exactly state1; its normals can be nonunit/zero.
// Box faces use the cached column-major rotation-tagged box_transform. Preserve
// it with the bounds/orientation; editing those fields does not refresh it.
// Only entries [0,count) are valid; slot preserves the source index (0..5).
// Equations are dot(normal,position)=distance, with the retained half-space >=.
// Uses source coordinates, with no automatic NWF/world placement or rendering.
ActiveClipPlanes active_clip_planes(const LoadedClipSet &);
struct CurrentView {
  std::string chunk_name;
  uint32_t parts = 0;
  Camera camera;
  ViewFields viewer, state, clip_set;
  std::vector<ViewFields> clip_planes;
  uint32_t wire_version = 0;
  bool viewer_avatar_is_null = false;
  // Legacy count0 still follows one independently serialized first plane.
  std::optional<uint32_t> clip_declared_plane_count;
  // parts is the effective mask. Retain any skipped, version-inapplicable bits.
  uint32_t ignored_parts = 0;
  // Interprets the current raw arrays without allocation or cached copies.
  // Absent fields remain absent. Invalid or inconsistent arrays throw Error.
  ViewpointState named_state() const;
  // nullopt means parts2 is absent; avatar strings borrow storage from this.
  std::optional<ViewerState> named_viewer() const;
  ClipPlane named_clip_plane(size_t index) const;
  // nullopt for viewpoint-only records that do not store a clip set.
  std::optional<ClipSettings> named_clip_settings() const;
  std::optional<LoadedClipSet> loaded_clipping(ClipLoadProfile) const;
};
struct Background {
  int32_t mode = 0;
  std::vector<std::array<double, 3>> colors; // serialized palette order
  ObjectGraph objects;
  Id paper_style = none, asset = none; // identities in objects
};
struct Headlight {
  double ambient = 0, secondary_value = 0;
  constexpr double intensity() const noexcept { return secondary_value; }
};
struct Culling {
  double area_cull_threshold = 0, near_distance = 0, far_distance = 0;
  // Stored near/far modes begin at 105, backface mode at 65.
  std::optional<uint32_t> near_mode, far_mode, backface_mode;
  uint32_t loaded_near_mode() const noexcept {
    return near_mode.value_or(near_distance != 0 ? 1u : 0u);
  }
  uint32_t loaded_far_mode() const noexcept {
    return far_mode.value_or(far_distance != 0 ? 1u : 0u);
  }
  uint32_t loaded_backface_mode() const noexcept {
    return backface_mode.value_or(1u);
  }
};
struct NavigationSpeed {
  double value = 0;
};
struct CommentIds {
  uint64_t next = 0;
  std::optional<uint64_t> second_counter; // separate tag counter from version 86
  uint64_t next_comment_id() const noexcept { return next; }
  uint64_t next_tag_id() const noexcept { return second_counter.value_or(next); }
};
enum class SavedCommentStatus : int32_t {
  new_comment = 0, active = 1, approved = 2, resolved = 3
};
struct SavedComment {
  std::string author, text;
  int64_t timestamp = 0; // source stream time, without timezone conversion
  uint64_t id = 0;
  int32_t status = 0;
  // True only for an explicit null marker in the serialized comment.
  bool author_is_null = false, text_is_null = false;
  // Since 454 a nonempty author name is followed by a separate account ID.
  // A present ID can itself contain an explicit null or empty string.
  std::optional<std::string> author_id;
  bool author_id_is_null = false;
  // This field uses a different enumeration from ClashResult::status.
  std::optional<SavedCommentStatus> named_status(uint32_t version) const noexcept {
    if (version < 52 || status < 0 || status > 3)
      return std::nullopt;
    return static_cast<SavedCommentStatus>(status);
  }
};
enum class SearchOperator : uint32_t {
  never = 0,
  has_category = 1,
  no_category = 2,
  has_property = 3,
  no_property = 4,
  same_type = 5,
  equals = 6,
  not_equals = 7,
  less_than = 8,
  less_equal = 9,
  greater_equal = 10,
  greater_than = 11,
  contains = 12,
  wildcard = 13,
  within_day = 14,
  within_week = 15
};
enum class SearchOption : uint32_t {
  category_internal_name = 1,
  category_display_name = 2,
  property_internal_name = 4,
  property_display_name = 8,
  ignore_value_case = 16,
  negate = 32,
  start_group = 64,
  ignore_value_accents = 128,
  ignore_value_character_widths = 256
};
struct SearchCondition {
  Id category = none, property = none; // SavedItems.objects name objects
  uint32_t condition = 0, options = 0; // stream order: options, condition
  Value value; // strings and graph=0 objects belong to SavedItems.objects
  std::optional<SearchOperator> operation() const {
    if (condition <= static_cast<uint32_t>(SearchOperator::within_week))
      return static_cast<SearchOperator>(condition);
    return {};
  }
  bool has_option(SearchOption option) const {
    return (options & static_cast<uint32_t>(option)) != 0;
  }
  uint32_t unknown_options() const { return options & ~uint32_t{0x1ff}; }
};
struct SavedSelection {
  uint32_t kind =
      0; // implicit-selection mode; unused for plain find-selection records
  // Stream path identities, not ObjectGraph IDs. Use the owning SavedItems
  // model only after its explicit partition associations are verified.
  std::vector<uint32_t> path_links;
  std::vector<std::pair<std::string, std::string>> item_paths;
  uint32_t item_path_mode = 0; // kind 2: raw zone containment flag
  std::vector<SearchCondition> conditions;
  std::string locator; // original find-selection expression
  uint32_t search_mode = 0;
  bool prune_below_match = false;
  std::string source;
  int64_t timestamp = 0;
  // Kind 2 only. Parallel to item_paths, element then path. An empty
  // vector on caller-constructed selections means all strings are present.
  std::vector<std::array<bool, 2>> item_path_nulls;
};
enum class AnimationObjectKind : uint32_t {
  show_viewpoint = 150,
  set_variable = 151,
  pause = 152,
  play_animation = 153,
  stop_animation = 154,
  message = 155,
  load_model = 156,
  store_property = 157,
  on_key_press = 158,
  sphere = 159,
  selection_sphere = 160,
  on_hotspot = 161,
  on_variable = 162,
  on_script = 163,
  on_timer = 164,
  on_animation = 165,
  on_collision = 166,
  on_start = 167
};
enum class AnimationEnum : uint32_t {
  play_start,
  play_end,
  stop_animation,
  variable_modifier,
  variable_comparison,
  timer,
  script_trigger,
  animation_trigger,
  key_trigger,
  hotspot_trigger,
  hotspot_type
};
// Stable, nonlocalized names; unknown domain/value returns an empty view.
// Raw values remain in the records. Play start/end have different value maps.
std::string_view animation_enum_name(AnimationEnum, int32_t) noexcept;
struct AnimationPathRecord {
  std::pair<std::string, std::string> item_path;
  std::optional<int32_t> mode; // absent for show_viewpoint
  std::array<bool, 2> item_path_nulls{};
};
struct AnimationVariableRecord {
  std::string name;
  Value value;           // owning ObjectGraph's strings and references
  int32_t operation = 0; // source assignment/comparison enumeration
};
struct AnimationTimeRecord {
  double delay = 0;            // seconds
  std::optional<int32_t> mode; // absent for pause
};
struct AnimationPlayRecord {
  std::pair<std::string, std::string> animation_path;
  bool finish = false; // pause at end (native option name "finish")
  int32_t start_type = 0, end_type = 0;
  double start_time = 0, end_time = 0; // seconds; interpreted by start/end type
  std::array<bool, 2> animation_path_nulls{};
};
struct AnimationTextRecord {
  std::string text;
};
struct AnimationPropertyRecord {
  SavedSelection selection;
  std::string variable, category, property;
};
struct AnimationKeyRecord {
  uint16_t key = 0;
  int32_t mode = 0;
};
struct AnimationSphereRecord {
  std::array<double, 3> center{};
  double radius = 0;
};
struct AnimationSelectionSphereRecord {
  SavedSelection selection;
  double radius = 0;
};
struct AnimationHotspotRecord {
  Reference hotspot;
  int32_t mode = 0;
};
struct AnimationCollisionRecord {
  SavedSelection selection;
  bool gravity = false;
};
using AnimationObjectValue =
    std::variant<std::monostate, AnimationPathRecord, AnimationVariableRecord,
                 AnimationTimeRecord, AnimationPlayRecord, AnimationTextRecord,
                 AnimationPropertyRecord, AnimationKeyRecord,
                 AnimationSphereRecord, AnimationSelectionSphereRecord,
                 AnimationHotspotRecord, AnimationCollisionRecord>;
struct AnimationObject {
  Id owner = none; // ObjectGraph.objects ID; repeated references stay shared
  AnimationObjectKind kind = AnimationObjectKind::on_start;
  AnimationObjectValue value;
};
// Borrows the typed record. Non-animation objects return nullptr; an ID outside
// the graph (including none) throws Error. The graph must remain unchanged.
const AnimationObject *animation_object(const ObjectGraph &, Id);
struct ScriptCondition {
  bool negated = false, open_bracket = false, close_bracket = false;
  bool has_operator = false;
  uint8_t operator_code = 0; // 0=AND, 1=OR; other codes retained unchanged
  Id event = none;           // SavedItems.objects ID
};
struct SavedScript {
  bool enabled = false;
  std::vector<ScriptCondition> conditions;
  std::vector<Id> actions; // SavedItems.objects IDs, including null/repetition
};
enum class RedlineType : uint32_t { line, ellipse, cloud, tag, text, arrow };
struct Redline {
  RedlineType type = RedlineType::line;
  std::vector<std::array<double, 2>> points;
  std::string text;
  int32_t width = 0;
  std::array<double, 3> color{};
  std::optional<uint16_t> style; // source pattern, version >=409
  // Raw [comment ID, tag ID]. Before version 86 only the first is stored.
  std::array<uint64_t, 2> tag_ids{};
  std::optional<uint64_t> comment_id() const noexcept {
    if (type != RedlineType::tag)
      return std::nullopt;
    return tag_ids[0];
  }
  std::optional<uint64_t> tag_id(uint32_t version) const noexcept {
    if (type != RedlineType::tag)
      return std::nullopt;
    return tag_ids[version >= 86 ? 1 : 0];
  }
  uint32_t tag_extra = 0; // reserved wire word, ignored in tag equality
  bool tag_position_flag = false, tag_bounds_flag = false;
  std::array<double, 3> tag_position{};
  std::array<double, 6> tag_bounds{};
  bool text_is_null = false; // explicit null marker on a text redline
};
struct AnimationKeyFrame {
  double time = 0;
  bool interpolate = false;
  uint32_t flags = 0;
  std::optional<std::array<double, 3>> translation, center, color, scale_size;
  // Native rotation component order is retained without normalization.
  std::optional<std::array<double, 4>> rotation, tool_orientation,
      scale_orientation;
  std::optional<double> opacity, focal_distance;
  std::optional<Camera> camera;
  std::vector<ViewFields> clip_planes;
  ViewFields clip_set;
  std::optional<uint32_t> clip_declared_plane_count;
  // Selection frames only. The raw flags and optional fields stay unchanged.
  uint32_t ignored_flags(uint32_t wire_version) const noexcept {
    return flags & ~(wire_version < 115 ? 0x1fu : 0x7fu);
  }
  // Bit mask after loading, before any track-level center propagation.
  uint32_t elements_used(uint32_t wire_version) const noexcept;
  // Uses the containing document's wire version; absent clipping stays absent.
  std::optional<LoadedClipSet> loaded_clipping(uint32_t wire_version,
                                               ClipLoadProfile) const;
};
struct TimeLinerStatus {
  uint32_t mode = 0;
  std::string appearance;
  bool appearance_is_null = false;
};
struct TimeLinerTaskType {
  std::array<TimeLinerStatus, 5> states;
}; // start,end,underrun,overrun,simulation-start
struct TimeLinerAppearance {
  std::array<double, 3> color{};
  double opacity = 0; // historical field name; the wire value is transparency
  double transparency() const noexcept { return opacity; }
};
// Numeric values match the task status returned by the native reader.
// Early/late comparisons are relative to the corresponding planned endpoint.
enum class TimeLinerTaskStatus : int32_t {
  incomplete = -1,
  on_schedule = 0,
  entirely_before = 1,
  entirely_after = 2,
  early_start_late_finish = 3,
  late_start_early_finish = 4,
  early_start = 5,
  late_finish = 6,
  both_early = 7,
  both_late = 8,
  actual_only = 9,
  planned_only = 10,
  early_finish = 11,
  late_start = 12
};
struct TimeLinerDateRange {
  std::optional<int64_t> start, end;
  bool enabled = false;
  bool start_adjusted = false; // legacy conversion only
};
struct TimeLinerSchedule {
  TimeLinerDateRange actual, planned;
  // Compares present endpoints independently of the enable switches.
  TimeLinerTaskStatus status() const noexcept;
};
struct TimeLinerCosts {
  // Material, labor, equipment, subcontractor. The numeric slots and
  // their presence flags are independent, including in the native total.
  std::array<double, 4> values{};
  std::array<bool, 4> present{};
  bool complete() const noexcept {
    return present[0] && present[1] && present[2] && present[3];
  }
  std::optional<double> total() const noexcept {
    if (!present[0] && !present[1] && !present[2] && !present[3])
      return std::nullopt;
    return values[1] + values[0] + values[2] + values[3];
  }
};
struct TimeLinerTask {
  bool enabled = false;
  std::string synchronization_id, display_id, task_type, data_source;
  std::array<int64_t, 2> actual_dates{},
      planned_dates{}; // start,end; original stream time
  // enabled, start-date flag, end-date flag
  std::array<bool, 3> actual_flags{}, planned_flags{};
  std::optional<SavedSelection> implicit_selection, find_selection;
  std::optional<CurrentView> legacy_view;  // viewpoint only; no clip set
  std::vector<SavedComment> task_comments; // separate serialized list
  std::vector<std::string> user_data;
  uint32_t animation_behavior = 0;
  std::pair<std::string, std::string> animation_path, script_path;
  bool progress_flag = false;
  double progress_percent = 0;
  // material, labor, equipment, subcontractor
  std::array<double, 4> costs{};
  std::array<bool, 4> cost_flags{};
  std::optional<std::pair<std::string, double>> legacy_cost;
  bool task_type_is_null = false, data_source_is_null = false;
  std::array<bool, 2> animation_path_nulls{}, script_path_nulls{};
  bool synchronization_id_is_null = false, display_id_is_null = false;
  bool is_data_source_root() const noexcept;
  TimeLinerCosts saved_costs() const noexcept { return {costs, cost_flags}; }
  std::optional<double> progress() const noexcept {
    return progress_flag ? std::optional<double>(progress_percent) : std::nullopt;
  }
};
struct TimeLinerCsv {
  std::array<std::string, 4> fields; // source strings in serialized order
  bool first_row_header = false, custom_date_format = false;
  std::string date_format;
  std::optional<int32_t> row_count;
};
struct TimeLinerDataSource {
  std::string provider_id, provider_name, project;
  double provider_version = 0;
  int64_t sync_time = 0;
  std::vector<std::pair<std::string, std::string>> available_fields,
      user_fields;
  // type,synchronization-ID,planned-start,planned-end,actual-start,actual-end,
  // material-cost,labor-cost,equipment-cost,subcontractor-cost
  std::vector<std::pair<std::string, std::string>> field_mappings;
  std::optional<TimeLinerCsv> csv;
};
using TimeLinerValue =
    std::variant<std::monostate, TimeLinerTask, TimeLinerTaskType,
                 TimeLinerAppearance, TimeLinerStatus, TimeLinerDataSource>;
struct ProductRule {
  std::string plugin, name;
  bool enabled = false;
  std::vector<std::pair<int32_t, Value>>
      parameters; // values use SavedItems.objects
};
struct Assignee {
  std::string name;
  std::optional<std::string> id;
};
struct NwfPath {
  Id parent = none;
  uint32_t flags = 0, type = 0;
  int32_t sibling = -1;
  std::string class_name, name, source;
  std::array<uint8_t, 16> guid{};
  uint64_t entity = 0;
  std::vector<uint32_t> fragment_checksums;
  std::vector<double> bounds;
  // Bit 16 stores a path box, bit 32 a node box with its own transform.
  // `bounds` above remains the original concatenated wire-order projection.
  std::optional<std::array<double, 6>> bounds_bit16, bounds_bit32;
  bool terminal = false; // negative depth in a PathMap/PathSet stream
};
struct SelectionLocatorPath {
  std::string root;
  std::vector<std::string> parts;
};
struct SelectionLocator {
  bool select_all = false;
  std::vector<SelectionLocatorPath> paths; // source order; union of targets
};
// Early clash paths are private to the clash block. They are never Model
// PathLinks. Versions 3..35 use map_id, earlier records carry inline paths.
struct LegacyClashPath {
  Id map_id = none;
  int32_t inline_size = -1; // -1 null, 0 empty, 1 partition only
  uint32_t flags = 0;
  std::vector<NwfPath> nodes; // includes partition at index 0 if present
  std::optional<std::array<double, 6>> fragment_bounds;
  // Before version 3, a derived slot in SavedItems::inline_clash_map.
  // map_id always retains its original wire meaning.
  Id inline_id = none;
  Id binding_id() const noexcept { return inline_size < 0 ? map_id : inline_id; }
};
struct LegacyClashSelection {
  bool flag = false;
  std::vector<LegacyClashPath> paths;
  // One descriptor per declared node. Keep the original empty/missing
  // descriptor even if the application would discard it during loading.
  std::vector<LegacyClashPath> node_paths;
};
// Pre-36 SelectionSets and clash tests use the same NW3 selection layout.
// The two counted lists preserve path and node descriptors separately.
using LegacySelection = LegacyClashSelection;
struct LegacyClashOptions {
  std::array<uint32_t, 2> leading{};
  uint32_t ignore_flags = 0;
  std::array<uint32_t, 3> trailing{};
  std::array<LegacyClashSelection, 2> selections; // before 36
  std::array<SelectionLocator, 2> locators; // 8..59, after the results
  std::array<std::string, 2> locator_roots; // retained even for zero paths
  // The first three built-ins are encoded by bits 1..3. External plugins
  // use the ignore_plugins table only on the pre-36 branch.
  constexpr bool ignore_same_layer() const { return (ignore_flags & 2) != 0; }
  constexpr bool ignore_same_file() const { return (ignore_flags & 4) != 0; }
  constexpr bool ignore_same_group() const { return (ignore_flags & 8) != 0; }
  constexpr bool ignore_plugin(size_t slot) const {
    return slot < 28 && (ignore_flags & (uint32_t{16} << slot)) != 0;
  }
};
struct LegacyClashMap {
  uint32_t kind = 0, flags = 0;
  std::vector<NwfPath> paths;
  // Pre-3 descriptors can each have a different field mask. When present,
  // this vector parallels paths. flags is their union.
  std::vector<uint32_t> inline_masks;
};
using LegacySelectionMap = LegacyClashMap;
struct LegacyClashResult {
  std::array<LegacyClashPath, 2> sides;
  std::optional<std::string> comment; // before 3, no saved author or date
};
enum class ClashSimulationType : uint32_t { none, timeliner, animator };
constexpr std::optional<ClashSimulationType>
clash_simulation_type(uint32_t code) noexcept {
  if (code > 2)
    return {};
  return static_cast<ClashSimulationType>(code);
}
struct ClashTest {
  uint32_t type = 0, status = 0, simulation_type = 0;
  std::string custom_test;
  std::array<SavedSelection, 2> selections;
  std::array<bool, 2> self_intersect{};
  std::array<uint32_t, 2> primitive_flags{};
  double tolerance = 0, simulation_step = 0;
  std::pair<std::string, std::string> animation_path;
  std::vector<ProductRule> rules;
  bool relative_touch = false;
  double relative_tolerance = 0, absolute_tolerance = 0;
  std::optional<int64_t> run_time;
  std::optional<bool> merge_composites;
  std::optional<int32_t> priority;
  std::optional<Assignee> assignee;
  std::shared_ptr<const LegacyClashOptions> legacy_options; // before 68
  std::array<bool, 2> animation_path_nulls{};
  std::optional<ClashSimulationType> simulation_kind() const noexcept {
    return clash_simulation_type(simulation_type);
  }
  // Primitive flags are raw from version 76. Earlier tests default to 1.
  constexpr uint32_t effective_primitives(size_t side) const {
    auto bits = primitive_flags.at(side) & 7u;
    return bits ? bits : 1u;
  }
};
struct ClashSimulationEvent {
  uint32_t type = 0;
  std::array<int64_t, 2> times{};
  double time = 0;
  std::string name;
  // Historical member name. TimeLiner stores source label and synchronization
  // ID here. Its task name is in name. Animator stores scene then animation
  // in item_paths, with only the latter serialized before version 98.
  std::array<std::string, 2> task_names;
  std::array<std::pair<std::string, std::string>, 2> item_paths;
  std::array<bool, 2> task_name_nulls{};
  std::array<std::array<bool, 2>, 2> item_path_nulls{};
  bool name_is_null = false;
  bool offset_stored = false;
  std::optional<ClashSimulationType> kind() const noexcept {
    return clash_simulation_type(type);
  }
  std::optional<int64_t> start_time() const noexcept {
    return type ? std::optional<int64_t>(times[0]) : std::nullopt;
  }
  std::optional<int64_t> end_time() const noexcept {
    return type ? std::optional<int64_t>(times[1]) : std::nullopt;
  }
  std::optional<double> minimum_time_offset() const noexcept {
    return offset_stored ? std::optional<double>(time) : std::nullopt;
  }
  std::optional<std::string_view> task_source() const & noexcept {
    if (type != 1 || task_name_nulls[0])
      return {};
    return task_names[0];
  }
  std::optional<std::string_view> task_sync_id() const & noexcept {
    if (type != 1 || task_name_nulls[1])
      return {};
    return task_names[1];
  }
  std::optional<std::string_view> task_source() const && = delete;
  std::optional<std::string_view> task_sync_id() const && = delete;
};
struct ClashResult {
  std::string test_name;
  std::optional<int32_t> priority;
  double distance = 0;
  std::array<uint32_t, 2> path_links{none, none};
  std::optional<std::array<uint32_t, 2>> fallback_path_links;
  std::array<std::array<double, 3>, 2> points{}, bounds{};
  int64_t created_time = 0;
  uint32_t status = 0;
  std::optional<uint32_t> run_test_type;
  std::optional<int64_t> approved_time, resolved_time;
  std::optional<Assignee> approved_by, assigned_to, resolved_by;
  ClashSimulationEvent simulation;
  std::shared_ptr<const LegacyClashResult> legacy_paths; // before 36
  // Preserve the serialized enum in status. Version 113 inserted value 2.
  constexpr uint32_t normalized_status(uint32_t version) const noexcept {
    return version < 113 && (status == 2 || status == 3) ? status + 1 : status;
  }
};
struct ClashResultGroup {
  std::string test_name; // serialized from version 450
  std::optional<int32_t> priority;
};
using ClashValue =
    std::variant<std::monostate, ClashTest, ClashResult, ClashResultGroup>;
struct SavedSheetInfo {
  std::string sheet_id;
  uint32_t sheet_type = 0;
  std::vector<Id> property_categories; // SavedItems.objects
  std::optional<std::string> initial_file, initial_sheet;
  std::optional<std::string> legacy_file_and_sheet;
  std::optional<std::string> initial_sheet_display_name;
  std::optional<std::array<uint8_t, 16>> source_guid;
  // The pre-431 combined field has its own marker. Absent fields stay false.
  bool sheet_id_is_null = false, initial_file_is_null = false,
       initial_sheet_is_null = false, legacy_file_and_sheet_is_null = false,
       initial_sheet_display_name_is_null = false;
};
struct SavedFileInfo {
  std::string default_sheet_id;
  std::vector<Id> property_categories; // SavedItems.objects
  std::optional<std::array<uint8_t, 16>> source_guid, file_version_guid;
  std::vector<Id>
      default_sheet_matches; // SavedItems.items; preserves ambiguity
  bool default_sheet_id_is_null = false;
};
enum class SavedLightKind : uint32_t {
  point = 82, distant = 83, spot = 84, web = 85
};
struct SavedLight {
  Id object = none; // SavedItems.objects: point 28, distant 27, spot/web 29
  std::array<double, 3> position{}, target{};
  SavedLightKind kind = SavedLightKind::distant;
  // Unit direction from the saved handles. Absent for a point light or
  // a degenerate/non-finite vector. The object's own direction is separate.
  std::optional<std::array<double, 3>> direction() const noexcept;
};
enum class ViewAnimationSmoothing : uint32_t { linear = 0, sync = 1, spline = 2 };
struct ViewAnimationSettings {
  bool looped = false; // native flag bit 0
  bool com_looped = false; // the COM getter tests the entire word against 1
  uint32_t other_bits = 0;
  std::optional<ViewAnimationSmoothing> smoothing;
};
struct AnimationGroupFlags {
  bool active = false, looped = false, ping_pong = false;
  uint32_t other_bits = 0;
};
struct ZoneCuboid {
  // Native affine: three basis vectors followed by the origin.
  std::array<double, 12> affine{};
  std::array<double, 3> color{}, minimum{}, maximum{};
  double transparency = 0, line_width = 0;
  std::optional<uint32_t> flags; // since wire 444
  bool hidden() const noexcept { return (flags.value_or(0) & 1) != 0; }
  bool highlighted() const noexcept { return (flags.value_or(0) & 2) != 0; }
  uint32_t other_flags() const noexcept { return flags.value_or(0) & ~3u; }
  // Bit 0/1/2 selects the maximum X/Y/Z. Applies this affine only.
  // Returns nullopt for reversed bounds or nonfinite inputs/results.
  std::optional<std::array<std::array<double, 3>, 8>> corners() const noexcept;
};
struct SavedZone {
  uint32_t shape = 0; // 0 no geometry, 1 cuboid
  std::optional<ZoneCuboid> cuboid;
  std::optional<uint32_t> apply_status; // since wire 444
  std::optional<uint32_t> zone_type;    // since wire 448
  std::string custom_type_name;
  bool custom_type_name_is_null = false;
  uint32_t effective_apply_status() const noexcept {
    return apply_status.value_or(2);
  }
  uint32_t effective_zone_type() const noexcept { return zone_type.value_or(1); }
  bool is_custom_type() const noexcept { return effective_zone_type() == 6; }
};
struct SavedItem {
  // Saved item80: SavedItems.objects, type182 before wire443, type185 from443.
  Id material_asset = none;
  std::optional<SavedSheetInfo> sheet_info;
  std::optional<SavedFileInfo> file_info;
  std::optional<SavedLight> light;
  uint32_t type = 0;
  Id parent = none;
  uint64_t offset = 0, end_offset = 0; // decoded chunk offsets
  bool complete = false;
  bool name_is_null = false; // retains the stream's null-string marker
  std::string name;
  std::vector<SavedComment> comments;
  std::array<uint8_t, 16> guid{};
  std::vector<SchemaInstance> properties;
  std::optional<CurrentView> view;
  std::optional<double> cut_duration;
  uint32_t animation_flags = 0, animation_mode = 0;
  std::optional<double> end_time;
  bool infinite = false;
  std::optional<AnimationKeyFrame> keyframe;
  std::optional<SavedScript> script;
  TimeLinerValue timeliner;
  ClashValue clash;
  uint32_t child_list =
      0; // distinguishes the two serialized lists in animation folders
  std::optional<SavedSelection> selection;
  // Pre-36 type 5 only. Map IDs here belong to legacy_selection_map.
  // The condition list, mode, source and timestamp remain in selection.
  std::shared_ptr<const LegacySelection> legacy_selection;
  uint32_t redline_count = 0, element_record_count = 0;
  std::vector<Id> element_records; // SavedItems.objects, type 89
  std::vector<Redline> redlines;
  std::shared_ptr<const SavedZone> zone; // saved item type 86
  // Saved viewpoint animations and the current view animation use type 1.
  std::optional<ViewAnimationSettings> view_animation() const noexcept {
    if (type != 1)
      return std::nullopt;
    ViewAnimationSettings settings;
    settings.looped = (animation_flags & 1) != 0;
    settings.com_looped = animation_flags == 1;
    settings.other_bits = animation_flags & ~1u;
    if (animation_mode <= 2)
      settings.smoothing = static_cast<ViewAnimationSmoothing>(animation_mode);
    return settings;
  }
  // Folders serialize the same child collection twice. The last read wins
  // even when its count is zero. Both copies remain in SavedItems::items.
  uint32_t loaded_child_list() const noexcept {
    return type == 33 || type == 35 ? 1u : 0u;
  }
  std::optional<AnimationGroupFlags> animator_flags() const noexcept {
    if (type < 32 || type > 38 || type == 34)
      return std::nullopt;
    return AnimationGroupFlags{bool(animation_flags & 1),
                               bool(animation_flags & 2),
                               bool(animation_flags & 4), animation_flags & ~7u};
  }
};
struct CachedReference {
  std::string name, path;
  uint64_t timestamp = 0, size = 0;
  bool name_is_null = false, path_is_null = false;
};
struct CacheOption {
  std::string name;
  Value value; // strings and graph=0 object references: NwfData.option_values
               // or SavedItems.objects
  uint32_t flags = 0; // nested option-set flags when value.tag == 0
  std::vector<CacheOption> children;
  bool name_is_null = false;
};
struct CachePlugin {
  std::string name;
  int32_t version = 0;
  bool has_options = false;
  CacheOption options; // root option set; unnamed
  bool name_is_null = false;
};
enum class NwfCacheFormat : uint8_t {
  none,
  legacy_xrefs,
  nw5_validation,
  plugin_options
};
struct NwfLegacyOverridePatch {
  uint32_t values = 0, mask = 0; // exact serialized words, in wire order
  // Full merge expression after clearing bit 2 in both words. Actual
  // partition writeback depends on the reader profile.
  constexpr uint32_t apply_to_original(uint32_t original) const noexcept {
    const auto native_mask = mask & ~uint32_t{4};
    const auto native_values = values & ~uint32_t{4};
    return (original & ~native_mask) | (native_values & native_mask);
  }
};
struct NwfReference {
  // partition (version 217+) selects the target model partition or, for a
  // nested NWF, its exact SceneSet namespace. Empty uses the target default.
  std::string name, original_path, partition, display_name, plugin, extra;
  std::array<uint8_t, 16> source_guid{}, reference_guid{};
  // Legacy reference override patch, serialized only before version64.
  std::optional<NwfLegacyOverridePatch> legacy_override_patch;
  // load_flags: bit0 replaces source units; bit1 replaces the base transform;
  // bit2 replaces up/north/front vectors. Before version244 these are all set.
  // The orientation_flag below is a separate transform execution hint.
  uint32_t flags = 0, load_flags = 7, linear_units = 0, angular_units = 0,
           orientation_flag = 0, extra_enum = 0;
  std::array<double, 12> affine{}; // native row-major 3x3, then translation
  // Stored vectors, not the resolved loading orientation. Front is zero
  // before109.
  std::array<double, 3> up{}, front{}, north{};
  std::vector<CachedReference> cached_files;
  std::vector<CachePlugin> cache_plugins; // primary plugin first
  std::vector<CacheOption> cache_options;
  NwfCacheFormat cache_format = NwfCacheFormat::none;
  // NW5 validation fields are present only for cache_format::nw5_validation:
  // plugin/version, synthetic collapse enum and ordered values whose names
  // normally come from the installed plugin schema.
  bool legacy_cache_encoding = false;
  std::string cache_validation_plugin;
  int32_t cache_validation_version = -1, legacy_option_value_count = 0;
  std::optional<int32_t> collapse_type;
  std::vector<Value> legacy_option_values;
  // Null markers for serialized strings. Absent versioned fields stay false.
  bool name_is_null = false, original_path_is_null = false,
       partition_is_null = false, display_name_is_null = false,
       plugin_is_null = false, extra_is_null = false,
       cache_validation_plugin_is_null = false;
};
// These legacy tables are flat in stream order. Rows parallel SavedItems.items
// (normalized types 61 and 60). No modern name, parent or date flags are
// synthesized for fields represented differently by the old format.
struct LegacyTimeLinerTask {
  int32_t task_type_index = -1, data_source_index = -1;
  std::optional<std::string> selection_set; // before version 81
  bool selection_set_is_null = false, flag = false, has_comments = false;
  int32_t parameter = 0; // -1 in the modern-to-legacy task conversion
  // Saved signed word. Conversion writes an actual date delta, but older
  // files can retain -1 even for dated tasks. See legacy_timeliner_timing.
  int64_t time = 0;
  std::optional<int32_t> outline_level; // hierarchy depth before version 84
  std::optional<bool> planned_flag, trailing_flag;
  std::optional<int32_t> id, parent_id;
  bool synchronization_id_is_null = false, display_id_is_null = false;
};
struct LegacyTimeLinerSource {
  // Module 8. Conversion duplicates sync_time here. Older writers can
  // differ, and the first value remains authoritative on import.
  std::optional<int64_t> additional_time;
  // Type, sync ID, planned start/end, actual start/end. Empty field strings
  // are distinct from pairs not present in this version.
  std::array<bool, 6> mapping_present{};
};
struct LegacyTimeLinerTable {
  std::optional<int32_t> module_version;
  std::vector<LegacyTimeLinerTask> tasks;
  std::vector<LegacyTimeLinerSource> sources;
  std::optional<int32_t> task_table_flag; // version 84+, nonzero is true
};
struct SavedItems {
  bool legacy_clash =
      false; // types mapped to 50/51/52; result status retains old enum
  std::vector<std::pair<std::string, int32_t>> ignore_plugins;
  std::vector<NwfReference> source_references; // cache values use objects below
  uint32_t root_count = 0;
  std::vector<SavedItem> items; // preorder; parent is an index in this vector
  ObjectGraph objects; // shared name/variant objects across the entire block
  // Applies only to serialized PathLink fields, including element records.
  // Named locators, searches, GUIDs and item-path strings are not evaluated.
  Id model = none;
  bool associations_verified = false, implicit_node_map = false;
  std::shared_ptr<const LegacyClashMap> legacy_clash_map; // versions 3..35
  // Parallel to the active clash table after scene binding. The wire
  // IDs never change. Missing, null and ambiguous targets stay none.
  std::vector<Id> legacy_clash_targets;
  std::shared_ptr<const LegacySelectionMap> legacy_selection_map;
  std::vector<Id> legacy_selection_targets; // parallel after scene binding
  // Derived only for pre-3 clash blocks. Each inline chain has private slots
  // after the common partition root. No on-disk PathLink is synthesized.
  std::shared_ptr<const LegacyClashMap> inline_clash_map;
  std::shared_ptr<const LegacyTimeLinerTable> legacy_timeliner;
  // Derived dates for a complete type-61 task. Preserves the raw date
  // arrays and flags, including zero-valued modern timestamps.
  TimeLinerSchedule timeliner_schedule(Id item) const;
  const LegacySelectionMap *embedded_path_map() const noexcept {
    if (legacy_selection_map)
      return legacy_selection_map.get();
    return legacy_clash_map ? legacy_clash_map.get() : inline_clash_map.get();
  }
  // Direct membership only. The parent itself may have been superseded.
  bool in_loaded_list(const SavedItem &item) const {
    return item.child_list ==
           (item.parent == none ? 0u : items.at(item.parent).loaded_child_list());
  }
};
// Before version 34 a saved view copy owns either one node map or one
// independent path set per material group. All selectors below are local.
// Versions 3..32 also wrap the copy in a private compressed stream.
struct ImplicitPathSet;
struct OverridePathMap;
struct LegacyElementCopy {
  Id owner = none;
  uint32_t version = 0;
  std::optional<LegacyClashPath> partition;
  std::vector<uint32_t> page_sizes;
  int32_t terminator = -1;
  uint64_t decoded_bytes = 0;
  std::shared_ptr<const OverridePathMap> node_map;
  std::vector<std::shared_ptr<const ImplicitPathSet>> material_sets;
};
const LegacyElementCopy *legacy_element_copy(const ObjectGraph &, Id) noexcept;
struct SavedElementTargets {
  // Model paths parallel to node_map->links or to each group's local IDs.
  std::vector<Id> nodes;
  std::vector<std::vector<Id>> materials;
  bool complete = false;
  Id partition_path = none; // resolved partition in the supplied model
};
// Supply the owning partition explicitly. Missing/ambiguous targets are none.
// This overload treats path 0 as the already selected partition.
SavedElementTargets resolve_saved_element_paths(const Model &, const SavedItems &,
                                               Id record);
struct Scene;
// Resolve the stored partition descriptor from a source model root, then
// match private selectors below that occurrence. GUIDs use this scene's store.
SavedElementTargets resolve_saved_element_paths(const Scene &, Id model,
                                               const SavedItems &, Id record);
// Saved viewpoint element (type 89). All IDs, including the returned
// Appearance's material and asset, index SavedItems::objects.objects.
// PathLink spans borrow the record's integers; no model binding is implied.
struct SavedMaterialGroup {
  Id appearance = none;
  std::span<const Id> path_links; // empty for a private path set
  const ImplicitPathSet *implicit_set = nullptr;
  std::span<const Id> local_paths;
};
struct SavedMaterialSnapshot {
  std::vector<SavedMaterialGroup> groups;
  Id tail_object = none, default_appearance = none;
};
SavedMaterialSnapshot saved_material_snapshot(const SavedItems &, Id record,
                                              uint32_t version);
Appearance saved_appearance(const SavedItems &, Id object, uint32_t version);
// One entry per SavedItems::items slot. All IDs refer to the original block.
struct AnimationItemInfo {
  bool loaded = false; // not superseded by a later folder list
  Id scene = none; // closest loaded scene, including self
  Id track = none; // track itself or the direct owner of a compatible frame
  Id final_keyframe = none; // first greatest strictly positive time in subtree
  // Selection track: first explicit loaded center in saved order.
  // Selection frame: own center or the source for implicit propagation.
  Id center_source = none;
  // Tracks and groups, ignoring infinite playback. A finite scene end time
  // takes precedence. Invalid children or times can leave this unavailable.
  std::optional<double> duration;
};
// Analyze a decoded Animator block without sorting or copying frame payloads.
std::vector<AnimationItemInfo> analyze_animation(
    const SavedItems &, uint32_t wire_version, uint64_t max_items = 20000000);
// ElementItemPath separates names with LF, not slash. Empty components are
// significant; an entirely empty path denotes the element's implicit root.
std::vector<std::string> split_saved_item_path(std::string_view,
                                               uint64_t max_parts = 20000000);
enum class SavedItemPathStatus {
  missing,
  resolved,
  element_root,
  unavailable,
  ambiguous_element,
  context_required
};
enum class SavedItemPathSemantics {
  require_context,     // empty components differ between native generations
  modern,              // resolve empty components as null/empty child names
  legacy_stop_at_empty // an empty component returns the current group/item
};
struct SavedItemPathResult {
  SavedItemPathStatus status = SavedItemPathStatus::missing;
  Id block = none, item = none; // ProductData block and SavedItems item IDs
  // Native lookup picks the first sibling in source order. This flag records
  // duplicates encountered along that route, including on unsuccessful paths.
  bool duplicate_names = false;
};
struct ProductData;
// Immutable index for one ProductData/source. owner_chunk supplies the exact
// namespace; element_name is ElementItemPath.first and path is .second.
class SavedItemPathIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit SavedItemPathIndex(const ProductData &,
                              uint64_t max_items = 20000000);
  SavedItemPathResult resolve(
      std::string_view owner_chunk, std::string_view element_name,
      std::string_view path,
      SavedItemPathSemantics = SavedItemPathSemantics::require_context) const;
};
// One row per serialized occurrence, including empty or null references.
// All IDs are local to the original ProductData. The index owns its results.
enum class SavedReferenceRole : uint8_t {
  selection_zone,
  task_zone,
  task_type,
  task_source,
  task_animation,
  task_script,
  status_appearance,
  simulation_animation,
  clash_animation,
  clash_event_path,
  clash_task_name, // TimeLiner event display name (slot == none)
  script_condition,
  script_action,
  clash_task_source, // source name, task_names[0]
  clash_task_sync_id // synchronization ID, task_names[1], scoped to the source
};
struct SavedReference {
  SavedReferenceRole role{};
  Id block = none, item = none; // item == none for block-level settings
  Id slot = none;              // original array index, if applicable
  Id object = none;            // script event/action in SavedItems.objects
  // For paths: element and path. For single names only [0] is used.
  std::array<bool, 2> nulls{};
  // Name matches are candidates only. They never populate target.
  SavedItemPathResult target;
  Id candidate_group = none;
};
struct SavedItemLocation {
  Id block = none, item = none;
  bool operator==(const SavedItemLocation &) const = default;
};
class SavedReferenceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit SavedReferenceIndex(
      const ProductData &,
      SavedItemPathSemantics = SavedItemPathSemantics::require_context,
      uint64_t max_items = 20000000, uint64_t max_references = 20000000);
  std::span<const SavedReference> references() const noexcept;
  // Takes a row ID in references(). Equal names share a candidate list.
  std::span<const SavedItemLocation> candidates(Id row) const;
  // Row IDs in source order for resolved paths, including first-sibling
  // matches flagged duplicate_names. Use item == none for element roots.
  std::span<const Id> incoming(Id block, Id item) const noexcept;
};
struct ZoneSelectionResult {
  // Legacy validity checks only the containment flag and path fields.
  // A valid specification may still have missing or ambiguous targets.
  bool valid_spec = false;
  std::optional<bool> contained_only; // 1 true, 2 false, otherwise unknown
  struct Slot {
    bool valid_path = false;
    SavedItemPathResult target;
  };
  std::vector<Slot> slots; // source order, including duplicates and nulls
};
// Returns nullopt for other selection kinds. Resolves each valid path for
// diagnostics even when the entire specification fails legacy validation.
// Check the target SavedItem::zone before accessing its shape.
std::optional<ZoneSelectionResult>
resolve_zone_selection(const SavedItemPathIndex &, std::string_view owner_chunk,
                       const SavedSelection &, uint64_t max_paths = 20000000);
struct TimeLinerGui {
  std::optional<int32_t> module_version;
  std::vector<std::pair<std::string, int32_t>> columns;
  std::optional<int32_t> legacy_value;
  std::vector<std::array<int32_t, 2>> legacy_pairs;
};
struct TimeLinerClock {
  std::optional<int32_t> module_version;
  int64_t time = 0;
};
enum class TimeLinerFieldKind : uint8_t {
  time,
  integer,
  boolean,
  string,
  animation_path
};
struct TimeLinerFieldRef {
  TimeLinerFieldKind kind = TimeLinerFieldKind::time;
  uint32_t index = 0;
};
enum class TimeLinerIntervalUnit : int32_t {
  percent, weeks, days, hours, minutes, seconds
};
enum class TimeLinerOverlay : int32_t { none, top, bottom };
enum class TimeLinerView : int32_t {
  actual, actual_difference, planned, planned_difference, actual_vs_planned
};
enum class TimeLinerAnimation : int32_t { unlinked, saved_animations, selected };
struct TimeLinerSimulationSettings {
  int64_t duration_seconds = 0, interval_size = 0;
  int32_t interval_unit_code = 0, parameter = 0;
  std::optional<TimeLinerIntervalUnit> interval_unit;
  std::optional<TimeLinerOverlay> overlay;
  std::optional<TimeLinerAnimation> animation;
  std::optional<TimeLinerView> view;
  std::optional<std::string_view> overlay_text, font_face;
  std::optional<int32_t> font_points, font_weight;
  std::optional<int64_t> start_time, end_time;
  std::optional<bool> override_dates, show_tasks_in_interval, font_italic;
  // Percentage steps require the effective schedule span in seconds.
  // Invalid values, unknown units and unrepresentable products return nullopt.
  std::optional<int64_t>
  step_seconds(std::optional<int64_t> span_seconds = {}) const noexcept;
};
struct TimeLinerSimulation {
  std::optional<int32_t> module_version;
  // Typed arrays retain per-type order; ordered_fields restores wire order by
  // indexing those arrays. Enum meanings and time units are not normalized.
  std::vector<int64_t> times;
  std::vector<int32_t> integers;
  std::vector<bool> booleans;
  std::vector<std::string> strings;
  std::optional<std::pair<std::string, std::string>> animation_path;
  std::vector<TimeLinerFieldRef> ordered_fields;
  std::array<bool, 2> animation_path_nulls{};
  uint32_t wire_version = 0;
  std::array<bool, 2> string_nulls{}; // overlay, font
  // Borrows strings from this record. Absent fields and unknown modes stay
  // unset. Malformed or incomplete arrays are rejected.
  TimeLinerSimulationSettings settings() const &;
  TimeLinerSimulationSettings settings() const && = delete;
};
enum class LegacyTimeLinerLinkStatus : uint8_t {
  absent, resolved, missing, ambiguous, unavailable, cycle, invalid_ancestor
};
struct LegacyTimeLinerLink {
  LegacyTimeLinerLinkStatus status = LegacyTimeLinerLinkStatus::absent;
  Id block = none, index = none;
};
struct LegacyTimeLinerTaskLinks {
  // Parent and data source index SavedItems.items. Task type indexes
  // LegacyTimeLinerDefinitions.task_types in its own block.
  LegacyTimeLinerLink parent, task_type, data_source;
  // Before version 81 the selection is one literal name, not a locator.
  LegacyTimeLinerLink selection_set;
  bool duplicate_id = false;
};
// One row per legacy task. Forward references preserve original row IDs.
std::vector<LegacyTimeLinerTaskLinks>
legacy_timeliner_links(const ProductData &, Id task_block,
                       uint64_t max_tasks = 20000000);
struct TimeLinerTaskSummary {
  // All IDs are SavedItems.items slots in this block, never output offsets.
  Id item = none, parent = none, child_count = 0;
  LegacyTimeLinerLinkStatus parent_status = LegacyTimeLinerLinkStatus::absent;
  // Nearest source root in the stored tree, including this row. A different
  // explicit source is reported without rewriting either task's identity.
  Id source_root = none;
  bool source_conflict = false, unlinked_root = false;
  TimeLinerSchedule schedule;
  TimeLinerCosts costs;
};
// One row per task in file order. Folders and definitions have no rows.
// Aggregates only verified task edges, without inserting runtime parents.
std::vector<TimeLinerTaskSummary>
timeliner_task_summaries(const ProductData &, Id task_block,
                         uint64_t max_items = 20000000);
struct LegacyTimeLinerState {
  bool flag = false;
  // Serialized parameters, without applying native runtime conversion.
  std::array<int32_t, 3> parameters{};
  // Modes 0..2 are built in. Mode 3 indexes the legacy appearance list
  // with parameters[2]. Other combinations have no verified conversion.
  std::optional<uint32_t> appearance_mode() const noexcept;
};
struct LegacyTimeLinerAppearance {
  std::string name;
  std::array<int32_t, 3> color{};
  double opacity = 0; // historical field name; the wire value is transparency
  double transparency() const noexcept { return opacity; }
  TimeLinerAppearance normalized() const noexcept {
    return {{color[0] / 255.0, color[1] / 255.0, color[2] / 255.0}, opacity};
  }
};
struct LegacyTimeLinerTaskType {
  std::string name, legacy_name;
  // Start, end, underrun, overrun, simulation start. Older streams
  // omit the tail.
  std::vector<LegacyTimeLinerState> states;
  bool flag = false;
};
struct LegacyTimeLinerDefinitions {
  std::optional<int32_t> module_version;
  // The containing chunk identifies which definition collection is present.
  std::vector<LegacyTimeLinerAppearance> appearances;
  std::vector<LegacyTimeLinerTaskType> task_types;
  std::optional<LegacyTimeLinerState> default_status;
};
struct LegacyTimeLinerAppearanceLink {
  Id task_type = none, state = none; // both none for the default status
  std::optional<uint32_t> mode;      // empty for unknown state combinations
  LegacyTimeLinerLink appearance;   // indexes the appearances in its block
};
// Pass a decoded task type or default status block. One row per stored
// state, in wire order. Built-in modes have no appearance table target.
std::vector<LegacyTimeLinerAppearanceLink>
legacy_timeliner_appearance_links(const ProductData &, Id definition_block,
                                  uint64_t max_states = 20000000);
enum class TextureMapping : uint32_t {
  box,
  plane,
  cylinder,
  sphere,
  explicit_uv
};
struct TextureSpace {
  TextureMapping mapping = TextureMapping::explicit_uv;
  bool parameters_present = false; // before version 428 only mapping is stored
  // Serialized vectors: two common vectors, then two type-specific vectors
  // for box, plane and cylinder. Their semantic axes are not normalized.
  std::vector<std::array<double, 3>> vectors;
  std::array<double, 4> rotation{}; // source XYZW quaternion
  bool cylinder_flag = false;
  double cylinder_cap_threshold = 0;
  std::vector<uint32_t> directions; // box: 6 pairs; cylinder: 4 enums
};
// Before version 34 one local map precedes an interleaved dictionary.
// The selector IDs in the value records always keep their wire namespace.
struct PathDictionaryEntry {
  bool node_scope = false;
  Id record = none; // index into paths/nodes or the unified records
  Id terminator = none; // signed negative end marker for a node list
};
struct LegacyPathDictionary {
  uint32_t kind = 0, flags = 0;
  std::vector<NwfPath> paths;
  std::vector<PathDictionaryEntry> entries; // wire order
};
struct NwfTextureSpace {
  bool node_scope =
      false; // shared node identity, otherwise exact path identity
  std::vector<Id>
      paths; // NWF selectors; legacy node lookup may contain candidates
  TextureSpace value;
};
struct TextureSpaceOverrides {
  bool implicit_node_map = false;
  std::vector<NwfTextureSpace> records;
  Id model = none; // read_scene(): exact source model namespace
  bool associations_verified = false;
  std::shared_ptr<const LegacyPathDictionary> embedded_map;
  std::vector<Id> embedded_targets; // parallel to entries after read_scene()
};
enum class ProductStatus { not_handled, decoded, partial, failed };
struct DatabaseFieldMapping {
  std::string field, display;
};
struct DatabaseLink {
  Id name = none; // DatabaseLinks.objects, type 52 name object
  std::string tagged_sql;
  std::vector<uint8_t>
      encoded_connection; // exact saved bytes, retained on failure
  std::optional<std::string> tagged_connection; // UTF-8; no macro expansion
  bool hold_open = false, active = false;
  std::vector<DatabaseFieldMapping> fields;
};
struct DatabaseLinks {
  std::vector<DatabaseLink> links;
  ObjectGraph objects; // shared name identities across the complete block
};
struct GuidStore {
  bool present = false;
  // Serialized order is significant; duplicates are retained.
  std::vector<std::array<uint8_t, 16>> guids;
};
struct GridSegment {
  uint32_t type = 0; // 5: straight line; 2: circular arc
  // Line: start/end. Arc: center/start/end, in the system's 2D frame.
  std::vector<std::array<double, 2>> points;
};
struct GridLine {
  std::string label;
  std::array<double, 2> parameters{}; // local minimum and maximum elevations
  std::array<uint8_t, 2> flags{}; // lower/upper limit types (see grid.hpp)
  std::vector<GridSegment> segments;
  bool label_is_null = false;
};
struct GridLevel {
  std::string label;
  double elevation = 0;
  bool label_is_null = false;
};
struct GridSystem {
  std::string label;
  std::array<double, 12> frame{}; // raw origin, X, Y, handedness hint
  std::vector<GridLine> lines;
  std::vector<GridLevel> levels;
  std::optional<int32_t> locked_level;
  bool label_is_null = false;
};
struct Grids {
  std::vector<GridSystem> systems;
  std::optional<int32_t> active_system, render_mode;
};
struct SceneStatistics {
  std::string text; // saved statistics report, with original line breaks
};
struct SceneProperties {
  std::string saved_filename;
  std::optional<std::array<uint8_t, 16>> guid;
  uint64_t legacy_value = 0; // retained field; native reader discards it
};
struct FileSerial {
  std::string value;
};
struct ToolState {
  uint32_t saved_tool = 0, effective_tool = 0;
  std::optional<std::string> plugin_name; // tool 700 from version 408
};
struct GraphicsSystemState {
  uint32_t saved_value = 0; // native reader consumes but ignores this value
};
struct ExternalReferenceTable {
  std::string json, saved_filename;
  std::vector<std::pair<std::string, std::string>> path_remaps;
};
enum class ExternalPathStatus { null_path, original, remapped, ambiguous };
struct ExternalPathResolution {
  ExternalPathStatus status = ExternalPathStatus::original;
  std::string_view path;
  std::span<const Id> entries; // saved table positions, including duplicates
};
enum class ExternalReadPathStatus {
  null_path,
  original,
  remapped,
  invalid_encoding
};
struct ExternalReadPathResolution {
  ExternalReadPathStatus status = ExternalReadPathStatus::original;
  std::u16string
      path;        // owned native UTF-16 units, including unpaired surrogates
  Id entry = none; // last matching saved table entry
  std::span<const Id> entries; // all matches in saved order; borrows the index
  bool table_encoding_replaced = false;
};
// Classification supplied by the containing application's protocol registry.
// These are the native GetURLType values, not an inference from a URI prefix.
enum class FileUrlType { local = 0, remote = 1, unsupported = 2 };
enum class FileUrlGeneration { v2017, v2026 };
enum class FileUrlStatus {
  classified,
  invalid_url,
  unknown_protocol,
  requires_character_classification
};
struct FileProtocolRegistration {
  std::u16string scheme;
  FileUrlType type = FileUrlType::local;
};
struct FileUrlClassification {
  FileUrlStatus status = FileUrlStatus::unknown_protocol;
  FileUrlType type = FileUrlType::unsupported;
  std::u16string scheme; // owned, exact case; no percent decoding
  Id protocol = none;    // first matching registration position
  bool used_default = false;
};
// Immutable protocol snapshot. Defaults reproduce the verified local-file
// registration, not every application/plugin protocol. First duplicate wins;
// unknown nonempty schemes never use the default. Copies share the index.
class FileProtocolContext {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  // A non-ASCII scheme predicate must match the source runtime's combined
  // iswalpha/iswdigit classification and be safe for concurrent const calls.
  // Without it, relevant non-ASCII scheme characters remain explicitly unknown.
  explicit FileProtocolContext(
      std::vector<FileProtocolRegistration> = {{u"file", FileUrlType::local}},
      std::optional<std::u16string> default_scheme = u"file",
      std::function<bool(char16_t)> non_ascii_letter_or_digit = {});
  FileUrlClassification classify(std::optional<std::u16string_view>,
                                 FileUrlGeneration) const;
};
struct ProteinUriReadResolution {
  ExternalReadPathResolution reference;
  Id string = none;        // original ObjectGraph.strings identity
  Id embedded_file = none; // original ObjectGraph.embedded_files identity
  const EmbeddedAssetFile *embedded = nullptr; // borrows the immutable graph
  bool uses_xref = false;
  // Present only for the protocol-context overload; absent for embedded,
  // null or invalid UTF8 input. Requires-character-classification never maps.
  std::optional<FileUrlClassification> classification;
};
// Build once for a caller-selected XRef scope. Exact case-sensitive keys;
// no basename/prefix matching or filesystem access. Keep the source table
// alive and unchanged while the index and its returned views are used.
struct NwfData;
class ExternalReferenceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;
  ProteinUriReadResolution query_protein(ProteinUriReadResolution,
                                         FileUrlType) const;

public:
  explicit ExternalReferenceIndex(const ExternalReferenceTable &);
  // Borrows NwfData::path_remaps, shared by all contexts in that document.
  explicit ExternalReferenceIndex(const NwfData &);
  ExternalReadPathResolution scene_path(const NwfReference &) const;
  ExternalPathResolution resolve(const ExternalGeometry &) const;
  // UTF-8 stream read semantics: NUL termination, native conversion and last
  // matching table entry. Raw inspection above retains exact saved byte keys.
  ExternalReadPathResolution resolve_read_path(const ExternalGeometry &) const;
  // QueryXRef on an already converted native wide path; no binary stream error
  // handling or additional UTF-8 conversion. Empty/NUL paths bypass lookup.
  ExternalReadPathResolution query_path(std::u16string_view) const;
  // Read one type13 Protein property's URI in an explicitly selected graph.
  // UTF-8 stream mode only. Embedded entries bypass XRef; remote entries query
  // it; local entries query only when the native absolute-path predicate holds.
  // Supply explicit classification or a verified protocol snapshot/profile.
  // These queries do not use the host filesystem or infer shader texture roles.
  // Returned entry spans borrow this index; embedded bytes borrow the graph.
  ProteinUriReadResolution resolve_protein_uri(const ObjectGraph &, Id owner,
                                               Id property, Id ordinal,
                                               FileUrlType) const;
  ProteinUriReadResolution resolve_protein_uri(const ObjectGraph &, Id owner,
                                               Id property, Id ordinal,
                                               const FileProtocolContext &,
                                               FileUrlGeneration) const;
  // Indexed embedded lookup for bulk reads; avoids rescanning property files.
  ProteinUriReadResolution resolve_protein_uri(const ProteinGraphIndex &,
                                               Id owner, Id property,
                                               Id ordinal,
                                               const FileProtocolContext &,
                                               FileUrlGeneration) const;
};
enum class ExternalReferenceScopeStatus {
  absent,
  available,
  unavailable,
  ambiguous
};
struct ExternalReferenceScope {
  ExternalReferenceScopeStatus status = ExternalReferenceScopeStatus::absent;
  Id block = none; // file directory/ProductData.blocks index, not a model ID
  const ExternalReferenceTable *table = nullptr; // borrowed source record
};
using DatabaseCell = std::variant<std::monostate, int64_t, double, std::string,
                                  std::vector<uint8_t>>;
struct DatabaseForeignKey {
  int64_t id = 0, sequence = 0;
  std::string table, from, on_update, on_delete, match;
  std::optional<std::string> to; // null means the referenced primary key
};
struct DatabaseTable {
  std::string name;
  std::vector<std::string> columns;
  std::vector<std::vector<DatabaseCell>> rows;
  std::vector<DatabaseForeignKey> foreign_keys;
};
struct DatabaseSchemaEntry {
  std::string type, name, table;
  std::optional<std::string> sql; // null for automatic indexes
  int64_t root_page = 0;
};
struct FileDatabase {
  std::string prefix, suffix;
  uint32_t page_size = 0, page_count = 0, user_version = 0;
  std::vector<DatabaseSchemaEntry> schema;
  std::vector<DatabaseTable> tables;
  // Virtual-table DDL remains in schema; rows and module-specific behavior are
  // not evaluated. Ordinary tables, including virtual-table shadow tables,
  // are still returned. A nonempty list makes the enclosing ProductBlock
  // partial.
  std::vector<std::string> unread_virtual_tables;
};
struct Hyperlink {
  std::string url, label;
  Id category = none; // HyperlinkOverrides.objects, type 52
  std::vector<std::array<double, 3>> positions;
  bool url_is_null = false, label_is_null = false;
  // Applied only in the absence of a saved category object.
  std::string_view default_category() const noexcept;
};
// Borrowed metadata view. Strings and category use the attribute graph.
// Positions are packed XYZ triples. Missing strings retain the none ID.
struct MetadataHyperlink {
  Id label = none, url = none;
  Reference category;
  std::span<const double> positions;
  std::string_view default_category(const ObjectGraph &) const;
};
std::vector<MetadataHyperlink> metadata_hyperlinks(const Object &);
// First direct URL attribute in saved order. Does not apply overrides.
std::optional<Reference> url_attribute(const Model &, Id path);
struct HyperlinkOverride {
  uint32_t path_link = none;
  std::vector<Hyperlink> links;
};
struct NodeHyperlinkOverride {
  std::vector<Id> paths; // explicit PathLink or implicit node candidates
  std::vector<Hyperlink> links;
};
struct HyperlinkOverrides {
  std::vector<HyperlinkOverride> paths;
  ObjectGraph objects;
  std::vector<NodeHyperlinkOverride> nodes;
  bool implicit_node_map = false;
  Id model = none;
  bool associations_verified = false;
  std::shared_ptr<const LegacyPathDictionary> embedded_map;
  std::vector<Id> embedded_targets; // parallel to entries after read_scene()
};
struct PropertyOverrideCategory {
  std::string name; // user-visible category name
  std::vector<Property> properties; // names and values use the block graph
  bool name_is_null = false;
  static constexpr std::string_view internal_name = "LcOaPropOverrideCat";
  static constexpr bool recognizes(std::string_view id) noexcept {
    return id == internal_name || id == "LcOaPropOverrideCategory";
  }
  static constexpr std::string_view internal_property_name =
      "LcOaPropOverrideProp";
};
struct PropertyOverride {
  bool node_scope = false;
  std::vector<Id> paths;
  std::vector<PropertyOverrideCategory> categories;
};
struct PropertyOverrides {
  std::vector<PropertyOverride> records;
  ObjectGraph objects;
  bool implicit_node_map = false;
  Id model = none;
  bool associations_verified = false;
  std::shared_ptr<const LegacyPathDictionary> embedded_map;
  std::vector<Id> embedded_targets; // parallel to entries after read_scene()
};
struct NodeOverride {
  uint32_t path_link = none, flags = 0;
};
struct NodeScopedOverride {
  std::vector<Id> paths; // node identity, not one specific occurrence
  uint32_t flags = 0;
};
struct OverridePathMap;
struct NodeOverrides {
  std::vector<NodeOverride> paths;
  std::vector<NodeScopedOverride> nodes;
  bool implicit_node_map = false;
  // Version >= 437: low byte is the override mask, high byte the values.
  // effective = (base & ~mask) | (values & mask). Older words remain raw.
  bool mask_value_encoding = false;
  Id model = none;
  bool associations_verified = false;
  // Before version 34 the block owns its path map. In this case path_link
  // is a resolved model path or none; local IDs remain in embedded_map.
  std::shared_ptr<const OverridePathMap> embedded_map;
};
struct LegacyCacheValidation {
  std::string plugin;
  int32_t plugin_version = 0, collapse_type = 0;
  uint32_t prefix_word = 0;
  int32_t option_count = 0;
  std::vector<Value> option_values; // ordered, IDs in CacheMetadata.objects
  std::array<uint32_t, 2> trailing_words{}; // raw, may include padding
  bool plugin_is_null = false;
};
struct CacheMetadata {
  int32_t version = 0;
  uint32_t flags = 0;
  std::string source_filename, source_sheet;
  int64_t source_timestamp = 0;
  uint64_t source_size = 0;
  std::vector<CachePlugin> plugins;
  std::vector<CachedReference> references;
  std::vector<CacheOption> options;
  bool saved_state = false;
  ObjectGraph objects;
  std::optional<LegacyCacheValidation> legacy; // cache module 5 only
  bool source_filename_is_null = false, source_sheet_is_null = false;
};
enum class NwcCacheStatus : uint8_t {
  matched,
  unsupported_layout,
  source_path,
  source_sheet,
  source_metadata,
  plugin,
  plugin_version,
  collapse_type,
  option_count,
  option_value,
  missing_primary,
  duplicate_primary,
  primary_metadata,
  dependency
};
struct NwcCacheComparison {
  NwcCacheStatus status = NwcCacheStatus::unsupported_layout;
  Id primary = none; // first primary in NwfReference::cached_files
  Id plugin = none;  // modern plugin index, or none for top-level options
  Id option = none;  // first differing top-level or ordered option
  Id reference = none, dependency = none; // failing rows in NWF and NWC
  bool matched() const noexcept { return status == NwcCacheStatus::matched; }
};
// Compare complete decoded snapshots. Pass the reference's owning graph
// (NwfData::option_values or SavedItems::objects). No filesystem access.
NwcCacheComparison compare_nwc_cache(const NwfReference &reference,
                                     const ObjectGraph &values,
                                     const CacheMetadata &cache);
struct CacheDocumentName {
  // Some third-party NWD writers store a filename as the complete
  // LcOpDBCache payload instead of a versioned cache metadata record.
  std::string name;
};
struct SpatialNode {
  uint32_t type = 0; // 0 null, 1 shape, 2 static leaf, 3 static group, 4 single
                     // leaf, 5 dynamic group
  Id parent = none, first_child = none, next_sibling = none;
  Id fragment = none; // raw root-partition fragment slot for type 1/4
  std::optional<Id> partition_fragment_slot() const noexcept {
    return type == 1 || type == 4 ? std::optional<Id>(fragment)
                                  : std::nullopt;
  }
};
struct SpatialHierarchy {
  std::vector<SpatialNode>
      nodes;       // preorder, compact adjacency; no geometry copies
  Id model = none; // owning Scene.models index, filled by read_scene()
  bool associations_verified = false; // hierarchy block -> source model
  bool fragment_slots_verified = false; // partition slots -> Model.instances
  // When verified, native fragment slot -> Model.instances index. Empty when
  // the native bounds/filter mapping could not be reproduced for this file.
  std::vector<Id> fragment_instances;
  std::string fragment_mapping_diagnostic;
  std::optional<Id> instance_for_fragment_slot(Id slot) const noexcept {
    if (!fragment_slots_verified || slot >= fragment_instances.size())
      return std::nullopt;
    return fragment_instances[slot];
  }
};
enum class PublishOption : uint32_t {
  has_password = 1,
  display_on_open = 2,
  has_expiry_date = 16,
  has_been_resaved = 32,
  allow_resave = 64,
  display_at_password = 128,
  embed_textures = 256,
  embed_database_properties = 512,
  prevent_object_property_export = 1024
};
struct PublishInformation {
  Id name = none, class_name = none; // objects below
  uint32_t attribute_flags = 0, flags = 0;
  std::string title, subject, author, publisher, copyright, published_for,
      comments, keywords;
  int64_t published = 0, expires = 0;
  ObjectGraph objects;
  // Title, subject, author, publisher, copyright, published-for, comments,
  // keywords. A true bit distinguishes a null field from an empty string.
  std::array<bool, 8> null_strings{};
  int64_t published_unix_seconds() const noexcept { return published; }
  std::optional<int64_t> expiry_unix_seconds() const noexcept {
    if (!has_option(PublishOption::has_expiry_date))
      return {};
    return expires;
  }
  bool has_option(PublishOption option) const noexcept {
    return (flags & static_cast<uint32_t>(option)) != 0;
  }
  static constexpr uint32_t known_flags = 0x7f3;
  uint32_t unknown_flags() const noexcept { return flags & ~known_flags; }
};
// LightWorks values retain their wire type separately from the C++ storage.
using LightWorksValue =
    std::variant<uint32_t, double, std::string, std::vector<uint8_t>,
                 std::vector<uint32_t>, std::vector<double>,
                 std::vector<std::string>>;
struct LightWorksField {
  uint32_t id = 0, type = 0;
  std::string name; // empty when the file and known schema supply no name
  LightWorksValue value;
};
struct LightWorksFieldDefinition {
  uint32_t id = 0, type = 0;
  std::string name;
};
struct LightWorksDefinition {
  uint32_t type = 0, version = 0;
  std::string name;
  bool stored = false;
  std::vector<LightWorksFieldDefinition> fields;
};
struct LightWorksObject {
  uint32_t type = 0, flags = 0, header_flags = 0;
  std::optional<uint32_t> identity;
  std::optional<std::array<uint8_t, 4>> extension;
  Id parent = none, first_child = none, next_sibling = none;
  Id reference = none; // same archive's object index; no copied object payload
  bool null_reference = false;
  std::vector<LightWorksField> fields;
};
struct LightWorksArchive {
  uint32_t engine_version = 0, encoding = 0, flags = 0, block_bits = 0;
  uint32_t compression = 0, cipher = 0, stream_flags = 0;
  std::string key_name;
  std::vector<uint8_t> cipher_parameters;
  std::vector<LightWorksDefinition> definitions;
  std::vector<LightWorksObject> objects;
  uint32_t frame_count =
      0; // decoded linked pages; object fields may span pages
  uint32_t header_value = none, root_page = 0;
  std::vector<uint8_t> encoded_key; // encoding0 key bytes, before restoration
  std::vector<Id> page_order;       // logical traversal of physical pages
  bool complete = true;
  std::string diagnostic; // first unsupported object/layout in this archive
  std::vector<uint8_t> unparsed_object_stream; // decoded bytes from that object onward
};
struct LightWorksImage {
  uint32_t width = 0, height = 0, bits_per_pixel = 0;
  std::vector<uint8_t> pixels; // packed source bytes; no color conversion
};
// On-demand codec1 (raw) or codec2 (zlib) image decoding. Pass a resolved
// LtImage object, not an identity-reference record. Source fields stay intact.
LightWorksImage decode_lightworks_image(const LightWorksObject &,
                                        uint64_t max_bytes = 256ull << 20);
struct LegacyShaderArgument {
  std::string name;
  uint32_t type = 0;
  LightWorksValue value;
  bool null_string = false;
};
struct LegacyShader {
  std::string name;
  std::vector<LegacyShaderArgument> arguments;
};
struct PresenterEntity {
  uint32_t mode = 0;
  Id archive = none; // PresenterData.archives / PresenterLights.archives
  std::string legacy_material_name;
  std::optional<LegacyShader> legacy_shader;
  std::array<std::optional<LegacyShader>, 5> legacy_material_shaders;
  bool mode_saved = false; // no mode before version 67 or in archive-only records
};
struct PresenterBinding {
  bool node_scope = false;
  std::vector<uint32_t> paths; // exact link or node candidate IDs, file-local
  Id material = none;          // index in PresenterData.materials
  std::optional<uint32_t> legacy_scope; // v2 material dictionary only
  Id terminator = none; // raw signed-negative end of a local node list
};
struct PresenterTextureBinding {
  bool node_scope = false;
  std::vector<uint32_t> paths;
  uint32_t mapping = 0;
  std::optional<PresenterEntity> entity;
  Id terminator = none;
};
struct PresenterData {
  std::optional<bool> enabled;
  bool implicit_node_map = false;
  PresenterEntity background;
  std::vector<PresenterEntity> materials;
  std::vector<PresenterBinding> material_bindings;
  std::vector<PresenterTextureBinding> texture_bindings;
  std::vector<LightWorksArchive> archives;
  Id model = none; // Scene.models index, assigned by read_scene()
  bool associations_verified = false; // selectors checked against Model.paths
  // Before stream version 39. A nested v1 dictionary owns a second map.
  // The map paths are retained once. Selectors live in the bindings above.
  std::optional<uint32_t> legacy_version, material_version, texture_version;
  std::optional<double> legacy_scale;
  std::shared_ptr<const LegacyPathDictionary> material_map, texture_map;
  // Model-local path IDs parallel to each list after scene association.
  std::vector<Id> material_targets, texture_targets;
  // Outer payload and both selector lists were fully consumed. Independent
  // of archive object support and association with a source model.
  bool selectors_decoded = false;
};
struct PresenterLights {
  std::vector<PresenterEntity> lights;
  std::vector<LightWorksArchive> archives;
};
struct RenderStyleData {
  // Freedom 2013 LcOwRenderStyleElement fields. The archive is the saved
  // RenderStyleEntity object; its LightWorks object graph remains file-local.
  std::optional<uint32_t> saved_style; // raw enum value; not normalized
  std::optional<LightWorksArchive> entity;
  std::optional<bool> auto_exposure;
  std::optional<LegacyShader> legacy_shader;
};
struct PresenterForeground {
  PresenterEntity foreground;
  std::vector<LightWorksArchive> archives;
};
struct PresenterEnvironment {
  LightWorksArchive archive;
};
struct PresenterRpcEntity {
  Id archive = none;
  // Saved local XYZ in file order. Instances share the archive.
  std::vector<std::array<double, 3>> positions;
};
struct PresenterRpcData {
  std::vector<PresenterRpcEntity> entities;
  std::vector<LightWorksArchive> archives;
};
struct ProductThumbnail {
  std::vector<uint8_t> raw_payload; // wrapper bytes and PNG are retained verbatim
  uint64_t png_offset = 0, png_size = 0;
  uint32_t width = 0, height = 0;
  uint8_t bit_depth = 0, color_type = 0, compression_method = 0,
          filter_method = 0, interlace_method = 0;
  std::span<const uint8_t> png_bytes() const noexcept {
    if (png_offset > raw_payload.size() ||
        png_size > raw_payload.size() - png_offset)
      return {};
    return std::span<const uint8_t>(raw_payload).subspan(
        static_cast<size_t>(png_offset), static_cast<size_t>(png_size));
  }
  std::span<const uint8_t> wrapper_prefix() const noexcept {
    if (png_offset > raw_payload.size())
      return {};
    return std::span<const uint8_t>(raw_payload).first(
        static_cast<size_t>(png_offset));
  }
  std::span<const uint8_t> wrapper_suffix() const noexcept {
    if (png_offset > raw_payload.size() ||
        png_size > raw_payload.size() - png_offset)
      return {};
    return std::span<const uint8_t>(raw_payload).subspan(
        static_cast<size_t>(png_offset + png_size));
  }
};
using ProductValue = std::variant<
    std::monostate, CurrentView, Background, Headlight, Culling,
    NavigationSpeed, CommentIds, SavedItems, TimeLinerGui, TimeLinerClock,
    TimeLinerSimulation, LegacyTimeLinerDefinitions, DatabaseLinks, GuidStore,
    Grids, SceneStatistics, SceneProperties, ToolState, GraphicsSystemState,
    ExternalReferenceTable, FileDatabase, HyperlinkOverrides,
    GeometryCompression, FileSerial, NodeOverrides, PublishInformation,
    CacheMetadata, CacheDocumentName, TextureSpaceOverrides, SpatialHierarchy,
    PresenterData, PresenterLights, RenderStyleData, ProductThumbnail,
    PropertyOverrides, PresenterForeground, PresenterEnvironment,
    PresenterRpcData>;
// Both whole-table interpretations passed validation. Offsets in each
// SavedItems refer to the same decoded block. No paths are bound here.
struct LegacyTaskAlternatives {
  SavedItems with_planned, without_planned;
};
struct ProductBlock {
  ProductStatus status = ProductStatus::not_handled;
  uint64_t decoded_bytes = 0, consumed_bytes = 0;
  ProductValue value;
  std::string diagnostic;
  // Only attempted incomplete blocks retain their tail. Opaque directory
  // entries can be retrieved explicitly with Document::read_chunk().
  std::vector<uint8_t> unparsed_tail;
  // Non-null only on ambiguous wire 56/57 legacy task tables.
  std::shared_ptr<const LegacyTaskAlternatives> legacy_task_alternatives;
};
struct ProductData {
  uint32_t version = 0;
  std::vector<Chunk> chunks;
  std::vector<SchemaDefinition> schemas;
  std::vector<ProductBlock> blocks; // one per Document::chunks() entry
};
struct AnnotationRef {
  Id item = none, index = none; // original SavedItems item and list offset
  bool operator==(const AnnotationRef &) const = default;
};
enum class AnnotationKind { comment, task_comment, tag };
struct AnnotationLocation {
  Id block = none;
  AnnotationRef source;
  AnnotationKind kind = AnnotationKind::comment;
};
// One ProductData only. Spans expose every occurrence, not a guessed target.
// Only decoded blocks participate. Zero and absent IDs have no lookup entries.
class SavedAnnotationIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit SavedAnnotationIndex(const ProductData &,
                                uint64_t max_records = 20000000);
  std::span<const AnnotationLocation> comments(uint64_t comment_id) const;
  std::span<const AnnotationLocation> tags_for_comment(uint64_t comment_id) const;
  std::span<const AnnotationLocation> tags(uint64_t tag_id) const;
  // Restrict to ordinary comments of the indicated item. A span of size
  // greater than one is ambiguous, even when the text is identical.
  std::span<const AnnotationLocation> local_comments(Id block, Id item,
                                                     uint64_t comment_id) const;
};
struct EmbeddedResource {
  std::string name;
  uint32_t block_size_hint = 0;
  std::vector<uint8_t> bytes; // original encoded file; no image transcoding
};
struct EmbeddedReference {
  std::u16string filename;
  std::string chunk_name; // native UTF-8 bytes, including unpaired surrogates
  bool local = false;     // original URL begins with nwd:///.#
};
// Native nwd:/// URL syntax, NUL termination and separator selection. No URL
// unescaping, filesystem lookup or implicit selection of a containing file.
std::optional<EmbeddedReference>
parse_embedded_reference(std::u16string_view path);
struct EmbeddedResourceLookup {
  Id block = none; // first matching directory entry; pass to read_resource()
  std::span<const Id> blocks; // all matching entries, borrowed from the index
};
class EmbeddedResourceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  // Index the explicitly selected source file. Keep chunks alive/unchanged.
  explicit EmbeddedResourceIndex(std::span<const Chunk> chunks);
  // Exact NUL-terminated byte identity, with native first-match precedence.
  EmbeddedResourceLookup find(std::string_view chunk_name) const;
};
struct Scene {
  uint32_t version = 0;
  std::string header;
  std::vector<Chunk> chunks;
  std::vector<bool>
      parsed_chunks; // one per directory entry; false means opaque/unparsed
  std::vector<Model> models;
  std::vector<SchemaDefinition> schemas;
  std::vector<CurrentView> current_views;
  std::vector<EmbeddedResource> resources;
  std::shared_ptr<const ProductData> products;
  Timing timing;
  std::vector<std::string> warnings;
};
// One index per decoded LcOpLightsElement. All candidates are in the
// same model namespace. Equal fields do not establish occurrence identity.
class SavedLightIndex {
public:
  enum class Basis { unavailable, no_asset, protein_guid, json_content };
private:
  struct Range {
    Id first = 0, count = 0;
  };
  struct Entry {
    Range asset, state;
    Basis basis = Basis::unavailable;
  };
  const Entry &entry(Id) const;
  Id model_ = none;
  std::vector<Entry> entries_;
  std::vector<Reference> matches_;

public:
  // Requires scene.products. A missing or ambiguous model namespace
  // yields model() == none. The index owns its results.
  SavedLightIndex(const Scene &, Id block);
  Id model() const noexcept { return model_; }
  Basis basis(Id item) const { return entry(item).basis; }
  // Same light type and nonzero type-182 GUID or nonempty type-185 JSON.
  std::span<const Reference> candidates(Id saved_item) const;
  // Also require bit-exact numeric payload and state words. Includes
  // no-asset lights only when both objects have no asset reference.
  std::span<const Reference> state_candidates(Id saved_item) const;
};
// One root LcOpXRefTable applies to the file's streams, including named sheets.
// Prefixed tables are not substitutes. Scene lookup requires loaded products;
// ProductData lookup also supports NWF. Keep the source storage
// alive/unchanged.
ExternalReferenceScope external_reference_scope(const Scene &);
ExternalReferenceScope external_reference_scope(const ProductData &);
// Directory-only lookup reports unavailable for an existing unique root.
ExternalReferenceScope external_reference_scope(std::span<const Chunk>);
// Expands the native nwd:///.#resource form using an explicitly supplied file
// name. Performs no filesystem lookup or general path normalization.
std::u16string expand_embedded_reference_path(std::u16string_view path,
                                              std::u16string_view filename);
struct OverridePathMap {
  uint32_t kind = 0, flags = 0;
  std::vector<NwfPath> paths; // slot zero is the partition root or null
  std::vector<Id> links;      // wire IDs parallel to NodeOverrides::paths
};
// One material element, including empty resets. IDs refer to this NWF
// context's appearance_overrides and appearance_values, never a child model.
struct NwfAppearanceSnapshot {
  Id chunk = none, first_selection = 0, selection_count = 0;
  Id default_appearance = none; // absent/null/non-appearance tail resets
  uint32_t tail_type = 0;
  Id tail_index = none; // 55: appearance, 54: material, 182/185: asset
};
// Before version 34 each appearance owns a separate implicit path set.
// Slot zero represents the root. Kind 0 selects nothing, 1 selects the root,
// 2 selects the terminal entries. Positive-depth ancestors are retained.
struct ImplicitPathSet {
  uint32_t kind = 0, flags = 0;
  std::vector<NwfPath> paths;
};
struct AppearanceSelection {
  Id appearance = none;
  // Local terminal indices when implicit_set is present, otherwise the
  // original NWF PathMap links. Neither numbering indexes Model.paths.
  std::vector<Id> paths;
  std::shared_ptr<const ImplicitPathSet> implicit_set;
};
struct NwfTransformOverride {
  Id path = none; // NWF path-map ID
  uint32_t flags = 0;
  // Native row-vector order: identity=0 values, linear=9, translation=3,
  // affine=12, projective=16. Records retain their original order.
  std::vector<double> values;
  Id chunk = none; // Document directory index, none for standalone decoding
};
// One sheet-scoped NWF payload context. Chunk IDs index the owning
// Document::chunks() directory; selector IDs remain local to this context.
struct NwfContext {
  std::string name_space;
  Id scene_set_chunk = none, path_map_chunk = none;
  std::vector<Id> appearance_chunks, transform_chunks, texture_space_chunks;
  ObjectGraph option_values;
  std::vector<NwfReference> references;
  uint32_t linear_units = 0, angular_units = 0, path_map_kind = 0,
           path_map_flags = 0;
  std::array<double, 3> up{}, front{}, north{};
  std::vector<NwfPath> paths; // indexed by wire ID, same as NwfData
  Model appearance_values;
  std::vector<AppearanceSelection> appearance_overrides;
  std::vector<NwfTransformOverride> transform_overrides;
  std::vector<NwfTextureSpace> texture_spaces;
  Id global_asset = none; // compatibility: direct asset tail of last block
  std::vector<NwfAppearanceSnapshot> appearance_snapshots;
  std::vector<std::string> unparsed_core;
  std::shared_ptr<const LegacyPathDictionary> texture_space_map;
};
struct NwfData {
  std::string path_map_namespace;  // directory prefix owning the implicit map
  std::vector<bool> parsed_chunks; // Document directory coverage; standalone
                                   // decoders leave empty
  Id scene_set_chunk = none, path_map_chunk = none;
  std::vector<Id> appearance_chunks, transform_chunks, texture_space_chunks;
  ObjectGraph option_values;
  std::vector<NwfReference> references;
  uint32_t linear_units = 0, angular_units = 0, path_map_kind = 0,
           path_map_flags = 0;
  std::array<double, 3> up{}, front{}, north{};
  std::vector<NwfPath>
      paths;               // implicit map: 0 root, 1+ selectors, none null
  Model appearance_values; // shared appearances/materials/assets only
  std::vector<AppearanceSelection> appearance_overrides;
  std::vector<NwfTransformOverride> transform_overrides;
  std::vector<NwfTextureSpace> texture_spaces;
  Id global_asset = none; // compatibility: direct asset tail of last block
  std::vector<NwfAppearanceSnapshot> appearance_snapshots;
  std::string saved_filename, xref_json;
  std::vector<std::pair<std::string, std::string>> path_remaps;
  std::vector<std::string> unparsed_core;
  // Other sheet namespaces in directory order. The legacy fields above hold
  // the default context ("cache" when present, otherwise the first context).
  std::vector<NwfContext> additional_contexts;
  std::shared_ptr<const LegacyPathDictionary> texture_space_map;
};
NwfData decode_nwf_scene_set(std::span<const uint8_t>, uint32_t version,
                             Options options = {});
void decode_nwf_path_map(NwfData &, std::span<const uint8_t>);
void decode_nwf_transforms(NwfData &, std::span<const uint8_t>);
void decode_nwf_texture_spaces(NwfData &, std::span<const uint8_t>,
                               uint32_t version);
// Scope is the entire directory prefix before the final backslash. The
// empty namespace is distinct from "cache". Block IDs index ProductData.
struct SheetItemRef {
  Id block = none, item = none;
  bool operator==(const SheetItemRef &) const = default;
};
struct SheetScope {
  std::string id;
  std::vector<SheetItemRef> items;
  std::vector<Id> scene_sets, geometry, partitions;
  std::vector<Id> scene_properties, backgrounds, thumbnails, current_views;
  std::vector<Id> models; // populated by sheet_catalog(Scene)
  std::vector<Id> lights, headlights; // directory order, including duplicates
};
enum class SheetDefaultStatus {
  absent, incomplete, ambiguous, unmatched, matched
};
enum class SheetGuidStatus { unavailable, equal, different };
enum class SheetSourceStatus : uint8_t {
  invalid_item, no_scene_set, duplicate_scene_set, context_unavailable,
  no_source_guid, unmatched, unique, ambiguous
};
struct SheetSourceLink {
  SheetSourceStatus status = SheetSourceStatus::invalid_item;
  Id scene_set = none; // directory index of the unique local SceneSet
  // Positions in that SceneSet's references. Only nonzero source GUIDs.
  std::span<const Id> references;
};
struct SheetInitialPath {
  ExternalReferenceScopeStatus scope = ExternalReferenceScopeStatus::absent;
  Id xref_block = none;
  // Absent for missing fields, invalid items or an indeterminate root table.
  std::optional<ExternalReadPathResolution> file;
};
// Supply products and optional NWF contexts from the same document. Keep
// both immutable and alive. Returned spans borrow the index, including
// duplicate root-table keys and repeated reference occurrences.
class SheetSourceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl;

public:
  explicit SheetSourceIndex(const ProductData &, const NwfData * = nullptr);
  SheetInitialPath initial_path(SheetItemRef) const;
  SheetSourceLink source_link(SheetItemRef) const;
};
struct SheetCatalog {
  std::vector<SheetScope> scopes;
  std::vector<Id> file_info_blocks;
  SheetDefaultStatus default_status = SheetDefaultStatus::absent;
  Id default_scope = none; // unique FileInfo child, may lack a local anchor
  const SheetScope *find(std::string_view id) const noexcept;
  const SheetScope *saved_default() const noexcept;
};
// All occurrences are retained. A GUID comparison is evidence only and
// does not redirect a sheet to another namespace.
SheetCatalog sheet_catalog(const ProductData &);
SheetCatalog sheet_catalog(const Scene &); // requires scene.products
const SavedItem *sheet_item(const ProductData &, SheetItemRef) noexcept;
SheetGuidStatus sheet_scene_guid(const ProductData &, SheetItemRef,
                                 Id scene_properties_block) noexcept;
std::optional<MetadataPaperStyleFields>
sheet_paper(const ProductData &, Id background_block) noexcept;

// A 2D shape's local affine and its representation's measurement transform
// are different stages. The latter is identity without a saved viewport
// matrix. No paper, canvas, display-unit or project transforms are applied.
struct PlotMeasureSpace {
  std::array<double, 9> matrix{1, 0, 0, 0, 1, 0, 0, 0, 1};
  Reference appearance, viewport;
  bool has_matrix = false;
  std::array<double, 3> homogeneous(std::array<double, 2> world) const noexcept;
  std::optional<std::array<double, 2>>
  project(std::array<double, 2> world) const noexcept;
};
PlotMeasureSpace plot_measure_space(const ObjectGraph &, Id representation);
class Document {
  friend class GeometryStore;
  Document() = default;
  struct Impl;
  std::shared_ptr<Impl> impl_;
  std::vector<uint8_t> read_product_payload(size_t index) const;
  enum class ProductFilter { all, catalog, sheet };
  ProductData read_products_impl(ProductFilter,
                                 std::optional<std::string_view>) const;
  NwfData read_nwf_impl(std::string_view, bool exact) const;
  Scene read_scene_impl(std::optional<std::string_view>) const;

public:
  explicit Document(const std::filesystem::path &path, Options options = {});
  // Retains the buffer. No alias may modify or resize it while in use.
  static Document from_bytes(std::shared_ptr<const std::vector<uint8_t>> bytes,
                             Options options = {});
  uint32_t version() const;
  const std::string &header() const;
  const std::vector<Chunk> &chunks() const;
  std::vector<uint8_t> read_chunk(size_t index) const;
  EmbeddedResource read_resource(size_t index) const;
  EmbeddedResource read_resource_limited(size_t index,
                                         uint64_t max_payload_bytes) const;
  Scene read_scene() const;
  // Exact namespace, including the bare namespace (""). Reject duplicate
  // or missing anchors. Unselected directory slots retain their original IDs.
  Scene read_scene_sheet(std::string_view id) const;
  NwfData read_nwf_sheet(std::string_view id) const;
  // Catalog reads only FileInfo and schema dependencies. Sheet products
  // also include scene properties, backgrounds, lights, headlights,
  // current views, thumbnails and the root XRef table.
  SheetCatalog read_sheet_catalog() const;
  ProductData read_sheet_products() const;
  NwfData read_nwf() const;
  // Select one exact NWF namespace for downstream project import. An empty
  // namespace selects cache if present, otherwise the first context.
  NwfData read_nwf_context(std::string_view name_space) const;
  ProductData
  read_products() const; // also works for NWF without embedded geometry
  const Options &options() const;
};
// Applies only to unresolved native NWF appearance links. It never
// relaxes transforms, saved selections or the shared PathMap.
enum class NwfAppearanceRecovery {
  disabled, inspect, apply_unique,
  apply_revisions // also accept corroborated hierarchy and fragment changes
};
// Runtime PathLink states are computed, never read from a list of IDs.
// Select the consumer explicitly. The NWF projection defaults to the modern profile.
enum class PathLinkProfile {
  freedom_2013, exporter_2017_manage_2026, manage_2026
};
// Name comparison alone cannot establish a reference identity.
enum class NwfPartitionName : uint8_t {
  untested, exact, suffix, bypassed, mismatch, unknown
};
NwfPartitionName compare_nwf_partition_names(std::string_view saved,
                                              std::string_view source,
                                              PathLinkProfile);
struct PathLinkSelection {
  uint8_t state = 1;
  std::vector<size_t> slots; // retained input positions, including null links
};
// Input states are in request order (one per link), not a table indexed by ID.
uint8_t single_path_state(uint8_t state, PathLinkProfile, uint32_t mode);
PathLinkSelection filter_path_states(std::span<const uint8_t> states,
                                     PathLinkProfile, uint32_t mode);

enum class NwfPathEvidence {
  unavailable, null_root, aggregate, structure, fragments_and_bounds, guid,
  ambiguous, unmatched, displaced
};
// Priority of the chosen child within its source group, before scoring.
// "deferred" denotes a slot already paired with a different saved ordinal.
enum class NwfSiblingOrder : uint8_t {
  unavailable, predicted, saved, previous, lower, upper, interval, remaining,
  deferred
};
struct NwfPathMatch {
  NwfPathEvidence evidence = NwfPathEvidence::unavailable;
  Id node = none, path = none; // model occurrence and source path
  Id via = none; // saved link supplying this result (may be a descendant)
  uint8_t state = 6; // standalone default, tables use missing_state()
  double score = 0; // arbitration score, not a confidence or probability
  Id source_sibling = none; // original child vector order, structural results only
  NwfSiblingOrder sibling_order = NwfSiblingOrder::unavailable;
  bool guid_difference = false; // different GUID on this structural prefix
  NwfPartitionName partition_name = NwfPartitionName::untested;
};
enum class NwfPathDomain : uint8_t {
  global, product, appearance,
  // Only if a Presenter block has a second, distinct texture table.
  presenter_texture
};
struct NwfPathTable {
  Id owner = none;
  std::vector<NwfPathMatch> links; // indices in the selected map or set
  PathLinkProfile profile = PathLinkProfile::exporter_2017_manage_2026;
  NwfPathDomain domain = NwfPathDomain::global;
  Id record = none; // product block or appearance selection for local IDs
  bool signed_nulls = false; // NW3 saved selections allow any negative ID
  uint8_t missing_state() const {
    return profile == PathLinkProfile::freedom_2013 ? 5 : 6;
  }
  uint8_t state(Id link) const {
    if (link == none || (signed_nulls && link > uint32_t(INT32_MAX)))
      return 0;
    return link < links.size() ? links[link].state : missing_state();
  }
  uint8_t single(Id link, uint32_t mode) const {
    return single_path_state(state(link), profile, mode);
  }
  PathLinkSelection filter(std::span<const Id> links, uint32_t mode) const;
};
struct ProjectOptions {
  Options reader;
  // Exact root NWF namespace. Nested references use their own partition
  // field independently. Empty selects cache or the first context.
  std::string nwf_context_namespace;
  std::vector<std::filesystem::path> search_paths;
  std::vector<std::pair<std::string, std::filesystem::path>> remaps;
  bool load_textures = true;
  uint32_t max_reference_depth = 32;
  bool resolve_external_geometry =
      true; // locate files and, when enabled, index external RCS resources
  FileProtocolContext protein_protocols{};
  // Explicit URL-classifier profile; independent of file wire version.
  FileUrlGeneration protein_url_generation = FileUrlGeneration::v2026;
  bool load_external_rcs = true;
  uint64_t max_external_rcs_voxels = 1000000;
  // Allow matching NWC snapshots of loader inputs. Explicit remaps win.
  bool use_nwc_companions = true;
  // Also accept unique v72 3DS hierarchy and bounds matches without a
  // matching fragment checksum. See StudioBinding for per-path evidence.
  bool accept_studio_bounds = false;
  NwfAppearanceRecovery appearance_recovery = NwfAppearanceRecovery::disabled;
  // Diagnostic projection only. Does not apply matches to project bindings.
  bool index_nwf_paths = false;
  // Select the matching algorithm explicitly, independent of file version.
  PathLinkProfile nwf_path_profile = PathLinkProfile::exporter_2017_manage_2026;
  // Opt-in root selection for either embedded scenes or NWF. Choose only
  // one of these options or nwf_context_namespace. Nested refs are unchanged.
  std::optional<std::string> root_sheet_id;
  bool use_saved_default_sheet = false;
  // Nested RCP scans also require load_external_rcs. Zero disables RCP.
  uint32_t max_external_rcp_runtime_records = 4096;
  // Bind native point-cloud occurrences in global NWF maps. Voxel identity
  // checks registration and bounds, not converted fragment checksums.
  bool bind_native_cloud_paths = false;
  // Global NWF maps only. Retain native RFA entity occurrences when all
  // physical partitions agree. No converted fragment checksums inferred.
  bool bind_native_rfa_paths = false;
  // Total distinct embedded SceneSet payload bytes per load. Zero disables.
  uint64_t max_embedded_scene_bytes = 2ull << 30;
  // Resolve light assets. Saved blocks require reader.products.
  // load_textures controls reading external bytes, including IES.
  bool load_light_resources = false;
};
class RfaData; // See nwd/rfa.hpp
class FbxData; // See nwd/fbx.hpp
struct StudioData; // Optional 3DS source records, see nwd/studio.hpp
struct ProjectSource {
  std::filesystem::path path;
  uint32_t version = 0;
  std::shared_ptr<const Scene> scene;
  std::shared_ptr<const NwfData> nwf;
  std::shared_ptr<const ProductData> products;
  std::shared_ptr<const StudioData> studio; // NWF external 3DS, version is 0
  // Direct point cloud sources have version 0 and no Scene or NwfData.
  // Use node.source for the shared index, node.reference for the occurrence.
  std::shared_ptr<const RcsReader> rcs;
  std::shared_ptr<const RcpProjectReader> rcp;
  std::shared_ptr<const FbxData> fbx; // Native FBX source, version is 0
  std::shared_ptr<const RfaData> rfa; // Native family records, version is 0
  // path names the physical file. Follow these directory indices in order
  // through read_resource() and Document::from_bytes() to reach this source.
  std::vector<Id> embedded_blocks;
};
enum class NwfOverrideProfile { native2013, native2017, native2026 };
struct NwfRootState {
  // Project node ID of the partition occurrence. A single-reference NWF
  // reuses its child's partition, even through multiple nested wrappers.
  Id partition_node = none;
  uint8_t original = 0, applied_2013 = 0;
  bool generated = false; // empty or multi-reference SceneSet
};
class ModelIndex;
struct ProjectNode {
  Id parent = none, source = none, model = none, reference = none;
  // Legacy values/mask patch serialized on the owning NWF reference (before
  // version64); retained per occurrence and never applied to shared models.
  std::optional<NwfLegacyOverridePatch> legacy_override_patch;
  // Full 32-bit merge preview at this occurrence, using the incoming
  // 2013 byte. Only populated for a local patch and an identified target.
  std::optional<uint32_t> legacy_effective_root_original_overrides;
  std::string name, requested_path, status;
  std::array<double, 16> to_parent{1, 0, 0, 0, 0, 1, 0, 0,
                                   0, 0, 1, 0, 0, 0, 0, 1}; // meters to meters
  bool placement_supported = true;
  // Change of transform hint relative to the source base (false at NWF root).
  // Independent of the direction override selected by load_flags bit 2.
  bool orientation_changed = false;
  // requested_path remains the original source. ProjectSource holds the NWC.
  bool used_nwc_companion = false;
  NwfRootState root_overrides; // after this stage, before enclosing aliases
  // Occurrence-scoped material state. Only a reset over earlier assignments
  // needs the shared fragment index. No defaults are expanded per instance.
  Id appearance_owner = none;
  Id first_default_owner = none, first_default_snapshot = none;
  std::shared_ptr<const ModelIndex> appearance_reset_index;
  // Last matching root XRef row in the parent NWF, before caller remaps.
  Id scene_xref_entry = none;
  bool scene_caller_remapped = false;
  // Candidate indices in the immediate container, including ambiguous hits.
  std::vector<Id> scene_resource_blocks;
};
struct ProjectAppearance {
  Id source = none, model = none,
     appearance = none; // model=none: NWF appearance_values
};
struct AppliedAppearance {
  Id node = none, instance = none;
  ProjectAppearance appearance;
  Id owner = none, selection = none; // occurrence and NWF selection index
};
struct ProjectAppearanceStack {
  ProjectAppearance base;
  // Explicit groups in application order, including superseded records.
  // Defaults and resets are stored separately in appearance_snapshots.
  std::span<const AppliedAppearance> overrides;
};
struct AppliedTransform {
  Id owner = none, node = none, instance = none;
  std::array<double, 16> matrix{}; // meters; applied in the owner NWF frame
};
// A native target never denotes a Model path. A scan or voxel in a direct
// RCS uses runtime == none. Only a voxel has a descriptor index.
struct NativeCloudTarget {
  enum class Kind : uint8_t { file, scan, voxel };
  Kind kind = Kind::file;
  Id node = none, runtime = none, voxel = none;
  bool operator==(const NativeCloudTarget &) const = default;
};
// Scoped to one direct NWF occurrence and its global PathMap. A branch
// preserves a saved grouping, not a complete list of native category members.
struct NativeRfaTarget {
  enum class Kind : uint8_t { file, branch, entity };
  Kind kind = Kind::file;
  Id node = none, link = none, parent = none; // parent in Project::rfa_targets
  Id entity = none, frame = none; // saved ID and assembly frame for entities
  // Bounds evidence on the saved endpoint only, in metres. The tight box
  // may include geometry outside this definition's own edge samples.
  std::optional<double> edge_error, tight_error;
};
struct TextureSpaceAssignment {
  Id owner = none, node = none, path = none, record = none;
  // record indexes the owning NWF's texture_spaces. A node-scope record also
  // addresses other occurrences of the same source graph/object identity.
  // The implicit project root uses node == owner and path == none.
  // Native assignments use node == cloud.node and path == none.
  NativeCloudTarget cloud{};
};
enum class ProductBindingKind {
  presenter_material,
  presenter_texture,
  hyperlink,
  node_override,
  texture_space,
  property_override
};
enum class ProductBindingStatus { resolved, empty, unresolved, native_cloud, native_rfa };
struct ProductBinding {
  Id owner = none; // Project.nodes NWF occurrence; its source owns the block
  Id block = none, record = none;
  ProductBindingKind kind = ProductBindingKind::node_override;
  bool node_scope = false;
  ProductBindingStatus status = ProductBindingStatus::unresolved;
  Id node = none, path = none; // target ProjectNode and source Model.paths
  // A selector for NWF PathMap root ID 0 addresses the owning project node
  // and all of its reference occurrences, rather than one source model path.
  bool project_root = false;
  NativeCloudTarget cloud{}; // only for status native_cloud
  Id rfa_target = none; // Project::rfa_targets for status native_rfa
};
// One original NWF transform record on a particular project occurrence.
// A resolved target identifies a path, independently of matrix application.
struct NwfTransformBinding {
  Id owner = none, record = none; // record indexes owner source transform_overrides
  ProductBindingStatus status = ProductBindingStatus::unresolved;
  Id node = none, path = none; // Project.nodes and source Model.paths
  bool project_root = false;   // node is the NWF owner, path is none
};
// One slot in AppearanceSelection::paths, or one empty binding if the
// selection has no slots. A resolved path need not contain any fragments.
struct NwfAppearanceBinding {
  Id owner = none, selection = none, slot = none;
  ProductBindingStatus status = ProductBindingStatus::unresolved;
  Id node = none, path = none;
  bool project_root = false; // node is owner and path is none
  // Earlier slot with the same resolved implicit-set target. The target
  // receives this group's appearance only once. Explicit links stay ordered.
  Id duplicate_of = none;
  Id candidate = none; // Project.appearance_candidates, also in inspect mode
  // Resolved split: node identifies the occurrence, path stays none.
  // Read every source path from appearance_candidates[candidate].related_paths.
  bool multiple_paths = false;
  Id rfa_target = none; // Project::rfa_targets for status native_rfa
};
// The block selects the namespace. With a SavedItems::embedded_path_map(),
// path_link is the local map ID, including signed null markers. For a pre-3
// inline clash use LegacyClashPath::binding_id() in the derived table.
struct SavedPathBinding {
  Id owner = none, block = none, path_link = none;
  ProductBindingStatus status = ProductBindingStatus::unresolved;
  Id node = none, path = none;
  // A resolved NWF implicit root addresses the owner's project subtree,
  // rather than an arbitrary referenced model's path0.
  bool project_root = false;
  NativeCloudTarget cloud{}; // only for status native_cloud
  Id rfa_target = none; // Project::rfa_targets for status native_rfa
};
SelectionLocator parse_selection_locator(std::string_view,
                                         uint64_t max_parts = 1000000);
enum class SelectionTargetStatus {
  resolved,
  tree_root,
  missing,
  ambiguous,
  unsupported_root,
  unavailable
};
struct SelectionTarget {
  SelectionTargetStatus status = SelectionTargetStatus::missing;
  Id block = none, item = none; // ProductData.blocks / SavedItems.items
};
struct SelectionLocatorResult {
  bool select_all = false;
  std::vector<SelectionTarget> targets; // one per locator path, same order
};
// Reusable name index. Owns its names/indices, not model or selection payloads.
// Resolves saved-item identities; it does not evaluate their search conditions.
class SelectionSetIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit SelectionSetIndex(const ProductData &,
                             uint64_t max_items = 10000000);
  SelectionLocatorResult resolve(std::string_view owner_chunk,
                                 const SelectionLocator &) const;
};
enum class ScalarField : uint8_t { none, nat64_value, text, presenter_mapping };
struct PropertyReference {
  Reference attribute; // source Model.graphs attribute object
  Id property = none;  // Object.properties index, or none for non-vector fields
  ScalarField scalar = ScalarField::none;
  // Scalar leaf in visit_schema_properties order, scoped to attribute.
  Id schema_ordinal = none;
};
// Borrowed source context. graphs is needed only for name-valued references.
struct SearchValueView {
  const Value &value;
  const ObjectGraph &strings;
  std::span<const ObjectGraph> graphs{};
};
struct SearchTextOptions {
  bool ignore_case = false, ignore_accents = false, ignore_widths = false;
};
// Runtime preferences for the 2026/2027 numeric search rules. Precompute
// once per world/display pair. The file version does not imply these settings.
class SearchNumericContext {
  std::array<double, 4> tolerances_{};

public:
  SearchNumericContext(uint32_t world_units, uint32_t display_units,
                       int32_t decimal_places);
  double tolerance(uint32_t candidate_tag) const noexcept;
  // Returns no result for incompatible or nonnumeric tags. Direction matters.
  // This comparison is not a strict weak ordering and must not be used to sort.
  std::optional<int> compare(const Value &candidate,
                             const Value &target) const noexcept;
};
// Application-specific handling of nonnumeric values. This is independent
// of numeric tolerances and category/property name lookup.
enum class SearchValueProfile { portable, legacy_2017, modern_2026 };
struct SearchValueOptions {
  SearchTextOptions text;
  // Explicit policy: older search uses exact numeric order; newer applications
  // may use unit-dependent tolerances. A callback takes precedence over exact.
  bool exact_numeric_order = false;
  std::function<std::optional<int>(SearchValueView, SearchValueView)>
      compare_numeric;
  // Supply the application's complete text normalization when flags are used.
  // Width normalization uses full-width wildcard characters U+FF0A/U+FF1F.
  std::function<std::optional<std::u16string>(std::u16string_view,
                                              const SearchTextOptions &)>
      transform;
  uint64_t max_text_units = 1ull << 20;
  uint64_t max_match_steps = 100000000;
  // Enables tolerant numeric equality and order. An explicit compare_numeric
  // callback still overrides the four ordering operators only.
  std::optional<SearchNumericContext> modern_numeric;
  // Portable keeps both name fields and raw payload equality, rejecting
  // noncanonical booleans. Modern compares name displays, normalizes booleans
  // and treats same-tag 9 or 13 as equal for saved searches only.
  SearchValueProfile profile = SearchValueProfile::portable;
};
enum class SearchValueStatus {
  match,
  no_match,
  text_context_required,
  unsupported_operation,
  unsupported_value,
  numeric_context_required
};
bool search_storage_type_equal(const Value &, const Value &) noexcept;
// Evaluates the value phase (operators5..15) for an existing property.
// Category, property-name, negate, grouping and selection-scope logic are
// separate.
SearchValueStatus search_value_match(SearchOperator, SearchValueView candidate,
                                     SearchValueView target,
                                     const SearchValueOptions & = {});
// Opt in to generated fields by supplying their localized display names.
// For a stand-alone index supply the scene's stream version. Project and
// scene selection readers set it from the owner of each model.
struct ScalarIndexOptions {
  MetadataRegistry profile = MetadataRegistry::manage_2026;
  std::optional<uint32_t> source_version;
  std::optional<std::string> nat64_display, text_display;
};
// Type 184. The definition table is borrowed during index construction.
// Scene and project selections bind both source fields per target model.
struct SchemaIndexOptions {
  std::optional<uint32_t> source_version;
  std::optional<std::span<const SchemaDefinition>> schemas;
  // Opt into a default category for attributes without an explicit class.
  MetadataRegistry profile = MetadataRegistry::manage_2026;
  std::optional<std::string> default_category_display;
  // Without a resolver only nonempty ASCII display IDs are used as labels.
  // The callback can translate a display ID, but cannot change its identity.
  std::function<std::optional<std::string>(std::string_view)> display_name;
  // The view and its path expire on return. By default only strings and
  // GUIDs have value labels. Use the source reference for occurrence IDs.
  std::function<std::optional<std::string>(const Model &, PropertyReference,
                                           const SchemaPropertyView &)>
      format_value;
};
// Type 98. Labels are supplied in the locator's language. A stored class
// overrides the profile default. Slots follow PresenterMapping (including 4).
struct PresenterMappingIndexOptions {
  MetadataRegistry profile = MetadataRegistry::manage_2026;
  std::optional<std::string> default_category_display;
  std::string property_display;
  std::array<std::optional<std::string>, 6> value_display{};
};
// Immutable UTF-8 .name resource table. Each input is the complete text of
// one file in the same locale. No file access, process locale or DLL lookup.
struct NameResourceLimits {
  uint64_t max_input_bytes = 32ull << 20;
  uint64_t max_entries = 200000;
  uint64_t max_expanded_bytes = 64ull << 20;
  uint32_t max_depth = 64;
};
class NameResources {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit NameResources(std::span<const std::string_view> files,
                         NameResourceLimits = {});
  size_t size() const noexcept;
  // Views borrow the shared table. A raw entry without a resolved display
  // has a missing substitution. Literal percent placeholders are preserved.
  std::optional<std::string_view> raw(std::string_view key) const;
  std::optional<std::string_view> display(std::string_view key) const;
  std::optional<std::string_view> linear_unit(uint32_t unit) const;
};
// Values after decoding the application's linear_format preference.
enum class PropertyLinearStyle : uint32_t {
  decimal, feet_inches, feet_fractional_inches, fractional_inches,
  yards_feet_inches, miles_yards_feet_inches, architectural
};
// Explicit application preferences for property-tree values.
// Unit IDs follow the scene unit fields. Supply the units of the input values.
struct PropertyDecimalOptions {
  uint32_t world_units, display_units;
  uint32_t decimal_places; // 0..17
  uint32_t world_angles = 1, display_angles = 0; // 0 degrees, 1 radians
  char decimal_separator = '.';
  PropertyLinearStyle linear_style = PropertyLinearStyle::decimal;
  bool degrees_minutes_seconds = false;
  uint32_t fractional_precision = 7; // denominator = 2 << precision, 0..7
  // The application format IDs are distinct from the scene's unit IDs.
  // Linear formats 0..15 are shared, 16 is the modern architectural style.
  static PropertyDecimalOptions from_display_units(
      uint32_t world_units, uint32_t world_angles, uint32_t linear_format,
      uint32_t angular_format, uint32_t decimal_places,
      uint32_t fractional_precision, char decimal_separator = '.');
  bool operator==(const PropertyDecimalOptions &) const = default;
};
// Reusable converter for numbers, lengths, angles, areas, volumes and XYZ.
// No count suffix. Returns nullopt for unsupported or nonfinite values.
class PropertyDecimalFormat {
  std::array<double, 4> scales_{};
  std::optional<std::string> linear_, angular_;
  double angle_scale_;
  uint32_t places_;
  char separator_;
  PropertyLinearStyle style_;
  bool dms_;
  uint32_t denominator_;
  std::array<std::optional<std::string>, 4> parts_; // miles to inches
  bool append_decimal(std::string &, double, bool adaptive) const;
  bool append_compound(std::string &, double) const;
  bool append_dms(std::string &, double) const;

public:
  explicit PropertyDecimalFormat(PropertyDecimalOptions,
                                 const NameResources *resources = nullptr);
  std::optional<std::string> label(const Value &) const;
};
struct PropertyIndexOptions {
  bool include_internal = false;
  uint64_t max_entries = 20000000;
  // Limits owned name, display-label and typed-value-key bytes, not allocator
  // overhead or allocations made inside the caller's formatter.
  uint64_t max_label_bytes = 256ull << 20;
  // Overrides built-in vector labels. Return nullopt for missing context.
  std::function<std::optional<std::string>(const Model &, PropertyReference)>
      format_value;
  // format_value only receives vector fields. Scalar labels are derived
  // from the profile and the source bytes.
  std::optional<ScalarIndexOptions> scalars;
  std::optional<SchemaIndexOptions> schema;
  std::optional<PresenterMappingIndexOptions> presenter_mapping;
  // Use tag-8 name displays. Counted values group by display, while
  // uncounted names retain both fields. Custom labels still take precedence.
  bool name_values = false;
  // Decimal labels for signed/unsigned 32/64-bit integer fields. Custom
  // formatters still supply the entire base label when configured.
  bool integer_values = false;
  // Use only the first indexed attribute of each exact category per path.
  // Require the modern " [n]" suffix on value locators and verify the total
  // across placements. No application plugins are invoked.
  bool counted_values = false;
  // Built-in Boolean labels use LcOaDataBooleanTrue/False with Yes/No
  // fallbacks. Counted mode compares nonzero values as true.
  bool boolean_values = false;
  // Optional localized labels for stored names and Boolean values.
  std::optional<NameResources> resources;
  // Explicit linear and angular formats. Counted scalar values use modern
  // tolerances in first-owner order. Custom formatters retain exact grouping.
  std::optional<PropertyDecimalOptions> decimals;
};
enum class PropertyLocatorStatus {
  resolved,
  tree_root,
  missing,
  ambiguous,
  unsupported_root,
  display_context_required,
  unsupported_path,
  unsupported_value,
  count_mismatch
};
struct PropertyLocatorResult {
  PropertyLocatorStatus status = PropertyLocatorStatus::missing;
  // Borrowed from the index; records retain source graph/property identities.
  std::span<const PropertyReference> records;
  // For a counted value, sum of owner path counts over matching fields.
  std::optional<uint64_t> occurrences;
};
// Optional exact internal names in addition to the locator display labels.
// An empty string matches an allocated empty name, never a null field.
struct PropertyLocatorKeys {
  std::optional<std::string_view> category, property;
};
// A counted scalar group retains the exact, unconverted first value.
// Records are borrowed from the index. Separate candidates may have identical
// display text and counts. Never infer which one a saved locator intended.
struct PropertyNumericGroup {
  uint32_t tag;
  double representative;
  uint64_t occurrences;
  std::span<const PropertyReference> records;
};
struct PropertyLocatorBatch {
  PropertyLocatorStatus status = PropertyLocatorStatus::missing;
  // Parallel to input indexes. Local hits are candidates only unless the
  // combined status is resolved. Missing sources contribute no records.
  std::vector<PropertyLocatorResult> sources;
  // Weighted total before checking the suffix. Local statuses refer to the
  // base label, only the batch status validates the combined count.
  std::optional<uint64_t> occurrences;
  // Multi-model decimal groups can have different representatives from the
  // local indexes. Keep the batch alive while consuming these record spans.
  std::shared_ptr<const std::vector<std::vector<PropertyReference>>> regrouped;
  uint64_t replayed_records = 0;
};
// Index direct property vectors and optionally generated attribute fields.
// No application plugins are invoked.
class PropertyLocatorIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;
  struct Match;
  Match lookup(const SelectionLocatorPath &, PropertyLocatorKeys) const;

public:
  explicit PropertyLocatorIndex(const Model &, PropertyIndexOptions = {});
  PropertyLocatorResult resolve(const SelectionLocatorPath &) const;
  PropertyLocatorResult resolve_named(const SelectionLocatorPath &,
                                      PropertyLocatorKeys) const;
  // Inspect all scalar groups matching the full counted label and keys in
  // this index. Empty for an unresolved prefix or missing numeric context.
  // This does not merge candidates or select a winner.
  std::vector<PropertyNumericGroup>
  numeric_candidates(const SelectionLocatorPath &, PropertyLocatorKeys = {},
                     uint64_t max_groups = 1000000) const;
  // Compare names at every prefix and typed values across independently
  // indexed models. Keep all indexes alive while using their record spans.
  static PropertyLocatorBatch
  resolve_across(std::span<const PropertyLocatorIndex>,
                 const SelectionLocatorPath &, PropertyLocatorKeys = {});
  // One positive placement count per index. Does not duplicate source rows.
  static PropertyLocatorBatch
  resolve_weighted(std::span<const PropertyLocatorIndex>,
                   std::span<const uint64_t> placements,
                   const SelectionLocatorPath &, PropertyLocatorKeys = {},
                   uint64_t max_replay_records = 20000000);
  uint64_t entry_count() const noexcept;
  uint64_t label_bytes() const noexcept;
  std::span<const Id> owners(Reference attribute) const;
};
struct ProjectFileReference {
  std::string requested_path, status, diagnostic;
  std::u16string read_path;
  ExternalReadPathStatus read_status = ExternalReadPathStatus::original;
  ExternalReferenceScopeStatus scope_status =
      ExternalReferenceScopeStatus::absent;
  Id xref_block = none, xref_entry = none;
  std::vector<Id> xref_entries;
  bool source_encoding_replaced = false, table_encoding_replaced = false;
  bool uses_xref = true;
  bool caller_remapped = false;
  std::filesystem::path file; // resource container or external file
  std::optional<EmbeddedReference> embedded;
  Id resource_block = none;
  std::vector<Id> resource_blocks;
  std::optional<FileUrlClassification> protein_classification;
  // Directory chain from file to the container holding resource_block.
  std::vector<Id> embedded_blocks;
};
// IDs are local to one Model. A page index addresses Model::geometries,
// a metadata index addresses Model::graphs. Shared nodes have no table index.
enum class ModelRecordScope { geometry, geometry_page, metadata, shared_nodes };
struct ModelRecord {
  ModelRecordScope scope = ModelRecordScope::geometry;
  Id index = none, object = none; // direct geometry has no graph object
  bool operator==(const ModelRecord &) const = default;
};
// Borrowed. Returns null for direct geometry or an invalid graph/object.
const ObjectGraph *record_graph(const Model &, ModelRecord) noexcept;
const ExternalGeometry *external_descriptor(const Model &, ModelRecord) noexcept;

struct PlotResourceFile {
  Id source = none, model = none;
  ModelRecord record;
  enum class Kind { image, font } kind = Kind::image;
  // Encoded file or font and raw pixels are independent. Neither replaces
  // the other. Consult the image header for pixel format and row layout.
  std::shared_ptr<const std::vector<uint8_t>> bytes, pixels;
  std::shared_ptr<const ProjectFileReference> reference; // legacy filename
  std::string status, diagnostic;
};
enum class PlotLinkField { figure_style, fill, stroke, text_brush, font };
struct PlotLinkIssue {
  Id source = none, model = none;
  ModelRecord record;
  PlotLinkField field = PlotLinkField::figure_style;
  PlotLink link;
  PlotLinkStatus status = PlotLinkStatus::unavailable;
};
struct ExternalGeometryFile {
  Id source = none, model = none, geometry = none;
  std::shared_ptr<const ProjectFileReference> reference;
  std::shared_ptr<const RcsReader> rcs; // shared read-only mapping per file
  Id rcs_voxel = none; // valid only when content_status == loaded
  // A loaded RCS reader can still be present when a voxel index is missing or
  // invalid, so callers can inspect the whole external resource.
  enum class ContentStatus {
    not_applicable,
    disabled,
    unresolved,
    loaded,
    descriptor_index_missing,
    descriptor_index_ambiguous,
    descriptor_index_invalid,
    unsupported,
    failed,
    descriptor_schema_invalid,
    descriptor_scan_invalid,
    descriptor_scan_unavailable,
    descriptor_guid_mismatch,
    descriptor_scan_ambiguous
  } content_status = ContentStatus::not_applicable;
  std::string diagnostic;
  // geometry is a page or projected slot, or none for graph-only records.
  // record identifies the exact descriptor, including nested page objects.
  ModelRecord record;
  VxlBinding vxl; // direct RCS is a one-scan source
  std::shared_ptr<const RcpProjectReader> rcp; // vxl.scan indexes external_rcs_files()
};
struct TextureFile {
  Id source = none, model = none, asset = none;
  std::string alias, requested_path, status;
  std::filesystem::path resolved_path;
  std::shared_ptr<const std::vector<uint8_t>>
      bytes; // aliasing view for embedded files
  bool active = false, thumbnail = false;
  std::shared_ptr<const ProjectFileReference> reference;
  std::optional<ProteinUriSlot>
      protein_uri;          // graph selected by source/model/asset
  bool enabled_path = true; // structural reachability, not shader evaluation
  // Index in Asset::files. Embedded-only entries and generated URI requests
  // have no file slot. Equal paths may have distinct slots within one asset.
  Id asset_file = none;
  // Embedded slot providing the bytes, including unique alias matches.
  Id embedded_file = none;
};
// One string value in AssetGraph::description.uris. Indices are local to
// this asset, except for request and the range into Project::texture_targets.
struct AssetTextureUse {
  Id source = none, model = none, asset = none;
  Id owner = none, parameter = none, ordinal = none;
  Id first = 0, count = 0; // saved candidates, in original file order
  Id request = none; // generated URI request in Project::textures, if any
  bool thumbnail = false, reachable = false, enabled_path = false;
};
enum class PresenterResourceOwnerKind : uint8_t {
  background,
  material,
  texture_binding,
  light,
  foreground,
  environment,
  rpc,
  render_style
};
// A serialized LightWorks parameter named "file name". This preserves the
// source object/field identity and does not assign a shader role to the file.
struct PresenterResourceReference {
  Id source = none, model = none, block = none, entity = none;
  Id archive = none, object = none;
  PresenterResourceOwnerKind owner_kind = PresenterResourceOwnerKind::material;
  // Indices in PresenterData.material_bindings or texture_bindings. A material
  // can be selected by more than one binding; background/lights have none.
  std::vector<Id> binding_records;
  uint32_t object_type = 0, name_field = none, value_field = none;
  std::string property_name, raw_path, lookup_path, status;
  std::shared_ptr<const ProjectFileReference> reference;
  std::shared_ptr<const std::vector<uint8_t>>
      bytes; // shared embedded/external bytes when texture loading is enabled
};
// A file-name argument in a model attribute or an older Presenter block.
// block == none identifies a model record. Otherwise entity and bindings
// refer to the original product block, as for PresenterResourceReference.
struct InlinePresenterResource {
  Id source = none, model = none;
  ModelRecord record;
  Id block = none, entity = none;
  PresenterResourceOwnerKind owner_kind = PresenterResourceOwnerKind::material;
  std::vector<Id> binding_records;
  Id slot = none, argument = none; // slot only applies to material shaders
  std::string shader_name, raw_path, status;
  bool null_path = false;
  std::shared_ptr<const ProjectFileReference> reference;
  std::shared_ptr<const std::vector<uint8_t>> bytes;
};
enum class NwfAppearanceEvidence {
  missing_anchor, ambiguous_anchor, missing_target, ambiguous_target,
  unavailable_bounds, changed_bounds, conflicting_target, eligible,
  collapsed_group, split_shape, reclassified_shape
};
// Additional checks for revised geometry. These are inferred associations,
// independent of the original PathMap and its runtime state.
enum class NwfRevisionEvidence {
  none, material_and_entity, composite_partition, logical_shape
};
struct NwfAppearanceCandidate {
  Id owner = none, link = none; // global NWF PathMap ID within this occurrence
  Id anchor_link = none;       // nearest saved non-file ancestor with GUID
  Id node = none, anchor_path = none, path = none; // model occurrence and paths
  uint32_t target_count = 0; // matching descendants, before comparing bounds
  NwfAppearanceEvidence evidence = NwfAppearanceEvidence::missing_anchor;
  bool checksum_match = false, applied = false;
  std::optional<double> bounds_similarity, max_error_meters;
  // Alternative source paths with matching aggregate bounds and fragment
  // count. Only apply_revisions can use these, and only with extra evidence.
  std::vector<Id> related_paths;
  NwfRevisionEvidence revision = NwfRevisionEvidence::none;
  // For material_and_entity and logical_shape, references in the target
  // model's graphs. The latter gets its entity from the immediate parent.
  Reference material_attribute, entity_attribute;
  // Additional logical path check for changed runtime fragment bounds.
  // max_error_meters above always retains the runtime measurement.
  std::optional<double> logical_error_meters;
};
struct StudioBinding {
  Id owner = none, link = none; // NWF occurrence and its PathMap ID
  Id node = none, path = none;  // model occurrence and Model.paths ID
  bool empty_mesh = false;
  bool accepted = false; // checksum, verified empty group or bounds opt-in
  // Single-fragment v72 archive reconstructed from source mesh data.
  // Absence means unsupported. A differing value does not prove a change.
  std::optional<uint32_t> replayed_checksum;
  bool checksum_match = false;
  // A terminal zero-length sequence and the empty box match a named
  // source material group with no faces. No checksum is synthesized.
  bool empty_group_match = false;
  // Ordered v72 multi-fragment replay shared by occurrences of one part.
  // checksum_match requires the complete sequence, including its order.
  std::shared_ptr<const std::vector<uint32_t>> replayed_checksums;
};
struct DwfxSheet; // nwd/dwfx.hpp
struct DwfxSelector {
  Id path = none; // implicit path table of owner
  Id instance = none; // unique GUID and compatible class name
  // Diagnostic only. One named instance without a Guid property, with a
  // consistent explicit W2X object number, class and visual.
  Id name_candidate = none;
  enum class Status { unmatched, ambiguous, class_conflict, matched };
  Status status = Status::unmatched;
};
struct DwfxOccurrence {
  Id owner = none, node = none; // NWF and external reference occurrences
  std::filesystem::path file;
  std::shared_ptr<const DwfxSheet> sheet;
  // Identity evidence within this occurrence. No NWC checksum or placement
  // is inferred. A path can have candidates in several occurrences.
  std::vector<DwfxSelector> selectors;
};
struct LightResources; // See nwd/light_resources.hpp
struct Project {
  std::vector<ProjectSource> sources; // shared scene or selected NWF context
  std::vector<ProjectNode> nodes; // each reference occurrence stays distinct
  // Outermost override that selects a material (flags bit 1), sorted by
  // (node,instance), preserving the legacy material-override projection.
  // Inspect appearance_override_layers / appearance_stack() for all fields.
  std::vector<AppliedAppearance> appearance_overrides;
  // All selected appearance layers, sorted by (node,instance) and retained in
  // application order within each pair. Unlike appearance_overrides, this
  // includes partial overlays without pretending they are complete values.
  std::vector<AppliedAppearance> appearance_override_layers;
  std::vector<AppliedTransform>
      transform_overrides; // sorted (owner,node,instance)
  std::vector<TextureSpaceAssignment> texture_space_assignments;
  std::vector<ProductBinding> product_bindings; // NWF product selectors
  std::vector<TextureFile> textures;
  // Raw Presenter file-name properties with archive/object/field provenance.
  std::vector<PresenterResourceReference> presenter_resources;
  // One per unique geometry record, not per instance. File resolution does not
  // imply decoding of external point-cloud/mesh plugin formats.
  std::vector<ExternalGeometryFile> external_geometry_files;
  std::vector<std::string> warnings;
  bool complete = true;
  // One entry per distinct source identity, sorted by (owner,block,path_link).
  // SavedItems keep the original repeated IDs and field positions.
  std::vector<SavedPathBinding> saved_path_bindings;
  // Retains group targets, duplicates and unresolved records in wire order
  // within each owner. See transform_overrides for per-instance matrices.
  std::vector<NwfTransformBinding> transform_bindings;
  std::vector<NwfAppearanceBinding> appearance_bindings;
  std::vector<StudioBinding> studio_bindings;
  // At most one per (owner, link), shared by repeated material slots.
  std::vector<NwfAppearanceCandidate> appearance_candidates;
  std::vector<NwfPathTable> nwf_path_tables; // global maps, sorted by owner
  std::vector<NwfPathTable> nwf_local_path_tables; // owner, domain, record
  std::vector<PlotResourceFile> plot_resources;
  std::vector<PlotLinkIssue> plot_link_issues;
  std::vector<DwfxOccurrence> dwfx_sheets;
  // Present when texture collection is enabled. Equal aliases share ranges.
  std::vector<AssetTextureUse> texture_uses;
  std::vector<Id> texture_targets; // indices into textures
  std::vector<NativeRfaTarget> rfa_targets; // saved NWF occurrences, parents first
  std::shared_ptr<const LightResources> light_resources;
  // reader.products enables discovery. load_textures controls byte reads.
  std::vector<InlinePresenterResource> inline_presenter_resources;
};
// One dictionary lookup in one source layer. A hit with an empty list
// explicitly clears that value. Different blocks are never merged by name.
enum class DictionaryStatus { missing, found, ambiguous, incomplete };
struct DictionaryMatch {
  DictionaryStatus status = DictionaryStatus::missing;
  Id block = none, record = none;
  Id replaced = 0; // earlier entries for this key within the same block
  const PropertyOverride *properties = nullptr;
  const std::vector<Hyperlink> *links = nullptr;
  const TextureSpace *texture = nullptr;
  const ObjectGraph *objects = nullptr; // property names or link categories
};
// Keep the scene/project alive and unchanged. The index stores references,
// not copies of payloads. Queries on a completed index may run concurrently.
class PathDictionaryIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit PathDictionaryIndex(const Scene &, uint64_t max_entries = 20000000);
  explicit PathDictionaryIndex(const Project &, uint64_t max_entries = 20000000);
  PathDictionaryIndex(Scene &&, uint64_t = 20000000) = delete;
  PathDictionaryIndex(Project &&, uint64_t = 20000000) = delete;
  // Scene: target is a model ID. Project: target is a model occurrence.
  // owner == none selects the embedded scene. Otherwise query just that
  // NWF occurrence. Pass target == owner and path == none for its root.
  // Native keys are paths for properties/links, nodes for texture spaces.
  // Explicit scope also exposes the other dictionary for inspection.
  DictionaryMatch find(ProductBindingKind kind, Id target, Id path,
                       Id owner = none, std::optional<bool> node_scope = {}) const;
  // Query the exact native occurrence in its direct NWF owner.
  DictionaryMatch find_cloud(ProductBindingKind kind, NativeCloudTarget,
                             std::optional<bool> node_scope = {}) const;
  size_t size() const noexcept; // unique keys, without expanding instances
};
const NwfPathTable *nwf_path_table(const Project &, Id owner);
const NwfPathTable *nwf_path_table(const Project &, Id owner, NwfPathDomain,
                                   Id record);
const SavedPathBinding *saved_path_binding(const Project &, Id owner, Id block,
                                           Id path_link);
Project load_project(const std::filesystem::path &, ProjectOptions = {});
// Follow enclosing references to the same partition. Unresolved or ambiguous
// roots return nullopt. The profile describes the loader, not the file version.
std::optional<uint8_t> project_root_overrides(const Project &, Id occurrence,
                                               NwfOverrideProfile);
// Keep the source alive and unchanged. Indexes each queried model once,
// sharing the hierarchy across occurrences. Const queries may run concurrently.
enum class ClashPathStatus {
  unresolved, empty, project_root, primary, fallback, ineligible_group, no_geometry,
  native_cloud, native_rfa
};
struct AnimatorFbx;
struct ClashPathTarget {
  ClashPathStatus status = ClashPathStatus::unresolved;
  Id node = none, model = none; // Project.nodes (none for Scene), Scene.models
  Id path = none, composite_path = none; // outermost composite or path itself
  Id fallback_group = none; // consulted fallback, including rejected groups
  Id expected_group = none; // v423+ writer candidate from primary, if any
  NativeCloudTarget cloud{}; // only for status native_cloud
  Id rfa_target = none; // Project::rfa_targets for status native_rfa
  // If present, model/path are in the merged scene at this input index.
  // fbx_link identifies the saved selector (a group for fallback).
  Id fbx = none, fbx_link = none;
};
enum class ClashFieldState { missing, common, varies, incomplete };
template <class T> struct ClashField {
  ClashFieldState state = ClashFieldState::missing;
  T value{}; // meaningful only when common
};
struct ClashGroupSummary {
  Id item = none, representative = none;
  uint32_t child_count = 0, result_count = 0, status = 0;
  double distance = 0;
  std::array<double, 3> center{};
  std::optional<std::array<std::array<double, 3>, 2>> bounds;
  ClashField<uint32_t> run_test_type;
  ClashField<int64_t> created, approved, resolved;
  // Common identity/name fields point to the first contributing saved item.
  ClashField<Id> approved_by, assigned_to, resolved_by, simulation_name;
  ClashField<uint32_t> simulation_type;
  Id simulation_start = none, simulation_end = none; // earliest/latest items
};
enum class ClashPairStatus {
  unresolved, missing_labels, same_composite, unique, representative, duplicate
};
struct ClashAnnotations {
  Id representative = none;
  // Sources index the original SavedItems. Each list preserves order.
  std::vector<AnnotationRef> comments, redlines;
  // Duplicate items whose status transition requests a runtime comment.
  // No synthetic comment, author, localized message or time is inserted.
  std::vector<Id> reopened, auto_resolved;
};
struct ClashPairEntry {
  Id item = none, test = none, representative = none;
  ClashPairStatus status = ClashPairStatus::unresolved;
  // Only true for tests invoking the pre-427 composite migration.
  bool legacy_merge = false;
  // Normalized status after folding the identified pair in reverse tree order.
  std::optional<uint32_t> merged_status;
  Id approval_source = none, assignment_source = none; // after pair fold
  Id viewpoint_source = none; // saved item, including a camera-less final view
  Id annotations = none; // ClashAnalysis::annotations, shared by the pair
};
struct ClashAnalysis {
  // Ordered by original SavedItems item ID. Groups describe the saved tree.
  std::vector<ClashGroupSummary> groups;
  std::vector<ClashPairEntry> results;
  std::vector<ClashAnnotations> annotations;
};
struct ClashAnalysisOptions {
  // Old NW9 streams retain custom type labels, but clear recognized ones.
  std::optional<std::array<std::string_view, 5>> localized_names;
  uint64_t max_items = 20000000;
  bool include_annotations = false; // project duplicate pairs only
  uint64_t max_annotations = 20000000; // input comments, redlines and transitions
};
class ClashPathIndex {
  struct Impl;
  std::shared_ptr<Impl> impl_;

public:
  explicit ClashPathIndex(const Scene &, uint64_t max_paths = 20000000);
  explicit ClashPathIndex(const Project &, uint64_t max_paths = 20000000);
  // The index copies input pointers. Keep projects, merged scenes and
  // conversions alive and unchanged. Links also count against max_paths.
  ClashPathIndex(const Project &, std::span<const AnimatorFbx>,
                 uint64_t max_paths);
  ClashPathIndex(const Project &&, std::span<const AnimatorFbx>,
                 uint64_t) = delete;
  ClashPathIndex(const Scene &&, uint64_t = 20000000) = delete;
  ClashPathIndex(const Project &&, uint64_t = 20000000) = delete;
  // Scene: owner = none. Project: NWF occurrence or NWD/NWC model node.
  // block and item index ProductData.blocks and SavedItems.items. side = 0/1.
  ClashPathTarget resolve(Id owner, Id block, Id item, size_t side) const;
  // Non-mutating analysis of one decoded SavedItems block. Pair comparisons
  // are scoped to a test and preserve the identity of project occurrences.
  ClashAnalysis analyze(Id owner, Id block, ClashAnalysisOptions = {}) const;
};
struct ClashRuleSettings {
  bool merge_composites = false;
  Id pair_rule = none, same_rule = none; // consumed indices in ClashTest.rules
  bool consumed(Id rule) const noexcept {
    return rule != none && (rule == pair_rule || rule == same_rule);
  }
};
ClashRuleSettings clash_rule_settings(const ClashTest &, uint32_t version);
std::optional<uint32_t>
clash_run_test_type(const ClashResult &, uint32_t version,
                    std::span<const std::string_view, 5> localized_names);

struct ReferenceOrientation {
  std::array<double, 3> up{}, north{}, front{};
};
enum class ReferenceOrientationProfile { native2017, native2026 };
// Explicit non-null partition/model states at a caller-selected load stage.
// They need not match: source-load hooks and reference overrides can separate
// them. None of these operations infer or execute plugin callbacks.
struct ModelPartitionOrientation {
  ReferenceOrientation model, partition;
};
enum class InitialUpSource { partition, view_world_up, default_y };
enum class InitialNorthPath { projected, cross_x, cross_y };
struct InitialPartitionOrientation {
  ModelPartitionOrientation directions;
  ReferenceOrientation scene_set;
  InitialUpSource up_source = InitialUpSource::partition;
  InitialNorthPath north_path = InitialNorthPath::projected;
  bool front_generated = false;
  std::array<bool, 3> scene_set_filled{};
};
struct SceneSetRootOrientation {
  ReferenceOrientation directions;
  bool front_generated = false;
};
// Directions are per occurrence. Profiles describe loading behavior and are
// independent of the file version. All results own their values.
struct NwfReferenceOrientation {
  ReferenceOrientationProfile profile;
  ReferenceOrientation source_partition;
  ModelPartitionOrientation after_base;
  ReferenceOrientation model_after_override;
  uint32_t base_action_flags = 0;
  bool orientation_hint = false;
  bool override_selected = false;
  bool source_front_generated = false; // nested SceneSet root only
};
// Project a SceneSet's saved vectors onto its root partition.
SceneSetRootOrientation nwf_root_orientation(const NwfData &,
                                           double rotation_tolerance = 1e-10);
// Pass the nested NWF occurrence or an individual model node under an NWF
// reference. Returns nullopt when the source partition has no saved directions.
// Invalid, unresolved or unplaced occurrences throw Error. No plugin calls.
std::optional<NwfReferenceOrientation>
project_reference_orientation(const Project &, Id node,
                              ReferenceOrientationProfile);
// Explicit initial-view direction phase. Pass the partition after the base
// action, the selected view's world-up (nullopt for absent), and the parent's
// current SceneSet state. The model-only override does not modify the partition.
InitialPartitionOrientation initialize_nwf_orientation(
    const ReferenceOrientation &partition,
    const std::optional<std::array<double, 3>> &world_up,
    const ReferenceOrientation &scene_set, ReferenceOrientationProfile,
    double vector_resolution = 1e-10, double rotation_tolerance = 1e-10);

  std::array<double, 16> model_base_matrix(const Model &);
std::array<double, 16> nwf_transform_matrix(const NwfTransformOverride &);
// Replaces the stored base transform in metric space, including validated
// NWF input/output unit overrides. Singular source bases still throw when a
// nonidentity replacement requires inversion.
std::array<double, 16> reference_placement_matrix(const Model &,
                                                  const NwfReference &,
                                                  uint32_t parent_units);
// Returns the outermost override selecting a material (flags bit 1), or the
// model's base appearance. It does not merge partial fields.
ProjectAppearance effective_appearance(const Project &, Id node, Id instance);
// Base appearance plus every raw override, from inner to outer. The span is
// borrowed from Project and remains valid until its layer vector is modified.
ProjectAppearanceStack appearance_stack(const Project &, Id node, Id instance);
// Permanent whole-appearance replacement after NWF defaults, resets and
// selector groups. A result with appearance == none has no appearance.
ProjectAppearance loaded_appearance(const Project &, Id node, Id instance);
const Model &appearance_arena(const Project &, ProjectAppearance);
std::array<double, 16> project_world_matrix(const Project &, Id node,
                                            Id instance); // output meters
// One drawing object and its nested local records. Shared links use the
// source model's root table. Returned views borrow the model or graph.
ObjectGraph decode_plot_record(std::span<const uint8_t> data, uint32_t version,
                               bool shared_nodes, const Options &options = {},
                               const GeometryCompression &compression = {},
                               std::span<const SchemaDefinition> schemas = {});
PlotLinkView resolve_plot_link(const Model &, const ObjectGraph &source,
                               const PlotLink &) noexcept;
Geometry decode_geometry(std::span<const uint8_t> data,
                         unsigned normal_bits = 8, bool raw_coordinates = false,
                         bool raw_strips = false);
// One complete triangle-strip, line-strip or point record (94/95/96).
// Use the source model's compression settings, or {} for a missing block.
Geometry decode_primitive_record(std::span<const uint8_t> data,
                                 uint32_t version,
                                 const GeometryCompression &compression,
                                 uint64_t max_entries = 100000000);
// Borrowed pointers. Keep the source graph (or page root) alive.
struct GeometryObjectView {
  const ObjectGraph *graph = nullptr;
  Id owner = none;
  const Geometry *special = nullptr;
  const GeometryPrimitiveObject *primitive = nullptr;
  const GeometryCoordinateObject *coordinates = nullptr;
  std::array<const AttributeArray *, 3> attributes{}; // UV, normal, color
};
GeometryObjectView geometry_object_view(const ObjectGraph &, Id owner);
struct GeometryResultView {
  MetadataGeometryResult result;
  const GeometryReferenceObject *reference = nullptr; // null result target
  Id geometry = none; // Model::geometries index when projected or paged
  GeometryObjectView local; // inline or anonymous primitive, if present
};
// Borrowed view of a type 71 attribute. Use graph=none for shared nodes.
// Does not infer an instance or overwrite any saved GeomRef fields.
GeometryResultView resolve_geometry_result(const Model &, Reference attribute);
// Null children return an empty view. For nested billboards pass the previous
// view so that graph-local IDs stay in the same namespace.
GeometryObjectView billboard_child(const Model &, const Geometry &);
GeometryObjectView billboard_child(const GeometryObjectView &);
Geometry decode_billboard_record(std::span<const uint8_t>, uint32_t version,
                                 const GeometryCompression &, bool shared_nodes,
                                 std::span<const SchemaDefinition> schemas = {},
                                 uint64_t max_entries = 100000000);
enum class TextStyleStatus {
  not_text,
  null_style,
  unavailable,
  wrong_type,
  resolved
};
struct TextStyleResolution {
  TextStyleStatus status = TextStyleStatus::not_text;
  const ObjectGraph *graph = nullptr;
  Id object = none;
};
// A view into model/page storage. Unavailable includes an unloaded or
// out-of-range table; raw saved identities remain in Geometry::text_fields.
TextStyleResolution resolve_text_style(const Model &, const Geometry &);
TextStyleResolution resolve_graph_text_style(const Model &,
                                             const GeometryObjectView &);
CurrentView decode_current_view(std::span<const uint8_t> data,
                                uint32_t version);
std::vector<uint32_t> triangle_indices(const Geometry &geometry);
// On-demand slot decoding: XYZ normals, RGB/RGBA colors or UV.
// Unused lanes are zero. Type 56 has three components and no saved alpha.
// Short normals divide by 32767; values are not clamped or renormalized.
// Nonfinite source values and decoded results (including one-bit float normal
// palettes) are retained. No expanded vertex arrays are cached.
std::array<float, 4> attribute_value(const AttributeArray &attribute,
                                     size_t slot);
// Only packed float normals and RGBA differ. AttributeArray::finite
// describes the default (modern) decoding, independent of this selection.
enum class AttributeDecodeProfile { modern, freedom_2013 };
std::array<float, 4> attribute_value(const AttributeArray &attribute,
                                     size_t slot, AttributeDecodeProfile profile);
std::array<double, 16> world_matrix(const Model &model,
                                    const Instance &instance);
// Indices for repeated data-processing queries. Built once, no geometry
// copying. Rebuild after changing model.paths or model.instances. IDs are
// model-local.
class ModelIndex {
  std::vector<Id> child_offsets_, children_, instance_offsets_, instances_;

public:
  explicit ModelIndex(const Model &model);
  std::span<const Id> children(Id path) const;
  std::span<const Id> instances(Id path) const;
  struct PathPrimitives {
    uint64_t count = 0;
    PrimitiveTypes types;
    bool all_surfaces_solid = false; // false if no fragment has surfaces
  };
  // Use the indexed model. Counts direct instances, including repeats.
  PathPrimitives primitives(const Model &model, Id path) const;
  size_t storage_bytes() const;
};
// Source hierarchy, in model units. Each result uses Model.paths numbering.
// A logical box encloses child boxes after their own transforms. Applying a
// combined path transform to the unplaced box avoids reboxing at every parent.
enum class LogicalBoxStatus { empty, available, unavailable };
struct LogicalBox {
  LogicalBoxStatus status = LogicalBoxStatus::empty;
  std::array<double, 6> bounds{1, 1, 1, 0, 0, 0}; // lower XYZ, upper XYZ
};
struct LogicalPathBounds {
  LogicalBox node; // includes this node's transform only, in its parent frame
  LogicalBox path; // includes all ancestors, before external NWF placement
};
// Use the index for this exact model. Missing frames or invalid fragments
// propagate to their ancestors. No geometry or material data is copied.
std::vector<LogicalPathBounds> logical_bounds(const Model &, const ModelIndex &);
// References point into the model. No string/property materialization occurs.
const Object &path_object(const Model &model, Id path);
// Path zero resolves to the hierarchy alias when missing_partition() is true.
Reference path_reference(const Model &model, Id path);
const Object &resolve_object(const Model &model, Reference reference);
std::string_view resolve_string(const ObjectGraph &graph, Id string);

// Serialized node index, 1-based; zero means no store index. Non-node types
// return nullopt. Incomplete node records throw Error.
std::optional<uint32_t> node_guid_index(const Object &object);
// Type 180 stores the original 16 GUID bytes in Object.bytes (4-byte aligned
// on disk). Non-GUID attributes return nullopt; malformed payloads throw.
std::optional<std::array<uint8_t, 16>> guid_attribute(const Object &object);

// Reverse lookup for a loaded logical hierarchy. The model must remain alive
// and unchanged. The returned span borrows storage from this index.
class NodePathIndex {
  const Model *model_;
  Reference root_;
  Id root_path_ = 0;
  std::vector<Id> offsets_, paths_;
  friend class NodeGuidIndex;

public:
  explicit NodePathIndex(const Model &model);
  NodePathIndex(Model &&) = delete;
  Reference canonical(Reference object) const;
  std::span<const Id> paths(Reference object) const;
  size_t storage_bytes() const;
};

enum class NodeGuidStatus {
  resolved,
  no_index,
  missing_store,
  unavailable_store,
  ambiguous_store,
  index_out_of_range,
  detached_index, // positive index but no logical path to a store
  missing_partition // root alias without a serialized partition
};
struct NodeGuidResult {
  NodeGuidStatus status = NodeGuidStatus::no_index;
  uint32_t index = 0; // original 1-based value, never a path/object ID
  Id block = none;    // Scene.products block, when uniquely identified
  const std::array<uint8_t, 16> *guid = nullptr; // borrowed, only if resolved
};
// A value result for object queries. A resolved GUID comes from either a
// store block or the first GUID attribute on an unindexed detached node.
struct ObjectGuidResult {
  NodeGuidStatus status = NodeGuidStatus::no_index;
  uint32_t index = 0;
  Id block = none;
  Reference attribute;
  std::optional<std::array<uint8_t, 16>> guid;
};
// Binds serialized node indices to the same model namespace's GuidStore.
// The Scene, its products and models must stay alive and unchanged. Duplicate
// namespaces are ambiguous. Inline partitions share the outer serialized
// model's store, including indexed roots. Path queries borrow GUIDs and
// never fall back to attributes. Equal GUIDs do not merge occurrences.
class NodeGuidIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit NodeGuidIndex(const Scene &scene);
  NodeGuidIndex(Scene &&) = delete;
  NodeGuidResult resolve(Id model, Id path) const;
  ObjectGuidResult resolve_node(Id model, Reference object,
                                const NodePathIndex &paths) const;
};
} // namespace nwd
