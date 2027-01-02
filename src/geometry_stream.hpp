#pragma once
#include "internal.hpp"

namespace nwd::detail {
// Packed fields are shared by normals, colors, UVs and quantized coordinates.
inline uint32_t packed_bits(std::span<const uint8_t> bytes, uint64_t bit,
                            unsigned width) {
  require(width <= 32, "packed component bit width");
  if (!width)
    return 0;
  uint64_t w = bit / 32;
  unsigned shift = bit % 32;
  size_t need = shift + width > 32 ? 8 : 4;
  require(w <= bytes.size() / 4 && need <= bytes.size() - w * 4,
          "truncated packed palette");
  uint32_t first;
  std::memcpy(&first, bytes.data() + w * 4, 4);
  uint64_t value = first;
  if (need == 8) {
    uint32_t second;
    std::memcpy(&second, bytes.data() + w * 4 + 4, 4);
    value = ((value << 32) | second) >> (64 - shift - width);
  } else
    value >>= 32 - shift - width;
  return static_cast<uint32_t>(
      value & (width == 32 ? UINT32_MAX : (1ull << width) - 1));
}

struct CoordinatePayload {
  std::vector<float> values;
  std::vector<uint32_t> indices;
  std::shared_ptr<const CoordinateQuantization> quantization;
};
void decode_coordinate_palette(CoordinateQuantization &, std::vector<float> &);
CoordinatePayload read_coordinate_payload(Cursor &, bool raw,
                                          uint64_t max_entries);
// Values belong to one source stream/model scope. Presence of a geometry chunk
// selects paging; the wire version alone does not select it.
struct GeometryStreamContext {
  uint32_t version = 0;
  GeometryCompression compression;
  bool paged = false;
  std::optional<uint32_t> geometry_record_count; // source table, if supplied
  bool use_shared_nodes = false; // separate from paging; set after shared load
  // Borrowed immutable scene table; absent differs from a present empty table.
  std::optional<std::span<const SchemaDefinition>> schemas;
  bool reference_uses_store() const { return version >= 25 && paged; }
};

inline bool special_geometry_type(uint32_t type) {
  return type == 101 || type == 103 || type == 104 || type == 105 ||
         type == 172 || type == 175 || type == 181;
}
inline const ObjectGraph *page_graph(const Geometry &g) noexcept {
  if (g.plot)
    return g.plot->record_graph.get();
  if (g.billboard)
    return g.billboard->record_graph.get();
  return g.text_fields ? g.text_fields->record_graph.get() : nullptr;
}

// Enumerate definitions once, not every path through aliased brushes or
// shared roots. A page owns one graph even when it nests more geometries.
template <class Visit, class External>
void visit_model_graphs(const Model &m, Visit visit, External external) {
  // Projected historical records already occur in graph 0. Only visit
  // actual geometry-store pages here, preserving their wire order.
  size_t count = m.geometries.size();
  if (m.inline_projection && !m.inline_projection->geometries.empty())
    count = m.inline_projection->geometries.front().value;
  require(count <= m.geometries.size() && count < none && m.graphs.size() < none,
          "inline projection geometry range");
  for (Id i = 0; i < count; ++i) {
    const auto &g = m.geometries[i];
    if (g.external)
      external(ModelRecord{ModelRecordScope::geometry, i}, i, *g.external);
    if (auto *graph = page_graph(g))
      visit(*graph, {ModelRecordScope::geometry_page, i});
  }
  for (Id i = 0; i < m.graphs.size(); ++i)
    visit(m.graphs[i], {ModelRecordScope::metadata, i});
  visit(m.shared_nodes, {ModelRecordScope::shared_nodes});
}
template <class External, class Drawing, class Presenter>
void visit_model_resources(const Model &m, External external, Drawing drawing,
                           Presenter presenter) {
  auto visit = [&](const ObjectGraph &graph, ModelRecord where) {
    if (graph.geometry_arena) {
      for (const auto &item : graph.geometry_arena->special) {
        if (!item.data.external)
          continue;
        where.object = item.owner;
        Id gid = where.scope == ModelRecordScope::geometry_page ? where.index
                                                               : none;
        if (where.scope == ModelRecordScope::metadata && !where.index &&
            m.inline_projection) {
          const auto &table = m.inline_projection->geometries;
          const auto it = std::lower_bound(
              table.begin(), table.end(), item.owner,
              [](const InlineObjectBinding &b, Id id) { return b.owner < id; });
          if (it != table.end() && it->owner == item.owner)
            gid = it->value;
        }
        external(where, gid, *item.data.external);
      }
    }
    for (const auto &p : graph.plot_records) {
      where.object = p.owner;
      drawing(where, graph, p);
    }
    for (Id id : graph.presenter_file_owners) {
      where.object = id;
      presenter(where, graph);
    }
  };
  visit_model_graphs(m, visit, external);
}
inline void read_external_header(Cursor &r, ExternalGeometry &e) {
  e.loader = r.string(&e.null_strings[0]);
  e.format = r.string(&e.null_strings[1]);
  // ReadXRef consumes a wide string both with and without a remapping context.
  // Preserve the saved path here; resolution must not overwrite source data.
  e.source_path = r.string(&e.null_strings[2]);
  e.payload_record_offset = r.pos;
}
void read_external_body(Cursor &, ExternalGeometry &,
                        std::span<const SchemaDefinition>, uint32_t version);

inline void read_analytic_fields(Cursor &r, Geometry &g) {
  require(g.type == 104 || g.type == 105, "analytic geometry type");
  g.flags = r.u32();
  for (unsigned i = 0; i < (g.type == 104 ? 10u : 13u); ++i)
    g.parameters[i] = r.read<float>(); // retain signed/nonfinite source values
}
inline std::shared_ptr<TextGeometryFields>
read_text_parameters(Cursor &r, Geometry &g, uint32_t version) {
  auto fields = std::make_shared<TextGeometryFields>();
  g.text = r.string(&fields->text_is_null);
  fields->parameter_count = version < 103 ? 8 : 12;
  for (unsigned i = 0; i < fields->parameter_count; ++i)
    g.parameters[i] = r.read<float>();
  return fields;
}

inline GeometryCompression read_geometry_compression(Cursor &r,
                                                     uint32_t version) {
  GeometryCompression out;
  out.flags = r.u32();
  if (version >= 26) {
    out.normal_precision = r.byte();
    out.color_precision = r.byte();
    out.texture_coordinate_precision = r.byte();
    out.reserved_byte = r.byte(); // native reserved byte, retained raw
    out.coordinate_precision = r.read<float>();
  }
  return out;
}

struct GeometryStripPayload {
  std::vector<uint32_t> lengths;
  std::vector<uint32_t> indices;
  // No serialized indices before version20, for lines, or for an empty index
  // array. Keep that fact separate from the derived sequential vertex list.
  bool implicit_indices = true;
  StripEncoding encoding;
};

GeometryStripPayload read_geometry_strips(Cursor &, uint32_t type,
                                          const GeometryStreamContext &,
                                          uint32_t vertex_count,
                                          uint64_t max_entries,
                                          bool retain_unused_entries = false);
// Payload only: the enclosing arena owns the wire object ID and sharing.
AttributeArray
read_geometry_attribute_payload(Cursor &, uint32_t type, uint32_t vertex_count,
                                const GeometryStreamContext &,
                                uint64_t max_entries = 100000000);
Geometry decode_geometry_record(std::span<const uint8_t>,
                                const GeometryStreamContext &,
                                unsigned normal_override = 0,
                                uint64_t max_entries = 100000000);
} // namespace nwd::detail
