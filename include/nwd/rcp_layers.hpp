#pragma once
#include "reader.hpp"

namespace nwd {
struct RcpLayerCacheItem {
  Id container = none, xml_node = none;
  std::optional<std::string_view> uuid, point_cloud_uuid, crc;
  std::optional<std::array<uint8_t, 16>> cache_guid, scan_guid;
  std::optional<uint32_t> checksum;
  RcpScanMatch scan;
  bool duplicate_cache = false, duplicate_scan = false;
  std::string filename() const;
};

// Views refer to the original project. Includes incomplete and duplicate XML
// entries.
std::vector<RcpLayerCacheItem> rcp_layer_caches(const RcpProjectReader &,
                                                uint64_t max_items = 1000000);
struct RcpLayerCacheOptions {
  uint64_t max_bytes = 8ull << 30, max_voxels = 1000000,
           max_voxel_bytes = 128ull << 20;
};
struct RcpLayerRecord {
  uint64_t offset = 0;
  uint32_t points = 0, validity_words = 0;
  uint64_t validity_bytes = 0, layer_bytes = 0;
};
struct RcpPointLayers {
  std::vector<uint8_t> validity, layers;
  // Invalidated points keep their raw byte but have no effective layer.
  std::optional<uint8_t> layer(Id point) const;
};
// An ADVLC100 sidecar. The raw constructor checks record alignment against
// the supplied scan. Use open_rcp_layer_cache for project identity and CRC.
class RcpLayerCache {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  RcpLayerCache(const std::filesystem::path &, const RcsReader &,
                RcpLayerCacheOptions = {});
  std::span<const RcpLayerRecord> records() const noexcept;
  std::span<const uint8_t> raw() const noexcept;
  uint32_t checksum() const;
  RcpPointLayers decode(Id voxel) const;
};
// item_node is the XML ID, not the vector position. A file may be supplied
// explicitly, or give one or more directories to search by cache UUID.
RcpLayerCache open_rcp_layer_cache(const RcpProjectReader &, Id item_node,
                                   const std::filesystem::path &file,
                                   RcpLayerCacheOptions = {});
RcpLayerCache
find_rcp_layer_cache(const RcpProjectReader &, Id item_node,
                     std::span<const std::filesystem::path> directories = {},
                     RcpLayerCacheOptions = {});

using RcpField = std::optional<std::string_view>;
struct RcpLayerLink {
  RcpIdentityLinkStatus status = RcpIdentityLinkStatus::missing_id;
  Id region_layer =
      none; // index into project.region_layers(), retains removed layers
};
enum class RcpFilterResult { inside, outside, partial, unknown };
struct RcpOperationNode {
  enum class Operation { filter, unite, subtract, intersect, unknown };
  Operation meaning() const noexcept;
  static RcpFilterResult apply(Operation, RcpFilterResult left,
                               RcpFilterResult right) noexcept;
  RcpFilterResult combine(RcpFilterResult left,
                          RcpFilterResult right) const noexcept;
  enum class Side { root, left, right };
  Id xml_node = none, tree = none, parent = none;
  Side side = Side::root;
  RcpField leaf, operation;
  std::vector<Id> left, right; // node indices, keep duplicate children
  std::vector<Id> filters;     // ImpFilter XML IDs
  std::vector<Id>
      selections; // direct selection indices, excluding nested items
};
struct RcpOperationTree {
  Id xml_node = none, owner_node = none, region_layer = none;
  Id first = 0, count = 0; // contiguous preorder range in nodes
  bool deletion = false;
  std::vector<Id> roots; // indices in nodes
};
struct RcpSelection {
  enum class Kind {
    rectangle,
    lasso,
    cylinder,
    plane,
    multi_plane,
    octree,
    sphere,
    multi
  };
  Kind kind = Kind::rectangle;
  Id xml_node = none, container = none, parent = none, operation_node = none,
     clip = none;
  RcpField order, volume_type, num_volumes, num_spheres;
  Id geometry_filter = none; // XML node
  RcpField filter_order, filter_id;
  std::vector<Id> properties, shapes; // indices in the respective arrays
  std::vector<Id> plane_groups;
  enum class OrderStatus {
    not_composite,
    ordered,
    missing_list,
    duplicate_list,
    unknown_child,
    missing_order,
    invalid_order,
    duplicate_order
  };
  OrderStatus order_status = OrderStatus::not_composite;
  Id list_node = none, subtree_count = 1;
  // Ready to use only when order_status == ordered. XML order stays in
  // the index's selections array even for invalid or repeated orders.
  std::vector<Id> ordered_children;
  RcpOperationNode::Operation child_operation =
      RcpOperationNode::Operation::unknown;
};
struct RcpSelectionProperties {
  Id xml_node = none, selection = none;
  RcpField type, id, source, inverted, layer_index;
  RcpLayerLink layer;
  RcpProjectVector3 minimum, maximum;
  Id bounds = none, limit_planes = none, tree_lists = none;
  RcpProjectVector3 offset;
  std::array<RcpField, 16> transform{}; // m11, m12, ... m44
  RcpField limit_enabled, coordinate_system_changed, coordinate_system,
      vertical_coordinate_system;
  Id coordinate_node = none, global_transform = none, clip_filters = none;
  std::vector<Id> scans, clip_sets, plane_groups;
};
struct RcpSelectionShape {
  enum class Kind { cylinder, plane, octree, sphere, volume, face };
  Kind kind = Kind::face;
  Id xml_node = none, selection = none, clip = none, volume = none,
     points_node = none;
  // volume is the containing volume shape index for a face.
  RcpField index, planes_index, radius, plane_distance, distance, size,
      max_depth, element_count, data;
  std::array<RcpField, 3> xyz{},
      direction{};           // center, normal, octree minimum or XYZ
  Id plane_group = none;     // face -> plane_groups
  std::vector<Id> positions; // volume -> volume_positions
};
struct RcpPlaneGroup {
  enum class Kind { selection, volume, common_limit, clip_limit };
  Kind kind = Kind::selection;
  Id xml_node = none, owner_node = none;
  Id selection = none, clip = none, volume = none;
  RcpField index, volume_type;
  std::vector<Id> faces; // indices into shapes in XML order
};
struct RcpVolumePosition {
  Id xml_node = none, points_node = none, volume = none;
  std::array<RcpField, 3> xyz{};
  RcpField endpoint_type;
  enum class Endpoint { coordinate = 1, cylinder = 2, unknown = 0 };
  Endpoint endpoint() const noexcept {
    if (!endpoint_type || *endpoint_type == "ENDPOINT_TYPE_COORD")
      return Endpoint::coordinate;
    return *endpoint_type == "ENDPOINT_TYPE_CYLINDER" ? Endpoint::cylinder
                                                      : Endpoint::unknown;
  }
};
struct RcpClipSet {
  Id xml_node = none, owner_node = none, properties = none;
  RcpField operation_flag;
  std::vector<Id> clips;
};
struct RcpClipGeometryFilter {
  Id xml_node = none, clip = none;
  RcpField order, id;
  std::vector<Id> selections;
};
struct RcpClipLimit {
  Id xml_node = none, clip = none;
  RcpField volume_type;
  std::vector<Id> plane_groups;
};
struct RcpClipNode {
  Id xml_node = none, filters = none;
  RcpField guid, outside;
  std::vector<Id> plane_groups;
  Id set = none;
  std::vector<Id> scans, geometry_filters, limits;
};
struct RcpSelectionScan {
  Id xml_node = none, selection = none, clip = none;
  RcpField index, file_id;
  RcpScanMatch scan; // only when FileId parses as a scan GUID
  Id properties = none, visible_node = none;
  RcpField visible;
  RcpProjectVector3 position, rotation, scale;
};
// Retains the project for all borrowed field strings. Array links use indices,
// with none for unavailable links. XML IDs are kept separately for raw access.
struct RcpSelectionIndex {
  RcpProjectReader project;
  std::array<RcpLayerLink, 128> layers{};
  std::vector<RcpOperationTree> trees;
  std::vector<RcpOperationNode> nodes;
  std::vector<RcpClipNode> clips;
  std::vector<RcpSelection> selections;
  std::vector<RcpSelectionProperties> properties;
  std::vector<RcpSelectionShape> shapes;
  std::vector<RcpSelectionScan> scans;
  std::vector<RcpPlaneGroup> plane_groups;
  std::vector<RcpVolumePosition> volume_positions;
  std::vector<RcpClipSet> clip_sets;
  std::vector<RcpClipGeometryFilter> geometry_filters;
  std::vector<RcpClipLimit> clip_limits;
  // Both spans use indices relative to trees[tree].first. Only leaf inputs
  // are read. Use disjoint spans or the same span for in-place reduction.
  RcpFilterResult evaluate(Id tree, std::span<const RcpFilterResult> leaves,
                           std::span<RcpFilterResult> scratch) const;
  // Evaluate nested MultiSelection results in SelectionOrder. Spans
  // start at selection and cover its subtree_count entries in XML order.
  // Interleaved attached clip selections are skipped in both spans.
  // Use disjoint spans or the same span for in-place reduction.
  RcpFilterResult evaluate_selection(Id selection,
                                     std::span<const RcpFilterResult> leaves,
                                     std::span<RcpFilterResult> scratch) const;
  explicit RcpSelectionIndex(const RcpProjectReader &,
                             uint64_t max_records = 1000000);
};
} // namespace nwd
