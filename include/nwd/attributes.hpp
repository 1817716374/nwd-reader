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
};
PropertyPageStatus property_page_status(const Model &, Id owner);
} // namespace nwd
