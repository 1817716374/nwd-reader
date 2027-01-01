#pragma once
#include "rcp_views.hpp"

namespace nwd {
using RcpAnnotationGuid = std::array<uint8_t, 16>;
enum class RcpAnnotationKind {
  note,
  distance,
  single_point,
  angle,
  note_25d,
  distance_25d,
  angle_25d,
  advanced,
  pick,
  markup,
  attached_project,
  unknown
};
struct RcpAnnotationLink {
  RcpIdentityLinkStatus status = RcpIdentityLinkStatus::missing_id;
  Id index = none; // target array depends on the relation
};
struct RcpAnnotationRef {
  Id xml_node = none;
  RcpField value;
  std::optional<RcpAnnotationGuid> guid;
};
struct RcpAnnotationRelation : RcpAnnotationRef {
  RcpAnnotationLink target;
};
struct RcpAnnotationScan : RcpAnnotationRef {
  // Independent GUID matches. A shot ID and its runtime PCPid may differ.
  RcpScanMatch match;
  RcpAnnotationLink shot; // project().shots(), by ShotInfo/@id
};
struct RcpSavedTransform {
  Id xml_node = none;
  std::optional<int32_t> type;
  std::optional<RcpSelectionPoint> translation, scale;
  std::optional<std::array<double, 9>> rotation; // row major
};
// Read one tform element. Components absent in the file remain unset.
// Duplicate components or incomplete/non-finite values throw Error.
RcpSavedTransform rcp_saved_transform(const RcpProjectDocument &, Id xml_node);

struct RcpAnnotationInfo {
  Id xml_node = none;
  RcpAnnotationRef id;
  RcpField title, description;
  std::optional<RcpSelectionPoint> source;
  RcpAnnotationScan local_scan;
  std::optional<RcpSavedTransform> local_transform;
  std::vector<RcpAnnotationRef> attachments, tags;
};
struct RcpAnnotationCylinder {
  Id xml_node = none, cylinder_node = none, quality_node = none;
  RcpField snap_mode, quality_preview_uuid;
  std::optional<double> radius, length;
  std::optional<RcpSelectionPoint> center, axis;
  std::optional<double> mean_distance_deviation, standard_distance_deviation,
      mean_angle_deviation, standard_angle_deviation, coverage;
};
struct RcpAnnotationPosition {
  Id xml_node = none;
  std::optional<RcpSelectionPoint> xyz;
  RcpField endpoint_type;
  std::optional<RcpAnnotationCylinder> cylinder;
};
struct RcpAnnotationPick {
  Id xml_node = none, node_25d = none, angle_node = none;
  std::optional<RcpSelectionPoint> xyz, xyz_25d;
  std::optional<std::array<double, 2>> angle;
  RcpAnnotationPosition position;
};
struct RcpAnnotationSnap {
  Id xml_node = none, frame_node = none, fixed_node = none;
  RcpField direction, resolution_mode;
  std::optional<RcpSelectionPoint> coordinate;
  std::optional<int32_t> global;
  std::optional<std::array<double, 9>> fixed_rotation;
};
struct RcpMarkupMesh {
  // Keep slots for malformed entries. Stored V1/V2/V3 are never shifted.
  std::vector<std::optional<RcpSelectionPoint>> vertices, normals;
  std::vector<std::optional<std::array<int32_t, 3>>> triangles;
};
struct RcpAnnotation {
  Id xml_node = none;
  RcpAnnotationKind kind = RcpAnnotationKind::unknown;
  RcpAnnotationRef guid;
  RcpAnnotationInfo info;
  RcpAnnotationRelation related_3d, related_25d;
  RcpAnnotationScan scan;
  RcpField name, text, description, path, relative_path;
  std::optional<int32_t> visible, precision, units, source, converted, style;
  std::optional<RcpSelectionPoint> text_rgb, line_rgb, fill_rgb, normal1,
      normal2;
  RcpAnnotationPosition position;
  std::optional<std::array<double, 2>> angle;
  std::vector<RcpAnnotationPick>
      picks; // original Pick1..3 slots through last present
  std::optional<RcpAnnotationSnap> snap;
  std::optional<RcpMarkupMesh> mesh;
};
struct RcpAnnotationVisibility {
  Id xml_node = none;
  bool complete = true;
  std::vector<RcpAnnotationRelation> entries;
};
struct RcpView25D {
  Id xml_node = none;
  RcpField id, title;
  RcpAnnotationScan scan;
  std::optional<RcpSelectionPoint> direction;
  std::optional<double> fov;
  std::optional<int32_t> color_mode;
  RcpAnnotationVisibility visible_annotations;
};
struct RcpNavigatorView25D {
  Id xml_node = none, parent_group = none; // navigator_view_groups()
  RcpField id, title;
  RcpAnnotationLink saved_view;
};
struct RcpAnnotationUse {
  Id annotation = none, slot = none; // index in info.tags or info.attachments
};
struct RcpComment {
  Id xml_node = none, parent_node = none, annotation = none;
  RcpField id, user, user_id, text, time_created, time_published;
  std::optional<int32_t> original_post, published;
};
struct RcpCommentField {
  enum class Kind { comment_id, has_unread_items, is_resolved, reply_count };
  Id xml_node = none, parent_node = none, annotation = none;
  Kind kind = Kind::comment_id;
  RcpField value;
  std::optional<int32_t> integer;
  RcpAnnotationLink
      comment; // exact CommentId -> comments(), no thread inference
};
struct RcpAnnotationDisplay {
  Id xml_node = none;
  std::optional<int32_t> measurements, notes, tags;
};
// Retains the project and all string views. No attachment or path is opened.
class RcpAnnotationIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpAnnotationIndex(const RcpProjectReader &,
                              uint64_t max_records = 1000000,
                              uint32_t max_annotations = 100000);
  const RcpProjectReader &project() const noexcept;
  const RcpAnnotationDisplay &display() const noexcept;
  std::span<const RcpAnnotation> annotations() const noexcept;
  std::span<const RcpView25D> views_25d() const noexcept;
  std::span<const RcpNavigatorView25D> navigator_25d() const noexcept;
  RcpAnnotationLink find(const RcpAnnotationGuid &) const noexcept;
  // Per-occurrence lookups, retaining the original slot even on repeated IDs.
  std::span<const RcpAnnotationUse>
  tag_uses(const RcpAnnotationGuid &) const noexcept;
  std::span<const RcpAnnotationUse>
  attachment_uses(const RcpAnnotationGuid &) const noexcept;
  std::span<const RcpComment> comments() const noexcept;
  std::span<const RcpCommentField> comment_fields() const noexcept;
  RcpAnnotationLink find_comment(std::string_view id) const noexcept;
  const RcpAnnotationVisibility &visible_annotations(Id saved_view) const;
  const RcpAnnotationVisibility &
  visible_annotations(const RcpSavedViewQuery &) const;
  std::span<const RcpViewIssue> issues() const noexcept;
};
} // namespace nwd
