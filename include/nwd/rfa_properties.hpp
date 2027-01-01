#pragma once
#include "nwd/rfa.hpp"

namespace nwd {
// On-demand projection of an element body. All object indices refer to
// RfaProperties::graph. Element IDs are saved IDs, never vector indices.
struct RfaParamValue {
  Id object, parameter; // owning value set and saved parameter ID
  bool direct;          // false for a secondary set, e.g. a physical asset
  std::variant<double, int32_t, std::u16string, Id> value;
};
struct RfaParamDefinition {
  Id object, parameter, group;
  std::u16string caption, description, dynamic_group, type_id, spec_id;
  bool variable, read_only, visible, instance, material;
  std::optional<Id> restriction;
  std::optional<bool> boundless;
};
struct RfaNamedValue {
  Id parameter, element, expression;
  std::optional<Id> expression_parameter;
  double number;
  int32_t integer;
  std::u16string text;
  bool instance, reporting;
};
struct RfaParamGroup {
  Id object, type_index = none;
  std::u16string type_name;
  std::vector<RfaNamedValue> values;
};
struct RfaParamBinding {
  Id object, family_parameter, element_property, geometry_tag;
  bool symbol;
};
struct RfaFamilyInfo {
  std::u16string name;
  RfaGuid document_guid;
  Id category, surrogate, active_type = none;
  std::vector<Id> dependencies; // graph objects, including MaterialFSDO
  std::optional<RfaGuid> content_key;
  struct Mapping {
    Id host, nested;
  };
  std::vector<Mapping> mappings;
  std::vector<Id> core_ids;
};
struct RfaStyle {
  Id category, owner, type, pen, color, line_pattern, material;
  bool screen_sized;
};
struct RfaCategory {
  std::u16string name;
  Id owner, parent, type, flags;
  std::vector<Id> styles;
};
struct RfaAssetProperty {
  Id object, child;
  std::u16string name, unit;
  std::vector<Id> connected;
  // Id denotes a reference to a graph object. monostate leaves the
  // original payload accessible via the object's schema and fields.
  std::variant<std::monostate, bool, int32_t, float, double,
               std::vector<double>, std::u16string, Id>
      value;
};
struct RfaAsset {
  Id object; // containing object or connected Asset
  Id offset; // inline asset offset within the body, distinguishes siblings
  std::u16string name, library, scene;
  Id type, image, child;
  std::vector<Id> connected, properties;
};
struct RfaRaster {
  Id object, width, height, bytes_value;
  double dpi_x, dpi_y, width_feet, height_feet;
  // Pass the same element and graph. The returned bytes borrow its record.
  std::span<const uint8_t> bytes(const RfaElement &, const RfaGraph &) const;
};
struct RfaPhysicalProperties {
  Id object;
  std::u16string grade, name, species, subclass;
  double bending, bending_reinforcement, compression_parallel,
      compression_perpendicular, concrete_compression, minimum_tensile_strength,
      minimum_yield_stress, reduction_factor, resistance_calc_strength,
      shear_parallel, shear_perpendicular, shear_reinforcement,
      shear_strength_reduction, unit_weight;
  std::array<double, 3> poisson_modulus, shear_modulus, thermal_expansion,
      young_modulus;
  Id behavior, material_type;
  bool lightweight, thermally_treated;
};
struct RfaMaterialDependency {
  Id object, category, material, family_parameter;
};
struct RfaParameterOrder {
  Id object, group;
  std::vector<Id> parameters;
};
struct RfaMaterialPath {
  int32_t key;
  std::u16string path;
  int32_t value;
};
struct RfaMaterial {
  Id object, appearance, structural_set, physical, physical_new;
  std::u16string name, material_class, category, keywords, legacy_library,
      legacy_name;
  Id color, shininess;
  float transparency, smoothness;
  bool glow, use_render_appearance;
  struct Pattern {
    Id id, color;
  };
  Pattern cut, cut_background, surface, surface_background;
  struct AssetKey {
    RfaGuid type;
    Id value;
  };
  std::vector<AssetKey> owned_indices, shared_ids;
  std::vector<Id> owned_objects;
};
struct RfaAppearance {
  Id object, color;
  float transparency;
  std::u16string name;
};
struct RfaTagMaterial {
  Id tag, material;
};
struct RfaView {
  std::u16string name, description, custom_scale;
  std::array<double, 3> origin, horizontal, vertical, direction;
  double scale;
  Id drawing, type, extent, primary, viewer, view_template, default_template,
      viewport;
  Id model_display, parts_visibility, back_clipping, light_scheme;
  bool is_template, named;
  std::vector<Id> dependent, hidden;
  // Graph object links, including the display manager.
  Id display, filter_overrides, graphic_overrides, hidden_settings;
  std::vector<Id> draw_filters;
};
struct RfaDisplay {
  Id object, raytrace, static_render;
  bool hidden_line, lighting, use_gdi, ambient_shadows, cast_shadows;
  std::u16string image_path;
  std::array<double, 2> offsets, scales;
  Id background, ground, sky, image_flags, background_type;
  Id fog_color, fog_density, fog_start, fog_end;
  bool fog_enabled;
  Id edges, hidden_lines, silhouette_style, surfaces, transparency;
  bool silhouettes, surface_patterns, smooth_edges;
  Id extension, jitter, watercolor;
  bool sketchy;
  double burn, crush, gamma, exposure, physical_scale, saturation, vignetting,
      white_point;
  Id rpc_appearance, exposure_type, ambient, shadow, sun_settings, sunlight;
};
struct RfaRenderSettings {
  Id object, light_scheme;
  float visibility_distance;
  Id resolution, page_width, quality, lighting, background, color;
  bool screen_resolution;
  std::u16string image;
  double offset_width, offset_height;
  Id fit;
  // Indices into RfaProperties::assets, distinct even for one object.
  Id environment_asset, quality_asset, exposure_asset;
};
struct RfaProperties {
  RfaGraph graph;
  Id element = none, owner_family = none, level = none, symbol = none,
     symbol_family = none;
  std::vector<RfaParamValue> parameters;
  std::optional<RfaParamDefinition> definition;
  std::vector<RfaParamGroup> groups;
  std::vector<RfaParamBinding> bindings;
  std::vector<RfaParameterOrder> parameter_order;
  std::vector<RfaMaterialDependency> material_dependencies;
  std::vector<RfaMaterialPath> material_paths;
  std::vector<RfaPhysicalProperties> physical;
  std::optional<RfaFamilyInfo> family;
  std::optional<RfaStyle> style;
  std::optional<RfaCategory> category;
  std::vector<RfaTagMaterial> tag_materials;
  std::optional<RfaMaterial> material;
  std::optional<RfaAppearance> appearance;
  std::optional<RfaView> view;
  std::optional<RfaDisplay> display;
  std::vector<RfaRenderSettings> render_settings;
  Id thumbnail = none;
  std::vector<RfaRaster> rasters;
  std::vector<RfaAsset> assets;
  std::vector<RfaAssetProperty> properties;
  std::vector<Id> unprojected_properties;
};
RfaProperties rfa_properties(const RfaData &, const RfaElement &,
                             const Options & = {});
// Unique saved ID in one document, or none if absent or ambiguous.
Id rfa_element_index(const RfaDocument &, Id id);
// Unique key in this partition only. No automatic revision selection.
Id rfa_content_document(const RfaPartition &, const RfaGuid &key);
struct RfaMaterialLink {
  enum class Status { unset, missing, ambiguous, wrong_type, resolved };
  Status status = Status::unset;
  Id id = none, document = none, element = none;
};
using RfaElementLink = RfaMaterialLink;
// Resolve a material's appearance ID using the same document scope.
RfaElementLink rfa_appearance_link(const RfaData &, Id partition, Id document,
                                   Id appearance);
RfaElementLink rfa_style_link(const RfaData &, Id partition, Id document,
                              Id style);
RfaElementLink rfa_category_link(const RfaData &, Id partition, Id document,
                                 Id category);
// Search the local document first, then the primary document only if
// the ID is absent. The target must be a MaterialElem.
RfaMaterialLink rfa_material_link(const RfaData &, Id partition, Id document,
                                  Id material);
} // namespace nwd
