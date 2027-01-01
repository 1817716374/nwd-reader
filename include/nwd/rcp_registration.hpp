#pragma once
#include "rcp_annotations.hpp"

namespace nwd {
// Stored scan coordinates. Axes are columns of the row-major rotation.
struct RcpOrientedBox {
  RcpSelectionPoint center{}, size{}, minimum{}, maximum{};
  std::array<double, 9> rotation{};
  // Local signs +++, +-+, -++, --+, ++-, +--, -+-, ---.
  std::array<RcpSelectionPoint, 8> corners{};
  bool contains(RcpSelectionPoint point) const noexcept;
};
// Column-major affine placement for a ShotInfo original transform or an
// asset frame. For OrientedBoundingBox use RcpRegistrationShot::box instead.
std::array<double, 16> rcp_placement_matrix(const RcpSavedTransform &);
struct RcpImportColumn {
  Id xml_node = none;
  std::optional<int32_t> index;
};
struct RcpScanImport {
  Id xml_node = none, text_node = none, filter_node = none,
     advanced_node = none;
  std::optional<double> unit_scale, range_min, range_max, intensity_min,
      intensity_max;
  std::optional<int32_t> skip_lines, density;
  RcpField separator, import_columns, noise_level, up_direction, original_cs,
      target_cs, original_vcs, target_vcs;
  std::vector<RcpImportColumn> columns;
};
struct RcpRegistrationLink {
  RcpIdentityLinkStatus status = RcpIdentityLinkStatus::missing_id;
  Id index = none;
};
struct RcpRegistrationShot {
  Id xml_node = none, box_node = none;
  RcpRegistrationLink group;
  std::optional<bool> has_rgb, has_intensity;
  RcpField scale_adjustment, shot_guid, shot_version, thumbnail_guid,
      thumbnail_version, header_guid, header_version, hash;
  std::optional<RcpSavedTransform> transform, box_transform;
  std::optional<RcpOrientedBox> box;
  std::optional<RcpScanImport> settings;
};
struct RcpLaserRegistration {
  Id xml_node = none;
  std::optional<bool> registered, bundle_adjusted;
  RcpField level, status;
  std::optional<double> overlap, quality, orthonormality, adjustment_residual;
};
struct RcpRegistrationGroup {
  Id xml_node = none, parent = none;
  RcpField id, name;
  RcpRegistrationLink shot;
  std::optional<RcpSavedTransform> transform;
  std::optional<RcpLaserRegistration> laser;
};
struct RcpRegistrationMap {
  Id xml_node = none, group = none,
     bounds_node = none; // none for a project map
  RcpField id, name, guid, version;
  std::optional<RcpSavedTransform> transform;
  // Stored min XYZ, max XYZ. Inverted ranges are retained.
  std::optional<std::array<double, 6>> bounds;
};
struct RcpRegistrationPair {
  Id xml_node = none;
  std::optional<int32_t> left_id, right_id;
};
struct RcpMatchingScan {
  Id xml_node = none, metrics_node = none;
  std::optional<int32_t> status, match, no_match;
  std::optional<double> weight, overlap, balance, quality;
  std::optional<RcpSavedTransform> transform;
  std::vector<RcpRegistrationPair> pairs;
};
struct RcpPairMatchResult {
  Id xml_node = none, map_node = none;
  std::vector<RcpRegistrationPair> pairs;
  std::vector<RcpMatchingScan> scans;
};
struct RcpRegistrationProject {
  Id xml_node = none, auto_registration_node = none;
  RcpField version, app, path, cache;
  std::optional<int32_t> phase;
};
class RcpRegistrationIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpRegistrationIndex(const RcpProjectDocument &,
                                uint64_t max_records = 1000000);
  const RcpProjectDocument &document() const noexcept;
  const RcpRegistrationProject &project() const noexcept;
  // Parallel to document().shots(). Group links refer to this index's groups().
  std::span<const RcpRegistrationShot> shots() const noexcept;
  // All GroupInfo levels in XML order, including root groups.
  std::span<const RcpRegistrationGroup> groups() const noexcept;
  std::span<const RcpRegistrationMap> maps() const noexcept;
  std::span<const RcpPairMatchResult> matches() const noexcept;
  std::span<const RcpViewIssue> issues() const noexcept;
};
} // namespace nwd
