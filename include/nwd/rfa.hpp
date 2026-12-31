#pragma once
#include "nwd/reader.hpp"

namespace nwd {
// Direct Revit family data. All indices are local to one RfaData.
// A family can contain multiple partitions and nested content documents.
struct RfaStream {
  Id directory;
  std::string path;
  std::vector<uint8_t> bytes;
};
struct RfaParameter {
  Id xml_node, owner; // PartAtom parameter and enclosing group/part
  std::string name, display_name, type, parameter_type, units, value;
};
struct RfaField {
  std::string name;
  uint32_t code, extent = 0;
  Id target = none, parent = none; // class ID and enclosing field index
  std::vector<Id> extra_targets;
};
struct RfaClass {
  std::string name;
  Id base = none;
  uint32_t version = 0;
  std::vector<RfaField> fields;
  std::vector<std::array<uint8_t, 16>> ids;
};
struct RfaElementRow {
  Id id, original, created, modified, user_modified, partition, owner;
};
struct RfaSegment {
  uint64_t offset; // logical stream offset, after removing page framing
  uint32_t continuation, count, size, uncompressed, section;
};
struct RfaRecord {
  Id segment, offset; // first segment and offset in its inflated data
  std::optional<uint32_t> adler;
  std::vector<uint8_t> data; // includes the 16-bit class ID
  Id root_wire_id = 2; // 1 for the main ADocument, none for a detached table
};
using RfaGuid = std::array<uint8_t, 16>;
struct RfaEpisode {
  RfaGuid guid;
  uint8_t strength;
};
struct RfaHistory {
  Id next_sequence, subsequence_deficit;
  RfaGuid creation, detach, upgrade, previous_upgrade, save_as;
  std::vector<Id> upgrade_versions;
  // Stored newest first. A sequence number counts from the opposite end.
  std::vector<RfaEpisode> episodes;
};
struct RfaIncrement {
  struct Version {
    Id caused_by, elements;
  };
  std::vector<Version> versions;
  std::u16string user, comment;
  Id greatest, total_episodes;
  uint64_t timestamp;
  Id major_version, elements;
  // preview, global, history, element table, content documents, partition
  // table, increments, formats, basic file info, transmission, PartAtom, XML.
  std::array<Id, 12> revisions;
  bool overwrite;
};
struct RfaIncrementTable {
  std::vector<RfaIncrement> increments, local;
  struct Entry {
    Id episode, value;
  };
  std::vector<Entry> permutation;
};
struct RfaGlobalRecord {
  Id stream;
  // Byte offset of the record in the inflated stream.
  Id offset;
  std::optional<RfaGuid> content_key;
  RfaRecord record;
};
struct RfaCurve {
  enum class Kind { line, arc, ellipse };
  Kind kind;
  Id tag, command, category, flags;
  std::array<double, 2> parameters;
  std::array<double, 3> origin{}, direction{}, x_axis{}, y_axis{};
  std::array<double, 2> radii{};
  bool filled = false;
};
struct RfaInstance {
  std::array<double, 12> transform; // saved 3x3 followed by origin
  Id symbol, representation;
};
struct RfaGeometry {
  std::array<double, 6> bounds, tight_bounds;
  Id type, flags;
  std::vector<Id> children; // direct subnode class IDs in source order
  std::vector<RfaCurve> curves;
  std::optional<RfaInstance> instance;
  // Offset of the first unprojected field in records[2].data.
  size_t consumed = 0;
};
struct RfaElement {
  Id id, class_id, category, family, view, design_option, unplaced_owner, misc;
  Id view_rules, flags;
  std::optional<std::array<double, 6>> outline;
  // deletion, regeneration, wildcards, non-deterministic, dependency,
  // appearance, deferred and deferred propagation lists, respectively.
  std::array<std::vector<Id>, 8> parents;
  bool has_nondeterministic_children;
  std::array<RfaRecord, 3> records; // header, element body, graphics
  std::optional<RfaGeometry> geometry;
};
struct RfaDocument {
  std::vector<Id> by_id; // element indices sorted by saved ID
  std::optional<std::array<uint8_t, 16>>
      content_key; // absent for primary document
  std::vector<RfaElement> elements;
};
struct RfaPartition {
  Id stream;
  std::vector<RfaSegment> segments;
  std::vector<RfaDocument> documents;
};
class RfaData {
public:
  explicit RfaData(const std::filesystem::path &, const Options & = {});
  std::string title, product_version;
  std::vector<std::string> categories;
  std::optional<RcpXmlDocument> part_atom;
  std::vector<RfaParameter> parameters;
  std::vector<RfaStream> streams;
  std::vector<RfaClass> classes; // indexed by saved class ID, 0..11 reserved
  std::vector<RfaElementRow> elements, graveyard;
  std::vector<RfaPartition> partitions;
  std::optional<RfaHistory> history;
  std::optional<RfaIncrementTable> increment_table;
  std::vector<RfaGlobalRecord> globals;
  std::vector<std::string> diagnostics;
};
// On-demand, record-local graph. Values index the named schema fields.
// For arrays of primitives count consecutive values start at offset.
// Inline classes and nested arrays own a contiguous child range. Reference
// targets index objects (0 is the root). Handle 1 is external except in
// Global/Latest, where it identifies the document itself.
struct RfaValue {
  enum class Kind { scalar_array, utf16, inline_class, array, reference };
  Kind kind{};
  Id schema, field, offset, end, count, first = none;
  Id parent = none; // containing value or none for a top-level field
  Id wire_reference = none, target = none;
};
struct RfaObject {
  Id class_id, wire_id, first, count, offset, end;
};
struct RfaGraph {
  std::vector<RfaObject> objects;
  std::vector<RfaValue> values;
  // All offsets refer to the supplied record, not the partition.
  std::span<const uint8_t> bytes(const RfaRecord &, Id value) const;
};
RfaGraph rfa_graph(const RfaData &, const RfaRecord &, const Options & = {});
// Topology is projected on demand from an element's graphics record.
// Every object link is an index into graph.objects. The parallel index
// table maps an object to its typed vector without duplicating geometry.
struct RfaBody {
  Id object, flags, tag, tessellation_type, tessellation_version;
  std::vector<Id> faces, edges, shared_surfaces;
};
struct RfaFace {
  Id object, first_loop, surface, filling, background, cut_type, flags,
      render_style;
  std::vector<Id> regions;
};
struct RfaEdge {
  Id object;
  std::array<Id, 2> faces, next, previous;
  uint8_t flags;
  // One UV pair per adjacent face, in faces[] order.
  using Sample = std::array<std::array<double, 2>, 2>;
  std::array<Sample, 2> endpoints;
  std::vector<Sample> interior;
};
struct RfaLoop {
  Id object, face, next_loop, first, last;
  bool open;
  std::array<double, 4> envelope;
  struct Side {
    Id edge;
    unsigned side;
  };
  std::vector<Side> ordered;
  // True only after verifying both directions and the loop sentinel.
  bool closed_chain = false;
};
struct RfaSurface {
  enum class Kind { plane, cylinder, revolution, ruled };
  Kind kind;
  Id object;
  std::array<double, 4> envelope;
  bool orientation;
  using Vec = std::array<double, 3>;
  Vec origin{}, x_axis{}, y_axis{}, z_axis{};
  double radius = 0;
  std::array<Id, 2> profiles{none, none};
  std::array<Vec, 2> points{};
};
struct RfaProfile {
  enum class Kind { line, arc, ellipse, hermite, nurbs };
  Kind kind;
  Id object;
  std::array<double, 2> parameters;
  using Vec = std::array<double, 3>;
  Vec origin{}, x_axis{}, y_axis{}; // line direction in x_axis
  std::array<double, 2> radii{};
  bool filled = false, periodic = false, closed = false, rational = false;
  Id degree = 0;
  struct Node {
    double parameter;
    Vec point, tangent;
  };
  struct Control {
    double weight;
    Vec point;
  };
  std::vector<Node> nodes;
  std::vector<Control> controls;
  std::vector<double> knots;
};
struct RfaGroup {
  Id object;
  std::vector<Id> children, conditions;
  std::optional<std::array<double, 3>> model_test;
  bool use_test = false, select_by_test = false;
};
struct RfaGraphicInfo {
  Id object, tag, command, style,
      flags; // GInfo.m_categoryId is a graphics style ID
};
struct RfaPlacement {
  Id object, info, embedded, forbidden_target, tag;
  bool resolve_in_view, has_scale;
  std::optional<RfaInstance> instance;
  Id document_handle =
      none; // InstanceInfo.m_cda.m_pDoc, 1 is the owning document
};
struct RfaFilling {
  Id object, face, data, pattern, color, flags;
  double scale;
  std::array<double, 2> origin, direction, uv_scale;
  bool mirrored, placed_draft;
};
struct RfaCondition {
  enum class Kind { direction, selected, integer };
  Kind kind;
  Id object, comparison, view = none, parameter = none, value = none;
  std::array<double, 3> direction{};
  bool negate = false;
};
struct RfaPolyline {
  Id object;
  std::vector<std::array<double, 3>> points;
  std::array<double, 6> bounds;
  bool filled;
};
struct RfaPoint {
  Id object;
  std::array<double, 3> point;
  Id size, border, flags;
};
struct RfaBitmap {
  Id object;
  std::array<double, 3> point;
  std::array<Id, 2> size;
  Id type, alignment;
};
struct RfaTopology {
  RfaGraph graph;
  struct Index {
    enum class Kind {
      other,
      body,
      face,
      edge,
      loop,
      surface,
      profile,
      group,
      placement,
      filling,
      condition,
      polyline,
      point,
      bitmap
    };
    Kind kind = Kind::other;
    Id index = none;
    Id graphic_info = none; // index in graphic_info, independent of kind
  };
  std::vector<Index> by_object;
  std::vector<RfaProfile> profiles;
  std::vector<RfaGroup> groups;
  std::vector<RfaPlacement> placements;
  std::vector<RfaFilling> fillings;
  std::vector<RfaCondition> conditions;
  std::vector<RfaPolyline> polylines;
  std::vector<RfaPoint> points;
  std::vector<RfaBitmap> bitmaps;
  std::vector<RfaBody> bodies;
  std::vector<RfaFace> faces;
  std::vector<RfaEdge> edges;
  std::vector<RfaLoop> loops;
  std::vector<RfaSurface> surfaces;
  std::vector<Id> unprojected_surfaces;
  std::vector<RfaGraphicInfo> graphic_info;
};
RfaTopology rfa_topology(const RfaData &, const RfaElement &,
                         const Options & = {});
// Candidate for a main-document element, when the unpermuted episode
// sequence and original ID are available. No nested document lookup.
std::optional<RfaGuid> rfa_element_guid(const RfaData &, Id entity);
// Exact entity candidates in the primary document of each partition.
// No automatic choice of revision or converted NWC path is made.
struct RfaPathCandidate {
  Id node, partition,
      element; // project reference node, partition index, element index
  // Empty if either identity is unavailable. A mismatch is retained.
  std::optional<bool> guid_match;
};
std::vector<RfaPathCandidate> rfa_path_candidates(const Project &, Id owner,
                                                  Id path);
} // namespace nwd
