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
  std::optional<std::array<uint8_t, 16>> guid; // native byte order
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
};
struct DwfxGlyphs {
  Id visual = none;
  std::array<double, 2> origin{};
  double em_size = 0;
  // UnicodeString, Indices and other run attributes live on the XML node.
  bool metrics_known = false;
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
};
DwfxSheet read_dwfx_sheet(const std::filesystem::path &,
                          std::string_view section_id, const Options & = {});
} // namespace nwd
