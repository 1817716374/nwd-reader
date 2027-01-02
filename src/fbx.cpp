#include "nwd/fbx.hpp"
#include "nwd/primitives.hpp"
#include "matrix4.hpp"
#include "grid_project.hpp"
#include <algorithm>
#include <fstream>
#include <limits>
#include <map>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include "ufbx/ufbx.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
extern "C" ufbx_scene *nwd_fbx_read(const ufbx_stream *, const ufbx_load_opts *,
                                    char *, size_t);
extern "C" void nwd_fbx_free(ufbx_scene *);
extern "C" bool nwd_fbx_local_content(const ufbx_dom_node *);
namespace nwd {
namespace {
std::string_view str(ufbx_string v) {
  return v.length ? std::string_view(v.data, v.length) : std::string_view{};
}
std::span<const uint8_t> bytes(ufbx_blob v) {
  return {static_cast<const uint8_t *>(v.data), v.size};
}
template <class T> Id index_of(const T *p) { return p ? p->typed_id : none; }
template <class T> Id element_of(const T *p) {
  return p ? p->element_id : none;
}
std::array<double, 3> xyz(ufbx_vec3 p) { return {p.x, p.y, p.z}; }
std::array<double, 16> matrix(const ufbx_matrix &m) {
  return {m.m00, m.m10, m.m20, 0, m.m01, m.m11, m.m21, 0,
          m.m02, m.m12, m.m22, 0, m.m03, m.m13, m.m23, 1};
}
int axis(ufbx_coordinate_axis a) {
  switch (a) {
  case UFBX_COORDINATE_AXIS_POSITIVE_X:
    return 1;
  case UFBX_COORDINATE_AXIS_NEGATIVE_X:
    return -1;
  case UFBX_COORDINATE_AXIS_POSITIVE_Y:
    return 2;
  case UFBX_COORDINATE_AXIS_NEGATIVE_Y:
    return -2;
  case UFBX_COORDINATE_AXIS_POSITIVE_Z:
    return 3;
  case UFBX_COORDINATE_AXIS_NEGATIVE_Z:
    return -3;
  default:
    return 0;
  }
}
FbxElement::Kind kind(ufbx_element_type t) {
  using K = FbxElement::Kind;
  switch (t) {
  case UFBX_ELEMENT_NODE:
    return K::node;
  case UFBX_ELEMENT_MESH:
    return K::mesh;
  case UFBX_ELEMENT_LIGHT:
    return K::light;
  case UFBX_ELEMENT_CAMERA:
    return K::camera;
  case UFBX_ELEMENT_BONE:
    return K::bone;
  case UFBX_ELEMENT_MATERIAL:
    return K::material;
  case UFBX_ELEMENT_TEXTURE:
    return K::texture;
  case UFBX_ELEMENT_VIDEO:
    return K::video;
  case UFBX_ELEMENT_ANIM_STACK:
    return K::animation_stack;
  case UFBX_ELEMENT_ANIM_LAYER:
    return K::animation_layer;
  case UFBX_ELEMENT_ANIM_VALUE:
    return K::animation_value;
  case UFBX_ELEMENT_ANIM_CURVE:
    return K::animation_curve;
  default:
    return K::other;
  }
}
struct Budget {
  uint64_t count, bytes_left;
  template <class T> void reserve(std::vector<T> &out, size_t size) {
    if (size >= none || size > count || size > bytes_left / sizeof(T))
      throw Error("FBX output resource limit");
    count -= size;
    bytes_left -= size * sizeof(T);
    out.reserve(size);
  }
  template <size_t N, class T>
  FbxLayer<N> layer(const T &v, size_t corners, ufbx_string name = {},
                    Id set = none) {
    FbxLayer<N> a;
    a.name = str(name);
    a.set = set;
    if (!v.exists)
      return a;
    if (v.indices.count != corners)
      throw Error("FBX layer corner count");
    a.indices = {v.indices.data, v.indices.count};
    reserve(a.values, v.values.count);
    for (const auto &p : v.values) {
      if constexpr (N == 2)
        a.values.push_back({p.x, p.y});
      if constexpr (N == 3)
        a.values.push_back(xyz(p));
      if constexpr (N == 4)
        a.values.push_back({p.x, p.y, p.z, p.w});
    }
    return a;
  }
  template <class T> std::vector<Id> ids(const T &list) {
    std::vector<Id> result;
    reserve(result, list.count);
    for (auto *p : list)
      result.push_back(index_of(p));
    return result;
  }
};
size_t read_data(void *user, void *data, size_t size) noexcept {
  try {
    auto &f = *static_cast<std::ifstream *>(user);
    if (size > static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))
      return SIZE_MAX;
    f.read(static_cast<char *>(data), static_cast<std::streamsize>(size));
    if (f.bad() || (!f && !f.eof()))
      return SIZE_MAX;
    return static_cast<size_t>(f.gcount());
  } catch (...) {
    return SIZE_MAX;
  }
}
Id dom_id(const ufbx_dom_node &node) {
  if (!node.values.count)
    return none;
  auto &v = node.values[0];
  return v.type == UFBX_DOM_VALUE_NUMBER && v.value_int >= 0 &&
                 v.value_int < none &&
                 v.value_float == static_cast<double>(v.value_int)
             ? static_cast<Id>(v.value_int)
             : none;
}
std::string_view dom_text(const ufbx_dom_node &node) {
  if (!node.values.count || node.values[0].type != UFBX_DOM_VALUE_STRING)
    return {};
  return str(node.values[0].value_str);
}
void read_mesh_layers(FbxMesh &mesh, const ufbx_dom_node *node,
                      Budget &budget) {
  if (!node)
    return;
  size_t elements = 0, bindings = 0;
  for (auto *part : node->children) {
    auto type = str(part->name);
    if (type.starts_with("LayerElement"))
      ++elements;
    if (type == "Layer")
      for (auto *child : part->children)
        bindings += str(child->name) == "LayerElement";
  }
  budget.reserve(mesh.layer_elements, elements);
  budget.reserve(mesh.layer_bindings, bindings);
  for (auto *part : node->children) {
    auto type = str(part->name);
    if (type.starts_with("LayerElement")) {
      auto &elem = mesh.layer_elements.emplace_back();
      elem.type = type;
      elem.typed_index = dom_id(*part);
      for (auto *field : part->children) {
        auto key = str(field->name);
        if (key == "Name")
          elem.name = dom_text(*field);
        if (key == "MappingInformationType")
          elem.mapping = dom_text(*field);
        if (key == "ReferenceInformationType")
          elem.reference = dom_text(*field);
      }
    } else if (type == "Layer") {
      auto layer = dom_id(*part);
      for (auto *child : part->children) {
        if (str(child->name) != "LayerElement")
          continue;
        auto &link = mesh.layer_bindings.emplace_back();
        link.layer = layer;
        for (auto *field : child->children) {
          auto key = str(field->name);
          if (key == "Type")
            link.type = dom_text(*field);
          if (key == "TypedIndex")
            link.typed_index = dom_id(*field);
        }
      }
    }
  }
}
// Some writers leave the Texture subtype empty despite declaring an
// FbxFileTexture template. Only use a single, explicit file template.
struct FileUvDefaults {
  std::optional<int64_t> mapping;
  std::optional<bool> swap;
  std::optional<std::string_view> set;
};
FileUvDefaults file_uv_defaults(const ufbx_dom_node *root) {
  if (!root)
    return {};
  const ufbx_dom_node *selected = nullptr;
  for (auto *section : root->children) {
    if (str(section->name) != "Definitions")
      continue;
    for (auto *type : section->children) {
      if (str(type->name) != "ObjectType" || dom_text(*type) != "Texture")
        continue;
      for (auto *item : type->children) {
        if (str(item->name) != "PropertyTemplate" ||
            dom_text(*item) != "FbxFileTexture")
          continue;
        if (selected)
          return {};
        selected = item;
      }
    }
  }
  FileUvDefaults defaults;
  if (!selected)
    return defaults;
  for (auto *list : selected->children) {
    if (str(list->name) != "Properties70")
      continue;
    for (auto *entry : list->children) {
      if (str(entry->name) != "P" || entry->values.count != 5)
        continue;
      const auto key = dom_text(*entry);
      const auto &value = entry->values[4];
      if (value.type == UFBX_DOM_VALUE_NUMBER) {
        if (key == "CurrentMappingType")
          defaults.mapping = value.value_int;
        if (key == "UVSwap")
          defaults.swap = value.value_int != 0;
      } else if (key == "UVSet" && value.type == UFBX_DOM_VALUE_STRING)
        defaults.set = str(value.value_str);
    }
  }
  return defaults;
}
const ufbx_prop *texture_setting(const ufbx_props &props,
                                 std::string_view name) {
  for (auto *p = &props; p; p = p->defaults) {
    if (!p->props.count)
      continue;
    auto it = std::lower_bound(p->props.begin(), p->props.end(), name,
                               [](const ufbx_prop &prop, std::string_view key) {
                                 return str(prop.name) < key;
                               });
    for (; it != p->props.end() && str(it->name) == name; ++it)
      if (!(it->flags & UFBX_PROP_FLAG_NO_VALUE))
        return it;
  }
  return nullptr;
}
} // namespace
std::optional<FbxProjectionBounds>
fbx_projection_bounds(std::span<const std::array<double, 3>> points) noexcept {
  if (points.empty())
    return {};
  FbxProjectionBounds b{points.front(), points.front()};
  for (auto &p : points)
    for (unsigned i = 0; i < 3; ++i) {
      if (!std::isfinite(p[i]))
        return {};
      b.low[i] = std::min(b.low[i], p[i]);
      b.high[i] = std::max(b.high[i], p[i]);
    }
  return b;
}
std::optional<std::array<double, 2>> FbxProjectionBounds::project(
    FbxUvSource source, const std::array<double, 3> &point) const noexcept {
  if (source != FbxUvSource::xy && source != FbxUvSource::yz &&
      source != FbxUvSource::xz)
    return {};
  const unsigned axes[] = {source == FbxUvSource::yz ? 1u : 0u,
                           source == FbxUvSource::xy ? 1u : 2u};
  std::array<double, 2> uv;
  for (unsigned j = 0; j < 2; ++j) {
    unsigned axis = axes[j];
    double extent = high[axis] - low[axis];
    if (!std::isfinite(extent) || extent < 1e-6)
      return {};
    uv[j] = (point[axis] - low[axis]) / extent;
    if (!std::isfinite(uv[j]))
      return {};
  }
  return uv;
}
FbxUvBinding fbx_uv_binding(const FbxMesh &mesh,
                            const FbxTexture &texture) noexcept {
  FbxUvBinding result;
  if (texture.current_mapping_type && *texture.current_mapping_type >= 1 &&
      *texture.current_mapping_type <= 3)
    result.source = static_cast<FbxUvSource>(*texture.current_mapping_type);
  Id typed = none;
  size_t refs = 0;
  for (const auto &binding : mesh.layer_bindings) {
    if (binding.type != "LayerElementUV" || binding.layer == none)
      continue;
    if (binding.layer < result.layer_number) {
      result.layer_number = binding.layer;
      refs = 0;
      typed = binding.typed_index;
    }
    if (binding.layer == result.layer_number)
      ++refs;
  }
  size_t definitions = 0;
  bool supported = false;
  for (const auto &e : mesh.layer_elements)
    if (typed != none && e.type == "LayerElementUV" && e.typed_index == typed) {
      ++definitions;
      supported = (e.mapping == "ByPolygonVertex" || e.mapping == "ByVertice" ||
                   e.mapping == "ByVertex") &&
                  (e.reference == "Direct" || e.reference == "IndexToDirect");
    }
  size_t sets = 0;
  for (size_t i = 0; i < mesh.uvs.size() && i < none; ++i) {
    const auto &layer = mesh.uvs[i];
    if (!texture.uv_set.empty() && layer.name == texture.uv_set) {
      result.named = static_cast<Id>(i);
      ++result.name_matches;
    }
    if (typed != none && layer.set == typed) {
      result.declared = static_cast<Id>(i);
      ++sets;
    }
  }
  if (result.name_matches != 1)
    result.named = none;
  result.ambiguous = refs > 1 || definitions > 1 || sets > 1;
  if (result.ambiguous || !supported || sets != 1)
    result.declared = none;
  return result;
}
FbxData::FbxData(const std::filesystem::path &file, const Options &options) {
  auto size = std::filesystem::file_size(file);
  auto limit = static_cast<size_t>(
      std::min<uint64_t>(SIZE_MAX, options.max_decoded_chunk));
  if (!size || size > limit || !options.max_objects)
    throw Error("FBX input resource limit");
  std::ifstream input(file, std::ios::binary);
  if (!input)
    throw Error("cannot open FBX");
  ufbx_stream stream{};
  stream.user = &input;
  stream.read_fn = read_data;
  ufbx_load_opts o{};
  o.file_format = UFBX_FILE_FORMAT_FBX;
  o.load_external_files = false;
  o.index_error_handling = UFBX_INDEX_ERROR_HANDLING_ABORT_LOADING;
  o.retain_dom = true;
  o.node_depth_limit = 512;
  o.temp_allocator.memory_limit = limit;
  o.result_allocator.memory_limit = limit;
  o.file_size_estimate = size;
  char msg[512]{};
  auto *s = nwd_fbx_read(&stream, &o, msg, sizeof(msg));
  if (!s) {
    throw Error(std::string("FBX load failed: ") + msg);
  }
  storage_ = std::shared_ptr<ufbx_scene>(s, nwd_fbx_free);
  if (!s->root_node || !s->metadata.version ||
      s->metadata.file_format != UFBX_FILE_FORMAT_FBX)
    throw Error("invalid FBX document");
  Budget b{options.max_objects, limit};
  version = s->metadata.version;
  ascii = s->metadata.ascii;
  meters_per_unit = s->settings.unit_meters;
  centimeters_per_unit = 1;
  for (const auto &prop : s->settings.props.props)
    if (str(prop.name) == "UnitScaleFactor") {
      centimeters_per_unit = prop.value_real;
      break;
    }
  frames_per_second = s->settings.frames_per_second;
  const auto &a = s->settings.axes;
  axes = {axis(a.right), axis(a.up), axis(a.front)};
  root = index_of(s->root_node);
  b.reserve(warnings, s->metadata.warnings.count);
  for (auto &w : s->metadata.warnings)
    warnings.push_back({w.element_id, w.count, str(w.description)});
  b.reserve(elements, s->elements.count);
  for (auto *e : s->elements) {
    if (e->element_id != elements.size())
      throw Error("FBX element index mismatch");
    auto &out = elements.emplace_back();
    out.kind = kind(e->type);
    out.index = e->typed_id;
    out.name = str(e->name);
    if (auto *d = e->dom_node) {
      out.record = str(d->name);
      if (d->values.count && d->values[0].type == UFBX_DOM_VALUE_NUMBER &&
          version >= 7000)
        out.saved_id = d->values[0].value_int;
    }
    b.reserve(out.properties, e->props.props.count);
    for (const auto &p : e->props.props) {
      static_assert(int(UFBX_PROP_REFERENCE) ==
                    int(FbxProperty::Type::reference));
      auto &x = out.properties.emplace_back();
      x.name = str(p.name);
      x.type = static_cast<FbxProperty::Type>(p.type);
      x.integer = p.value_int;
      x.text = str(p.value_str);
      x.bytes = bytes(p.value_blob);
      std::copy_n(p.value_real_arr, 4, x.numbers.begin());
      x.user_defined = (p.flags & UFBX_PROP_FLAG_USER_DEFINED) != 0;
      x.animated = (p.flags & UFBX_PROP_FLAG_ANIMATED) != 0;
      x.synthetic = (p.flags & UFBX_PROP_FLAG_SYNTHETIC) != 0;
      x.has_value = (p.flags & UFBX_PROP_FLAG_NO_VALUE) == 0;
    }
  }
  b.reserve(connections, s->connections_src.count);
  for (auto &c : s->connections_src)
    connections.push_back({element_of(c.src), element_of(c.dst),
                           str(c.src_prop), str(c.dst_prop)});
  b.reserve(nodes, s->nodes.count);
  for (auto *n : s->nodes) {
    auto &v = nodes.emplace_back();
    v.element = n->element_id;
    v.parent = index_of(n->parent);
    v.mesh = index_of(n->mesh);
    v.children = b.ids(n->children);
    v.materials = b.ids(n->materials);
    b.reserve(v.attributes, n->all_attribs.count);
    for (auto *p : n->all_attribs)
      v.attributes.push_back(element_of(p));
    v.to_parent = matrix(n->node_to_parent);
    v.to_world = matrix(n->node_to_world);
    v.geometry_to_node = matrix(n->geometry_to_node);
    v.geometry_to_world = matrix(n->geometry_to_world);
    v.visible = n->visible;
  }
  b.reserve(meshes, s->meshes.count);
  for (auto *m : s->meshes) {
    auto &v = meshes.emplace_back();
    v.element = m->element_id;
    v.instances = b.ids(m->instances);
    v.has_deformers = m->all_deformers.count != 0;
    read_mesh_layers(v, m->element.dom_node, b);
    b.reserve(v.positions, m->vertices.count);
    for (auto &p : m->vertices)
      v.positions.push_back(xyz(p));
    if (m->vertex_indices.count > options.max_objects)
      throw Error("FBX corner limit");
    v.corners = {m->vertex_indices.data, m->vertex_indices.count};
    b.reserve(v.faces, m->faces.count);
    for (size_t i = 0; i < m->faces.count; ++i) {
      auto &f = m->faces[i];
      if (f.index_begin > v.corners.size() ||
          f.num_indices > v.corners.size() - f.index_begin)
        throw Error("FBX face range");
      v.faces.push_back(
          {f.index_begin, f.num_indices,
           i < m->face_material.count ? m->face_material[i] : none});
    }
    v.normals = b.layer<3>(m->vertex_normal, v.corners.size());
    b.reserve(v.uvs, m->uv_sets.count);
    b.reserve(v.tangents, m->uv_sets.count);
    b.reserve(v.bitangents, m->uv_sets.count);
    for (auto &u : m->uv_sets) {
      v.uvs.push_back(
          b.layer<2>(u.vertex_uv, v.corners.size(), u.name, u.index));
      v.tangents.push_back(
          b.layer<3>(u.vertex_tangent, v.corners.size(), u.name, u.index));
      v.bitangents.push_back(
          b.layer<3>(u.vertex_bitangent, v.corners.size(), u.name, u.index));
    }
    b.reserve(v.colors, m->color_sets.count);
    for (auto &c : m->color_sets)
      v.colors.push_back(
          b.layer<4>(c.vertex_color, v.corners.size(), c.name, c.index));
  }
  b.reserve(materials, s->materials.count);
  for (auto *m : s->materials) {
    auto &v = materials.emplace_back();
    v.element = m->element_id;
    v.shading_model = str(m->shading_model_name);
    v.diffuse_texture = index_of(m->fbx.diffuse_color.texture);
    v.diffuse_texture_enabled = m->fbx.diffuse_color.texture_enabled;
    if (m->fbx.diffuse_color.has_value)
      v.diffuse = xyz(m->fbx.diffuse_color.value_vec3);
    if (m->fbx.diffuse_factor.has_value)
      v.diffuse_factor = m->fbx.diffuse_factor.value_real;
    if (m->fbx.transparency_factor.has_value)
      v.transparency_factor = m->fbx.transparency_factor.value_real;
    b.reserve(v.textures, m->textures.count);
    for (auto &t : m->textures)
      v.textures.push_back(
          {index_of(t.texture), str(t.material_prop), str(t.shader_prop)});
  }
  using VideoPath = std::pair<std::string_view, std::string_view>;
  std::map<VideoPath, Id> payloads;
  b.reserve(videos, s->videos.count);
  for (auto *video : s->videos) {
    auto &v = videos.emplace_back();
    v.element = video->element_id;
    v.relative_path = str(video->relative_filename);
    v.absolute_path = str(video->absolute_filename);
    if (!video->content.size || !nwd_fbx_local_content(video->element.dom_node))
      continue;
    v.status = FbxVideo::Status::embedded;
    v.content_owner = video->typed_id;
    v.content = bytes(video->content);
    if (!v.absolute_path.empty()) {
      auto [it, fresh] = payloads.emplace(
          VideoPath{v.absolute_path, v.relative_path}, v.content_owner);
      if (!fresh)
        it->second = none;
    }
  }
  for (auto &v : videos) {
    if (v.status != FbxVideo::Status::missing)
      continue;
    auto it = payloads.find({v.absolute_path, v.relative_path});
    if (it == payloads.end())
      continue;
    if (it->second == none) {
      v.status = FbxVideo::Status::ambiguous;
      continue;
    }
    v.status = FbxVideo::Status::shared;
    v.content_owner = it->second;
    v.content = videos.at(it->second).content;
  }
  const auto file_defaults = file_uv_defaults(s->dom_root);
  b.reserve(textures, s->textures.count);
  for (auto *t : s->textures) {
    auto video = index_of(t->video);
    auto content =
        video == none ? std::span<const uint8_t>{} : videos.at(video).content;
    auto &v = textures.emplace_back();
    v.element = t->element_id;
    v.video = video;
    v.relative_path = str(t->relative_filename);
    v.absolute_path = str(t->absolute_filename);
    v.uv_set = str(t->uv_set);
    auto *dom = t->element.dom_node;
    if (t->type == UFBX_TEXTURE_FILE && dom && dom->values.count >= 3 &&
        dom->values[2].type == UFBX_DOM_VALUE_STRING &&
        !dom->values[2].value_str.length) {
      v.current_mapping_type = file_defaults.mapping;
      v.uv_swap = file_defaults.swap;
      if (file_defaults.set && !texture_setting(t->props, "UVSet"))
        v.uv_set = *file_defaults.set;
    }
    if (auto *mapping = texture_setting(t->props, "CurrentMappingType"))
      v.current_mapping_type = mapping->value_int;
    if (auto *swap = texture_setting(t->props, "UVSwap"))
      v.uv_swap = swap->value_int != 0;
    v.content = content;
    v.uv_to_texture = matrix(t->uv_to_texture);
    static_assert(int(UFBX_TEXTURE_SHADER) == int(FbxTexture::Kind::shader));
    v.kind = static_cast<FbxTexture::Kind>(t->type);
    v.clamp_u = t->wrap_u == UFBX_WRAP_CLAMP;
    v.clamp_v = t->wrap_v == UFBX_WRAP_CLAMP;
    b.reserve(v.layers, t->layers.count);
    for (const auto &layer : t->layers)
      v.layers.push_back(
          {index_of(layer.texture), uint32_t(layer.blend_mode), layer.alpha});
    v.file_textures = b.ids(t->file_textures);
    if (v.kind == FbxTexture::Kind::file)
      v.image = FbxTexture::Image::disabled;
    if (video != none) {
      switch (videos[video].status) {
      case FbxVideo::Status::embedded:
        v.image = FbxTexture::Image::embedded;
        break;
      case FbxVideo::Status::shared:
        v.image = FbxTexture::Image::shared;
        break;
      case FbxVideo::Status::ambiguous:
        v.image = FbxTexture::Image::ambiguous;
        break;
      default:
        break;
      }
    }
  }
  b.reserve(animations, s->anim_stacks.count);
  for (auto *v : s->anim_stacks)
    animations.push_back(
        {v->element_id, v->time_begin, v->time_end, b.ids(v->layers)});
  b.reserve(layers, s->anim_layers.count);
  for (auto *l : s->anim_layers) {
    auto &v = layers.emplace_back();
    v.element = l->element_id;
    v.weight = l->weight;
    v.additive = l->additive;
    v.blended = l->blended;
    b.reserve(v.tracks, l->anim_props.count);
    for (auto &p : l->anim_props) {
      auto *t = p.anim_value;
      if (!t)
        throw Error("missing FBX animation value");
      v.tracks.push_back({element_of(p.element),
                          t->element_id,
                          str(p.prop_name),
                          xyz(t->default_value),
                          {index_of(t->curves[0]), index_of(t->curves[1]),
                           index_of(t->curves[2])}});
    }
  }
  b.reserve(curves, s->anim_curves.count);
  for (auto *c : s->anim_curves) {
    auto &v = curves.emplace_back();
    v.element = c->element_id;
    b.reserve(v.keys, c->keyframes.count);
    for (auto &k : c->keyframes)
      v.keys.push_back({k.time,
                        k.value,
                        static_cast<FbxKey::Interpolation>(k.interpolation),
                        {k.left.dx, k.left.dy},
                        {k.right.dx, k.right.dy}});
  }
}
namespace {
using MatchPoint = std::array<double, 3>;
using MatchTriangle = std::array<MatchPoint, 3>;
using MatchMatrix = detail::matrix4::Matrix;
MatchPoint match_point(const MatchMatrix &m, const auto &p) {
  MatchPoint out;
  for (unsigned i = 0; i < 3; ++i) {
    out[i] = m[i] * p[0] + m[i + 4] * p[1] + m[i + 8] * p[2] + m[i + 12];
    detail::require(std::isfinite(out[i]),
                    "nonfinite FBX comparison coordinate");
  }
  return out;
}
void check_affine(const MatchMatrix &m) {
  detail::require(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1,
                  "expected affine FBX comparison");
  for (auto v : m)
    detail::require(std::isfinite(v), "invalid FBX comparison matrix");
}
struct ConvertedTriangle {
  MatchTriangle xyz;
  Id instance, ordinal;
  Id owner = none;
};
double minimum(const MatchTriangle &t, unsigned k) {
  return std::min({t[0][k], t[1][k], t[2][k]});
}
// Select a sorted key with the largest range on this node. A matching
// triangle has componentwise minima within tolerance in any cyclic order.
unsigned comparison_axis(std::span<const ConvertedTriangle> rows) {
  double best = -1;
  unsigned axis = 0;
  for (unsigned i = 0; i < 3; ++i) {
    double lo = std::numeric_limits<double>::max(), hi = -lo;
    for (auto &r : rows) {
      double v = minimum(r.xyz, i);
      lo = std::min(v, lo);
      hi = std::max(v, hi);
    }
    if (hi - lo > best) {
      best = hi - lo;
      axis = i;
    }
  }
  return axis;
}
} // namespace
static std::vector<FbxConvertedNode>
match_partition(const FbxData &fbx, const Model &m, const ModelIndex &index,
                Id partition, const MatchMatrix &placement, double tolerance,
                Budget &budget) {
  using detail::require;
  using Status = FbxConvertedFace::Status;
  require(std::isfinite(tolerance) && tolerance >= 0,
          "invalid FBX comparison tolerance");
  check_affine(placement);
  require(path_object(m, partition).type == 32, "expected converted file path");
  auto work = [&](size_t n) {
    require(n <= budget.count, "FBX comparison work limit");
    budget.count -= n;
  };
  std::vector<FbxConvertedNode> result;
  budget.reserve(result, fbx.nodes.size());
  result.resize(fbx.nodes.size());
  result.at(fbx.root).path = partition;
  std::vector<Id> pending;
  budget.reserve(pending, fbx.nodes.size());
  pending.push_back(fbx.root);
  // Validate a shared geometry once. Store only occurrences for this path.
  std::map<Id, PrimitiveView> cache;
  while (!pending.empty()) {
    Id node = pending.back();
    pending.pop_back();
    auto &part = result[node];
    const auto &n = fbx.nodes.at(node);
    auto paths = index.children(part.path);
    // Keep each occurrence, including identical sibling names. A changed
    // sibling sequence cannot be aligned safely by name alone.
    part.children_aligned = paths.size() == n.children.size();
    if (part.children_aligned) {
      work(paths.size());
      bool same = true;
      for (size_t i = 0; i < paths.size(); ++i) {
        const auto &child = fbx.nodes.at(n.children[i]);
        auto ref = path_reference(m, paths[i]);
        if (resolve_string(m.graphs.at(ref.graph),
                           path_object(m, paths[i]).name) !=
            fbx.elements.at(child.element).name) {
          same = false;
          break;
        }
      }
      part.children_aligned = same;
      if (same)
        for (size_t i = 0; i < paths.size(); ++i) {
          Id id = n.children[i];
          require(result.at(id).path == none && fbx.nodes[id].parent == node,
                  "invalid FBX tree");
          result[id].path = paths[i];
          pending.push_back(id);
        }
    }
    const auto instances = index.instances(part.path);
    if (n.mesh == none) {
      part.unsupported = !instances.empty();
      continue;
    }
    const auto &mesh = fbx.meshes.at(n.mesh);
    auto mat = detail::matrix4::multiply(placement, n.geometry_to_world);
    check_affine(mat);
    budget.reserve(part.faces, mesh.faces.size());
    part.faces.resize(mesh.faces.size());
    work(instances.size());
    struct Occurrence {
      Id id;
      const PrimitiveView *view;
    };
    std::vector<Occurrence> occurrences;
    budget.reserve(occurrences, instances.size());
    for (Id id : instances) {
      const auto &ins = m.instances.at(id);
      Id g = ins.geometry_reference == none
                 ? none
                 : m.geometry_references.at(ins.geometry_reference).geometry;
      if (g == none || m.geometries.at(g).type != 94) {
        part.unsupported = true;
        continue;
      }
      auto it = cache.find(g);
      if (it == cache.end()) {
        constexpr size_t bytes = sizeof(PrimitiveView) + 96;
        require(budget.bytes_left >= bytes, "FBX comparison index limit");
        budget.bytes_left -= bytes;
        const auto &geo = m.geometries[g];
        work(geo.coordinate_indices.size());
        work(geo.strip_lengths.size());
        work(geo.strip_indices.size());
        work(geo.attributes.size());
        it = cache.try_emplace(g, geo).first;
      }
      auto &view = it->second;
      work(view.strip_lengths().size());
      work(view.size());
      require(view.size() < none - part.triangles,
              "FBX comparison triangle limit");
      part.triangles += view.size();
      occurrences.push_back({id, &view});
    }
    std::vector<ConvertedTriangle> rows;
    budget.reserve(rows, part.triangles);
    for (auto [id, view] : occurrences) {
      auto world = world_matrix(m, m.instances.at(id));
      check_affine(world);
      view->visit([&](const PrimitiveElement &e) {
        auto &r = rows.emplace_back();
        r.instance = id;
        r.ordinal = e.ordinal;
        for (unsigned j = 0; j < 3; ++j)
          r.xyz[j] = match_point(world, view->position(e.slots[j]));
      });
    }
    unsigned axis = rows.empty() ? 0 : comparison_axis(rows);
    auto key = [&](const auto &r) { return minimum(r.xyz, axis); };
    std::sort(rows.begin(), rows.end(),
              [&](const auto &a, const auto &b) { return key(a) < key(b); });
    for (Id fi = 0; fi < mesh.faces.size(); ++fi) {
      const auto &face = mesh.faces[fi];
      auto &link = part.faces[fi];
      if (face.count != 3) {
        link.status = Status::non_triangle;
        continue;
      }
      require(face.first <= mesh.corners.size() &&
                  mesh.corners.size() - face.first >= 3,
              "invalid FBX face range");
      MatchTriangle xyz;
      for (unsigned j = 0; j < 3; ++j)
        xyz[j] =
            match_point(mat, mesh.positions.at(mesh.corners[face.first + j]));
      if (xyz[0] == xyz[1] || xyz[0] == xyz[2] || xyz[1] == xyz[2]) {
        link.status = Status::collapsed;
        continue;
      }
      double target = minimum(xyz, axis);
      auto start = std::lower_bound(
          rows.begin(), rows.end(), target,
          [&](const auto &r, double v) { return v - key(r) > tolerance; });
      for (auto it = start; it != rows.end() && key(*it) - target <= tolerance;
           ++it) {
        work(1);
        auto &r = *it;
        for (unsigned j = 0; j < 3; ++j) {
          double error = 0;
          for (unsigned k = 0; k < 3 && error <= tolerance; ++k)
            for (unsigned c = 0; c < 3; ++c)
              error =
                  std::max(error, std::abs(xyz[k][c] - r.xyz[(j + k) % 3][c]));
          if (error > tolerance)
            continue;
          if (r.owner == none && link.status == Status::unmatched) {
            link = {Status::matched, r.instance, r.ordinal, uint8_t(j), error};
          } else {
            if (r.owner != none)
              part.faces[r.owner] = {Status::ambiguous};
            link = {Status::ambiguous};
          }
          r.owner = fi;
        }
      }
    }
    for (const auto &face : part.faces)
      part.matched += face.status == Status::matched;
  }
  return result;
}

std::vector<FbxConvertedNode>
match_fbx_partition(const FbxData &fbx, const Model &m, const ModelIndex &index,
                    Id partition, const MatchMatrix &placement,
                    double tolerance, const Options &opts) {
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  return match_partition(fbx, m, index, partition, placement, tolerance,
                         budget);
}

bool FbxConversion::refers_to(const Project &p, const Scene &s) const noexcept {
  if (node >= p.nodes.size() || model >= s.models.size())
    return false;
  const auto source = p.nodes[node].source;
  return &p.nodes[node] == occurrence_ && source < p.sources.size() &&
         source_ && p.sources[source].fbx.get() == source_ &&
         &s.models[model] == merged_;
}

const FbxConversion::Link *FbxConversion::find_link(Id link) const noexcept {
  auto it =
      std::lower_bound(links.begin(), links.end(), link,
                       [](const Link &row, Id id) { return row.link < id; });
  return it != links.end() && it->link == link ? &*it : nullptr;
}

namespace {
void fbx_paths(FbxConversion &out, const NwfData &owner, Id ref_id,
               const Model &m, const ModelIndex &index,
               const NodeGuidIndex &guids, Budget &budget) {
  using S = FbxConversion::Link::Status;
  if (owner.path_map_chunk == none || owner.path_map_kind != 2 ||
      owner.paths.size() < 2)
    return;
  auto work = [&](size_t count) {
    detail::require(count <= budget.count, "FBX path work limit");
    budget.count -= count;
  };
  const auto &ref = owner.references.at(ref_id);
  const auto file_guid = guids.resolve(out.model, out.file_path);
  if (!file_guid.guid)
    return;
  auto root = [&](const NwfPath &v) {
    return v.parent == 0 && (v.flags & 513) == 513 && v.type == 32 &&
           v.guid == *file_guid.guid &&
           (v.guid == ref.reference_guid || v.guid == ref.source_guid);
  };
  // Don't allocate a merged path table or compute bounds when there
  // is no matching file record.
  work(owner.paths.size());
  if (std::none_of(owner.paths.begin() + 1, owner.paths.end(), root))
    return;
  std::vector<Id> nodes, slots;
  budget.reserve(nodes, m.paths.size());
  nodes.resize(m.paths.size(), none);
  budget.reserve(slots, owner.paths.size());
  slots.resize(owner.paths.size(), none);
  for (Id i = 0; i < out.nodes.size(); ++i)
    nodes.at(out.nodes[i].path) = i;
  size_t count = 0;
  for (Id i = 1; i < slots.size(); ++i) {
    const auto &v = owner.paths[i];
    if (root(v) || (v.parent && v.parent < i && slots[v.parent] != none))
      slots[i] = static_cast<Id>(count++);
  }
  budget.reserve(out.links, count);
  std::vector<LogicalPathBounds> boxes;
  const double meters = detail::grid_unit_meters(owner.linear_units);
  for (Id i = 1; i < slots.size(); ++i) {
    if (slots[i] == none)
      continue;
    auto &row = out.links.emplace_back();
    row.link = i;
    const auto &v = owner.paths[i];
    Id parent = 0;
    if (v.parent) {
      parent = out.links.at(slots[v.parent]).path;
      if (parent == none)
        continue;
    }
    if (!(v.flags & 1) || (v.flags & ~0x3ffu) ||
        (parent && (v.type == 32 || !(v.flags & (4 | 8 | 256 | 512))))) {
      row.status = S::unsupported;
      continue;
    }
    row.status = S::mismatch;
    auto children = detail::path_children(m, index, parent, v);
    work(children.size());
    Id chosen = none;
    for (Id path : children) {
      if ((!parent && path != out.file_path) || nodes[path] == none)
        continue;
      if (v.flags & 512) {
        auto g = guids.resolve(out.model, path);
        if (!g.guid || v.guid == std::array<uint8_t, 16>{} || *g.guid != v.guid)
          continue;
      }
      if (v.flags & 256)
        work(index.instances(path).size());
      if (v.flags & (8 | 128))
        work(path_object(m, path).attributes.size());
      work(v.name.size() + v.source.size() + v.class_name.size());
      if (!detail::match_path_fields(v, m, path, index, false))
        continue;
      if (v.bounds_bit16 || v.bounds_bit32) {
        if (boxes.empty()) {
          work(m.paths.size());
          work(m.instances.size());
          constexpr size_t stride = sizeof(LogicalPathBounds) + 2 * 320;
          detail::require(m.paths.size() <= budget.bytes_left / stride,
                          "FBX logical bounds limit");
          budget.bytes_left -= m.paths.size() * stride;
          boxes = logical_bounds(m, index);
        }
        auto same = [&](const auto &saved, const LogicalBox &actual,
                        double unit, double scale) {
          if (!saved)
            return true;
          if (actual.status == LogicalBoxStatus::empty)
            return *saved == std::array<double, 6>{1, 1, 1, 0, 0, 0};
          if (actual.status != LogicalBoxStatus::available || !(unit > 0))
            return false;
          for (size_t j = 0; j < 6; ++j)
            if (!(std::abs((*saved)[j] * unit - actual.bounds[j] * scale) <=
                  1e-6))
              return false;
          return true;
        };
        if (!same(v.bounds_bit16, boxes[path].path, meters,
                  m.meters_per_unit) ||
            !same(v.bounds_bit32, boxes[path].node, 1., 1.))
          continue;
      }
      if (chosen != none) {
        row.status = S::ambiguous;
        chosen = none;
        break;
      }
      chosen = path;
    }
    if (chosen != none) {
      row.status = S::resolved;
      row.path = chosen;
      row.fbx_node = nodes[chosen];
    }
  }
}
} // namespace

FbxConversion fbx_conversion(const Project &p, Id node, const Scene &scene,
                             Id model, double tolerance_meters,
                             const Options &options) {
  using detail::require;
  using S = FbxConversion::Status;
  using F = FbxConvertedFace::Status;
  require(tolerance_meters >= 0 && std::isfinite(tolerance_meters),
          "invalid FBX tolerance");
  FbxConversion out;
  out.node = node;
  out.model = model;
  const auto &occ = p.nodes.at(node);
  const auto &m = scene.models.at(model);
  if (occ.status != "loaded" || occ.source == none || occ.parent == none ||
      occ.reference == none || !occ.placement_supported || !scene.products ||
      m.paths.empty() || m.missing_partition() || m.inline_projection ||
      !(m.meters_per_unit > 0 && std::isfinite(m.meters_per_unit)))
    return out;
  auto &fbx = p.sources.at(occ.source).fbx;
  const auto &owner = p.sources.at(p.nodes.at(occ.parent).source).nwf;
  if (!fbx || !owner)
    return out;
  const auto &ref = owner->references.at(occ.reference);
  if (ref.plugin != "LcNwcLoaderPlugin:lcldfbx" || !ref.partition.empty())
    return out;
  out.occurrence_ = &occ;
  out.source_ = fbx.get();
  out.merged_ = &m;
  Budget budget{options.max_objects, options.max_decoded_chunk};
  auto take = [&](size_t count, size_t bytes) {
    require(count <= budget.count && count <= budget.bytes_left / bytes,
            "FBX conversion index limit");
    budget.count -= count;
    budget.bytes_left -= count * bytes;
  };
  take(m.paths.size(), 8 * sizeof(Id));
  take(m.instances.size(), sizeof(Id));
  take(scene.models.size(), 128);
  take(scene.products->chunks.size(), 64);
  NodeGuidIndex guids(scene);
  ModelIndex index(m);
  for (Id path : index.children(0)) {
    if (path_object(m, path).type != 32)
      continue;
    auto g = guids.resolve(model, path);
    if (!g.guid || *g.guid == std::array<uint8_t, 16>{} ||
        (*g.guid != ref.source_guid && *g.guid != ref.reference_guid))
      continue;
    // A single merged partition must not be counted for two references
    // sharing a GUID, including selections of the entire project.
    require(owner->references.size() <= budget.count, "FBX reference limit");
    budget.count -= owner->references.size();
    if (out.file_path != none ||
        std::any_of(owner->references.begin(), owner->references.end(),
                    [&](const auto &other) {
                      return &other != &ref &&
                             (*g.guid == other.reference_guid ||
                              *g.guid == other.source_guid);
                    })) {
      out.file_path = none;
      out.status = S::ambiguous_file;
      return out;
    }
    out.file_path = path;
  }
  if (out.file_path == none) {
    out.status = S::missing_file;
    return out;
  }
  auto scale = detail::matrix4::identity();
  scale[0] = scale[5] = scale[10] =
      fbx_loader_units(fbx->centimeters_per_unit).meters_per_unit;
  auto mat = detail::matrix4::multiply(occ.to_parent, scale);
  for (unsigned i = 0; i < 16; ++i)
    if (i % 4 != 3)
      mat[i] /= m.meters_per_unit;
  check_affine(mat);
  (void)detail::matrix4::inverse(mat);
  out.to_model = mat;
  out.nodes = match_partition(*fbx, m, index, out.file_path, mat,
                              tolerance_meters / m.meters_per_unit, budget);
  out.status = S::partial;
  // Structural candidates alone cannot authorize an entire file target.
  // Preserve zero-area source faces with coincident corners as diagnostics.
  // Every nonempty merged fragment must be reached by a unique match.
  std::vector<uint8_t> seen;
  budget.reserve(seen, m.instances.size());
  seen.resize(m.instances.size());
  bool verified = true;
  size_t groups = 0;
  for (const auto &part : out.nodes) {
    out.triangles += part.triangles;
    out.matched += part.matched;
    if (!part.children_aligned || part.path == none || part.unsupported ||
        part.triangles != part.matched)
      verified = false;
    for (const auto &face : part.faces) {
      if (face.status == F::collapsed)
        ++out.collapsed;
      else if (face.status == F::matched)
        seen.at(face.instance) = 1;
      else
        verified = false;
    }
    if (part.path == none)
      continue;
    auto ids = index.instances(part.path);
    if (!ids.empty())
      ++groups;
    for (Id id : ids)
      if (!seen.at(id))
        verified = false;
  }
  if (!verified || !out.triangles)
    return out;
  budget.reserve(out.groups, groups);
  for (Id id = 0; id < out.nodes.size(); ++id) {
    auto path = out.nodes[id].path;
    auto ids = index.instances(path);
    if (ids.empty())
      continue;
    auto &group = out.groups.emplace_back();
    group.fbx_node = id;
    group.path = path;
    budget.reserve(group.instances, ids.size());
    group.instances.assign(ids.begin(), ids.end());
  }
  fbx_paths(out, *owner, occ.reference, m, index, guids, budget);
  out.status = S::verified;
  return out;
}

std::vector<FbxUvComparison>
compare_fbx_uvs(const FbxData &fbx, const Model &m,
                std::span<const FbxConvertedNode> links,
                const GeometryCompression &compression, uint32_t max_passes,
                const Options &opts, FbxUvSearch search) {
  using detail::require;
  using Status = FbxUvComparison::Status;
  using Mapping = FbxUvCandidate::Mapping;
  using Uv = std::array<float, 2>;
  require(links.size() == fbx.nodes.size() && links.size() < none && max_passes,
          "invalid FBX UV comparison");
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  auto work = [&](uint64_t n) {
    require(n <= budget.count, "FBX UV comparison work limit");
    budget.count -= n;
  };
  struct Link {
    Id instance, triangle, node, face;
    uint8_t first;
  };
  size_t count = 0;
  work(links.size());
  for (const auto &part : links) {
    work(part.faces.size());
    require(part.faces.size() < none, "FBX UV face limit");
    for (const auto &face : part.faces)
      count += face.status == FbxConvertedFace::Status::matched;
  }
  std::vector<Link> order;
  budget.reserve(order, count);
  for (Id node = 0; node < links.size(); ++node) {
    const auto &part = links[node];
    for (Id i = 0; i < part.faces.size(); ++i) {
      const auto &f = part.faces[i];
      if (f.status != FbxConvertedFace::Status::matched)
        continue;
      require(part.path != none && f.instance < m.instances.size() &&
                  m.instances[f.instance].path == part.path &&
                  f.first_corner < 3,
              "invalid FBX UV occurrence");
      order.push_back({f.instance, f.triangle, node, i, f.first_corner});
    }
  }
  std::sort(order.begin(), order.end(), [](const Link &a, const Link &b) {
    return a.instance == b.instance ? a.triangle < b.triangle
                                    : a.instance < b.instance;
  });
  std::map<Id, std::optional<FbxProjectionBounds>> cache;
  size_t groups = 0;
  for (size_t i = 0; i < count; ++i)
    groups += !i || order[i - 1].instance != order[i].instance;
  std::vector<FbxUvComparison> result;
  budget.reserve(result, groups);
  for (size_t start = 0, end = 0; start < count; start = end) {
    const Id id = order[start].instance, node = order[start].node;
    end = start + 1;
    while (end < count && order[end].instance == id)
      ++end;
    const auto &mesh = fbx.meshes.at(fbx.nodes[node].mesh);
    const auto &ins = m.instances[id];
    const auto &geo = m.geometries.at(
        m.geometry_references.at(ins.geometry_reference).geometry);
    require(geo.type == 94 && links[node].faces.size() == mesh.faces.size(),
            "invalid FBX UV mesh");
    work(geo.coordinate_indices.size());
    work(geo.strip_lengths.size());
    work(geo.strip_indices.size());
    work(geo.attributes.size());
    PrimitiveView view(geo);
    for (size_t i = start; i < end; ++i)
      require(order[i].node == node && order[i].triangle < view.size() &&
                  (i == start || order[i - 1].triangle != order[i].triangle),
              "invalid FBX UV triangle");
    auto &row = result.emplace_back();
    row.node = node;
    row.instance = id;
    const auto &materials = fbx.nodes[node].materials;
    row.material_slot = mesh.faces[order[start].face].material_slot;
    for (size_t i = start + 1; i < end; ++i)
      if (mesh.faces[order[i].face].material_slot != row.material_slot) {
        row.mixed_slots = true;
        row.material_slot = none;
        break;
      }
    if (row.material_slot < materials.size()) {
      row.material = materials[row.material_slot];
      if (row.material != none) {
        const auto &material = fbx.materials.at(row.material);
        row.diffuse_texture = material.diffuse_texture;
        if (row.diffuse_texture != none) {
          work(mesh.layer_bindings.size());
          work(mesh.layer_elements.size());
          work(mesh.uvs.size());
          const auto &tex = fbx.textures.at(row.diffuse_texture);
          row.diffuse_uv = fbx_uv_binding(mesh, tex);
          row.diffuse_mapping = tex.uv_swap.value_or(false)
                                    ? Mapping::swap_flip_u
                                    : Mapping::flip_v;
        }
      }
    }
    auto *target = view.uv();
    if (!target) {
      row.status = Status::no_target;
      continue;
    }
    const auto projected = row.diffuse_uv.source;
    const bool planes = search == FbxUvSearch::all_static_planes;
    const bool use_plane = planes || (search == FbxUvSearch::declared_planes &&
                                      projected != FbxUvSource::layer);
    if (mesh.uvs.empty() && !use_plane) {
      row.status = Status::no_source;
      continue;
    }
    const FbxProjectionBounds *bounds = nullptr;
    if (use_plane) {
      auto it = cache.find(fbx.nodes[node].mesh);
      if (it == cache.end()) {
        constexpr size_t cost = sizeof(FbxProjectionBounds) + 96;
        require(budget.bytes_left >= cost, "FBX projection cache limit");
        budget.bytes_left -= cost;
        work(mesh.positions.size());
        it = cache
                 .emplace(fbx.nodes[node].mesh,
                          fbx_projection_bounds(mesh.positions))
                 .first;
      }
      if (it->second)
        bounds = &*it->second;
    }
    const size_t n = target->indices.size();
    if (end - start != view.size() || n != view.coordinate_indices().size() ||
        !n)
      continue;
    // Map every corner to an actual occurrence slot. A seam at a reused
    // slot must agree for the candidate layer and orientation.
    work(view.size());
    std::vector<std::array<Id, 3>> slots;
    budget.reserve(slots, view.size());
    view.visit([&](const PrimitiveElement &e) {
      const auto &link = order[start + e.ordinal];
      const auto &face = mesh.faces[link.face];
      require(face.count == 3 && face.first <= mesh.corners.size() &&
                  mesh.corners.size() - face.first >= 3,
              "invalid FBX UV face");
      auto &tri = slots.emplace_back();
      for (unsigned k = 0; k < 3; ++k)
        tri[k] = e.slots[(link.first + k) % 3];
    });
    std::vector<Uv> values;
    budget.reserve(values, n);
    values.resize(n);
    std::vector<uint8_t> seen;
    budget.reserve(seen, n);
    seen.resize(n);
    require(mesh.uvs.size() < none, "FBX UV layer limit");
    work(mesh.uvs.size());
    bool covered = false;
    const size_t layer_count = mesh.uvs.size();
    for (size_t test = 0; test < layer_count + (use_plane ? 3 : 0); ++test) {
      const auto source =
          test < layer_count ? FbxUvSource::layer
                             : static_cast<FbxUvSource>(1 + test - layer_count);
      const auto *src = test < layer_count ? &mesh.uvs[test] : nullptr;
      const Id layer = src ? static_cast<Id>(test) : none;
      if (src && src->indices.size() != mesh.corners.size())
        continue;
      if (!src && (!bounds || (!planes && source != projected)))
        continue;
      for (auto mode :
           {Mapping::direct, Mapping::flip_v, Mapping::swap_flip_u}) {
        work(3 * slots.size() + n);
        std::fill(seen.begin(), seen.end(), 0);
        bool valid = true;
        size_t filled = 0;
        for (size_t i = 0; i < slots.size() && valid; ++i) {
          auto base = mesh.faces[order[start + i].face].first;
          for (unsigned k = 0; k < 3; ++k) {
            std::array<double, 2> pair;
            if (src) {
              const Id index = src->indices[base + k];
              if (index >= src->values.size()) {
                valid = false;
                break;
              }
              pair = src->values[index];
            } else {
              const auto uv = bounds->project(
                  source, mesh.positions.at(mesh.corners[base + k]));
              if (!uv) {
                valid = false;
                break;
              }
              pair = *uv;
            }
            auto [u, v] = pair;
            if (mode == Mapping::swap_flip_u)
              std::swap(u, v);
            if (mode != Mapping::direct)
              v = 1.0 - v;
            if (!(std::abs(u) <= std::numeric_limits<float>::max() &&
                  std::abs(v) <= std::numeric_limits<float>::max())) {
              valid = false;
              break;
            }
            const Uv uv{static_cast<float>(u), static_cast<float>(v)};
            const Id slot = slots[i][k];
            if (seen[slot] && values[slot] != uv) {
              valid = false;
              break;
            }
            filled += !seen[slot];
            seen[slot] = 1;
            values[slot] = uv;
          }
        }
        if (!valid || filled != n)
          continue;
        covered = true;
        for (uint32_t pass = 0; pass < max_passes; ++pass) {
          work(n);
          Options remaining = opts;
          remaining.max_decoded_chunk = budget.bytes_left;
          auto a = replay_uv_encoding(values, compression, remaining);
          if (a.raw == target->raw &&
              a.palette_count == target->palette_count &&
              a.component_bits == target->component_bits &&
              a.quantization_bounds == target->quantization_bounds &&
              a.indices == target->indices &&
              a.packed_palette == target->packed_palette) {
            constexpr auto cost = 2 * sizeof(FbxUvCandidate);
            require(budget.bytes_left >= cost, "FBX UV candidate limit");
            budget.bytes_left -= cost;
            row.candidates.push_back({layer, mode, pass + 1, source});
          }
          if (pass + 1 < max_passes && !a.raw)
            for (size_t slot = 0; slot < n; ++slot) {
              auto uv = attribute_value(a, slot);
              values[slot] = {uv[0], uv[1]};
            }
        }
      }
    }
    if (covered)
      row.status = row.candidates.empty()       ? Status::unmatched
                   : row.candidates.size() == 1 ? Status::matched
                                                : Status::ambiguous;
  }
  return result;
}

std::vector<FbxImageComparison>
compare_fbx_images(const FbxData &fbx, const Project &project, Id model_node,
                   std::span<const FbxUvComparison> rows, const Options &opts) {
  using detail::require;
  using Status = FbxImageComparison::Status;
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  auto work = [&](size_t n) {
    require(n <= budget.count, "FBX image comparison work limit");
    budget.count -= n;
  };
  const auto &node = project.nodes.at(model_node);
  const auto &scene = project.sources.at(node.source).scene;
  require(scene && node.model < scene->models.size() &&
              project.textures.size() < none &&
              project.texture_uses.size() < none,
          "invalid FBX comparison target");
  auto visit = [&](const FbxMaterial &material, auto emit) {
    work(material.textures.size());
    require(material.textures.size() < none, "FBX texture link limit");
    for (Id link = 0; link < material.textures.size(); ++link) {
      auto root = material.textures[link].texture;
      const auto &t = fbx.textures.at(root);
      if (t.kind == FbxTexture::Kind::file)
        emit(link, root);
      else if (t.file_textures.empty())
        emit(link, none);
      else {
        work(t.file_textures.size());
        for (auto leaf : t.file_textures)
          emit(link, leaf);
      }
    }
  };
  work(rows.size());
  size_t count = 0;
  for (const auto &r : rows)
    if (r.material != none)
      visit(fbx.materials.at(r.material), [&](Id, Id) { ++count; });
  std::vector<FbxImageComparison> results;
  budget.reserve(results, count);
  // Repeated occurrences and aliases borrow the same encoded buffers.
  // Compare each distinct buffer pair once without merging slot identities.
  using Key = std::array<uintptr_t, 3>;
  std::map<Key, bool> equal;
  uint64_t bytes = opts.max_decoded_chunk;
  for (const auto &r : rows) {
    if (r.material == none)
      continue;
    const auto &native = fbx.nodes.at(r.node);
    require(native.materials.at(r.material_slot) == r.material,
            "FBX material occurrence mismatch");
    const auto view = fragment_view(project, model_node, r.instance);
    visit(fbx.materials.at(r.material), [&](Id link, Id leaf) {
      auto &item = results.emplace_back();
      item.instance = r.instance;
      item.material = r.material;
      item.link = link;
      item.texture = leaf;
      item.selected = view.selected;
      if (view.appearance)
        item.asset = view.appearance->asset;
      if (leaf == none)
        return;
      auto src = fbx.textures.at(leaf).image_bytes();
      if (src.empty()) {
        item.status = Status::no_source_bytes;
        return;
      }
      item.status = Status::no_target_bytes;
      work(view.textures.size());
      for (const auto &target : view.textures) {
        if (!target.bytes || target.bytes->empty())
          continue;
        if (item.status == Status::no_target_bytes)
          item.status = Status::different;
        if (target.bytes->size() != src.size())
          continue;
        Key key{reinterpret_cast<uintptr_t>(src.data()),
                reinterpret_cast<uintptr_t>(target.bytes->data()), src.size()};
        auto it = equal.find(key);
        if (it == equal.end()) {
          constexpr size_t cost = sizeof(Key) + 96;
          require(budget.bytes_left >= cost && src.size() <= bytes,
                  "FBX image byte comparison limit");
          budget.bytes_left -= cost;
          bytes -= src.size();
          it = equal
                   .emplace(key, std::equal(src.begin(), src.end(),
                                            target.bytes->begin()))
                   .first;
        }
        if (!it->second)
          continue;
        require(budget.bytes_left >= 2 * sizeof(Id), "FBX image slot limit");
        budget.bytes_left -= 2 * sizeof(Id);
        item.status = Status::identical;
        item.targets.push_back(
            static_cast<Id>(&target - project.textures.data()));
      }
      if (item.targets.empty())
        return;
      // Targets are in project order. Preserve every URI occurrence, even
      // when two parameters refer to the same embedded image.
      auto hit = [&](Id index) {
        return index != none && std::binary_search(item.targets.begin(),
                                                   item.targets.end(), index);
      };
      work(view.texture_uses.size());
      for (const auto &use : view.texture_uses) {
        work(use.count);
        require(use.first <= project.texture_targets.size() &&
                    use.count <= project.texture_targets.size() - use.first,
                "invalid FBX image target range");
        bool found = hit(use.request);
        for (size_t i = 0; !found && i < use.count; ++i)
          found = hit(project.texture_targets[use.first + i]);
        if (!found)
          continue;
        require(budget.bytes_left >= 2 * sizeof(Id), "FBX image URI limit");
        budget.bytes_left -= 2 * sizeof(Id);
        item.uses.push_back(
            static_cast<Id>(&use - project.texture_uses.data()));
      }
    });
  }
  return results;
}
} // namespace nwd
