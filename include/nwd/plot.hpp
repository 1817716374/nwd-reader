#pragma once
#include <nwd/reader.hpp>

namespace nwd {
// Native drawing discriminators, distinct from the stream class IDs.
enum class PlotSegmentKind : uint32_t {
  point_list = 1,
  polyline,
  cubic_bezier,
  quadratic_bezier,
  circle,
  ellipse,
  arc,
  triangles
};
enum class PlotBrushKind : uint32_t {
  geometry,
  image,
  solid,
  linear_gradient,
  radial_gradient,
  hatch,
  vertex_color
};
enum class PlotContentKind : uint32_t { path, text };
std::optional<PlotSegmentKind> plot_segment_kind(uint32_t object_type) noexcept;
std::optional<PlotBrushKind> plot_brush_kind(uint32_t object_type) noexcept;
std::optional<PlotContentKind>
plot_representation_kind(uint32_t object_type) noexcept;
std::optional<PlotContentKind>
plot_appearance_kind(uint32_t object_type) noexcept;

// Reader profile, independent of the file's stream version. The 2013
// reader excludes the first Bezier span from its workload estimate.
enum class PlotComplexityProfile { reader_2017_2027, reader_2013 };
// Point complexity estimates workload. It does not count output vertices.
// Unsupported types, invalid angles and incomplete records have no estimate.
std::optional<uint32_t>
plot_segment_complexity(const ObjectGraph &, Id owner,
                        PlotComplexityProfile profile =
                            PlotComplexityProfile::reader_2017_2027) noexcept;

struct PlotArc {
  std::array<double, 2> start,
      end; // local coordinates before drawing transforms
  double sweep_radians =
      0; // increasing angles positive, equal angles a full turn
};
// Uses the saved double angles, radii and rotation. Only sweep codes 0 and 1.
std::optional<PlotArc> plot_arc(const PlotConic &) noexcept;

struct PlotAttachment {
  Id path = none, slot = none; // direct path_object(...).attributes slot
  ModelRecord record;
};

enum class PlotEdgeRole {
  shape,
  transform,
  geometry,
  billboard_child,
  appearance,
  figure,
  text_line,
  viewport,
  canvas,
  style,
  font,
  figure_style,
  segment,
  fill,
  stroke,
  stroke_brush,
  text_brush,
  embedded_font,
  opacity_mask,
  clip,
  image_header,
  pattern,
  resource
};
struct PlotEdge {
  ModelRecord from, to; // within one model, never a project-global object ID
  PlotEdgeRole role{};
  Id slot = none; // array index, none for a scalar
  std::optional<int32_t>
      shared_index; // original shared-table slot, including -1
  PlotLinkStatus status = PlotLinkStatus::null_value;
};
struct PlotDefinition {
  ModelRecord record;
  uint32_t type = 0;
  const PlotRecord *payload = nullptr;
  Id resource = none; // Project::plot_resources
  // Segment or figure point complexity, or UTF-16 length for a text line.
  std::optional<uint32_t> point_complexity, text_complexity;
  std::optional<uint32_t> point_complexity_2013;
};
// One immutable model in a Project. Includes unreferenced definitions,
// repeated edges, null fields and unresolved shared links. Borrow the
// unchanged project for the lifetime of the index and its results.
class PlotIndex {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  PlotIndex(const Project &, Id source, Id model,
            uint64_t max_work = 100000000);
  PlotIndex(const Project &&, Id, Id, uint64_t = 0) = delete;
  std::span<const PlotDefinition> definitions() const noexcept;
  const PlotDefinition *find(ModelRecord) const noexcept;
  // Direct drawing geometry or a drawing nested in a billboard.
  const PlotDefinition *geometry(Id geometry) const;
  const PlotDefinition *resource(Id project_resource) const noexcept;
  // All direct type 106 occurrences, including repeats. Query by path
  // or by definition. Unavailable metadata cannot supply attachments.
  std::span<const PlotAttachment> attachments() const noexcept;
  std::span<const PlotAttachment> path(Id path) const;
  // Indices into attachments().
  std::span<const Id> attached(ModelRecord) const noexcept;
  std::span<const PlotEdge> outgoing(ModelRecord) const noexcept;
  // Indices into edges(). Only resolved references are included.
  std::span<const Id> incoming(ModelRecord) const noexcept;
  std::span<const PlotEdge> edges() const noexcept;
};
} // namespace nwd
