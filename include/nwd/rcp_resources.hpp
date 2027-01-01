#pragma once
#include "rcp_annotations.hpp"

namespace nwd {
struct RcpSaveInformation {
  Id xml_node = none;
  RcpField application, application_version, timestamp, user_id;
  std::optional<int32_t> count;
};
struct RcpProjectMetadata {
  Id xml_node = none;
  RcpField file_version;
  std::array<std::optional<int32_t>, 3> version{}, oldest_reader{};
  std::optional<int32_t> show_mirror_ball, scans_isolated;
  std::vector<RcpSaveInformation> saves;
};
struct RcpPublishInfo {
  Id xml_node = none;
  RcpField project_file_id, parent_folder_id, cloud_file_path,
      cloud_folder_path, user_id, last_modified_date;
  std::optional<bool> success;
};
struct RcpVirtualScan {
  Id xml_node = none, camera_node = none;
  RcpAnnotationRef id;
  RcpField name, cloud_id, cloud_version;
  std::optional<RcpSelectionPoint> center, up, eye;
  RcpAnnotationLink navigator; // project().project().scans()
};
struct RcpAttachment {
  enum class Type { unknown, image, pdf, binary };
  Id xml_node = none;
  RcpAnnotationRef uuid;
  Type type = Type::unknown;
  RcpField saved_type, source_path, project_path, project_relative_path,
      cloud_id, cloud_version;
};
struct RcpAssetFrame {
  Id xml_node = none;
  std::optional<RcpSavedTransform> transform;
  // Columns X and Z are the saved frame directions after scale.
  std::optional<std::array<double, 16>> matrix;
};
struct RcpAssetPoint {
  Id xml_node = none;
  std::optional<RcpSelectionPoint> position;
};
struct RcpAsset {
  Id xml_node = none, collection_node = none;
  RcpAnnotationRef id;
  RcpField name;
  RcpAssetFrame bounding_box, landing_plane;
  std::optional<RcpSelectionPoint>
      size; // explicit sizeX/Y/Z, separate from tform/S
  std::vector<RcpAssetPoint> attachment_points;
};
enum class RcpImageRole { preview, screenshot };
struct RcpImageMember {
  enum class Status {
    absent,
    missing,
    ambiguous,
    size_mismatch,
    unique,
    invalid
  };
  Status status = Status::absent;
  Id xml_node = none, entry = none;
  std::optional<int32_t> declared_size;
};
struct RcpEmbeddedImage {
  Id entry = none;
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> bytes; // original encoded file
};
// Read-only metadata, virtual panorama and attachment lookup. No external
// path or cloud identifier is opened. Archive images are loaded on request.
class RcpResourceIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpResourceIndex(const RcpProjectReader &,
                            uint64_t max_records = 1000000);
  const RcpProjectReader &project() const noexcept;
  const RcpProjectMetadata &metadata() const noexcept;
  std::span<const RcpPublishInfo> publications() const noexcept;
  std::span<const RcpVirtualScan> virtual_scans() const noexcept;
  std::span<const RcpAttachment> attachments() const noexcept;
  std::span<const RcpAsset> assets() const noexcept;
  RcpAnnotationLink find_asset(const RcpAnnotationGuid &) const noexcept;
  RcpAnnotationLink find_attachment(const RcpAnnotationGuid &) const noexcept;
  RcpAnnotationLink find_virtual_scan(const RcpAnnotationGuid &) const noexcept;
  RcpAnnotationLink navigator_virtual_scan(Id scan_index) const;
  const RcpImageMember &image(RcpImageRole) const;
  RcpEmbeddedImage read_image(RcpImageRole,
                              uint64_t max_bytes = 64ull << 20) const;
  std::span<const RcpViewIssue> issues() const noexcept;
};
} // namespace nwd
