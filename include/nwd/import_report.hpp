#pragma once
#include "reader.hpp"

namespace nwd {
// Labels and counts are importer diagnostics, not counts of model instances.
enum class ImportLineKind {
  other,
  blank,
  source,
  xref,
  ignored_xref,
  unloaded,
  not_found,
  parsed_file,
  processed,
  ignored,
  converted,
  added,
  missing_enabler,
  module_version,
  loader_version,
  color_file,
  unavailable_file,
  rvm_total,
  rvm_primitive,
  rvm_degenerate,
  rvm_culled,
  rvm_duplicates,
  attribute_files,
  unknown_chunks,
  mesh_version,
  heading,
  converted_keyframes,
  view,
  warning,
  no_warnings,
  project,
  failed,
  summary,
  incomplete_file,
  separator
};
struct ImportSummary {
  uint64_t converted, failed, ignored;
};
struct ImportLine {
  ImportLineKind kind = ImportLineKind::other;
  Id source = none; // line index of the current file heading, if any
  // Byte offsets in SceneStatistics::text. [offset,end) includes line ending.
  size_t offset = 0, end = 0;
  std::string_view text, label, value; // text excludes line ending
  std::optional<uint64_t> count;
  std::optional<ImportSummary> summary;
};
struct ImportCandidate {
  Id line = none;
  Reference partition;
  Id path = none; // one occurrence, none if paths are unavailable
  bool name = false, source_filename = false, source_leaf = false;
};

// Views borrow the original statistics text. No paths are opened or remapped.
class ImportReport {
  std::vector<ImportLine> lines_;
  std::vector<ImportCandidate> candidates_;
  Id model_ = none;
  void parse(std::string_view, uint64_t &budget);

public:
  explicit ImportReport(const SceneStatistics &,
                        uint64_t max_records = 2000000);
  ImportReport(const SceneStatistics &&, uint64_t = 0) = delete;
  // Select one decoded LcOpNwdStats directory entry. A missing or ambiguous
  // model namespace leaves model() == none and preserves the report.
  ImportReport(const Scene &, Id block, uint64_t max_records = 2000000);
  ImportReport(const Scene &&, Id, uint64_t = 0) = delete;
  Id model() const noexcept { return model_; }
  std::span<const ImportLine> lines() const noexcept { return lines_; }
  std::span<const ImportCandidate> candidates() const noexcept {
    return candidates_;
  }
  std::span<const ImportCandidate> candidates(Id line) const noexcept;
};
} // namespace nwd
