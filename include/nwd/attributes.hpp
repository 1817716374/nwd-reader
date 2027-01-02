#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// File-derived names in a UTF-8 stream, before optional resource translation.
// Object::strings retains the source IDs, including nulls and empty strings.
struct MetadataName {
  Id owner = none;
  std::optional<std::string_view> display, internal;
  bool display_from_internal = false, internal_from_display = false;
  bool display_replaced = false, internal_replaced = false;
};
MetadataName metadata_name(const ObjectGraph &, Id owner);
MetadataName metadata_name(const ObjectGraph &&, Id) = delete;

// Default internal category when an attribute has no explicit class.
// Empty for an unverified type/profile. Display names require locale data.
std::string_view default_attribute_category(uint32_t type,
                                            MetadataRegistry profile) noexcept;

// Explicit semantic priority (35). The saved priority is never clamped.
struct SemanticPriority {
  double priority = 0;
  std::optional<double> obsolete_priority;
  // Multiplier for one occurrence. The reader profile, independent of
  // stream version, determines rounding. Unsafe reciprocals return nullopt.
  std::optional<double> instance_factor(MetadataRegistry) const noexcept;
};
std::optional<SemanticPriority> semantic_priority(const Object &) noexcept;
// The version-zero transform prefix was discarded by the native reader.
// This copy is for inspection only. Object::numbers has the active payload.
std::optional<std::array<double, 12>>
obsolete_transform(const Object &) noexcept;

// Generated string properties of Nat64 (64/66/67) and Text (74/76).
// Numeric text lives in this object. Text attributes borrow the graph.
// A serialized null string is distinct from an allocated empty string.
struct ScalarAttribute {
  Id owner = none, class_name = none;
  ScalarField field = ScalarField::none;
  uint32_t flags = 0; // unmodified wire flags
  bool internal() const noexcept { return (flags & 0x20000u) != 0; }
  bool stable_id() const noexcept {
    return field == ScalarField::nat64_value && (flags & 0x01000000u);
  }
  uint64_t number = 0; // exact bits, Nat64 only
  bool hexadecimal = false;
  std::string_view property_key() const noexcept;
  std::optional<std::string_view> text() const & noexcept;
  std::optional<std::string_view> text() const && = delete;

private:
  std::optional<std::string_view> stored_;
  std::array<char, 20> digits_{};
  uint8_t length_ = 0;
  friend std::optional<ScalarAttribute> scalar_attribute(
      const ObjectGraph &, Id, uint32_t, MetadataRegistry);
};
// Returns nullopt for unrelated objects, including legacy binary proxies.
std::optional<ScalarAttribute> scalar_attribute(const ObjectGraph &, Id owner,
                                                uint32_t source_version,
                                                MetadataRegistry profile);
std::optional<ScalarAttribute> scalar_attribute(const ObjectGraph &&, Id,
                                                uint32_t, MetadataRegistry) = delete;

// Name views and direct payloads borrow the graph. A legacy text proxy owns
// its converted bytes. The underlying Object is always left unchanged.
struct BinaryAttribute {
  Id owner = none, class_name = none;
  std::optional<std::string_view> display_name, internal_name;
  bool text_proxy = false;
  std::span<const uint8_t> stored;
  std::vector<uint8_t> decoded;
  std::span<const uint8_t> bytes() const & noexcept {
    if (text_proxy)
      return decoded;
    return stored;
  }
  std::span<const uint8_t> bytes() const && = delete;
};
// Returns nullopt for unrelated objects. A malformed proxy or an exceeded
// output budget throws Error. Supply the source's container version.
std::optional<BinaryAttribute> binary_attribute(const ObjectGraph &, Id owner,
                                                uint32_t version,
                                                uint64_t max_bytes = 0xa00000);
std::optional<BinaryAttribute> binary_attribute(const ObjectGraph &&, Id,
                                                uint32_t,
                                                uint64_t = 0xa00000) = delete;

// Inspect page references on one hierarchy object without expanding paths.
// A page boundary inside a node is noncanonical. The reader preserves those
// references for inspection, but a native page loader can reject the node.
struct PropertyPageStatus {
  Id first_graph = none, last_graph = none;
  size_t slots = 0, missing = 0, non_attributes = 0, unverified = 0;
  bool split = false;
  size_t unavailable = 0; // subset of missing whose pages could not be read
};
PropertyPageStatus property_page_status(const Model &, Id owner);
// One position in the page root array. owner is an object ID in graph 1,
// attribute indexes that object's attributes (including inline entries).
struct PropertySlot {
  Id owner = none, attribute = none;
};
// Built on demand. Shared paths do not repeat slots. Serialized nulls,
// duplicate roots and unavailable pages retain their original positions.
class PropertySlotIndex {
  std::vector<PropertySlot> slots_;
  std::vector<size_t> offsets_;

public:
  explicit PropertySlotIndex(const Model &, uint64_t max_slots = 20000000);
  std::span<const PropertySlot> slots(Id graph) const &;
  std::span<const PropertySlot> slots(Id) const && = delete;
};
// Each entry is a distinct type-92 object in one model. A matching block
// has the same publication body, not necessarily the same owner or header.
struct PublicationRecord {
  Reference attribute;
  struct Owner {
    Reference object;
    Id attribute_ordinal = none;
    std::vector<Id> paths;
  };
  std::vector<Owner> owners;
  std::vector<Id> matching_blocks; // ProductData indices, in directory order
};
struct PublicationIndex {
  bool products_loaded = false;
  std::vector<Id> blocks; // file-level and exact model prefix, all statuses
  std::vector<PublicationRecord> records;
};
// The budget counts blocks, records, matching pairs, owner edges and paths.
// Only decoded blocks participate in comparison. No active record is inferred.
PublicationIndex publication_index(const Scene &, Id model,
                                   uint64_t max_entries = 20000000);
} // namespace nwd
