#pragma once
#include "nwd/rfa_properties.hpp"

namespace nwd {
using RfaMatrix = std::array<double, 16>;
// Public matrices are column-major, acting on column vectors.
RfaMatrix rfa_instance_matrix(const RfaInstance &);
std::array<double, 6> rfa_transform_bounds(const RfaMatrix &,
                                           const std::array<double, 6> &);

// Sample 0 is the first endpoint, followed by interior samples and the
// last endpoint. Empty for a side without a face. Unsupported types throw.
std::optional<std::array<double, 3>>
rfa_edge_point(const RfaTopology &, Id edge_object, Id sample, unsigned side);
struct RfaEdgeBounds {
  struct Source {
    Id edge = none, sample = none;
    unsigned side = 0;
  };
  std::array<double, 6> bounds{}; // valid only when sides > 0
  std::array<Source, 6> extrema;
  uint64_t sides = 0, unlocated = 0; // evaluated sides and samples with no face
};
// Extrema of recorded edge samples only, excluding nested definitions,
// curve-only graphics and unsampled surface interiors.
RfaEdgeBounds rfa_edge_bounds(const RfaTopology &, const RfaMatrix &);

struct RfaDefinition {
  Id element; // index within the selected document
  RfaTopology topology;
};
struct RfaOccurrence {
  enum class Status {
    projected,
    null_link,
    unsupported,
    missing_symbol,
    ambiguous_symbol,
    wrong_type,
    no_graphics,
    cycle,
    unsupported_placement
  };
  Status status = Status::projected;
  Id parent = none,
     slot = none; // parent occurrence and child slot, none for a symbol root
  Id definition = none,
     object = none; // topology graph object within this definition
  Id frame = none;  // index in frames
};
struct RfaFrame {
  Id definition,
      placement;     // occurrence of the calling GInstance, none for root
  RfaMatrix to_root; // definition feet to root feet
};
struct RfaAssembly {
  Id partition = none, document = none;
  std::vector<RfaDefinition> definitions; // one topology per element
  std::vector<RfaFrame> frames;           // one transform per symbol occurrence
  std::vector<RfaOccurrence>
      occurrences; // preorder, including group and filter nodes
};
// Follow GGroup children and local symbol references only. Conditions are
// retained on their groups. No visibility selection or tessellation.
RfaAssembly rfa_assembly(const RfaData &, Id partition, Id document, Id element,
                         const Options & = {});
} // namespace nwd
