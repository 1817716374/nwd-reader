#pragma once
#include "nwd/reader.hpp"

namespace nwd {
// Entry IDs address archive->entries(). XML IDs address the corresponding
// document's nodes(), never another page or a converted NWC model.
struct DwfxResource {
  std::string role, mime, href;
  Id entry = none, descriptor_node = none;
};
struct DwfxCommand {
  char op = 0;  // XPS command, case preserves absolute/relative coordinates
  Id first = 0; // index in values, one parameter group per command
  uint8_t count = 0;
};
struct DwfxRange {
  Id first = 0, count = 0;
  std::optional<bool> nonzero_fill;
};
struct DwfxVisual {
  enum class Kind { canvas, path, glyphs };
  Kind kind = Kind::canvas;
  Id node = none, parent = none; // FixedPage XML and parent visual
  std::array<double, 6> to_page{1, 0, 0, 1, 0, 0};
  bool transform_known = true;
  DwfxRange data, clip;
  Id font_entry = none, image_entry = none;
  std::vector<Id> sync; // W2X RenditionSync XML nodes, exact refName
};
struct DwfxInstance {
  Id node = none, definition = none; // object definition XML
  std::vector<Id> properties;
  std::optional<std::array<uint8_t, 16>>
      guid; // saved property, native byte order
  enum class Identity { unavailable, property, compact_object, object_uuid };
  Identity identity = Identity::unavailable;
  std::optional<std::array<uint8_t, 16>> derived_guid;
  std::optional<std::array<uint8_t, 16>> effective_guid() const noexcept {
    return guid ? guid : derived_guid;
  }
};
struct DwfxObjectLink {
  Id sync = none, object_node = none; // W2X XML
  Id visual = none, instance = none;  // unique references only
};
struct DwfxCoordinate {
  enum class Kind { units, viewport };
  Kind kind = Kind::units;
  Id node = none, visual = none; // W2X XML, visual targeted by refName
  std::string name, label;
  std::optional<std::array<double, 16>> transform;
  // Viewport only. Input is centered paper space, output is in label units.
  // Equivalent up to homogeneous scale. Empty if the transform is unavailable.
  std::optional<PlotMeasureSpace> measure;
};
struct DwfxGlyphs {
  Id visual = none;
  std::array<double, 2> origin{};
  double em_size = 0;
  // UnicodeString, Indices and other run attributes live on the XML node.
  bool metrics_known = false;
};
// Each change is retained in the XML tree. Visual IDs point into visuals,
// object_link indexes object_links. Other state IDs index extension nodes.
// Object state is carried only between siblings in an ordered canvas.
struct DwfxRendition {
  Id object_link = none, viewport = none, layer = none;
  Id font = none, text_align = none, line_weight = none, line_style = none,
     url = none;
  bool inherited_object = false;
  Id viewport_coordinate = none; // sheet.coordinates, distinct from the XML ID
};
struct DwfxAnnotation {
  enum class Kind {
    named_view,
    contour_set,
    polygon,
    ellipse,
    text,
    image,
    other
  };
  Kind kind = Kind::other;
  Id node = none, visual = none;
  std::optional<std::array<double, 4>> area;
  std::optional<std::array<double, 2>> center, start_point;
  std::optional<uint32_t> contours, count, start, end, width, height, format;
  Id entry = none; // image member
};
struct DwfxViewportData {
  Id entry = none;
  std::string file, view; // saved strings only, never opened
  std::optional<double> scale;
  std::optional<std::array<double, 3>> origin;
};
// One record per URL Item in a W2X RenditionSync. Index-only items
// reuse a preceding unambiguous definition within this sheet.
struct DwfxSheet;
struct DwfxHyperlink {
  enum class Status { unresolved, ambiguous, external, section };
  Id visual = none, item = none, definition = none; // W2X XML item/definition
  Id section = none; // destination manifest XML node
  Status status = Status::unresolved;
  std::string_view address(const DwfxSheet &) const;
  std::string_view view_name(const DwfxSheet &) const;
};
struct DwfxSheet {
  std::shared_ptr<const RcpReader> archive;
  std::string id, title, paper_units;
  std::array<double, 2> paper_size{}, page_size{};
  std::optional<std::array<double, 4>> paper_clip;
  std::optional<std::array<double, 16>> graphic_transform;
  Id manifest_entry = none, section = none, descriptor_entry = none,
     page_entry = none;
  std::optional<RcpXmlDocument> manifest, descriptor, page, extension, objects,
      dictionary;
  std::vector<DwfxResource> resources;
  std::vector<DwfxVisual> visuals;
  std::vector<DwfxCommand> commands;
  std::vector<double> values;
  std::vector<DwfxInstance> instances;
  std::vector<DwfxCoordinate> coordinates;
  std::vector<DwfxGlyphs> glyphs;
  std::vector<DwfxObjectLink> object_links;
  std::vector<std::string> issues;
  std::vector<DwfxRendition> renditions; // parallel to visuals
  std::vector<DwfxAnnotation> annotations;
  std::vector<DwfxViewportData> viewport_data;
  std::vector<DwfxHyperlink> hyperlinks;
  const DwfxCoordinate *viewport_for(Id visual) const noexcept;
  // Local visual coordinates to paper coordinates, origin at sheet center,
  // positive Y up. No model or measurement scale is applied.
  std::optional<std::array<double, 2>>
  centered_paper_point(Id visual, std::array<double, 2> point) const noexcept;
};
// Absolute XPS path geometry in local visual coordinates. The corresponding
// command still gives access to the original operands and relative flags.
struct DwfxSegment {
  enum class Kind { move, line, quadratic, cubic, arc, close };
  Kind kind = Kind::move;
  Id command = none;
  std::array<double, 2> from{}, to{}, control1{}, control2{};
  // Arc endpoints use the XPS ellipse parameters without tessellation.
  std::array<double, 2> radii{};
  double rotation_degrees = 0;
  bool large_arc = false, sweep = false;
};
class DwfxPathCursor {
  Id index_, end_;
  std::span<const DwfxCommand> commands_;
  std::span<const double> values_;
  std::array<double, 2> pen_{}, start_{}, control_{};
  DwfxSegment::Kind previous_ = DwfxSegment::Kind::move;

public:
  // Borrows the command/value arrays. Use a whole visual.data or visual.clip
  // range so preceding relative moves and reflected controls are available.
  DwfxPathCursor(const DwfxSheet &, const DwfxRange &);
  bool next(DwfxSegment &);
};

// Optional ePlot projection. Indices are local to one DwfxSheet. A fragment
// spans complete source subpaths. Relative commands still use the preceding
// pen position within the visual. Draw orders are one-based and inclusive.
struct DwfxFragment {
  enum class Kind { stroke, contour_set, polygon, ellipse, image, text };
  Kind kind = Kind::stroke;
  Id visual = none, instance = none;
  Id first_command = 0, command_count = 0;
  Id first_order = none, last_order = none;
};
struct DwfxDrawSpan {
  Id first_order = none, last_order = none;
  Id fragment_count = 0; // fragments of an instance need not be contiguous
  // Compare only order bounds and count. Never tests identity or checksum
  // values.
  std::optional<bool> matches_layout(const NwfPath &) const noexcept;
};
struct DwfxLayout {
  enum class Status {
    projected,
    source_issues,
    ambiguous_annotation,
    unsupported_visual
  };
  Status status = Status::source_issues;
  Id problem_visual = none;
  std::vector<DwfxFragment> fragments; // page order, including unowned visuals
  std::vector<DwfxDrawSpan> instances; // parallel to sheet.instances
};
// All or nothing: missing visuals would shift every subsequent order.
// max_entries bounds the number of visuals, annotations, instances, commands
// and fragments.
DwfxLayout dwfx_layout(const DwfxSheet &, uint64_t max_entries = 20000000);

// A projection of global NWF links onto drawing occurrences only. No
// override is applied. Local legacy maps have their own ID spaces and are
// excluded. A record with multiple links contributes one row per path slot.
struct DwfxBinding {
  enum class Kind { saved, product, appearance, transform, texture_space };
  Kind kind = Kind::saved;
  // Index in Project::{saved_path,product,appearance,transform}_bindings,
  // or in the owner's NwfData::texture_spaces.
  Id binding = none, owner = none, slot = none, path = none;
  DwfxSelector::Status status = DwfxSelector::Status::unmatched;
  Id occurrence = none, instance = none; // Project.dwfx_sheets, sheet.instances
};
std::vector<DwfxBinding> dwfx_bindings(const Project &,
                                       uint64_t max_entries = 20000000);
DwfxSheet read_dwfx_sheet(const std::filesystem::path &,
                          std::string_view section_id, const Options & = {});
} // namespace nwd
