#include "nwd/asset_values.hpp"
#include "guid_text.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <type_traits>
#include <stdexcept>

namespace nwd {
namespace {
std::optional<double> number(const AssetValue &v) {
  if (const auto *f = std::get_if<double>(&v); f && std::isfinite(*f))
    return *f;
  constexpr int64_t safe = int64_t{1} << 53;
  if (const auto *i = std::get_if<int64_t>(&v); i && *i >= -safe && *i <= safe)
    return static_cast<double>(*i);
  if (const auto *u = std::get_if<uint64_t>(&v);
      u && *u <= static_cast<uint64_t>(safe))
    return static_cast<double>(*u);
  return {};
}
std::optional<int64_t> integer(const AssetValue &v) {
  if (const auto *i = std::get_if<int64_t>(&v))
    return *i;
  if (const auto *u = std::get_if<uint64_t>(&v);
      u && *u <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
    return static_cast<int64_t>(*u);
  return {};
}
} // namespace
const AssetValueRange &AssetValues::range(Id owner, Id parameter) const {
  const auto &n = nodes.at(owner);
  if (parameter >= n.count)
    throw std::out_of_range("asset parameter outside node");
  return parameters.at(static_cast<size_t>(n.first) + parameter);
}
std::span<const AssetValue> AssetValues::elements(Id owner,
                                                  Id parameter) const {
  const auto &r = range(owner, parameter);
  if (r.first > values.size() || r.count > values.size() - r.first)
    throw std::out_of_range("asset value range");
  return std::span(values).subspan(r.first, r.count);
}
Id AssetValues::find(Id owner, std::string_view category,
                     std::string_view name) const {
  const auto &params = graph.description.nodes.at(owner).parameters;
  // The material reader walks ordered JSON objects by category then name.
  const auto key = std::pair{category, name};
  auto it =
      std::lower_bound(params.begin(), params.end(), key,
                       [](const AssetParameter &p, const auto &k) {
                         return std::pair<std::string_view, std::string_view>{
                                    p.category, p.name} < k;
                       });
  if (it == params.end() || it->category != category || it->name != name)
    return none;
  return static_cast<Id>(it - params.begin());
}
std::optional<double> AssetValues::meters(Id owner, Id parameter,
                                          Id ordinal) const {
  const auto &p = graph.description.nodes.at(owner).parameters.at(parameter);
  if (p.category != "scalars" || !p.units)
    return {};
  const auto &unit = *p.units;
  double factor;
  if (unit == "Inch")
    factor = 0.0254;
  else if (unit == "Foot")
    factor = 0.3048;
  else if (unit == "CentiMeter")
    factor = 0.01;
  else if (unit == "MilliMeter")
    factor = 0.001;
  else if (unit == "Meter")
    factor = 1;
  else
    return {};
  const auto vs = elements(owner, parameter);
  if (ordinal < vs.size())
    if (auto n = number(vs[ordinal]))
      return *n * factor;
  return {};
}
AssetIdentifiers asset_identifiers(const AssetValues &v, Id owner) {
  using Status = AssetIdentifier::Status;
  auto decode = [](AssetIdentifier &out, std::string_view text) {
    if (text.empty()) {
      out.status = Status::empty;
      return;
    }
    auto guid = detail::read_guid_text(text);
    if (!guid)
      out.status = Status::text;
    else if (*guid == std::array<uint8_t, 16>{})
      out.status = Status::zero;
    else {
      out.status = Status::guid;
      out.guid = *guid;
    }
  };
  auto property = [&](AssetIdentifier &out, std::string_view category,
                      std::string_view name) {
    out.parameter = v.find(owner, category, name);
    if (out.parameter == none ||
        v.range(owner, out.parameter).form == AssetValueRange::Form::absent)
      return;
    const auto values = v.elements(owner, out.parameter);
    if (values.empty())
      out.status = Status::empty;
    else if (values.size() != 1)
      out.status = Status::multiple;
    else if (auto *text = std::get_if<std::string>(&values.front()))
      decode(out, *text);
    else
      out.status = Status::non_string;
  };
  AssetIdentifiers out;
  if (const auto &id = v.graph.description.nodes.at(owner).instance_identifier)
    decode(out.instance, *id);
  property(out.version, "uuids", "VersionGUID");
  property(out.exchange, "uuids", "ExchangeGUID");
  property(out.library, "strings", "AssetLibID");
  return out;
}
std::optional<PhotometricLight> photometric_light(const AssetValues &v,
                                                  Id owner) {
  if (v.graph.description.nodes.at(owner).definition !=
      "GenericPhotometricLight")
    return {};
  PhotometricLight out;
  out.owner = owner;
  out.identifiers = asset_identifiers(v, owner);
  auto read = [&]<class T>(std::string_view category, std::string_view name,
                           std::optional<T> &dst) {
    Id id = v.find(owner, category, name);
    if (id == none)
      return;
    auto values = v.elements(owner, id);
    if constexpr (std::is_same_v<T, std::array<double, 3>>) {
      if (values.size() == 3) {
        auto a = number(values[0]), b = number(values[1]),
             c = number(values[2]);
        if (a && b && c)
          dst = T{*a, *b, *c};
      }
    } else if (values.size() == 1) {
      if constexpr (std::is_same_v<T, double>)
        dst = number(values[0]);
      else if constexpr (std::is_same_v<T, int64_t>)
        dst = integer(values[0]);
      else if (auto *p = std::get_if<T>(&values[0]))
        dst = *p;
    }
    if (!dst)
      out.invalid_parameters.push_back(id);
  };
  read("strings", "lightName", out.light_name);
  read("uris", "lightProfileFileName", out.light_profile_file_name);
  read("uris", "projMap", out.proj_map);
  read("uris", "shadowColMap", out.shadow_col_map);
  read("booleans", "Hidden", out.hidden);
  read("booleans", "ambientOnly", out.ambient_only);
  read("booleans", "atmosShadowOn", out.atmos_shadow_on);
  read("booleans", "common_Tint_toggle", out.common_tint_toggle);
  read("booleans", "diffuse", out.diffuse);
  read("booleans", "farAttenuationOn", out.far_attenuation_on);
  read("booleans", "glyphDisplay", out.glyph_display);
  read("booleans", "isLinearLight", out.is_linear_light);
  read("booleans", "lightAffectShadowCol", out.light_affect_shadow_col);
  read("booleans", "lightobjectvisible", out.light_object_visible);
  read("booleans", "nearAttenuationOn", out.near_attenuation_on);
  read("booleans", "on", out.on);
  read("booleans", "plotGlyph", out.plot_glyph);
  read("booleans", "projMapOn", out.proj_map_on);
  read("booleans", "shadowOn", out.shadow_on);
  read("booleans", "specular", out.specular);
  read("booleans", "targeted", out.targeted);
  read("booleans", "useShadowColMap", out.use_shadow_col_map);
  read("booleans", "webHasSymmetry", out.web_has_symmetry);
  read("integers", "revision", out.revision);
  read("integers", "version", out.version);
  read("choicelists", "colorShifting", out.color_shifting);
  read("choicelists", "common_Shared_Asset", out.common_shared_asset);
  read("choicelists", "decayType", out.decay_type);
  read("choicelists", "distribution", out.distribution);
  read("choicelists", "intensityUnits", out.intensity_units);
  read("choicelists", "lightColorUnits", out.light_color_units);
  read("choicelists", "lightTempPresets", out.light_temp_presets);
  read("choicelists", "lightobjectareatype", out.light_object_area_type);
  read("choicelists", "lightobjecttype", out.light_object_type);
  read("scalars", "atmosShadowColAmnt", out.atmos_shadow_col_amnt);
  read("scalars", "atmosShadowOpacity", out.atmos_shadow_opacity);
  read("scalars", "contrast", out.contrast);
  read("scalars", "cylinder_radius", out.cylinder_radius);
  read("scalars", "decayStartDistance", out.decay_start_distance);
  read("scalars", "dimmer", out.dimmer);
  read("scalars", "disc_radius", out.disc_radius);
  read("scalars", "electricalEfficiency", out.electrical_efficiency);
  read("scalars", "fallOff", out.fall_off);
  read("scalars", "farAttenuationEnd", out.far_attenuation_end);
  read("scalars", "farAttenuationStart", out.far_attenuation_start);
  read("scalars", "hotSpot", out.hot_spot);
  read("scalars", "illuminanceAt", out.illuminance_at);
  read("scalars", "intensityValue", out.intensity_value);
  read("scalars", "lightLossFactor", out.light_loss_factor);
  read("scalars", "lightTemperature", out.light_temperature);
  read("scalars", "lightobjectexponent", out.light_object_exponent);
  read("scalars", "nearAttenuationEnd", out.near_attenuation_end);
  read("scalars", "nearAttenuationStart", out.near_attenuation_start);
  read("scalars", "rectangle_length", out.rectangle_length);
  read("scalars", "rectangle_width", out.rectangle_width);
  read("scalars", "shadowDensity", out.shadow_density);
  read("scalars", "softDiffEdges", out.soft_diff_edges);
  read("scalars", "sphere_radius", out.sphere_radius);
  read("scalars", "cylinder_axis", out.cylinder_axis);
  read("scalars", "disc_normal", out.disc_normal);
  read("scalars", "webRotation", out.web_rotation);
  read("scalars", "webScaling", out.web_scaling);
  read("scalars", "webTranslation", out.web_translation);
  read("colors", "ambientColor", out.ambient_color);
  read("colors", "common_Tint_color", out.common_tint_color);
  read("colors", "filterColor", out.filter_color);
  read("colors", "rgbLightColor", out.rgb_light_color);
  read("colors", "shadowCol", out.shadow_col);
  read("colors", "specularColor", out.specular_color);
  return out;
}

std::optional<AssetTextureMapping> texture_mapping(const AssetValues &v,
                                                   Id owner) {
  AssetTextureMapping m;
  bool found = false;
  auto field = [&](std::string_view cat, std::string_view name, Id count = 1) {
    auto id = v.find(owner, cat, name);
    if (id == none)
      return none;
    found = true;
    return v.range(owner, id).count == count ? id : none;
  };
  auto scalar = [&](std::string_view name,
                    bool length = false) -> std::optional<double> {
    auto id = field("scalars", name);
    if (id == none)
      return {};
    if (length)
      return v.meters(owner, id);
    return number(v.elements(owner, id).front());
  };
  auto flag = [&](std::string_view name) -> std::optional<bool> {
    auto id = field("booleans", name);
    if (id != none)
      if (auto *b = std::get_if<bool>(&v.elements(owner, id).front()))
        return *b;
    return {};
  };
  auto code = [&](std::string_view name) -> std::optional<int64_t> {
    auto id = v.find(owner, "integers", name);
    auto choice = v.find(owner, "choicelists", name);
    if (id == none && choice == none)
      return {};
    found = true;
    if (id == none)
      id = choice;
    else if (choice != none)
      return {};
    const auto data = v.elements(owner, id);
    if (data.size() == 1)
      return integer(data.front());
    return {};
  };
  auto triple =
      [&](std::string_view name) -> std::optional<std::array<double, 3>> {
    auto id = field("scalars", name, 3);
    if (id == none)
      return {};
    auto data = v.elements(owner, id);
    std::array<double, 3> result;
    for (size_t i = 0; i < 3; ++i) {
      auto value = number(data[i]);
      if (!value)
        return {};
      result[i] = *value;
    }
    return result;
  };
  m.offset_meters = {scalar("texture_RealWorldOffsetX", true),
                     scalar("texture_RealWorldOffsetY", true),
                     scalar("texture_RealWorldOffsetZ", true)};
  m.scale_meters = {scalar("texture_RealWorldScaleX", true),
                    scalar("texture_RealWorldScaleY", true)};
  m.u_offset = scalar("texture_UOffset");
  m.v_offset = scalar("texture_VOffset");
  m.u_scale = scalar("texture_UScale");
  m.v_scale = scalar("texture_VScale");
  m.uv_scale = scalar("texture_UVScale");
  m.w_angle = scalar("texture_WAngle");
  m.u_repeat = flag("texture_URepeat");
  m.v_repeat = flag("texture_VRepeat");
  m.offset_lock = flag("texture_OffsetLock");
  m.scale_lock = flag("texture_ScaleLock");
  m.linked = flag("texture_LinkTextureTransforms");
  m.channel = code("texture_MapChannel");
  m.advanced_id = code("texture_MapChannel_ID_Advanced");
  m.advanced_uvw_source = code("texture_MapChannel_UVWSource_Advanced");
  m.angle = triple("texture_Angle");
  m.offset = triple("texture_Offset");
  m.tiling = triple("texture_Tiling");
  m.invert = flag("unifiedbitmap_Invert");
  m.filtering = code("unifiedbitmap_Filtering");
  m.blur = scalar("unifiedbitmap_Blur");
  m.blur_offset = scalar("unifiedbitmap_Blur_Offset");
  m.rgb_amount = scalar("unifiedbitmap_RGBAmount");
  m.bump_type = code("bumpmap_Type");
  m.bump_depth_meters = scalar("bumpmap_Depth", true);
  m.normal_scale = scalar("bumpmap_NormalScale");
  if (!found)
    return {};
  return m;
}
} // namespace nwd
