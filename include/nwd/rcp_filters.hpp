#pragma once
#include "rcp_geometry.hpp"

namespace nwd {
// Saved poses in column-major form. These do not apply any offsets or
// transform a query implicitly.
std::array<double, 16> rcp_selection_scan_matrix(const RcpSelectionScan &);
std::array<double, 16>
rcp_selection_global_matrix(const RcpSelectionProperties &);

// Test just TreeLists against a runtime. No geometry or plane decoding.
RcpFilterResult rcp_selection_scan_status(const RcpSelectionIndex &,
                                          Id properties, Id runtime);

struct RcpClipStage {
  Id clip, geometry_filter, selection, limit, plane_group;
  RcpOperationNode::Operation operation;
};
// Stages are in execution order. Each ClipNode has its own accumulator.
class RcpClipSetFilter {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpClipSetFilter(const RcpSelectionIndex &, Id clip_set);
  std::span<const RcpClipStage> stages() const noexcept;
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};

// Immutable shared constraints in selection coordinates. Pass a runtime index
// to check TreeLists, or none for a query without a scan. Does not interpret
// Inverted. Can also be applied independently to a composite's result.
class RcpSelectionConstraints {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpSelectionConstraints(const RcpSelectionIndex &, Id properties,
                          Id runtime = none);
  RcpFilterResult scan_status() const noexcept;
  std::span<const RcpSelectionPlane> planes() const noexcept;
  const RcpClipSetFilter *clips() const noexcept;
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};

// One leaf plus its saved constraints. A missing CommonProperties element
// leaves the geometry unrestricted only when no runtime was requested.
class RcpSelectionFilter {
  RcpSelectionGeometry geometry_;
  std::optional<RcpSelectionConstraints> constraints_;

public:
  RcpSelectionFilter(const RcpSelectionIndex &, Id selection, Id runtime = none,
                     RcpOctreeOptions = {});
  const RcpSelectionGeometry &geometry() const noexcept { return geometry_; }
  const RcpSelectionConstraints *constraints() const noexcept {
    return constraints_ ? &*constraints_ : nullptr;
  }
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};
} // namespace nwd
