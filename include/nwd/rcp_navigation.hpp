#pragma once
#include "rcp_views.hpp"

namespace nwd {
struct RcpNavigatorRegionGroup {
  Id xml_node = none, parent_group = none;
  RcpField id, title, visible, isolate_visible;
};
struct RcpNavigatorRegion {
  Id xml_node = none, parent_group = none;
  RcpField id, title, visible, isolate_visible;
  bool default_region = false;
  std::optional<int32_t> index;
  // Index -1 selects DefaultLayer. Nonnegative indices select RegionArray
  // entries by position. Layer/@Index is an independent stored number.
  RcpLayerLink by_index, by_id, layer;
};
struct RcpRegionCode {
  enum class Source {
    unresolved,
    default_layer,
    user_layer,
    removed,
    deleted,
    outside_array
  };
  Source source = Source::unresolved;
  Id layer = none;            // original layer in document().region_layers()
  Id visibility_layer = none; // default layer for removed entries
  std::optional<bool> visible;
};
class RcpRegionNavigator {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpRegionNavigator(const RcpProjectDocument &,
                              uint64_t max_records = 1000000);
  const RcpProjectDocument &document() const noexcept;
  std::span<const RcpNavigatorRegionGroup> groups() const noexcept;
  std::span<const RcpNavigatorRegion> regions() const noexcept;
  std::optional<bool> isolated() const noexcept;
  // All occurrences with a resolved layer, including repeated entries.
  std::span<const Id> occurrences(Id region_layer) const;
  RcpLayerLink layer_at(int32_t navigator_index) const noexcept;
  // Region visibility only. These lookups do not decode or filter points.
  using CodeTable = std::array<RcpRegionCode, 128>;
  RcpRegionCode code(Id region_code) const;
  CodeTable codes() const noexcept;
  CodeTable codes(const RcpSavedViewQuery &, RcpViewFallback) const;
  RcpRegionCode code(Id region_code, const RcpSavedViewQuery &,
                     RcpViewFallback) const;
  RcpViewVisibility saved_visibility(Id region,
                                     const RcpSavedViewQuery &) const;
  std::span<const RcpViewIssue> issues() const noexcept;
};
} // namespace nwd
