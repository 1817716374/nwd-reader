#include "internal.hpp"
#include "geometry_resources.hpp"
#include <zlib.h>
#include <type_traits>
namespace nwd::detail {
template <class T = int32_t>
static std::vector<T> indices(Cursor &r, uint32_t n,
                              uint32_t limit = UINT32_MAX) {
  require(n <= 100000000, "index count limit");
  // Each command produces at most 64 entries. Reject impossible counts before
  // allocating. Literals and back-references never advance the sequence.
  require((n + 63) / 64 <= r.data.size() - r.pos, "truncated index commands");
  std::vector<T> out;
  out.reserve(n);
  uint32_t next = 0;
  auto append = [&](T x, size_t count) {
    if (count > n - out.size())
      r.fail("index run exceeds declared count");
    out.insert(out.end(), count, x);
  };
  while (out.size() < n) {
    unsigned t = r.byte();
    if (t < 64) {
      require(t + 1 <= n - out.size(), "sequential run overrun");
      if constexpr (std::is_unsigned_v<T>)
        require(next + t < limit, "geometry index outside palette");
      for (unsigned j = 0; j <= t; ++j)
        out.push_back(static_cast<T>(next++));
    } else if (t < 128) {
      unsigned d = t - 64;
      require(d && d <= out.size(), "invalid short index back-reference");
      out.push_back(out[out.size() - d]);
    } else if (t < 192) {
      require(!out.empty(), "repeat without previous index");
      append(out.back(), t - 127);
    } else if (t >= 0xd0 && t < 0xe0) {
      if constexpr (std::is_unsigned_v<T>)
        r.fail("geometry index outside palette");
      else
        out.push_back(-static_cast<int32_t>(t - 0xd0 + 1));
    } else if (t >= 0xe0 && t < 0xf0) {
      unsigned d = (t - 0xe0) * 256 + r.byte();
      require(d && d <= out.size(), "invalid long index back-reference");
      out.push_back(out[out.size() - d]);
    } else if (t == 0xf0 || t == 0xf1) {
      uint32_t v = 0;
      const int bytes = t == 0xf0 ? 2 : 4;
      for (int j = 0; j < bytes; ++j)
        v = (v << 8) | r.byte();
      require(v <= INT32_MAX, "literal index overflow");
      if constexpr (std::is_unsigned_v<T>)
        require(v < limit, "geometry index outside palette");
      out.push_back(static_cast<T>(v));
    } else
      r.fail("invalid index opcode " + std::to_string(t));
  }
  r.align(4);
  return out;
}
void decode_coordinate_palette(CoordinateQuantization &q,
                               std::vector<float> &values) {
  const auto palette_count = q.palette_count;
  std::array<float, 3> step{};
  for (unsigned axis = 0; axis < 3; ++axis) {
    const float extent = q.bounds[axis + 3] - q.bounds[axis];
    const unsigned width = q.component_bits[axis];
    if (width == 1) {
      step[axis] = extent;
    } else if (width > 1) {
      const float ratio = std::fabs(extent) / q.saved_precision;
      // CVTTSS2SI to int64 followed by retaining the low uint32. Invalid
      // conversion produces INT64_MIN, whose low word is zero. Avoid C++ UB.
      uint32_t intervals = 0;
      if (std::isfinite(ratio) && double(ratio) >= -0x1p63 &&
          double(ratio) < 0x1p63)
        intervals = static_cast<uint32_t>(static_cast<int64_t>(ratio));
      step[axis] = extent / static_cast<float>(intervals);
    }
  }
  values.resize(uint64_t(palette_count) * 3);
  uint64_t bit = 0;
  for (uint32_t entry = 0; entry < palette_count; ++entry)
    for (unsigned axis = 0; axis < 3; ++axis) {
      const unsigned width = q.component_bits[axis];
      const uint32_t value = packed_bits(q.packed_palette, bit, width);
      bit += width;
      // Native decoding performs separate binary32 multiply and addition.
      // Retain this rounding even in consumer builds which enable FMA.
      volatile float product = static_cast<float>(value) * step[axis];
      const float decoded = product + q.bounds[axis];
      values[uint64_t(entry) * 3 + axis] = decoded;
      q.finite = q.finite && std::isfinite(decoded);
    }
}
CoordinatePayload read_coordinate_payload(Cursor &r, bool raw,
                                          uint64_t max_entries) {
  const int64_t stored_count = r.read<int32_t>();
  require(!raw || stored_count >= 0, "negative raw coordinate count");
  const uint64_t count = stored_count < 0 ? -stored_count : stored_count;
  require(count <= max_entries && count <= 100000000, "coordinate count limit");
  CoordinatePayload out;
  uint32_t palette_count;
  if (stored_count < 0) {
    auto q = std::make_shared<CoordinateQuantization>();
    q->saved_precision = r.read<float>();
    q->finite = std::isfinite(q->saved_precision);
    for (auto &value : q->bounds) {
      value = r.read<float>();
      q->finite = q->finite && std::isfinite(value);
    }
    for (auto &bits : q->component_bits)
      bits = r.byte();
    unsigned stride = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
      require(q->component_bits[axis] <= 32, "coordinate component bit width");
      stride += q->component_bits[axis];
    }
    palette_count = q->palette_count = r.u32();
    require(palette_count <= max_entries && palette_count <= 100000000,
            "coordinate palette resource limit");
    const uint64_t words = (uint64_t(palette_count) * stride + 31) / 32;
    auto packed = r.raw(words * 4);
    q->packed_palette.assign(packed.begin(), packed.end());
    decode_coordinate_palette(*q,out.values);
    out.quantization = std::move(q);
  } else {
    const uint64_t floats = raw ? count * 3 : r.u32();
    require(floats % 3 == 0 && floats <= (r.data.size() - r.pos) / 4,
            "invalid coordinate palette");
    palette_count = static_cast<uint32_t>(floats / 3);
    require(palette_count <= max_entries, "coordinate palette resource limit");
    out.values.resize(floats);
    for (auto &value : out.values)
      value = r.f32();
  }
  if (palette_count >= count) {
    out.indices.resize(count);
    for (uint32_t i = 0; i < count; ++i)
      out.indices[i] = i;
  } else {
    out.indices =
        indices<uint32_t>(r, static_cast<uint32_t>(count), palette_count);
  }
  return out;
}
static std::vector<uint32_t> packed(Cursor &r, uint64_t limit,
                                    StripEncoding &encoding, uint32_t groups) {
  uint32_t bits = r.byte(), count = r.u32();
  require(bits <= 32, "invalid packed bit width");
  require(count <= limit, "packed array resource limit");
  encoding.packed_length_bits = static_cast<uint8_t>(bits);
  encoding.packed_length_count = count;
  size_t nw = (static_cast<uint64_t>(bits) * count + 31) / 32;
  auto raw = r.raw(nw * 4);
  // Consume the full wire array, materialize only the active prefix.
  require(count >= groups, "strip length palette too small");
  std::vector<uint32_t> out(groups);
  if (bits)
    for (uint64_t i = 0; i < groups; ++i)
      out[i] = packed_bits(raw, i * bits, bits);
  return out;
}
GeometryStripPayload read_geometry_strips(Cursor &r, uint32_t type,
                                          const GeometryStreamContext &context,
                                          uint32_t vertex_count,
                                          uint64_t max_entries,
                                          bool retain_unused_entries) {
  require(type == 94 || type == 95, "invalid strip geometry type");
  const bool narrow = context.version >= 75;
  auto count = [&](bool compressed, int32_t &saved) {
    const int64_t value = r.read<int32_t>();
    saved = static_cast<int32_t>(value);
    require(compressed || value >= 0, "negative raw strip count");
    const auto n = uint64_t(value < 0 ? -value : value);
    require(n <= max_entries && n <= 100000000, "strip array resource limit");
    return uint32_t(n);
  };
  auto raw = [&](uint32_t n) {
    auto bytes = r.raw(uint64_t(n) * (narrow ? 2 : 4));
    std::vector<uint32_t> result(n);
    for (uint32_t i = 0; i < n; ++i) {
      if (narrow) {
        uint16_t x;
        std::memcpy(&x, bytes.data() + i * 2, 2);
        result[i] = x;
      } else {
        int32_t x;
        std::memcpy(&x, bytes.data() + i * 4, 4);
        require(x >= 0, "negative strip value");
        result[i] = uint32_t(x);
      }
    }
    return result;
  };
  GeometryStripPayload out;
  const bool compressed_lengths = (context.compression.flags & 0x10) != 0;
  auto &encoding = out.encoding;
  using L = StripEncoding::Lengths;
  using I = StripEncoding::Indices;
  int32_t saved_groups = 0;
  const auto groups = count(compressed_lengths, saved_groups);
  encoding.negative_length_count = saved_groups < 0;
  encoding.lengths =
      compressed_lengths ? L::packed : narrow ? L::uint16 : L::int32;
  if (compressed_lengths) {
    out.lengths = packed(r, max_entries, encoding, groups);
  } else {
    out.lengths = raw(groups);
  }
  if (type == 94 && context.version >= 20) {
    const bool compressed_indices = (context.compression.flags & 0x20) != 0;
    encoding.indices =
        compressed_indices ? I::commands : narrow ? I::uint16 : I::int32;
    const auto n = count(compressed_indices, encoding.saved_index_count);
    if (n) {
      out.implicit_indices = false;
      out.indices =
          compressed_indices
              ? indices<uint32_t>(
                    r, n, retain_unused_entries ? UINT32_MAX : vertex_count)
              : raw(n);
      if (!compressed_indices && !retain_unused_entries)
        for (auto index : out.indices)
          require(index < vertex_count, "strip index outside vertex array");
    }
  }
  uint64_t total = 0;
  for (auto length : out.lengths)
    total += length;
  const auto available =
      out.implicit_indices ? vertex_count : out.indices.size();
  require(retain_unused_entries ? total <= available : total == available,
          "strip length/index count mismatch");
  if (retain_unused_entries && !out.implicit_indices)
    for (size_t i = 0; i < total; ++i)
      require(out.indices[i] < vertex_count,
              "strip index outside vertex array");
  return out;
}
static AttributeArray attribute_payload(Cursor &r, uint32_t type, uint32_t n,
                                        unsigned normal_bits,
                                        const GeometryStreamContext *context,
                                        uint64_t max_entries = 100000000) {
  require(n <= max_entries && n <= 100000000, "vertex attribute count limit");
  AttributeArray a;
  a.type = type;
  const bool color = type >= 56 && type <= 58;
  if (color) {
    a.flag = r.u32(); // LcOglColorSet enum, independent of the array format
    a.bits = type == 58 ? 8u : 32u;
  } else if (a.type == 100 || a.type == 59)
    a.bits = normal_bits;
  else if (a.type == 61)
    a.bits = 32;
  else
    r.fail("unsupported vertex attribute " + std::to_string(a.type));
  const unsigned mode = color ? 4 : type == 61 ? 8 : 2;
  // ColorSet3f always reads an Array3f. ColorSet4f needs the model
  // compression context to distinguish a float table from a direct array.
  // Earlier ColorSet4ub payloads always use a direct Array4ub, even when
  // the model requests color compression. The float reader has no such gate.
  const bool direct_bytes = type == 58 && context && context->version < 74;
  const bool compressed = type != 56 && !direct_bytes &&
                          (context ? (context->compression.flags & mode) != 0
                                   : type != 57);
  if (context) {
    if (type == 100)
      a.bits = normal_bits >= 1 && normal_bits <= 15 ? normal_bits : 16;
    if (type == 57 && compressed)
      a.bits = context->compression.color_precision;
    if (type == 58 && compressed) {
      auto bits = context->compression.color_precision;
      a.bits = bits >= 1 && bits <= 7 ? bits : 8;
    }
  }
  int32_t slots = r.read<int32_t>();
  if (color && !compressed)
    require(slots >= 0, "packed color in raw mode");
  if (context) {
    require(compressed || slots >= 0,
            "compressed attribute in raw stream mode");
    if (compressed && (type == 100 || type == 58))
      require(slots < 0,
              "compressed integer attribute requires packed payload");
    if (compressed && slots < 0 && type == 59 && a.bits > 32)
      throw UnsupportedLayout("float-normal packed precision above 32");
    if (compressed && slots < 0 && type == 57 && a.bits > 32)
      throw UnsupportedLayout("float-color packed precision above 32");
  }
  if (a.type == 61 && slots < 0) {
    require(slots == -static_cast<int64_t>(n), "UV slot count mismatch");
    for (auto &x : a.quantization_bounds) {
      x = r.read<float>();
      a.finite = a.finite && std::isfinite(x);
    }
    for (auto &x : a.component_bits) {
      x = r.byte();
      require(x <= 32, "UV component bit width");
    }
    a.palette_count = r.u32();
    require(a.palette_count <= max_entries && a.palette_count <= 100000000,
            "UV palette count limit");
    auto raw = r.raw(4 * ((uint64_t(a.palette_count) *
                               (a.component_bits[0] + a.component_bits[1]) +
                           31) /
                          32));
    a.packed_palette.assign(raw.begin(), raw.end());
    if (a.palette_count < n)
      a.indices = indices(r, n);
    else {
      a.indices.resize(n);
      for (uint32_t j = 0; j < n; ++j)
        a.indices[j] = j;
    }
    for (auto index : a.indices)
      require(index >= 0 && uint32_t(index) < a.palette_count,
              "UV index outside palette");
    return a;
  }
  if (compressed && slots >= 0 &&
      (a.type == 61 || a.type == 57 || (a.type == 59 && context))) {
    require(static_cast<uint32_t>(slots) == n,
            "float attribute slot count mismatch");
    const auto components = a.type == 61 ? 2u : a.type == 57 ? 4u : 3u;
    auto floats = r.u32();
    require(floats % components == 0, "float attribute palette size");
    a.palette_count = floats / components;
    require(a.palette_count <= max_entries && a.palette_count <= 100000000,
            "float attribute palette count limit");
    a.raw = true;
    a.bits = 32;
    auto raw = r.raw(uint64_t(floats) * 4);
    a.packed_palette.assign(raw.begin(), raw.end());
    for (uint32_t j = 0; j < floats; ++j) {
      float v;
      std::memcpy(&v, raw.data() + 4ull * j, 4);
      a.finite = a.finite && std::isfinite(v);
    }
    if (a.palette_count < n)
      a.indices = indices(r, n);
    else {
      a.indices.resize(n);
      for (uint32_t j = 0; j < n; ++j)
        a.indices[j] = j;
    }
    for (auto index : a.indices)
      require(index >= (a.type == 59 ? -6 : 0) &&
                  (index < 0 || uint32_t(index) < a.palette_count),
              "float attribute index outside palette");
    return a;
  }
  if (slots >= 0) {
    require(static_cast<uint32_t>(slots) == n, "raw attribute slot mismatch");
    a.palette_count = slots;
    a.raw = true;
    a.bits = a.type == 100 ? 16 : a.type == 58 ? 8 : 32;
    unsigned components = a.type == 61 ? 2 : type == 57 || type == 58 ? 4 : 3;
    auto raw = r.raw(uint64_t(n) * components * a.bits / 8);
    a.packed_palette.assign(raw.begin(), raw.end());
    if (a.bits == 32)
      for (uint64_t j = 0; j < uint64_t(n) * components; ++j) {
        float value;
        std::memcpy(&value, raw.data() + j * 4, 4);
        a.finite = a.finite && std::isfinite(value);
      }
    a.indices.resize(n);
    for (uint32_t j = 0; j < n; ++j)
      a.indices[j] = j;
    return a;
  }
  a.palette_count = r.u32();
  require(slots == -static_cast<int64_t>(n), "attribute slot count mismatch");
  require(a.palette_count <= max_entries && a.palette_count <= 100000000,
          "attribute palette count limit");
  unsigned components = color ? 4 : 3;
  size_t bytes =
      4 * ((uint64_t(a.palette_count) * components * a.bits + 31) / 32);
  auto raw = r.raw(bytes);
  a.packed_palette.assign(raw.begin(), raw.end());
  if (a.palette_count >= n) {
    a.indices.resize(n);
    for (uint32_t j = 0; j < n; ++j)
      a.indices[j] = static_cast<int32_t>(j);
  } else
    a.indices = indices(r, n);
  if (type == 57 && a.bits == 0 && n)
    a.finite = false; // zero code divided by a zero scale
  for (auto j : a.indices) {
    require(j >= (a.type == 100 || a.type == 59 ? -6 : 0) &&
                (j < 0 || static_cast<uint32_t>(j) < a.palette_count),
            "attribute index outside palette");
    if (a.type == 59 && a.bits == 1 && j >= 0)
      a.finite = false; // palette values divide by zero; six axis codes do not
  }
  return a;
}
AttributeArray
read_geometry_attribute_payload(Cursor &r, uint32_t type, uint32_t n,
                                const GeometryStreamContext &context,
                                uint64_t max_entries) {
  return attribute_payload(r, type, n, context.compression.normal_precision,
                           &context, max_entries);
}
} // namespace nwd::detail
namespace nwd {
static Geometry geometry_record(std::span<const uint8_t> data,
                                unsigned normal_bits, bool raw_coordinates,
                                bool raw_strips,
                                const detail::GeometryStreamContext *context,
                                uint64_t max_entries = 100000000,
                                uint32_t text_version = UINT32_MAX,
                                bool use_shared_nodes = true,
                                const Options *limits = nullptr) {
  using namespace detail;
  require(context || normal_bits == 8 || normal_bits == 16,
          "unsupported normal precision");
  Cursor r(data, "geometry");
  require(r.u32() == 100, "geometry root ID must reset to 100");
  Geometry g;
  g.type = r.u32();
  if (g.type == 181) {
    auto e = std::make_shared<ExternalGeometry>();
    read_external_header(r, *e);
    auto payload = r.data.subspan(r.pos);
    if (context && context->schemas) {
      read_external_body(r, *e, *context->schemas, context->version);
      r.exact();
    }
    e->unparsed_payload.assign(payload.begin(), payload.end());
    g.external = std::move(e);
    return g;
  }
  if (g.type == 101 || g.type == 103 || g.type == 172 || g.type == 175) {
    if ((g.type == 172 || g.type == 175) && !context)
      throw UnsupportedLayout("drawing requires a geometry stream context");
    if (g.type == 101 && !context)
      throw UnsupportedLayout("billboard requires a geometry stream context");
    if (context) {
      text_version = context->version;
      use_shared_nodes = context->use_shared_nodes;
    }
    if (g.type != 103 || !use_shared_nodes) {
      auto graph = std::make_shared<ObjectGraph>();
      GeometryStreamContext local =
          context ? *context : GeometryStreamContext{};
      local.version = text_version;
      Options options = limits ? *limits : Options{};
      options.max_objects = max_entries;
      r.pos = 0;
      ObjectReader reader(data, *graph, text_version, options, &local);
      const auto root = reader.object(r);
      r.exact();
      require(root == 0 && graph->geometry_arena &&
                  !graph->geometry_arena->special.empty() &&
                  graph->geometry_arena->special.front().owner == root,
              "invalid geometry page root");
      graph->roots.push_back(root);
      g = graph->geometry_arena->special.front().data;
      // Clone only the root descriptor so no graph owns itself.
      if (g.plot) {
        auto fields = std::make_shared<PlotGeometryFields>(*g.plot);
        fields->record_graph = std::move(graph);
        g.plot = std::move(fields);
      } else if (g.billboard) {
        auto fields = std::make_shared<BillboardFields>(*g.billboard);
        fields->record_graph = std::move(graph);
        g.billboard = std::move(fields);
      } else {
        auto fields = std::make_shared<TextGeometryFields>(*g.text_fields);
        fields->record_graph = std::move(graph);
        g.text_fields = std::move(fields);
      }
      return g;
    }
    auto fields = read_text_parameters(r, g, text_version);
    fields->uses_shared_nodes = true;
    fields->shared_node_index = r.read<int32_t>();
    g.text_style = static_cast<Id>(fields->shared_node_index);
    g.text_fields = std::move(fields);
    r.exact();
    return g;
  }
  if (g.type == 104 || g.type == 105) {
    read_analytic_fields(r, g);
    r.exact();
    return g;
  }
  require(g.type == 94 || g.type == 95 || g.type == 96,
          "unsupported geometry type " + std::to_string(g.type));
  require(r.u32() == 101 && r.u32() == 60, "unsupported coordinate object");
  auto coordinates = read_coordinate_payload(r, raw_coordinates, max_entries);
  const uint32_t n = static_cast<uint32_t>(coordinates.indices.size());
  g.coordinates = std::move(coordinates.values);
  g.coordinate_indices = std::move(coordinates.indices);
  g.coordinate_quantization = std::move(coordinates.quantization);
  for (unsigned slot = 0; slot < 3; ++slot) {
    uint32_t oid = r.u32();
    if (!oid)
      continue;
    require(oid >= 102, "unexpected attribute object reference");
    const auto type = r.u32();
    if (context)
      require(slot == 0   ? type == 61
              : slot == 1 ? type == 59 || type == 100
                          : type >= 56 && type <= 58,
              "primitive attribute object type");
    g.attributes.push_back(
        attribute_payload(r, type, n, normal_bits, context, max_entries));
  }
  if (g.type == 96) {
    if (!context || context->version >= 14)
      g.flags = r.u32();
    require(g.flags <= 1, "point-set boolean field");
    r.exact();
    return g;
  }
  GeometryStreamContext standalone;
  standalone.version = 75; // standalone API retains its modern array framing
  standalone.compression.flags = raw_strips ? 0 : 0x30;
  auto strips = read_geometry_strips(r, g.type, context ? *context : standalone,
                                     n, max_entries);
  g.strip_encoding = strips.encoding;
  g.strip_lengths = std::move(strips.lengths);
  g.strip_indices = std::move(strips.indices);
  if (strips.implicit_indices &&
      (!limits || limits->expand_implicit_strip_indices)) {
    g.strip_indices.resize(n);
    for (uint32_t j = 0; j < n; ++j)
      g.strip_indices[j] = j;
  }
  r.exact();
  return g;
}
Geometry decode_geometry(std::span<const uint8_t> data, unsigned normal_bits,
                         bool raw_coordinates, bool raw_strips) {
  return geometry_record(data, normal_bits, raw_coordinates, raw_strips,
                         nullptr);
}
static Geometry contextual_record(std::span<const uint8_t> data,
                                  const detail::GeometryStreamContext &context,
                                  unsigned normal_override,
                                  uint64_t max_entries, const Options *limits) {
  using namespace detail;
  auto selected = context;
  if (normal_override) {
    require(normal_override <= 32,
            "normal precision override outside supported range");
    selected.compression.normal_precision = uint8_t(normal_override);
  }
  return geometry_record(data, selected.compression.normal_precision,
                         !(selected.compression.flags & 1), false, &selected,
                         max_entries, selected.version,
                         selected.use_shared_nodes, limits);
}
Geometry detail::decode_geometry_record(std::span<const uint8_t> data,
                                        const GeometryStreamContext &context,
                                        unsigned normal_override,
                                        uint64_t max_entries) {
  return contextual_record(data, context, normal_override, max_entries, nullptr);
}
Geometry decode_billboard_record(std::span<const uint8_t> data, uint32_t version,
                                 const GeometryCompression &compression,
                                 bool shared_nodes,
                                 std::span<const SchemaDefinition> schemas,
                                 uint64_t max_entries) {
  detail::Cursor header(data, "billboard record");
  detail::require(header.u32() == 100 && header.u32() == 101,
                  "expected a billboard record");
  detail::GeometryStreamContext context;
  context.version = version;
  context.compression = compression;
  context.paged = true;
  context.use_shared_nodes = shared_nodes;
  context.schemas = schemas;
  return detail::decode_geometry_record(data, context, 0, max_entries);
}
Geometry decode_primitive_record(std::span<const uint8_t> data,
                                 uint32_t version,
                                 const GeometryCompression &compression,
                                 uint64_t max_entries) {
  detail::Cursor header(data, "primitive record");
  detail::require(header.u32() == 100, "primitive root ID");
  const auto type = header.u32();
  detail::require(type >= 94 && type <= 96, "expected a primitive record");
  detail::GeometryStreamContext context;
  context.version = version;
  context.compression = compression;
  return detail::decode_geometry_record(data, context, 0, max_entries);
}
std::vector<uint32_t> triangle_indices(const Geometry &g) {
  std::vector<uint32_t> out;
  if (g.type != 94)
    return out;
  uint64_t total = 0;
  for (auto n : g.strip_lengths)
    total += n;
  const bool implicit = g.strip_indices.empty() && g.strip_encoding.implicit();
  const auto count =
      implicit ? g.coordinate_indices.size() : g.strip_indices.size();
  detail::require(total == count && count < none,
                  "strip lengths do not cover indices");
  const auto slot = [&](size_t i) {
    return implicit ? static_cast<Id>(i) : g.strip_indices[i];
  };
  for (size_t i = 0; i < count; ++i) {
    const auto index = slot(i);
    detail::require(index < g.coordinate_indices.size() &&
                        g.coordinate_indices[index] < g.coordinates.size() / 3,
                    "triangle vertex outside coordinate palette");
  }
  size_t p = 0;
  for (auto n : g.strip_lengths) {
    for (uint32_t j = 0; j + 2 < n; ++j) {
      uint32_t a = slot(p + j), b = slot(p + j + 1), c = slot(p + j + 2);
      if (j % 2)
        std::swap(a, b);
      if (g.coordinate_indices[a] != g.coordinate_indices[b] &&
          g.coordinate_indices[b] != g.coordinate_indices[c] &&
          g.coordinate_indices[c] != g.coordinate_indices[a])
        out.insert(out.end(), {a, b, c});
    }
    p += n;
  }
  return out;
}
} // namespace nwd
namespace nwd::detail {
namespace {
struct PageIndex {
  uint32_t width = 0;
  std::vector<GeometryBlock> blocks;
  std::vector<uint64_t> offsets;
  bool fixed = false;
};
PageIndex geometry_index(std::span<const uint8_t> file, const Chunk &c,
                         const Options &o) {
  require(c.flags == 1, "unsupported geometry chunk encoding");
  require(c.prefix_bytes && c.prefix_bytes < c.size && c.index_bytes &&
              c.index_bytes < c.size - c.prefix_bytes,
          "geometry requires block index");
  auto index = inflate_one(
      file.subspan(c.offset + c.size - c.index_bytes, c.index_bytes),
      o.max_decoded_chunk);
  require(index.consumed == c.index_bytes,
          "geometry index stream length mismatch");
  Cursor r(index.bytes, "geometry block index");
  uint32_t count = r.u32(), nb = r.u32();
  require(count < none && count <= o.max_objects && nb <= 10000000,
          "geometry index resource limit");
  require(uint64_t(count) + nb <= (r.data.size() - r.pos) / 4,
          "geometry index table truncated");
  PageIndex out;
  if (c.prefix_bytes == 4)
    out.width = Cursor(file.subspan(c.offset, 4)).u32();
  out.blocks.resize(nb);
  uint64_t pos = c.offset + c.prefix_bytes;
  for (auto &block : out.blocks) {
    block.file_offset = pos;
    block.compressed_size = r.u32();
    require(block.compressed_size, "empty geometry block");
    pos += block.compressed_size;
  }
  require(pos == c.offset + c.size - c.index_bytes,
          "geometry block table size mismatch");
  out.offsets.reserve(size_t(count) + 1);
  out.offsets.push_back(0);
  for (Id i = 0; i < count; ++i) {
    auto size = r.u32();
    require(size, "empty geometry record");
    out.offsets.push_back(out.offsets.back() + size);
  }
  r.exact();
  auto decoded = out.offsets.back();
  require(decoded <= o.max_decoded_chunk, "geometry output resource limit");
  out.fixed = out.width && (decoded + out.width - 1) / out.width == nb;
  if (out.fixed)
    for (auto &block : out.blocks) {
      block.decoded_size =
          static_cast<uint32_t>(std::min<uint64_t>(decoded, out.width));
      decoded -= block.decoded_size;
    }
  return out;
}

void inflate_block(std::span<const uint8_t> file, const GeometryBlock &b,
                   uint8_t *dst) {
  uLong source = b.compressed_size;
  uLongf size = b.decoded_size;
  int rc = uncompress2(dst, &size, file.data() + b.file_offset, &source);
  require(rc == Z_OK && source == b.compressed_size && size == b.decoded_size,
          "geometry compressed or decoded block boundary mismatch");
}
Bytes inflate_pages(std::span<const uint8_t> file, const PageIndex &index,
                    unsigned threads) {
  const auto decoded = index.offsets.back();
  Bytes bytes;
  if (index.fixed) {
    bytes.resize(decoded);
    parallel_for(index.blocks.size(), threads, [&](size_t i) {
      inflate_block(file, index.blocks[i], bytes.data() + i * index.width);
    });
  } else {
    // Nonstandard prefixes cannot predict offsets. Bound the aggregate
    // output even if the index understates the decoded stream length.
    bytes.reserve(decoded);
    for (auto &b : index.blocks) {
      auto x = inflate_one(file.subspan(b.file_offset, b.compressed_size),
                           decoded - bytes.size());
      require(x.consumed == b.compressed_size,
              "geometry block compressed boundary");
      bytes.insert(bytes.end(), x.bytes.begin(), x.bytes.end());
    }
    require(bytes.size() == decoded, "geometry decoded size mismatch");
  }
  return bytes;
}
} // namespace
void read_geometry(Model &model, std::span<const uint8_t> file, const Chunk &c,
                   const Options &o, const GeometryStreamContext *context,
                   uint32_t wire_version, bool use_shared_nodes) {
  auto index = geometry_index(file, c, o);
  auto bytes = inflate_pages(file, index, o.threads);
  const auto &record_offsets = index.offsets;
  const auto count = record_offsets.size() - 1;
  // Nested references also need the source page count during decoding.
  auto page_context = context ? *context : GeometryStreamContext{};
  page_context.geometry_record_count = static_cast<Id>(count);
  model.geometries.resize(count);
  auto parse = [&](unsigned bits, bool raw = false) {
    parallel_for(count, o.threads, [&](size_t i) {
      try {
        auto data = std::span(bytes).subspan(
            record_offsets[i], record_offsets[i + 1] - record_offsets[i]);
        const auto limit = std::min<uint64_t>(
            o.max_objects, o.max_decoded_chunk / (3 * sizeof(float)));
        model.geometries[i] =
            context ? contextual_record(data, page_context, o.normal_bits,
                                        limit, &o)
                    : geometry_record(data, bits, raw, raw, nullptr, limit,
                                      wire_version, use_shared_nodes, &o);
      } catch (const Error &e) {
        throw Error("record " + std::to_string(i + 1) + ": " + e.what());
      }
    });
    model.normal_bits = bits;
    model.raw_coordinates = raw;
  };
  if (context)
    parse(o.normal_bits ? o.normal_bits
          : context->compression.normal_precision >= 1 &&
                  context->compression.normal_precision <= 32
              ? context->compression.normal_precision
              : 16,
          !(context->compression.flags & 1));
  else if (o.normal_bits)
    parse(o.normal_bits);
  else {
    try {
      parse(8);
    } catch (const Error &first) {
      std::string reason = first.what();
      try {
        parse(16);
      } catch (const Error &second) {
        std::string reason2 = second.what();
        try {
          parse(8, true);
        } catch (const Error &third) {
          throw Error("8-bit: " + reason + "; 16-bit: " + reason2 +
                      "; raw coordinates: " + third.what());
        }
      }
    }
  }
}
} // namespace nwd::detail

namespace nwd {
struct GeometryResources {
  std::optional<size_t> chunk;
  Model model; // shared graph only, for the same resolvers used by read_scene
  std::vector<SharedNodeSlot> slots;
};

std::optional<size_t> GeometrySelection::shared_chunk() const noexcept {
  return resources_->chunk;
}
const ObjectGraph *GeometrySelection::shared_nodes() const noexcept {
  return resources_->chunk ? &resources_->model.shared_nodes : nullptr;
}
std::span<const SharedNodeSlot>
GeometrySelection::shared_slots() const noexcept {
  return resources_->slots;
}
const Geometry &GeometrySelection::at(Id page) const {
  const auto &ids = batch_.ids;
  auto it = std::lower_bound(ids.begin(), ids.end(), page);
  detail::require(it != ids.end() && *it == page, "geometry page not selected");
  return batch_.records[it - ids.begin()];
}
std::optional<TextGeometryView> GeometrySelection::text(Id page,
                                                        Id owner) const {
  const auto &g = at(page);
  if (owner == none)
    return text_geometry(resources_->model, g);
  const auto *graph = detail::page_graph(g);
  detail::require(graph && owner < graph->objects.size(),
                  "text owner outside page");
  if (graph->objects[owner].type != 103)
    return {};
  return text_geometry(resources_->model, geometry_object_view(*graph, owner));
}
PlotLinkView GeometrySelection::plot_link(Id page, Id owner,
                                          PlotEdgeRole role) const {
  const auto *graph = detail::page_graph(at(page));
  detail::require(graph && owner < graph->objects.size(),
                  "drawing owner outside page");
  const PlotLink *field = nullptr;
  using Role = PlotEdgeRole;
  if (role == Role::figure_style) {
    if (auto p = plot_fields<PlotFigure>(*graph, owner))
      field = &p->style;
  } else if (role == Role::fill || role == Role::stroke) {
    if (auto p = plot_fields<PlotPathStyle>(*graph, owner))
      field = role == Role::fill ? &p->fill : &p->stroke;
  } else if (role == Role::text_brush) {
    if (auto p = plot_fields<PlotTextStyle>(*graph, owner))
      field = &p->brush;
  } else if (role == Role::embedded_font) {
    if (auto p = plot_fields<PlotFont>(*graph, owner); p && p->embedded)
      field = &*p->embedded;
  }
  detail::require(field, "missing drawing link field");
  return resolve_plot_link(resources_->model, *graph, *field);
}
std::optional<Id> GeometrySelection::referenced_page(Id owner) const {
  const auto *graph = shared_nodes();
  detail::require(graph && owner < graph->objects.size(),
                  "shared object outside table");
  if (graph->objects[owner].type != 93)
    return {};
  detail::require(bool(graph->geometry_arena), "missing geometry arena");
  const auto &refs = graph->geometry_arena->references;
  auto it = std::lower_bound(
      refs.begin(), refs.end(), owner,
      [](const GeometryReferenceObject &r, Id id) { return r.owner < id; });
  detail::require(it != refs.end() && it->owner == owner,
                  "missing shared geometry reference");
  if (!it->uses_store)
    return {};
  detail::require(it->store_range_checked && it->data_id,
                  "unchecked shared geometry reference");
  return it->data_id - 1;
}
struct GeometryStore::Impl {
  Document source;
  size_t chunk;
  std::span<const uint8_t> file;
  detail::PageIndex index;
  std::vector<SchemaDefinition> schemas;
  detail::GeometryStreamContext context;
  std::optional<size_t> shared_chunk;
  mutable std::mutex resources_mutex;
  mutable std::shared_ptr<const GeometryResources> resources;

  Impl(const Document &doc, size_t slot) : source(doc), chunk(slot) {
    using namespace detail;
    require(slot < doc.chunks().size(),
            "geometry chunk index outside directory");
    const auto &c = doc.chunks()[slot];
    constexpr std::string_view suffix = "LcOpNwdGeometry";
    require(c.name == suffix || c.name.ends_with("\\LcOpNwdGeometry"),
            "expected a geometry chunk");
    bool mesh = false;
    file = mapped(doc, mesh);
    index = geometry_index(file, c, doc.options());
    require(index.fixed, "geometry block size unavailable for random access");
    const auto prefix = c.name.substr(0, c.name.size() - suffix.size());
    const auto compression = prefix + "LcOpNwdGeometryCompress";
    const auto legacy = prefix + "LcOpNwdSharedNodes";
    const auto shared = prefix + "LcOpSharedNodes";
    context.version = doc.version();
    context.paged = true;
    context.geometry_record_count = static_cast<Id>(index.offsets.size() - 1);
    bool have_settings = false, have_schemas = false;
    for (size_t i = 0; i < doc.chunks().size(); ++i) {
      const auto &name = doc.chunks()[i].name;
      if (name == compression) {
        require(!have_settings, "duplicate model geometry compression block");
        auto data = doc.read_product_payload(i);
        Cursor fields(data, name);
        context.compression = read_geometry_compression(fields, doc.version());
        fields.exact();
        have_settings = true;
      } else if (name == legacy || (doc.version() >= 452 &&
                                    doc.version() <= 455 && name == shared)) {
        require(!context.use_shared_nodes, "duplicate shared-nodes chunk");
        context.use_shared_nodes = true;
        shared_chunk = i;
      } else if (name == "LcOpCommonSchemas") {
        require(!have_schemas, "duplicate common schema table");
        schemas = decode_schemas(doc.read_chunk(i), doc.version());
        have_schemas = true;
      }
    }
    context.schemas = schemas;
    if (mesh)
      context.compression.flags = 0x01 | 0x10 | 0x20;
  }
};
GeometrySelection GeometryStore::read_linked(std::span<const Id> ids) const {
  GeometrySelection out;
  out.batch_ = read(ids);
  auto &s = *impl_;
  std::lock_guard lock(s.resources_mutex);
  if (!s.resources) {
    auto resources = std::make_shared<GeometryResources>();
    resources->chunk = s.shared_chunk;
    if (s.shared_chunk) {
      const auto i = *s.shared_chunk;
      const auto &c = s.source.chunks()[i];
      const auto &o = s.source.options();
      detail::require(c.flags == 1 || (s.context.version < 28 && !c.flags),
                      "shared-nodes encoding");
      detail::require(c.flags || c.size <= o.max_decoded_chunk,
                      "shared-nodes size limit");
      detail::read_shared_table(resources->model, s.source.read_chunk(i), o,
                                s.context, &resources->slots);
    }
    s.resources = std::move(resources);
  }
  out.resources_ = s.resources;
  return out;
}
GeometryStore::GeometryStore(const Document &doc, size_t slot)
    : impl_(std::make_shared<Impl>(doc, slot)) {}
size_t GeometryStore::chunk_index() const noexcept { return impl_->chunk; }
uint32_t GeometryStore::size() const noexcept {
  return static_cast<uint32_t>(impl_->index.offsets.size() - 1);
}
uint32_t GeometryStore::block_size() const noexcept {
  return impl_->index.width;
}
std::span<const GeometryBlock> GeometryStore::blocks() const noexcept {
  return impl_->index.blocks;
}
std::span<const SchemaDefinition> GeometryStore::schemas() const noexcept {
  return impl_->schemas;
}
GeometryLocation GeometryStore::locate(Id id) const {
  detail::require(id < size(), "geometry ID outside index");
  const auto &index = impl_->index;
  auto start = index.offsets[id], end = index.offsets[id + 1];
  auto first = static_cast<Id>(start / index.width);
  return {start, static_cast<uint32_t>(end - start), first,
          static_cast<Id>((end - 1) / index.width + 1 - first)};
}

namespace {
struct SelectedPages {
  detail::Bytes bytes;
  std::vector<size_t> offsets;
  uint32_t count = 0;
};
// In sorted ID order every record occupies contiguous bytes in the
// compacted output, including records spanning multiple deflate streams.
SelectedPages select_pages(const GeometryStore &store, std::span<const Id> ids,
                           std::span<const uint8_t> file, unsigned threads) {
  SelectedPages out;
  std::vector<Id> blocks;
  size_t total = 0;
  out.offsets.reserve(ids.size());
  for (auto id : ids) {
    const auto loc = store.locate(id);
    Id first = loc.first_block;
    const bool shared = !blocks.empty() && blocks.back() == first;
    const auto base =
        shared ? total - store.blocks()[first].decoded_size : total;
    out.offsets.push_back(base + loc.decoded_offset % store.block_size());
    for (Id j = first + shared; j < first + loc.block_count; ++j) {
      blocks.push_back(j);
      total += store.blocks()[j].decoded_size;
    }
  }
  out.count = static_cast<Id>(blocks.size());
  out.bytes.resize(total);
  detail::parallel_for(blocks.size(), threads, [&](size_t i) {
    detail::inflate_block(file, store.blocks()[blocks[i]],
                          out.bytes.data() + i * store.block_size());
  });
  return out;
}
} // namespace

std::vector<uint8_t> GeometryStore::read_raw(Id id) const {
  auto page = select_pages(*this, std::span(&id, 1), impl_->file,
                           impl_->source.options().threads);
  auto start = page.bytes.begin() + page.offsets.front();
  return {start, start + locate(id).size};
}

GeometryBatch GeometryStore::read(std::span<const Id> ids) const {
  using namespace detail;
  const auto &o = impl_->source.options();
  require(ids.size() <= o.max_objects && ids.size() < none,
          "geometry request size limit");
  GeometryBatch result;
  if (ids.empty())
    return result;
  result.ids.assign(ids.begin(), ids.end());
  auto &keys = result.ids;
  const bool sorted = std::is_sorted(keys.begin(), keys.end());
  if (!sorted)
    std::sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  require(keys.back() < size(), "geometry ID outside index");
  result.slots.reserve(ids.size());
  Id slot = 0;
  for (Id id : ids) {
    if (sorted)
      slot += keys[slot] != id;
    else
      slot = static_cast<Id>(std::lower_bound(keys.begin(), keys.end(), id) -
                             keys.begin());
    result.slots.push_back(slot);
  }
  auto pages = select_pages(*this, keys, impl_->file, o.threads);
  result.blocks_read = pages.count;
  result.bytes_inflated = pages.bytes.size();
  result.records.resize(keys.size());
  const auto limit = std::min<uint64_t>(o.max_objects, o.max_decoded_chunk /
                                                           (3 * sizeof(float)));
  parallel_for(keys.size(), o.threads, [&](size_t i) {
    try {
      auto record = std::span(pages.bytes)
                        .subspan(pages.offsets[i], locate(keys[i]).size);
      result.records[i] =
          contextual_record(record, impl_->context, o.normal_bits, limit, &o);
    } catch (const Error &e) {
      throw Error("record " + std::to_string(keys[i] + 1) + ": " + e.what());
    }
  });
  return result;
}
} // namespace nwd
