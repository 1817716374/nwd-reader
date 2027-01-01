#pragma once
#include "rcp_annotations.hpp"

namespace nwd {
struct RcpAttachmentOptions {
  // Child archives and scans only. Root settings are not inherited.
  RcpProjectOptions children;
  uint32_t max_depth = 32, max_projects = 256;
  uint32_t max_references = 100000, max_annotations_per_project = 100000;
  uint64_t max_records_per_project = 1000000;
  uint64_t max_child_xml_bytes = 256ull << 20, max_child_runtimes = 100000;
};
struct RcpAttachedProject {
  Id owner = none, annotation = none;
  // References retain XML order within the owner, including repeated targets.
  RcpExternalRcsStatus status = RcpExternalRcsStatus::missing_path;
  Id target = none;
  std::filesystem::path resolved_path;
  std::string diagnostic;
  // True on every loaded edge in a directed cycle, including self-links.
  bool cyclic = false;
};
struct RcpAttachmentOccurrence {
  Id reference = none, parent = none; // graph edge, parent occurrence
  uint32_t depth = 0;
  bool cycle = false;     // target already on this path
  bool truncated = false; // traversal stopped before outgoing edges
};
// Explicit opt-in for trusted projects. Nodes own immutable annotation
// indices. The root is node zero. Nothing is attached to Project implicitly.
class RcpAttachmentGraph {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpAttachmentGraph(const RcpProjectReader &,
                              RcpAttachmentOptions = {});
  explicit RcpAttachmentGraph(const RcpAnnotationIndex &,
                              RcpAttachmentOptions = {});
  std::span<const RcpAnnotationIndex> projects() const noexcept;
  std::span<const RcpAttachedProject> references() const noexcept;
  std::span<const Id> outgoing(Id project) const;
  std::span<const Id> incoming(Id project) const;
  const RcpAnnotation &annotation(Id reference) const;
  // Depth-first occurrence expansion, bounded independently of file count.
  // Root references start at depth one and have no parent occurrence.
  std::vector<RcpAttachmentOccurrence>
  occurrences(uint32_t max_occurrences = 100000, uint32_t max_depth = 32) const;
};
} // namespace nwd
