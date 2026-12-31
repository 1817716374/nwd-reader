#pragma once
#include "rcp_layers.hpp"

namespace nwd {
using RcpSelectionPoint = std::array<double, 3>;
struct RcpOctreeOptions {
  uint64_t max_elements = 1ull << 24, max_encoded_bytes = 64ull << 20;
};
struct RcpOctreeNode {
  Id slot = none, first_branch = none, displacement_slot = none;
  uint8_t depth = 0, occupied = 0, full = 0;
  // X, Y, Z select bits 0, 1, 2. Only nonterminal octants have slots.
  Id branch(unsigned octant) const noexcept;
};
// Owns the decoded words. Queries use the shape's coordinate frame.
class RcpSelectionOctree {
  struct Impl;
  std::shared_ptr<const Impl> impl_;

public:
  explicit RcpSelectionOctree(const RcpSelectionShape &, RcpOctreeOptions = {});
  RcpSelectionPoint minimum() const noexcept;
  RcpSelectionPoint maximum() const noexcept;
  double resolution() const noexcept;
  unsigned max_depth() const noexcept;
  std::span<const uint32_t> words() const noexcept;
  // Root at slot 0. No node for offsets, unused words or out-of-range slots.
  std::optional<RcpOctreeNode> node(Id slot) const noexcept;
  size_t unused_words() const noexcept;
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};
struct RcpSelectionSphere {
  RcpSelectionPoint center{};
  double radius = 0;
  Id xml_node = none;
};
class RcpSelectionSpheres {
  std::vector<RcpSelectionSphere> spheres_;

public:
  explicit RcpSelectionSpheres(const RcpSelectionIndex &, Id selection);
  std::span<const RcpSelectionSphere> spheres() const noexcept {
    return spheres_;
  }
  RcpFilterResult point(RcpSelectionPoint) const noexcept;
  RcpFilterResult box(RcpSelectionPoint lo,
                      RcpSelectionPoint hi) const noexcept;
};
} // namespace nwd
