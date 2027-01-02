#pragma once
#include <nwd/reader.hpp>

namespace nwd {
struct SchemaIdentifier {
  Id field = none; // direct child index of the root structure
  std::array<uint8_t, 16> guid{};
  bool multiple = false; // another direct GUID has ownership semantics 1
};
// The first direct GUID field with ownership semantics 1 wins, even if zero.
// A null instance or a schema with no such field has no identifier.
std::optional<SchemaIdentifier>
schema_identifier(const SchemaInstance &, std::span<const SchemaDefinition>);
std::optional<SchemaIdentifier>
schema_identifier(const ExternalGeometry &, std::span<const SchemaDefinition>);

enum class SchemaGuidSource {
  model_attribute,
  external_geometry,
  product_attribute,
  saved_property
};
struct SchemaGuidOccurrence {
  SchemaGuidSource source{};
  Id model = none;
  ModelRecord record; // model attribute or external descriptor
  Id block = none;
  Id object = none; // attribute in the product block's object graph
  Id item = none,
     property = none;   // SavedItems.items[item].properties[property]
  Id schema = none;     // in Scene.schemas or ProductData.schemas, per source
  Id ordinal = none;    // scalar ordinal from visit_schema_properties
  Id root_field = none; // direct root index, none for nested GUIDs
  uint32_t ownership = 0;
  std::array<uint8_t, 16> guid{};
  bool identifier = false;
};
// Owns IDs and GUIDs. Scope is one file. A match is a candidate, not proof
// of a foreign key. Only decoded blocks and external payloads are indexed.
// Null instances have no occurrences. All zero bytes are preserved in fields
// but excluded from identifier lookup to prevent accidental joins.
class SchemaGuidIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit SchemaGuidIndex(const Scene &, uint64_t max_work = 100000000);
  explicit SchemaGuidIndex(const ProductData &, uint64_t max_work = 100000000);
  std::span<const SchemaGuidOccurrence> occurrences() const & noexcept;
  std::span<const SchemaGuidOccurrence> occurrences() const && = delete;
  // Both lookups return indices into occurrences(), in traversal order.
  std::span<const Id> fields(const std::array<uint8_t, 16> &) const &;
  std::span<const Id> fields(const std::array<uint8_t, 16> &) const && = delete;
  std::span<const Id> identifiers(const std::array<uint8_t, 16> &) const &;
  std::span<const Id>
  identifiers(const std::array<uint8_t, 16> &) const && = delete;
};
} // namespace nwd
