#include "nwd/fbx.hpp"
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
} // namespace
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
  b.reserve(textures, s->textures.count);
  for (auto *t : s->textures) {
    auto video = index_of(t->video);
    auto content =
        video == none ? std::span<const uint8_t>{} : videos.at(video).content;
    textures.push_back({t->element_id, video, str(t->relative_filename),
                        str(t->absolute_filename), str(t->uv_set), content,
                        matrix(t->uv_to_texture)});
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
} // namespace nwd
