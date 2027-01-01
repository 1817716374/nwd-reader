#pragma once
#include "rcp_views.hpp"
#include <bitset>

namespace nwd {
struct RcpClassificationDefinition {
  Id xml_node = none;
  std::optional<uint8_t> id;
  std::optional<std::string_view> name;
  std::optional<std::array<double, 3>> rgb;
  std::optional<bool> visible, locked;
};
struct RcpClassificationIssue {
  Id xml_node = none;
  std::string message;
};
// Shared project metadata. All definition rows retain their original order.
class RcpClassificationIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpClassificationIndex(const RcpProjectReader &,
                                  uint64_t max_records = 1000000);
  const RcpProjectReader &project() const noexcept;
  std::span<const RcpClassificationDefinition> definitions() const noexcept;
  const RcpClassificationDefinition *definition(uint8_t id) const noexcept;
  std::span<const RcpClassificationIssue> issues() const noexcept;
};
using RcpClassMask = std::bitset<256>;
struct RcpClassList {
  Id xml_node = none;
  std::optional<std::string_view> value;
  RcpClassMask ids;
  bool complete = true;
};
struct RcpClassificationTable {
  enum class Source { project, scan, unresolved };
  RcpClassList listed, removed;
  std::optional<RcpClassMask> bitmap; // verified RCS field 302, before deletion
  Source source = Source::project;
  std::optional<RcpClassMask> active;
  std::optional<bool> is_lidar;
  Id saved_view = none;
  RcpClassMask hidden; // explicit saved entries only
  bool hidden_complete = false;
};
struct RcpPointClassification {
  uint8_t id = 0;
  bool raw_deleted = false;
  std::optional<bool> class_deleted, region_deleted;
  // All three causes must be known false to rule out deletion.
  std::optional<bool> deleted() const noexcept;
};
// Raw voxel census. Total counts include points with the saved deletion bit.
// Project edits, regions and view settings do not affect these counts.
struct RcsClassificationCounts {
  std::array<uint32_t, 256> total{}, raw_deleted{};
};
RcsClassificationCounts rcs_classification_counts(const RcsReader &, Id voxel);

// One runtime occurrence. The optional view is read during construction only.
// Project lists remain available without a matching external scan.
class RcpClassificationScan {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpClassificationScan(const RcpClassificationIndex &, Id runtime,
                        const RcpSavedViewQuery *view = nullptr,
                        uint64_t max_records = 1000000);
  Id runtime() const noexcept;
  const RcpClassificationIndex &index() const noexcept;
  const RcpClassificationTable &table() const noexcept;
  const RcsReader *reader() const noexcept;
  std::span<const RcpClassificationIssue> issues() const noexcept;
  // Use raw points and region results from this occurrence only.
  RcpPointClassification
  classify(const RcsRawPoint &,
           const RcpPointRegion &region = {}) const noexcept;
  // Requires a unique GUID match. Optional regions must align with output.
  void points(Id voxel, Id first, std::span<RcpPointClassification> output,
              std::span<const RcpPointRegion> regions = {}) const;
};
} // namespace nwd
