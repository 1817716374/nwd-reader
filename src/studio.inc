// Included in project.cpp to share the project matrix and unit conversions.
namespace studio {
struct Stream {
  std::span<const uint8_t> bytes;
  std::span<const uint8_t> take(size_t n) {
    require(n <= bytes.size(), "truncated 3DS record");
    auto v = bytes.first(n);
    bytes = bytes.subspan(n);
    return v;
  }
  template <class T> T get() {
    T v;
    auto src = take(sizeof(T));
    std::memcpy(&v, src.data(), sizeof(T));
    return v;
  }
  float number() {
    float x = get<float>();
    require(std::isfinite(x), "nonfinite 3DS number");
    return x;
  }
  std::string name() {
    auto end = std::find(bytes.begin(), bytes.end(), 0);
    require(end != bytes.end() && end - bytes.begin() <= 4096,
            "invalid 3DS string");
    auto data = take(size_t(end - bytes.begin()) + 1);
    return {reinterpret_cast<const char *>(data.data()), data.size() - 1};
  }
  template <class F> void chunks(F fn) {
    while (!bytes.empty()) {
      auto tag = get<uint16_t>();
      auto size = get<uint32_t>();
      require(size >= 6, "invalid 3DS chunk size");
      fn(tag, Stream{take(size - 6)});
    }
  }
  void end() const { require(bytes.empty(), "extra 3DS record bytes"); }
};

StudioPercent percent(uint16_t tag, Stream r) {
  const auto ratio = tag == 0x30 ? float(r.get<int16_t>()) / 100.f : r.number();
  r.end();
  return {tag, ratio};
}
void extra(StudioMaterial &src, uint16_t parent, uint16_t tag, Stream field,
           uint64_t &remaining, Id map = none) {
  require(remaining > 0, "3DS material extension limit");
  --remaining;
  auto &e = src.extra.emplace_back();
  e.parent = parent;
  e.tag = tag;
  e.map = map;
  e.bytes.assign(field.bytes.begin(), field.bytes.end());
}

struct Channel {
  StudioMap::Role role;
  uint16_t texture, mask;
};
using Role = StudioMap::Role;
constexpr Channel channels[] = {{Role::texture, 0xa200, 0xa33e},
                                {Role::texture2, 0xa33a, 0xa340},
                                {Role::opacity, 0xa210, 0xa342},
                                {Role::bump, 0xa230, 0xa344},
                                {Role::specular, 0xa204, 0xa348},
                                {Role::shininess, 0xa33c, 0xa346},
                                {Role::self_illumination, 0xa33d, 0xa34a},
                                {Role::reflection, 0xa220, 0xa34c}};

void read_map(Stream field, StudioMaterial &src, uint16_t tag,
              const Channel &ch, uint64_t &remaining) {
  require(remaining > 0, "3DS map limit");
  --remaining;
  Id index = static_cast<Id>(src.maps.size());
  auto &map = src.maps.emplace_back();
  map.channel = tag;
  map.mask = tag == ch.mask;
  map.role = ch.role;
  field.chunks([&](uint16_t t, Stream v) {
    auto color = [&]() {
      return std::array<uint8_t, 3>{v.get<uint8_t>(), v.get<uint8_t>(),
                                    v.get<uint8_t>()};
    };
    switch (t) {
    case 0x30:
    case 0x31:
      map.amount_record = percent(t, v);
      map.amount = map.amount_record->ratio;
      return;
    case 0xa300:
      map.file = v.name();
      break;
    case 0xa252:
      map.bump_percent = v.get<int16_t>();
      break;
    case 0xa351:
      map.flags = v.get<uint16_t>();
      break;
    case 0xa353:
      map.blur = v.number();
      break;
    case 0xa354:
      map.scale[0] = v.number();
      break;
    case 0xa356:
      map.scale[1] = v.number();
      break;
    case 0xa358:
      map.offset[0] = v.number();
      break;
    case 0xa35a:
      map.offset[1] = v.number();
      break;
    case 0xa35c:
      map.rotation = v.number();
      break;
    case 0xa360:
      map.tint1 = color();
      break;
    case 0xa362:
      map.tint2 = color();
      break;
    case 0xa364:
      map.red = color();
      break;
    case 0xa366:
      map.green = color();
      break;
    case 0xa368:
      map.blue = color();
      break;
    default:
      extra(src, tag, t, v, remaining, index);
      return;
    }
    v.end();
  });
}

void retain(std::vector<StudioExtra> &fields, uint16_t parent, uint16_t tag,
            Stream r, uint64_t &remaining) {
  require(remaining > 0, "3DS extension limit");
  --remaining;
  auto &field = fields.emplace_back();
  field.parent = parent;
  field.tag = tag;
  field.bytes.assign(r.bytes.begin(), r.bytes.end());
}

bool read_color(StudioColor &color, uint16_t tag, Stream c) {
  if (tag < 0x10 || tag > 0x13)
    return false;
  const bool linear = tag == 0x12 || tag == 0x13;
  auto &record = linear ? color.linear : color.display;
  StudioColor::Sample sample;
  sample.encoding = tag;
  for (auto &x : sample.rgb)
    x = (tag == 0x11 || tag == 0x12) ? c.get<uint8_t>() / 255.f : c.number();
  c.end();
  if (!record || !linear)
    record = sample;
  return true;
}

template <typename T> T &once(std::optional<T> &field) {
  require(!field, "duplicate 3DS field");
  return field.emplace();
}

void read_spot(Stream r, StudioLight &light, uint64_t &remaining) {
  auto &spot = once(light.spot);
  for (auto &x : spot.target)
    x = r.number();
  spot.hotspot = r.number();
  spot.falloff = r.number();
  r.chunks([&](uint16_t tag, Stream field) {
    switch (tag) {
    case 0x4627:
      spot.ray_shadows = true;
      break;
    case 0x4630:
      spot.shadowed = true;
      break;
    case 0x4641: {
      auto &s = once(spot.shadow);
      s.bias = field.number();
      s.filter = field.number();
      s.size = field.get<int16_t>();
      break;
    }
    case 0x4650:
      spot.show_cone = true;
      break;
    case 0x4651:
      spot.rectangular = true;
      break;
    case 0x4652:
      spot.overshoot = true;
      break;
    case 0x4653:
      once(spot.projector) = field.name();
      break;
    case 0x4656:
      once(spot.roll) = field.number();
      break;
    case 0x4657:
      once(spot.aspect) = field.number();
      break;
    case 0x4658:
      once(spot.ray_bias) = field.number();
      break;
    default:
      retain(light.extra, 0x4610, tag, field, remaining);
      return;
    }
    field.end();
  });
}

void read_light(Stream r, StudioLight &light, uint64_t &remaining) {
  for (auto &x : light.position)
    x = r.number();
  r.chunks([&](uint16_t tag, Stream field) {
    switch (tag) {
    case 0x4610:
      read_spot(field, light, remaining);
      return;
    case 0x4620:
      light.off = true;
      break;
    case 0x4625:
      light.attenuate = true;
      break;
    case 0x4654:
      do {
        require(remaining > 0, "3DS light exclusion limit");
        --remaining;
        light.exclusions.push_back({field.name(), none});
      } while (!field.bytes.empty());
      break;
    case 0x4659:
      once(light.inner_range) = field.number();
      break;
    case 0x465a:
      once(light.outer_range) = field.number();
      break;
    case 0x465b:
      once(light.multiplier) = field.number();
      break;
    default:
      if (!read_color(light.color, tag, field))
        retain(light.extra, 0x4600, tag, field, remaining);
      return;
    }
    field.end();
  });
}

void read_material(Stream r, StudioMaterial &src, Material &mat,
                   uint64_t &remaining) {
  r.chunks([&](uint16_t tag, Stream field) {
    auto ratio = [&](std::optional<StudioPercent> &out,
                     float *projection = nullptr) {
      field.chunks([&](uint16_t t, Stream v) {
        if (t != 0x30 && t != 0x31) {
          extra(src, tag, t, v, remaining);
          return;
        }
        out = percent(t, v);
        if (projection)
          *projection = out->ratio;
      });
    };
    switch (tag) {
    case 0xa000:
      src.name = field.name();
      break;
    case 0xa010:
    case 0xa020:
    case 0xa030: {
      auto &color = tag == 0xa010   ? src.ambient
                    : tag == 0xa020 ? src.diffuse
                                    : src.specular;
      field.chunks([&](uint16_t t, Stream c) {
        if (!read_color(color, t, c))
          extra(src, tag, t, c, remaining);
      });
      const auto &preferred = color.linear ? color.linear : color.display;
      if (preferred)
        std::copy_n(preferred->rgb.begin(), 3,
                    mat.values.begin() + 3 * ((tag - 0xa010) / 16));
      return;
    }
    case 0xa040:
      ratio(src.shininess, &mat.values[12]);
      return;
    case 0xa041:
      ratio(src.shininess_strength, &src.strength);
      return;
    case 0xa050:
      ratio(src.transparency, &mat.values[13]);
      return;
    case 0xa052:
      ratio(src.transparency_falloff);
      return;
    case 0xa053:
      ratio(src.reflection_blur);
      return;
    case 0xa084:
      ratio(src.illumination, &src.self_illumination);
      return;
    case 0xa080:
      src.self_illuminated = true;
      break;
    case 0xa081:
      src.two_sided = true;
      break;
    case 0xa082:
      src.decal = true;
      break;
    case 0xa083:
      src.additive = true;
      break;
    case 0xa085:
      src.wire = true;
      break;
    case 0xa087:
      src.wire_size = field.number();
      break;
    case 0xa088:
      src.face_map = true;
      break;
    case 0xa08a:
      src.flag_a08a = true;
      break;
    case 0xa08c:
      src.soften = true;
      break;
    case 0xa08e:
      src.wire_absolute = true;
      break;
    case 0xa240:
      src.use_falloff = true;
      break;
    case 0xa250:
      src.use_reflection_blur = true;
      break;
    case 0xa100:
      src.shading = field.get<uint16_t>();
      break;
    case 0xa310: {
      auto &a = src.automatic_reflection.emplace();
      a.shade = field.get<uint8_t>();
      a.antialias = field.get<uint8_t>();
      a.flags = field.get<uint16_t>();
      a.size = field.get<uint32_t>();
      a.interval = field.get<uint32_t>();
      break;
    }
    default:
      for (const auto &ch : channels)
        if (tag == ch.texture || tag == ch.mask) {
          read_map(field, src, tag, ch, remaining);
          return;
        }
      extra(src, 0xafff, tag, field, remaining);
      return;
    }
    field.end();
  });
  // File order is irrelevant. A duplicate of either member makes the
  // association ambiguous, even if the filenames happen to be equal.
  for (const auto &ch : channels) {
    Id texture = none, mask = none;
    bool ambiguous = false;
    for (Id i = 0; i < src.maps.size(); ++i) {
      auto &entry = src.maps[i];
      if (entry.role != ch.role)
        continue;
      auto &slot = entry.mask ? mask : texture;
      if (slot != none) {
        ambiguous = true;
        break;
      }
      slot = i;
    }
    if (!ambiguous && texture != none && mask != none) {
      src.maps[texture].paired_map = mask;
      src.maps[mask].paired_map = texture;
    }
  }
}
template <class T, class F>
void read_keys(Stream r, std::vector<T> &keys,
               std::optional<StudioTrackHeader> &header, unsigned minimum,
               uint64_t &remaining, F value) {
  require(!header, "duplicate 3DS track");
  header = StudioTrackHeader{r.get<uint16_t>(),
                             {r.get<uint32_t>(), r.get<uint32_t>()}};
  const auto count = r.get<uint32_t>();
  require(keys.empty() && count <= remaining &&
              count <= r.bytes.size() / (6 + minimum),
          "3DS key limit");
  remaining -= count;
  keys.resize(count);
  for (auto &entry : keys) {
    StudioKey &k = [&]() -> StudioKey & {
      if constexpr (std::is_same_v<T, StudioMorphKey>)
        return entry.key;
      else
        return entry;
    }();
    k.frame = r.get<uint32_t>();
    k.flags = r.get<uint16_t>();
    require(!(k.flags & ~31u), "3DS spline flags");
    for (int j = 0; j < 5; ++j)
      if (k.flags & (1 << j))
        k.spline[j] = r.number();
    value(entry, r);
  }
  r.end();
}

void track(Stream r, std::vector<StudioKey> &keys,
           std::optional<StudioTrackHeader> &header, unsigned components,
           uint64_t &remaining) {
  read_keys(r, keys, header, components * 4, remaining,
            [&](StudioKey &k, Stream &v) {
              for (unsigned j = 0; j < components; ++j)
                k.value[j] = v.number();
            });
}

template <class T, class F>
void read_node(Stream r, StudioKeyframeNode &meta, T &node, uint64_t &remaining,
               F data) {
  bool named = false;
  r.chunks([&](uint16_t t, Stream v) {
    switch (t) {
    case 0xb030:
      require(node.id == none, "duplicate 3DS node ID field");
      node.id = v.get<uint16_t>();
      break;
    case 0xb010: {
      require(!named, "duplicate 3DS node header");
      named = true;
      node.name = v.name();
      node.flags = {v.get<uint16_t>(), v.get<uint16_t>()};
      auto parent = v.get<uint16_t>();
      if (parent != 0xffff)
        node.parent = parent;
      break;
    }
    case 0xb020:
      track(v, node.position, node.position_header, 3, remaining);
      return;
    default:
      if (!data(t, v))
        retain(meta.extra, meta.tag, t, v, remaining);
      return;
    }
    v.end();
  });
  require(named && !node.name.empty(), "missing 3DS node header");
}

void read_keyframe_node(Stream r, StudioData &studio, uint16_t tag,
                        uint64_t &remaining) {
  auto &meta = studio.keyframe_nodes.emplace_back();
  meta.tag = tag;
  if (tag == 0xb002) {
    meta.record = static_cast<Id>(studio.nodes.size());
    auto &n = studio.nodes.emplace_back();
    read_node(r, meta, n, remaining, [&](uint16_t t, Stream v) {
      switch (t) {
      case 0xb011:
        n.instance = v.name();
        break;
      case 0xb013:
        for (auto &x : n.pivot)
          x = v.number();
        break;
      case 0xb014:
        for (auto &x : once(n.bounds))
          x = v.number();
        break;
      case 0xb015:
        once(n.morph_smoothing) = v.number();
        break;
      case 0xb021:
        track(v, n.rotation, n.rotation_header, 4, remaining);
        return true;
      case 0xb022:
        track(v, n.scale, n.scale_header, 3, remaining);
        return true;
      case 0xb026:
        read_keys(
            v, n.morph, n.morph_header, 1, remaining,
            [](StudioMorphKey &k, Stream &stream) { k.name = stream.name(); });
        return true;
      case 0xb029:
        track(v, n.hide, n.hide_header, 0, remaining);
        return true;
      default:
        return false;
      }
      v.end();
      return true;
    });
    studio.multiple_keys |= n.position.size() > 1 || n.rotation.size() > 1 ||
                            n.scale.size() > 1 || n.morph.size() > 1 ||
                            n.hide.size() > 1;
  } else if (tag == 0xb003 || tag == 0xb004) {
    meta.record = static_cast<Id>(studio.camera_tracks.size());
    auto &c = studio.camera_tracks.emplace_back();
    c.target = tag == 0xb004;
    read_node(r, meta, c, remaining, [&](uint16_t t, Stream v) {
      if (t == 0xb023)
        track(v, c.fov, c.fov_header, 1, remaining);
      else if (t == 0xb024)
        track(v, c.roll, c.roll_header, 1, remaining);
      else
        return false;
      return true;
    });
    studio.multiple_keys |= c.position.size() > 1 || c.fov.size() > 1 || c.roll.size() > 1;
  } else {
    using Kind = StudioLightTrack::Kind;
    meta.record = static_cast<Id>(studio.light_tracks.size());
    auto &l = studio.light_tracks.emplace_back();
    l.kind = tag == 0xb001 ? Kind::ambient : tag == 0xb005 ? Kind::point :
             tag == 0xb006 ? Kind::target : Kind::spot;
    read_node(r, meta, l, remaining, [&](uint16_t t, Stream v) {
      switch (t) {
      case 0xb024:
        track(v, l.roll, l.roll_header, 1, remaining);
        break;
      case 0xb025:
        track(v, l.color, l.color_header, 3, remaining);
        break;
      case 0xb027:
        track(v, l.hotspot, l.hotspot_header, 1, remaining);
        break;
      case 0xb028:
        track(v, l.falloff, l.falloff_header, 1, remaining);
        break;
      default:
        return false;
      }
      return true;
    });
    studio.multiple_keys |= l.position.size() > 1 || l.color.size() > 1 ||
                            l.roll.size() > 1 || l.hotspot.size() > 1 ||
                            l.falloff.size() > 1;
  }
}
Matrix placement(const StudioNode &node) {
  auto a = identity();
  if (!node.rotation.empty()) {
    const auto &q = node.rotation.front().value;
    // 3DS rotations run clockwise about the stored axis.
    const auto axis = normalize_direction({q[1], q[2], q[3]});
    // Some exporters leave roundoff-sized angles with a zero axis.
    const double angle = axis == std::array<double, 3>{} ? 0. : q[0];
    require(angle == q[0] || std::abs(q[0]) <= 2e-6, "3DS rotation axis");
    double c = std::cos(angle), s = -std::sin(angle);
    for (unsigned i = 0; i < 3; ++i) {
      for (unsigned j = 0; j < 3; ++j)
        a[i * 4 + j] = (i == j ? c : 0) + (1 - c) * axis[i] * axis[j];
      a[i * 4 + (i + 1) % 3] += s * axis[(i + 2) % 3];
      a[i * 4 + (i + 2) % 3] -= s * axis[(i + 1) % 3];
    }
  }
  for (int i = 0; i < 3; ++i) {
    if (!node.scale.empty())
      for (int j = 0; j < 3; ++j)
        a[i * 4 + j] *= node.scale.front().value[i];
    if (!node.position.empty())
      a[12 + i] = node.position.front().value[i];
  }
  return a;
}

struct MeshInput {
  Stream points, faces;
  std::optional<Stream> uv, flags, smooth;
  std::vector<Stream> groups;
  uint32_t vertices = 0, triangles = 0;
  void scan(Stream r, StudioMesh &m, uint64_t &remaining) {
    m.frame = identity();
    r.chunks([&](uint16_t tag, Stream f) {
      if (tag == 0x4110) {
        require(points.bytes.empty(), "duplicate 3DS vertices");
        vertices = f.get<uint16_t>();
        require(vertices, "empty 3DS point array");
        points.bytes = f.take(vertices * 12);
        f.end();
      } else if (tag == 0x4120) {
        require(faces.bytes.empty(), "duplicate 3DS faces");
        triangles = f.get<uint16_t>();
        require(triangles, "empty 3DS face array");
        faces.bytes = f.take(triangles * 8);
        f.chunks([&](uint16_t t, Stream x) {
          if (t == 0x4130) {
            Stream header = x;
            header.name();
            const uint64_t count = header.get<uint16_t>();
            require(count < remaining && count * 2 == header.bytes.size(),
                    "3DS material group limit or size");
            remaining -= count + 1;
            groups.push_back(x);
          }
          if (t == 0x4150) {
            require(!smooth && x.bytes.size() == 4 * triangles,
                    "invalid 3DS smoothing array");
            smooth = x;
          }
        });
      } else if (tag == 0x4111) {
        require(!flags, "duplicate 3DS point flags");
        flags = f;
      } else if (tag == 0x4140) {
        require(!uv, "duplicate 3DS texture vertices");
        uv = f;
      } else if (tag == 0x4160) {
        std::array<double, 12> v;
        for (auto &x : v)
          x = f.number();
        m.frame = affine(v);
        f.end();
      }
    });
    require(vertices && triangles, "empty 3DS mesh");
  }
};
struct Piece {
  Geometry g;
  GeometryReference ref;
};
using NameIndex = std::map<std::string, Id, std::less<>>;
std::vector<Piece> decode(MeshInput &in, StudioMesh &mesh,
                          const NameIndex &materials) {
  mesh.vertices.resize(in.vertices);
  for (auto &v : mesh.vertices)
    for (auto &x : v)
      x = in.points.number();
  auto points = studio_local_points(mesh);
  if (in.flags) {
    // Some writers emit exactly one word per vertex with no count.
    // Reject a truncated counted stream that still declares the full count.
    auto header = *in.flags;
    const auto first = header.get<uint16_t>();
    if (in.flags->bytes.size() == 2 * in.vertices && first != in.vertices)
      mesh.uncounted_vertex_flags = true;
    else {
      require(first == in.vertices, "3DS point flag count");
      *in.flags = header;
    }
    mesh.vertex_flags.resize(in.vertices);
    for (auto &f : mesh.vertex_flags)
      f = in.flags->get<uint16_t>();
    in.flags->end();
  }
  if (in.uv) {
    require(in.uv->get<uint16_t>() == in.vertices, "3DS texture vertex count");
    mesh.uv.resize(in.vertices);
    for (auto &v : mesh.uv)
      for (auto &x : v)
        x = in.uv->number();
    in.uv->end();
  }
  auto &faces = mesh.faces;
  faces.resize(in.triangles);
  mesh.face_flags.reserve(in.triangles);
  if (in.smooth)
    mesh.smoothing.reserve(in.triangles);
  for (auto &face : faces) {
    for (auto &i : face) {
      i = in.faces.get<uint16_t>();
      require(i < points.size(), "3DS vertex outside mesh");
    }
    mesh.face_flags.push_back(in.faces.get<uint16_t>());
    if (in.smooth)
      mesh.smoothing.push_back(in.smooth->get<uint32_t>());
  }
  std::vector<Id> owner(in.triangles, none);
  for (auto f : in.groups) {
    Id id = static_cast<Id>(mesh.parts.size());
    auto &part = mesh.parts.emplace_back();
    part.material_name = f.name();
    auto m = materials.find(part.material_name);
    require(m != materials.end(), "unknown 3DS material");
    part.material = m->second;
    for (unsigned n = f.get<uint16_t>(); n; --n) {
      auto face = f.get<uint16_t>();
      require(face < faces.size(), "3DS material face outside mesh");
      part.faces.push_back(face);
      auto &existing = owner[face];
      if (existing == none)
        existing = id;
      else
        require(mesh.parts[existing].material == part.material,
                "conflicting 3DS material groups");
    }
    f.end();
  }
  Id unassigned = static_cast<Id>(mesh.parts.size());
  if (std::find(owner.begin(), owner.end(), none) != owner.end())
    mesh.parts.emplace_back();
  std::vector<Piece> out(mesh.parts.size());
  // A per-part remap avoids copying every mesh vertex into each material.
  std::vector<std::array<Id, 2>> slots(in.vertices, {none, none});
  for (Id i = 0; i < in.triangles; ++i) {
    if (owner[i] == none) {
      owner[i] = unassigned;
      mesh.parts[unassigned].faces.push_back(static_cast<uint16_t>(i));
    }
  }
  for (Id id = 0; id < out.size(); ++id) {
    auto &piece = out[id];
    auto &g = piece.g;
    auto &box = piece.ref.bounds;
    g.type = 94;
    auto &part = mesh.parts[id];
    for (auto i : part.faces) {
      if (owner[i] != id)
        continue;
      owner[i] = none;
      part.strip_faces.push_back(i);
      g.strip_lengths.push_back(3);
      for (auto j : faces[i]) {
        auto &slot = slots[j];
        if (slot[0] != id) {
          slot = {id, static_cast<Id>(g.coordinate_indices.size())};
          for (int k = 0; k < 3; ++k) {
            auto x = points[j][k];
            g.coordinates.push_back(x);
            if (!slot[1])
              box[k] = box[k + 3] = x;
            else {
              box[k] = std::min(box[k], x);
              box[k + 3] = std::max(box[k + 3], x);
            }
          }
          part.palette_vertices.push_back(j);
          g.coordinate_indices.push_back(slot[1]);
          if (in.uv) {
            if (g.attributes.empty()) {
              auto &a = g.attributes.emplace_back();
              a.type = 61;
              a.raw = true;
            }
            auto &a = g.attributes.front();
            auto src = reinterpret_cast<const uint8_t *>(mesh.uv[j].data());
            a.packed_palette.insert(a.packed_palette.end(), src, src + 8);
            a.indices.push_back(static_cast<int32_t>(a.palette_count++));
          }
        }
        g.strip_indices.push_back(slot[1]);
      }
    }
  }
  return out;
}

template <class T>
void bind_named(const std::vector<T> &records, auto &tracks, auto bind) {
  std::map<std::string_view, Id> names;
  for (Id i = 0; i < records.size(); ++i) {
    auto [it, unique] = names.emplace(records[i].name, i);
    if (!unique)
      it->second = none;
  }
  for (auto &t : tracks) {
    auto it = names.find(t.name);
    if (it != names.end() && it->second != none)
      bind(t, it->second);
  }
}

// Keep one file-order index across all seven keyframe classes. A camera
// target or a light track may precede its object in the file.
void link_keyframes(StudioData &d, const NameIndex &meshes, Scene &scene) {
  bind_named(d.cameras, d.camera_tracks,
             [](auto &track, Id i) { track.camera = i; });
  bind_named(d.light_records, d.light_tracks, [&](auto &track, Id i) {
    using Kind = StudioLightTrack::Kind;
    if (track.kind != Kind::ambient &&
        (track.kind != Kind::point) == d.light_records[i].spot.has_value())
      track.light = i;
  });
  bool unresolved = false, unknown = !d.ambient_extra.empty();
  for (const auto &c : d.cameras)
    unknown |= !c.extra.empty();
  for (const auto &c : d.camera_tracks)
    unresolved |= c.camera == none;
  for (const auto &l : d.light_tracks)
    unresolved |= l.kind != StudioLightTrack::Kind::ambient && l.light == none;
  for (auto &l : d.light_records) {
    unknown |= !l.extra.empty();
    for (auto &e : l.exclusions) {
      if (auto m = meshes.find(e.name); m != meshes.end())
        e.mesh = m->second;
      else
        unresolved = true;
    }
  }
  for (auto &n : d.nodes) {
    if (n.name != "$$$DUMMY") {
      auto found = meshes.find(n.name);
      require(found != meshes.end(), "3DS node has no mesh");
      n.mesh = found->second;
    }
    for (auto &k : n.morph) {
      auto m = meshes.find(k.name);
      if (m != meshes.end() && n.mesh != none &&
          d.meshes[m->second].vertices.size() ==
              d.meshes[n.mesh].vertices.size())
        k.mesh = m->second;
      else
        unresolved = true;
    }
  }
  auto &nodes = d.keyframe_nodes;
  auto identity_of = [&](const StudioKeyframeNode &node) {
    auto pair = [](const auto &t) { return std::pair{t.id, t.parent}; };
    if (node.tag == 0xb002)
      return pair(d.nodes[node.record]);
    if (node.tag == 0xb003 || node.tag == 0xb004)
      return pair(d.camera_tracks[node.record]);
    return pair(d.light_tracks[node.record]);
  };
  std::map<Id, Id> ids;
  for (Id i = 0; i < nodes.size(); ++i) {
    const auto id = identity_of(nodes[i]).first;
    if (id != none && id != 0xffff)
      require(ids.emplace(id, i).second, "duplicate 3DS node ID");
  }
  d.implicit_node_ids = ids.empty() && !nodes.empty();
  for (auto &node : nodes) {
    unknown |= !node.extra.empty();
    const auto parent = identity_of(node).second;
    if (parent == none)
      continue;
    if (d.implicit_node_ids) {
      require(parent < nodes.size(), "3DS parent index outside keyframes");
      node.parent = parent;
    } else {
      auto it = ids.find(parent);
      require(it != ids.end(), "missing 3DS keyframe parent");
      node.parent = it->second;
    }
  }
  // Check cycles and the full depth even for branches without geometry.
  std::vector<unsigned> depth(nodes.size());
  std::vector<Id> chain;
  for (Id i = 0; i < nodes.size(); ++i) {
    auto j = i;
    while (j != none && !depth[j]) {
      require(chain.size() < 256, "3DS hierarchy depth limit");
      depth[j] = 257;
      chain.push_back(j);
      j = nodes[j].parent;
    }
    unsigned level = j == none ? 0 : depth[j];
    require(level <= 256 && level + chain.size() <= 256,
            "cyclic or deep 3DS keyframe hierarchy");
    while (!chain.empty()) {
      depth[chain.back()] = ++level;
      chain.pop_back();
    }
  }
  if (unresolved)
    scene.warnings.push_back("3DS unresolved camera, light, exclusion or morph references");
  if (unknown)
    scene.warnings.push_back("3DS unrecognized lighting, camera or keyframe fields retained");
}

void load(ProjectSource &source, const Options &options) {
  auto size = std::filesystem::file_size(source.path);
  require(size <= options.max_decoded_chunk && size <= SIZE_MAX &&
              size <= uint64_t(std::numeric_limits<std::streamsize>::max()),
          "3DS file size limit");
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  std::ifstream file(source.path, std::ios::binary);
  require(bool(file.read(reinterpret_cast<char *>(bytes.data()),
                         static_cast<std::streamsize>(size))),
          "3DS read failed");
  Stream root{bytes};
  require(root.get<uint16_t>() == 0x4d4d && root.get<uint32_t>() == size,
          "invalid 3DS root");
  auto studio = std::make_shared<StudioData>();
  auto scene = std::make_shared<Scene>();
  auto &m = scene->models.emplace_back();
  m.name = utf8(source.path.filename());
  // Source coordinates remain in file units. The NWF supplies the affine
  // and unit override per occurrence. No synthetic NWD version or checksum.
  m.linear_units = 0;
  m.meters_per_unit = 1;
  m.raw_coordinates = true;
  uint64_t remaining = std::min<uint64_t>(options.max_objects, none - 1);
  auto charge = [&](uint64_t n) {
    require(n <= remaining, "3DS object limit");
    remaining -= n;
  };
  NameIndex materials;
  NameIndex meshes;
  std::vector<MeshInput> inputs;
  root.chunks([&](uint16_t container, Stream body) {
    if (container == 2) {
      require(!studio->file_version, "duplicate 3DS version");
      studio->file_version = body.get<uint32_t>();
      body.end();
    }
    if (container != 0x3d3d && container != 0xb000)
      return;
    body.chunks([&](uint16_t tag, Stream r) {
      if (container == 0xb000) {
        if (tag == 0xb00a) {
          require(!studio->keyframe_header, "duplicate 3DS keyframe header");
          auto &h = studio->keyframe_header.emplace();
          h.revision = r.get<uint16_t>();
          h.file = r.name();
          h.frames = r.get<uint32_t>();
          r.end();
        }
        if (tag == 0xb008) {
          require(!studio->segment, "duplicate 3DS segment");
          studio->segment =
              std::array<int32_t, 2>{r.get<int32_t>(), r.get<int32_t>()};
          r.end();
        }
        if (tag == 0xb009) {
          require(!studio->has_current_frame, "duplicate 3DS current frame");
          studio->has_current_frame = true;
          studio->current_frame = r.get<uint32_t>();
          r.end();
        }
        if (tag >= 0xb001 && tag <= 0xb007) {
          charge(1);
          read_keyframe_node(r, *studio, tag, remaining);
        }
      } else if (tag == 0x2100) {
        auto &ambient = once(studio->ambient);
        r.chunks([&](uint16_t id, Stream v) {
          if (!read_color(ambient, id, v))
            retain(studio->ambient_extra, tag, id, v, remaining);
        });
      } else if (tag == 0x3d3e) {
        require(!studio->mesh_version, "duplicate 3DS mesh version");
        studio->mesh_version = r.get<uint32_t>();
        r.end();
      } else if (tag == 0x100) {
        studio->master_scale = r.number();
        require(studio->master_scale > 0, "invalid 3DS scale");
      } else if (tag == 0xafff) {
        charge(1);
        auto &v = studio->materials.emplace_back();
        read_material(r, v, m.materials.emplace_back(), remaining);
        v.appearance = static_cast<Id>(m.appearances.size());
        require(materials.emplace(v.name, v.appearance).second,
                "duplicate 3DS material");
        auto &a = m.appearances.emplace_back();
        a.material = v.appearance;
        a.flags = 1;
        for (auto &map : v.maps) {
          if (map.file.empty())
            continue;
          if (a.asset == none) {
            a.asset = static_cast<Id>(m.assets.size());
            a.flags |= 32;
            m.assets.emplace_back();
          }
          auto &files = m.assets[a.asset].files;
          map.asset_file = static_cast<Id>(files.size());
          files.emplace_back(map.file, map.file);
        }
      } else if (tag == 0x4000) {
        auto name = r.name();
        r.chunks([&](uint16_t t, Stream mesh) {
          if (t == 0x4700) {
            charge(1);
            auto &c = studio->cameras.emplace_back();
            c.name = name;
            for (auto &x : c.position)
              x = mesh.number();
            for (auto &x : c.target)
              x = mesh.number();
            c.bank = mesh.number();
            c.lens = mesh.number();
            mesh.chunks([&](uint16_t id, Stream v) {
              if (id == 0x4710)
                c.show_cone = true;
              else if (id == 0x4720)
                once(c.ranges) = {v.number(), v.number()};
              else {
                retain(c.extra, t, id, v, remaining);
                return;
              }
              v.end();
            });
          }
          if (t == 0x4600) {
            charge(1);
            auto &light = studio->light_records.emplace_back();
            light.name = name;
            read_light(mesh, light, remaining);
            ++studio->lights;
          }
          if (t != 0x4100)
            return;
          charge(1);
          require(meshes.emplace(name, static_cast<Id>(inputs.size())).second,
                  "duplicate 3DS mesh name");
          auto &meta = studio->meshes.emplace_back();
          meta.name = name;
          auto &input = inputs.emplace_back();
          input.scan(mesh, meta, remaining);
          charge(uint64_t(input.vertices) + input.triangles);
        });
      }
    });
  });
  require(!inputs.empty() || studio->lights || !studio->cameras.empty(),
          "missing 3DS scene objects");
  std::vector<std::vector<Piece>> decoded(inputs.size());
  parallel_for(inputs.size(), options.threads, [&](size_t i) {
    decoded[i] = decode(inputs[i], studio->meshes[i], materials);
  });
  for (size_t i = 0; i < inputs.size(); ++i) {
    auto &mesh = studio->meshes[i];
    for (size_t j = 0; j < mesh.parts.size(); ++j) {
      auto &piece = decoded[i][j];
      if (piece.g.strip_lengths.empty())
        continue;
      auto id = static_cast<Id>(m.geometries.size());
      mesh.parts[j].geometry = piece.ref.geometry = id;
      m.geometry_references.push_back(piece.ref);
      m.geometries.push_back(std::move(piece.g));
    }
  }
  link_keyframes(*studio, meshes, *scene);
  auto &frames = studio->keyframe_nodes;
  const bool static_meshes = studio->nodes.empty();
  if (std::any_of(studio->meshes.begin(), studio->meshes.end(),
                  [](const auto &mesh) { return mesh.uncounted_vertex_flags; }))
    scene->warnings.push_back("3DS vertex flags without count");
  std::map<Id, std::vector<Id>> children;
  // Only include non-mesh tracks in the model hierarchy when they
  // actually parent geometry. Other tracks must not shift NWF path slots.
  if (static_meshes) {
    charge(inputs.size());
    for (Id i = 0; i < inputs.size(); ++i) {
      auto &n = studio->nodes.emplace_back();
      n.name = studio->meshes[i].name;
      n.mesh = i;
      n.uses_mesh_frame = true;
      children[none].push_back(i);
    }
  } else {
    std::vector<bool> needed(frames.size());
    for (Id i = 0; i < frames.size(); ++i)
      if (frames[i].tag == 0xb002)
        for (auto j = i; j != none && !needed[j]; j = frames[j].parent)
          needed[j] = true;
    for (Id i = 0; i < frames.size(); ++i)
      if (needed[i])
        children[frames[i].parent].push_back(i);
  }
  m.hierarchy_graph = 0;
  auto &graph = m.graphs.emplace_back();
  std::map<std::string, Id, std::less<>> strings;
  auto intern = [&](const std::string &v) {
    auto [it, fresh] =
        strings.emplace(v, static_cast<Id>(graph.strings.size()));
    if (fresh)
      graph.strings.push_back(v);
    return it->second;
  };
  auto make_class = [&](const std::string &s) {
    auto id = static_cast<Id>(graph.objects.size());
    graph.objects.emplace_back().strings.push_back(intern(s));
    return id;
  };
  charge(3);
  auto object = make_class("Object"), set = make_class("Mesh Set"),
       shape = make_class("Mesh");
  auto add = [&](Id parent, Id type, Id cls, const std::string &s) {
    charge(1);
    auto id = static_cast<Id>(graph.objects.size());
    auto &o = graph.objects.emplace_back();
    o.type = type;
    o.name = intern(s);
    o.class_name = cls;
    if (parent != none)
      graph.objects[m.paths[parent].object].children.push_back(id);
    else
      graph.roots.push_back(id);
    m.paths.push_back({parent, id});
    return static_cast<Id>(m.paths.size() - 1);
  };
  add(none, 32, none, m.name);
  auto world = identity();
  world[0] = world[5] = world[10] = studio->master_scale;
  size_t visited = 0;
  std::function<void(Id, Id, const Matrix &, unsigned, bool)> emit =
      [&](Id parent, Id path, const Matrix &base, unsigned depth,
          bool use_frame) {
        auto it = children.find(parent);
        if (it == children.end())
          return;
        require(depth < 256, "3DS hierarchy depth limit");
        for (auto key : it->second) {
          if (!static_meshes && frames[key].tag != 0xb002) {
            auto &f = frames[key];
            auto &name = (f.tag == 0xb003 || f.tag == 0xb004)
                             ? studio->camera_tracks[f.record].name
                             : studio->light_tracks[f.record].name;
            f.path = add(path, 53, object, name);
            emit(key, f.path, world, depth + 1, true);
            continue;
          }
          ++visited;
          auto index = static_meshes ? key : frames[key].record;
          auto &n = studio->nodes[index];
          // Mesh vertices are in the editor frame before decode() removes
          // the stored basis. Restore it once for unkeyed meshes and for
          // camera/light ancestors without a mesh placement track.
          n.uses_mesh_frame = use_frame && n.mesh != none;
          auto local = use_frame ? world : multiply(base, placement(n));
          for (auto x : local)
            require(std::isfinite(x), "3DS transform overflow");
          n.path = add(path, 53, object, static_meshes ? n.name : n.instance);
          if (!static_meshes)
            frames[key].path = n.path;
          if (n.mesh != none) {
            auto &mesh = studio->meshes[n.mesh];
            auto pivot = identity();
            for (int k = 0; k < 3; ++k)
              pivot[12 + k] = -n.pivot[k];
            auto matrix = use_frame ? multiply(world, mesh.frame)
                                    : multiply(local, pivot);
            // The legacy 3DS loader compensates mirrored placements on the
            // local X basis after the pivot translation, leaving children in
            // the original inherited frame.
            const auto &a = matrix;
            double det = a[0] * (a[5] * a[10] - a[9] * a[6]) -
                         a[4] * (a[1] * a[10] - a[9] * a[2]) +
                         a[8] * (a[1] * a[6] - a[5] * a[2]);
            require(std::isfinite(det), "3DS placement determinant");
            if (!use_frame && det < 0)
              for (int i = 0; i < 3; ++i)
                matrix[i] = -matrix[i];
            for (auto x : matrix)
              require(std::isfinite(x), "3DS mesh transform overflow");
            auto tid = static_cast<Id>(m.transforms.size());
            auto &transform = m.transforms.emplace_back();
            transform.type = 17;
            std::copy_n(matrix.begin(), 12, transform.values.begin());
            transform.values[12] = 1;
            std::copy_n(matrix.begin() + 12, 3, transform.values.begin() + 13);
            const bool split = mesh.parts.size() > 1;
            auto owner = split ? add(n.path, 53, set, mesh.name) : n.path;
            for (Id part_index = 0; part_index < mesh.parts.size();
                 ++part_index) {
              const auto &part = mesh.parts[part_index];
              Id target =
                  add(owner, 22, shape, split ? part.material_name : mesh.name);
              auto &slot = studio->shapes.emplace_back();
              slot.path = target;
              slot.node = index;
              slot.part = part_index;
              if (part.geometry == none)
                continue;
              slot.instance = static_cast<Id>(m.instances.size());
              auto &f = m.instances.emplace_back();
              f.path = target;
              f.transform = tid;
              f.geometry_reference = part.geometry;
              f.appearance = part.material;
              // Generated fragments carry the standard material transparency
              // bit just like a replaced appearance in a saved scene.
              if (part.material != none &&
                  m.materials.at(m.appearances.at(part.material).material)
                          .transparency() > 0)
                f.flags |= 1u;
              f.primitive_count = static_cast<Id>(
                  m.geometries[part.geometry].strip_lengths.size());
              f.bits = 4;
            }
          }
          emit(key, n.path, local, depth + 1, use_frame);
        }
      };
  emit(none, 0, world, 0, static_meshes);
  require(visited == studio->nodes.size() &&
              (inputs.empty() || !m.instances.empty()),
          "disconnected or empty 3DS hierarchy");
  if (std::any_of(studio->nodes.begin(), studio->nodes.end(),
                  [](const auto &n) { return !n.hide.empty() || !n.morph.empty(); }))
    scene->warnings.push_back("3DS hide and morph keys retained without evaluation");
  if (studio->multiple_keys)
    scene->warnings.push_back(
        "3DS initial keys projected; animation tracks retained");
  if (!static_meshes &&
      std::any_of(studio->nodes.begin(), studio->nodes.end(),
                  [](const auto &node) { return node.uses_mesh_frame; }))
    scene->warnings.push_back(
        "3DS camera or light descendants use stored mesh frames");
  source.studio = std::move(studio);
  source.scene = std::move(scene);
}
} // namespace studio
