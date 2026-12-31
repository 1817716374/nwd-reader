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
  std::vector<std::string> diagnostics;
};
// On-demand, record-local graph. Values index the named schema fields.
// For arrays of primitives count consecutive values start at offset.
// Inline classes and nested arrays own a contiguous child range. Reference
// targets index objects (0 is the root); document handle 1 is external.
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
// Exact entity candidates in the primary document of each partition.
// No automatic choice of revision or converted NWC path is made.
struct RfaPathCandidate {
  Id node, partition,
      element; // project reference node, partition index, element index
};
std::vector<RfaPathCandidate> rfa_path_candidates(const Project &, Id owner,
                                                  Id path);
} // namespace nwd
