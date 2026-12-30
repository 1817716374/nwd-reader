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
// W2X Font records are deltas. Each snapshot retains inherited fields.
struct DwfxFontState {
  Id node = none;
  std::optional<int32_t> height, pitch, family;
  std::optional<uint16_t> rotation; // 65536 units per turn
  std::optional<bool> bold, italic, underline;
};
struct DwfxLayer {
  enum class Status { unnamed, named, conflict };
  Id node = none, definition = none; // change and resolved name in W2X
  int32_t number = 0;
  Status status = Status::unnamed;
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
  Id font_state = none,
     layer_change = none;        // sheet.font_states and sheet.layers
  Id weight_change = none;       // W2X change for the effective weight
  std::optional<int32_t> weight; // W2X logical line weight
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
  std::vector<DwfxFontState> font_states;
  std::vector<DwfxLayer> layers;
  const DwfxCoordinate *viewport_for(Id visual) const noexcept;
  // Local visual coordinates to paper coordinates, origin at sheet center,
  // positive Y up. No model or measurement scale is applied.
  std::optional<std::array<double, 2>>
  centered_paper_point(Id visual, std::array<double, 2> point) const noexcept;
};
// Optional inspection of Unicode glyph runs. These are font design units,
// independent of hinting, complex shaping or style simulation.
struct DwfxFontMetrics {
  enum class Status { ready, unsupported, invalid };
  Id entry = none, resource = none;
  Status status = Status::unsupported;
  uint16_t units_per_em = 0, glyph_count = 0;
  int16_t ascent = 0, descent = 0, line_gap = 0;
  bool glyph_boxes = false;
  enum class Kerning { absent, horizontal, unsupported };
  Kerning kerning = Kerning::absent; // legacy kern table only
};
// One record per glyph. Members of a cluster share both ranges. Unit
// offsets start after any leading XPS "{}" escape. first_unit is none
// without source text. first_glyph is relative to this run's mapping slice.
struct DwfxGlyphMapping {
  Id first_unit = none, unit_count = 1, first_glyph = 0, glyph_count = 1;
  Id glyph = none; // explicit font index, otherwise use the character map
  uint32_t codepoint = none; // only when the cluster has one Unicode scalar
  // Explicit XPS values in hundredths of an em. Omitted and zero differ.
  std::optional<double> advance, u_offset, v_offset;
};
struct DwfxGlyphMetric {
  uint32_t codepoint = 0;          // none if no single source scalar
  uint16_t glyph = 0, advance = 0; // glyph zero is the font's missing character
  int16_t left_bearing = 0, kern_before = 0;
  // TrueType glyph header box relative to its origin. Empty for spaces
  // or if the font has no supported outline table.
  std::optional<std::array<int16_t, 4>> box;
  // XPS local origin with offsets applied (left, right for RTL, or top
  // center for sideways runs) and unsigned pen increment in local units.
  std::array<double, 2> local_origin{};
  double local_advance = 0;
};
struct DwfxTextRun {
  enum class Status {
    ready,
    missing_font,
    unsupported_font,
    invalid_font,
    unsupported_run,
    invalid_run
  };
  enum class Align { unknown, left, center, right };
  Status status = Status::missing_font;
  Align align = Align::unknown;
  Id visual = none, font = none,
     annotation = none; // sheet.visuals, text.fonts, sheet.annotations
  Id first = 0, count = 0, missing = 0; // contiguous slice of text.glyphs
  int64_t advance = 0,
          alignment_width = 0; // sum of advances, and sum with bearings
  // Centered paper coordinates. The second point uses the ePlot alignment
  // width and the effective horizontal alignment.
  std::optional<std::array<double, 2>> origin, anchor;
  int64_t kerned_advance = 0;
  // Union of glyph boxes in font units from the left baseline, Y up.
  // Uses horizontal kern pairs when available. No missing-glyph fallback.
  std::optional<std::array<int64_t, 4>> design_bounds;
  // Mappings survive missing or unsupported fonts. Glyph metrics are
  // available only on ready runs, in the same order as these mappings.
  Id first_mapping = 0, mapping_count = 0;
  uint32_t bidi_level = 0;
  bool sideways = false, indexed = false;
  double local_advance = 0; // total pen distance, before visual transforms
  enum class Style { normal, bold, italic, bold_italic };
  Style style = Style::normal;
};
struct DwfxText {
  std::vector<DwfxFontMetrics> fonts;
  std::vector<DwfxGlyphMetric> glyphs;
  std::vector<DwfxTextRun> runs; // parallel to sheet.glyphs
  std::vector<DwfxGlyphMapping> mappings;
};
DwfxText dwfx_text(const DwfxSheet &, uint64_t max_glyphs = 4000000,
                   uint64_t max_font_bytes = 64ull << 20);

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
