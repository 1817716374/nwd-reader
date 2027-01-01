// Rebuild ordinary geometry archives from decoded pages. The NW3 checksum
// starts with a different header for each reference, but all bodies start
// at an 8-byte boundary. Build each shared body once, then combine in O(1).
namespace nwd {
namespace {
using detail::GeometryChecksum;
using detail::require;
struct PageKeys {
  std::optional<uint32_t> direct;
  std::optional<detail::ArchiveChecksum> legacy_body;
};
template <class T> class KeyBuffer {
  GeometryChecksum &sink;
  std::array<T, 384> buffer;
  size_t used = 0;

public:
  explicit KeyBuffer(GeometryChecksum &s) : sink(s) {}
  void flush() {
    sink.append(buffer.data(), used * sizeof(T));
    used = 0;
  }
  void put(T value) {
    buffer[used++] = value;
    if (used == buffer.size())
      flush();
  }
};

void write_positions(GeometryChecksum &sink, const Geometry &g) {
  sink.word(101);
  sink.word(60);
  sink.word(static_cast<Id>(g.coordinate_indices.size()));
  require(g.coordinates.size() % 3 == 0, "invalid position palette");
  KeyBuffer<float> buf(sink);
  for (auto id : g.coordinate_indices) {
    require(id < g.coordinates.size() / 3, "position slot outside palette");
    for (size_t j = 0; j < 3; ++j)
      buf.put(g.coordinates[3ull * id + j]);
  }
  buf.flush();
}

void write_channel(GeometryChecksum &sink, const AttributeArray *a, Id &next,
                   bool legacy) {
  if (!a) {
    sink.word(0);
    return;
  }
  Id type = legacy && a->type == 100 ? 59 : a->type;
  sink.word(next++);
  sink.word(type);
  if (auto color = a->color_binding())
    sink.word(color->mode);
  sink.word(static_cast<Id>(a->indices.size()));
  auto write = [&]<class T>(unsigned count) {
    KeyBuffer<T> buf(sink);
    for (size_t i = 0; i < a->indices.size(); ++i) {
      auto v = attribute_value(*a, i);
      for (unsigned j = 0; j < count; ++j) {
        if constexpr (std::is_same_v<T, float>)
          buf.put(v[j]);
        else {
          constexpr float scale = sizeof(T) == 2 ? 32767.f : 255.f;
          // Undo normalization of integer codes, including INT16_MIN.
          buf.put(static_cast<T>(std::round(v[j] * scale)));
        }
      }
    }
    buf.flush();
  };
  if (type == 100)
    write.template operator()<int16_t>(3);
  else if (type == 58)
    write.template operator()<uint8_t>(4);
  else
    write.template operator()<float>(type == 61 ? 2 : type == 57 ? 4 : 3);
}
bool word_array(GeometryChecksum &sink, std::span<const Id> values, bool wide) {
  sink.word(static_cast<Id>(values.size()));
  if (wide) {
    sink.append(values.data(), values.size_bytes());
    return true;
  }
  KeyBuffer<uint16_t> buf(sink);
  for (auto v : values) {
    if (v > UINT16_MAX)
      return false;
    buf.put(static_cast<uint16_t>(v));
  }
  buf.flush();
  return true;
}
PageKeys page_keys(const Model &model, const Geometry &g, const Options &opts,
                   std::span<const SchemaDefinition> schemas,
                   bool include_legacy = true) {
  PageKeys out;
  GeometryChecksum sink;
  sink.word(100);
  sink.word(g.type);
  if (g.type == 181 && g.external && !schemas.empty()) {
    auto &e = *g.external;
    auto wire = resolve_vxl(e, schemas, {});
    if (wire.status == VxlStatus::scan_unavailable && wire.saved_voxel >= 0) {
      if (auto p = detail::vxl_prefix(e.source_path))
        out.direct = detail::vxl_checksum(
            *p, e.schema, static_cast<Id>(wire.saved_scan), wire.saved_guid,
            static_cast<Id>(wire.saved_voxel), e.flags, e.bounds, e.flags2,
            e.geometry_kind);
    }
    return out;
  }
  if (g.type == 103) {
    auto view = text_geometry(model, g);
    if (view && sink.text(*view, 101))
      out.direct = sink.finish({});
    return out;
  }
  if (g.type == 104 || g.type == 105) {
    sink.word(g.flags);
    sink.append(g.parameters.data(), (g.type == 104 ? 10 : 13) * sizeof(float));
    out.direct = sink.finish({});
    return out;
  }
  if (g.type < 94 || g.type > 96)
    return out;
  auto n = g.coordinate_indices.size();
  for (auto count : {n, g.strip_indices.size(), g.strip_lengths.size()})
    require(count < none && count <= opts.max_objects,
            "geometry checksum array limit");
  if (!n || g.attributes.size() > 3)
    return out;
  std::array<const AttributeArray *, 3> attrs{};
  for (auto &a : g.attributes) {
    size_t slot = a.type == 61 ? 0 : a.type == 59 || a.type == 100 ? 1 : 2;
    if ((slot == 2 && (a.type < 56 || a.type > 58)) || attrs[slot] ||
        a.indices.size() != n)
      return out;
    attrs[slot] = &a;
  }
  auto &encoding = g.strip_encoding;
  bool explicit_indices = g.type == 94 && encoding.saved_index_count != 0;
  if (g.type != 96) {
    if (encoding.lengths == StripEncoding::Lengths::absent)
      return out;
    uint64_t used = 0;
    for (auto length : g.strip_lengths)
      used += length;
    require(used == (explicit_indices ? g.strip_indices.size() : n),
            "geometry checksum strip size");
    if (explicit_indices) {
      auto saved = int64_t(encoding.saved_index_count);
      require(uint64_t(saved < 0 ? -saved : saved) == used,
              "geometry checksum index count");
      for (auto v : g.strip_indices)
        require(v < n, "geometry checksum strip index");
    }
  }
  GeometryChecksum body;
  write_positions(body, g);
  Id next = 102;
  write_channel(body, attrs[0], next, false);
  auto legacy = body;
  auto old_next = next;
  write_channel(body, attrs[1], next, false);
  write_channel(body, attrs[2], next, false);
  auto finish = [&](GeometryChecksum &s, bool old) {
    if (g.type == 96)
      s.word(g.flags);
    else {
      if (!word_array(s, g.strip_lengths, old))
        return false;
      if (!old && g.type == 94) {
        if (explicit_indices) {
          if (!word_array(s, g.strip_indices, false))
            return false;
        } else
          s.word(0);
      }
    }
    s.align(8);
    return s.bytes <= size_t(std::numeric_limits<z_off_t>::max());
  };
  if (finish(body, false))
    out.direct = static_cast<uint32_t>(
        adler32_combine(sink.sum, body.sum, static_cast<z_off_t>(body.bytes)));
  // Pre-index NW3 profile. Never expand an explicit index array into new
  // vertices or assume a conversion for the historical color classes.
  if (include_legacy && !explicit_indices && !attrs[2]) {
    write_channel(legacy, attrs[1], old_next, true);
    legacy.word(0);
    if (finish(legacy, true))
      out.legacy_body = legacy;
  }
  return out;
}
std::vector<GeometryChecksumComparison>
compare_pages(const Model &model, const Options &opts,
              std::span<const SchemaDefinition> schemas) {
  auto n = model.geometries.size(), r = model.geometry_references.size();
  require(n < none && r < none && n <= opts.max_objects &&
              r <= opts.max_objects &&
              uint64_t(n) * sizeof(PageKeys) +
                      uint64_t(r) * sizeof(GeometryChecksumComparison) <=
                  opts.max_decoded_chunk,
          "geometry checksum table limit");
  std::vector<GeometryChecksumComparison> result(r);
  // Inline projections can omit unused source vertices and strip entries.
  // Do not substitute their projected prefixes for the original archive.
  std::vector<PageKeys> keys;
  if (!model.inline_projection && r) {
    keys.resize(n);
    detail::parallel_for(n, opts.threads, [&](size_t i) {
      keys[i] = page_keys(model, model.geometries[i], opts, schemas);
    });
  }
  for (size_t i = 0; i < r; ++i) {
    auto &row = result[i];
    auto &ref = model.geometry_references[i];
    row.geometry = ref.geometry;
    if (model.fragment_version >= 5)
      row.saved = ref.checksum;
    if (ref.geometry >= keys.size())
      continue;
    auto &page = keys[ref.geometry];
    row.direct = page.direct;
    if (!page.legacy_body)
      continue;
    auto type = model.geometries[ref.geometry].type;
    GeometryChecksum header;
    header.word(100);
    header.word(type == 94 ? 62 : type == 95 ? 81 : 80);
    // Combined reference candidate with an empty box, zero tolerance and
    // checksum fields, and the saved double origin.
    constexpr std::array<float, 6> empty{1, 1, 1, 0, 0, 0};
    header.append(empty.data(), 6 * sizeof(float));
    header.append(ref.origin.data(), 3 * sizeof(double));
    header.word(0);
    header.word(0);
    auto &suffix = *page.legacy_body;
    row.nw3 = static_cast<uint32_t>(adler32_combine(
        header.sum, suffix.sum, static_cast<z_off_t>(suffix.bytes)));
  }
  return result;
}
} // namespace
std::vector<GeometryChecksumComparison> geometry_checksums(const Model &m,
                                                           const Options &o) {
  return compare_pages(m, o, {});
}
std::vector<GeometryChecksumComparison>
geometry_checksums(const Scene &s, Id id, const Options &o) {
  return compare_pages(s.models.at(id), o, s.schemas);
}
namespace {
struct Channels {
  const AttributeArray *normal = nullptr, *uv = nullptr, *color = nullptr;
};
Channels normal_page(const Geometry &g, bool source) {
  Channels out;
  if (g.type != 94 || (source && g.coordinate_quantization) ||
      g.attributes.empty() || g.attributes.size() > 3 ||
      g.coordinate_indices.empty() || g.strip_lengths.empty() ||
      g.strip_encoding.lengths == StripEncoding::Lengths::absent)
    return {};
  for (auto &a : g.attributes) {
    if (a.indices.size() != g.coordinate_indices.size() || !a.finite)
      return {};
    if (a.type == 100 && !out.normal &&
        (source ? a.bits == 16 : !a.raw && a.bits > 0 && a.bits < 16))
      out.normal = &a;
    else if (a.type == 58 && !out.color && a.bits > 0 && a.bits <= 8 &&
             (!source || a.bits == 8))
      out.color = &a;
    else if (a.type == 61 && !out.uv && (!source || a.raw))
      out.uv = &a;
    else
      return {};
  }
  return out;
}
bool finite_frame(const GeometryReference &ref) {
  for (auto x : ref.origin)
    if (!std::isfinite(x))
      return false;
  for (auto x : ref.bounds)
    if (!std::isfinite(x))
      return false;
  return std::isfinite(ref.tolerance);
}
bool same_strips(const Geometry &a, const Geometry &b, uint64_t &limit) {
  if (a.strip_encoding.lengths == StripEncoding::Lengths::absent ||
      b.strip_encoding.lengths == StripEncoding::Lengths::absent)
    return false;
  auto n = a.coordinate_indices.size();
  if (n != b.coordinate_indices.size() ||
      a.strip_lengths.size() != b.strip_lengths.size())
    return false;
  auto charge = [&](size_t count) {
    require(count <= limit, "normal source comparison limit");
    limit -= count;
  };
  charge(a.strip_lengths.size());
  if (a.strip_lengths != b.strip_lengths)
    return false;
  // Empty derived arrays and materialized 0..n-1 arrays are equivalent.
  bool x = a.strip_encoding.implicit(), y = b.strip_encoding.implicit();
  if (!x || !y) {
    auto count = x ? n : a.strip_indices.size();
    if (count != (y ? n : b.strip_indices.size()))
      return false;
    charge(count);
    for (size_t i = 0; i < count; ++i) {
      auto idx = x ? i : a.strip_indices[i];
      if (idx >= n || idx != (y ? i : b.strip_indices[i]))
        return false;
    }
  }
  return true;
}
bool normal_pair(const Geometry &a, const Geometry &b, Channels left_channels,
                 const std::optional<GeometryCompression> &compression,
                 const Options &opts, unsigned pass_limit, unsigned &passes,
                 uint64_t &limit) {
  auto right_channels = normal_page(b, true);
  if (!right_channels.normal ||
      bool(left_channels.color) != bool(right_channels.color) ||
      bool(left_channels.uv) != bool(right_channels.uv))
    return false;
  if (!same_strips(a, b, limit))
    return false;
  auto n = a.coordinate_indices.size();
  auto charge = [&](size_t count) {
    require(count <= limit, "normal source comparison limit");
    limit -= count;
  };
  if (auto &packed = a.coordinate_quantization) {
    if (!compression || !packed->finite ||
        packed->saved_precision != compression->coordinate_precision)
      return false;
    charge(n);
    require(n <= opts.max_objects && n <= opts.max_decoded_chunk / 140,
            "normal source XYZ replay limit");
    std::vector<std::array<float, 3>> slots(n);
    for (size_t i = 0; i < n; ++i) {
      size_t v = b.coordinate_indices[i];
      require(v < b.coordinates.size() / 3, "normal source XYZ index");
      for (unsigned j = 0; j < 3; ++j)
        slots[i][j] = b.coordinates[3 * v + j];
    }
    charge(n);
    auto replay = replay_coordinate_encoding(slots, *compression, opts);
    auto &q = replay.quantization;
    if (!q || q->bounds != packed->bounds ||
        q->component_bits != packed->component_bits ||
        q->palette_count != packed->palette_count ||
        q->packed_palette != packed->packed_palette ||
        replay.indices != a.coordinate_indices ||
        replay.values != a.coordinates)
      return false;
  }
  auto &low = *left_channels.normal;
  auto &high = *right_channels.normal;
  charge(n);
  for (size_t i = 0; i < n; ++i) {
    if (!a.coordinate_quantization) {
      size_t u = a.coordinate_indices[i], v = b.coordinate_indices[i];
      require(u < a.coordinates.size() / 3 && v < b.coordinates.size() / 3,
              "normal source coordinate index");
      for (unsigned j = 0; j < 3; ++j) {
        float left = a.coordinates[3 * u + j], right = b.coordinates[3 * v + j];
        if (!std::isfinite(left) || left != right)
          return false;
      }
    }
    auto first = attribute_value(low, i), second = attribute_value(high, i);
    std::array<int, 3> code;
    for (unsigned j = 0; j < 3; ++j)
      code[j] =
          static_cast<int>(std::round(second[j] * 32767.f)) >> (16 - low.bits);
    int axis = detail::normal_axis(code, low.bits);
    if (axis || low.indices[i] < 0) {
      if (low.indices[i] != axis)
        return false;
    } else {
      for (unsigned j = 0; j < 3; ++j)
        if ((static_cast<int>(std::round(first[j] * 32767.f)) >>
             (16 - low.bits)) != code[j])
          return false;
    }
  }
  if (left_channels.color) {
    auto &l = *left_channels.color, &h = *right_channels.color;
    if (l.color_binding()->mode != h.color_binding()->mode)
      return false;
    charge(n);
    for (size_t i = 0; i < n; ++i) {
      auto v = attribute_value(l, i), w = attribute_value(h, i);
      for (unsigned j = 0; j < 4; ++j)
        if ((int(std::round(v[j] * 255.f)) >> (8 - l.bits)) !=
            (int(std::round(w[j] * 255.f)) >> (8 - l.bits)))
          return false;
    }
  }
  if (!left_channels.uv)
    return true;
  auto &l = *left_channels.uv, &h = *right_channels.uv;
  charge(n);
  if (l.raw) {
    for (size_t i = 0; i < n; ++i)
      if (attribute_value(l, i) != attribute_value(h, i))
        return false;
    return true;
  }
  if (!compression || !pass_limit)
    return false;
  require(n <= opts.max_objects && n <= opts.max_decoded_chunk / 104,
          "normal source UV replay limit");
  std::vector<std::array<float, 2>> slots(n);
  for (size_t i = 0; i < n; ++i) {
    auto v = attribute_value(h, i);
    slots[i] = {v[0], v[1]};
  }
  for (unsigned pass = 0; pass < pass_limit; ++pass) {
    charge(n);
    auto enc = replay_uv_encoding(slots, *compression, opts);
    if (enc.raw)
      return false;
    if (enc.palette_count == l.palette_count &&
        enc.quantization_bounds == l.quantization_bounds &&
        enc.component_bits == l.component_bits && enc.indices == l.indices &&
        enc.packed_palette == l.packed_palette) {
      passes = pass + 1;
      return true;
    }
    if (pass + 1 == pass_limit)
      break;
    charge(n);
    bool changed = false;
    for (size_t i = 0; i < n; ++i) {
      auto v = attribute_value(enc, i);
      changed |= v[0] != slots[i][0] || v[1] != slots[i][1];
      slots[i] = {v[0], v[1]};
    }
    if (!changed)
      break;
  }
  return false;
}
} // namespace
NormalSourceIndex::NormalSourceIndex(const Model &source, const Options &opts,
                                     NormalSourcePolicy policy)
    : source_(&source), opts_(opts) {
  if (source.inline_projection || source.fragment_version < 5)
    return;
  const auto n = source.geometries.size(),
             r = source.geometry_references.size();
  if (!n || !r)
    return;
  using Key = std::optional<uint32_t>;
  require(n < none && r < none && n <= opts.max_objects &&
              r <= opts.max_objects &&
              uint64_t(n) * sizeof(Key) <= opts.max_decoded_chunk,
          "normal source page limit");
  std::vector<Key> keys(n);
  detail::parallel_for(n, opts.threads, [&](size_t i) {
    auto &g = source.geometries[i];
    if (normal_page(g, true).normal)
      keys[i] = page_keys(source, g, opts, {}, false).direct;
  });
  auto eligible = [&](const GeometryReference &ref) {
    return ref.checksum && ref.geometry < n && keys[ref.geometry] &&
           (policy == NormalSourcePolicy::include_retained ||
            keys[ref.geometry] == ref.checksum) &&
           finite_frame(ref);
  };
  const auto &refs = source.geometry_references;
  auto count = std::count_if(refs.begin(), refs.end(), eligible);
  require(uint64_t(n) * sizeof(Key) + uint64_t(count) * sizeof(Entry) <=
              opts.max_decoded_chunk,
          "normal source index limit");
  by_key_.reserve(static_cast<size_t>(count));
  for (Id i = 0; i < r; ++i)
    if (eligible(refs[i]))
      by_key_.push_back(
          {refs[i].checksum, i, keys[refs[i].geometry] == refs[i].checksum});
  std::sort(by_key_.begin(), by_key_.end(), [](const Entry &a, const Entry &b) {
    return a.key == b.key ? a.reference < b.reference : a.key < b.key;
  });
}
NormalSourceMatch NormalSourceIndex::find(const Model &compressed, Id reference,
                                          uint64_t max_work,
                                          uint64_t max_matches,
                                          unsigned max_uv_passes) const {
  using Status = NormalSourceMatch::Status;
  NormalSourceMatch result;
  auto &r = compressed.geometry_references.at(reference);
  if (compressed.inline_projection || compressed.fragment_version < 5 ||
      r.geometry >= compressed.geometries.size())
    return result;
  auto &geometry = compressed.geometries[r.geometry];
  if (geometry.coordinate_quantization && !compressed.geometry_compression)
    return result;
  auto channels = normal_page(geometry, false);
  if (!channels.normal ||
      (channels.uv && !channels.uv->raw &&
       (!compressed.geometry_compression || !max_uv_passes)))
    return result;
  result.status = Status::no_key;
  if (!r.checksum)
    return result;
  auto first =
      std::lower_bound(by_key_.begin(), by_key_.end(), r.checksum,
                       [](const Entry &e, uint32_t k) { return e.key < k; });
  for (auto it = first; it != by_key_.end() && it->key == r.checksum; ++it) {
    require(max_work > 0, "normal source comparison limit");
    --max_work;
    auto &candidate = source_->geometry_references[it->reference];
    unsigned passes = 0;
    result.status = Status::mismatch;
    if (r.origin != candidate.origin || r.bounds != candidate.bounds ||
        r.tolerance != candidate.tolerance ||
        !normal_pair(compressed.geometries[r.geometry],
                     source_->geometries[candidate.geometry], channels,
                     compressed.geometry_compression, opts_, max_uv_passes,
                     passes, max_work))
      continue;
    require(result.references.size() < max_matches,
            "normal source match limit");
    result.references.push_back(it->reference);
    result.evidence.push_back({it->direct, passes});
  }
  if (!result.references.empty())
    result.status =
        result.references.size() == 1 ? Status::unique : Status::ambiguous;
  return result;
}
} // namespace nwd
