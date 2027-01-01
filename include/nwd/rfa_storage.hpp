#pragma once
#include "rfa.hpp"

namespace nwd {
struct RfaWorksetCheckout {
  RfaGuid guid;
  uint16_t user;
  bool at_risk;
};
struct RfaStorageIndex {
  Id global = none; // RfaData::globals
  RfaGraph graph;
  std::u16string software, owner;
  Id version, worksharing_increment, max_backups, masters_max_backups,
      open_workset_default;
  bool single_user, relativize_master_path, separate_files;
  struct Location {
    std::u16string server, path, region;
    Id type;
    RfaGuid project, model;
  } central;
  std::vector<std::u16string> users; // stored order, no assumed user ID base
  std::vector<RfaWorksetCheckout> checkouts;
  // Same order as RfaIncrement::revisions with formats (slot 7) omitted.
  std::array<Id, 11> revisions;
  std::vector<Id> increments, local;      // all matching revision vectors
  Id permissions = none, requests = none; // graph object indices
};
struct RfaLogicalPartition {
  Id id, dependency, type, created, modified;
  RfaGuid guid;
  bool deleted;
  std::u16string name;
};
struct RfaPartitionTable {
  Id global = none;
  RfaGraph graph;
  Id next_id, active_id, known_episode_set;
  std::vector<RfaLogicalPartition> partitions;
  // Unique table positions by saved ID or GUID, none if missing or ambiguous.
  Id find(Id id) const noexcept;
  Id find(const RfaGuid &) const noexcept;
};
// Missing global records return nullopt. Duplicate or unsupported records
// throw Error. These projections can be read independently.
std::optional<RfaStorageIndex> rfa_storage_index(const RfaData &,
                                                 const Options & = {});
std::optional<RfaPartitionTable> rfa_partition_table(const RfaData &,
                                                     const Options & = {});

struct RfaContentEntry {
  struct EpisodeCount {
    Id episode;
    int32_t count;
  };
  RfaGuid key;
  Id original, created, modified, user_modified;
  std::u16string author;
  std::vector<EpisodeCount> counts;
};
struct RfaDocumentInfo {
  Id global = none; // RfaData::globals
  RfaGraph graph;
  std::optional<RfaGuid> key;
  Id owner_family, containing_group, branch, sync_version;
  bool group_file, corrupt, core;
  std::vector<RfaGuid> upgrades;
  std::vector<std::u16string> builds;
  Id host_wire_id, host, content_table, style_settings, history,
      partition_table, element_table;
  std::vector<RfaContentEntry> contents;
  // These fields describe an embedded ElemTable only. For the primary
  // document use RfaData::elements and graveyard (Global/ElemTable).
  std::vector<RfaElementRow> elements, graveyard;
  std::optional<bool> expand_on_load;
  std::optional<Id> last_id;
  Id find_content(const RfaGuid &) const noexcept;
};
// Global/Latest when no key is supplied. Nested keys can be taken from
// RfaDocument::content_key or a host family's property record.
std::optional<RfaDocumentInfo>
rfa_document_info(const RfaData &, std::optional<RfaGuid> key = {},
                  const Options & = {});

struct RfaContentLink {
  Id document, element; // source indices within one partition
  RfaGuid key;
  struct Target {
    Id index = none;
    bool ambiguous = false;
  };
  Target local, global; // partition.documents and RfaData::globals
};
// One edge per Family with a content document, including nested families.
// Targets are matched independently. A missing or repeated key stays unbound.
std::vector<RfaContentLink> rfa_content_links(const RfaData &, Id partition,
                                              const Options & = {});

struct RfaPartitionEvidence {
  Id partition, stream; // indices into RfaData, not logical partition IDs
  std::optional<Id> suffix;
  uint64_t elements = 0; // primary and nested documents together
  std::optional<bool> increment_count_match, local_count_match;
  std::optional<bool> storage_match, local_storage_match;
};
// Compare a canonical decimal stream suffix against each increment table.
// Pass the storage index from this family. Missing evidence stays nullopt.
std::vector<RfaPartitionEvidence>
rfa_partition_evidence(const RfaData &, const RfaStorageIndex &,
                       const Options & = {});

struct RfaElementComparison {
  Id id, before = none, after = none; // saved ID and document-local indices
  // nullopt for an absent side. Header, body and graphics respectively.
  std::array<std::optional<bool>, 3> equal{};
};
// Merge two sorted element ID lists. Compare original record bytes only.
// Both documents must have the same content key (or both be primary).
std::vector<RfaElementComparison> rfa_compare_documents(const RfaDocument &,
                                                        const RfaDocument &,
                                                        const Options & = {});
} // namespace nwd
