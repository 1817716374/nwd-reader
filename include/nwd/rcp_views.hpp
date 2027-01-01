#pragma once
#include "rcp_regions.hpp"

namespace nwd {
struct RcpViewCamera {
  std::optional<RcpSelectionPoint> eye, center, up;
  // Stored full angle. No implicit fallback from ActiveViewport.
  std::optional<double> fov_radians;
  std::optional<int32_t> color_mode, point_size, lighting_sides, shading_mode,
      edge_lighting_mode;
  std::optional<bool> parallel;
};
struct RcpViewIssue {
  Id xml_node = none;
  std::string message;
};
struct RcpViewVisibility {
  enum class Source { absent, saved, unresolved };
  Source source = Source::absent;
  Id xml_node = none; // Status node, or the container for structural errors
  std::optional<bool> visible;
};
struct RcpViewAnnotation {
  Id xml_node = none;
  std::optional<std::array<uint8_t, 16>> guid;
};
struct RcpViewClassification {
  Id xml_node = none;
  std::optional<int32_t> value;
};
struct RcpViewColor {
  Id xml_node = none;
  std::optional<std::array<double, 4>> rgba;
};
// Six ordered quads, either a project LimitBoxes/LimitBox with six Face
// elements or a flat saved ViewState/LimitBox. Geometry in file coordinates.
// Queries are independent of Visible and FirstTime.
class RcpLimitBox {
  Id node_ = none;
  std::array<RcpSelectionPoint, 24> vertices_{};
  std::array<RcpSelectionPlane, 6> planes_{};
  std::optional<bool> visible_, first_time_;

public:
  RcpLimitBox(const RcpProjectDocument &, Id limit_box_xml_node);
  Id xml_node() const noexcept { return node_; }
  std::optional<bool> visible() const noexcept { return visible_; }
  std::optional<bool> first_time() const noexcept { return first_time_; }
  const auto &vertices() const noexcept { return vertices_; }
  const auto &planes() const noexcept { return planes_; }
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  // Conservative face tests. Partial includes possible overlap.
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};
enum class RcpViewFallback { unknown, project };

// An immutable projection of one ViewStates/ViewState. Identity lookups
// refer to this document, not display names or scan order in the view.
class RcpSavedViewQuery {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpSavedViewQuery(const RcpSelectionIndex &, Id saved_view,
                    uint64_t max_records = 1000000);
  const RcpProjectDocument &document() const noexcept;
  const RcpProjectSavedView &view() const noexcept;
  Id index() const noexcept;
  const RcpViewCamera &camera() const noexcept;
  std::span<const RcpViewIssue> issues() const noexcept;
  std::span<const RcpViewColor> gradient() const noexcept;
  std::span<const RcpViewAnnotation> visible_annotations() const noexcept;
  std::span<const RcpViewClassification>
  hidden_classifications() const noexcept;
  std::span<const std::optional<RcpSelectionPoint>>
  limit_vertices() const noexcept;
  std::optional<bool> regions_isolated() const noexcept;
  RcpViewVisibility scan(Id scan_index) const;
  RcpViewVisibility runtime(Id runtime_index) const;
  RcpViewVisibility layer(Id region_layer_index) const;
  const RcpLimitBox *limit_box() const noexcept;
  Id clip_set() const noexcept;
  const RcpClipSetFilter *clips() const noexcept;
  // Applies only the saved region flags to an existing query from the
  // same document. Choose the policy for absent entries explicitly.
  std::optional<bool> region_hidden(const RcpRegionQuery &, RcpSelectionPoint,
                                    RcpViewFallback) const;
};
} // namespace nwd
