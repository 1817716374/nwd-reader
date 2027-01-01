#include "nwd/rcp_attachments.hpp"
#include "rcp_project_internal.hpp"
#include "internal.hpp"
#include <algorithm>

namespace nwd {
namespace {
using detail::require;
using Status = RcpExternalRcsStatus;
struct CachedProject {
  Id target = none;
  std::string diagnostic;
};
struct Frame {
  Id project;
  size_t next = 0;
  Id parent = none;
};
} // namespace
struct RcpAttachmentGraph::Impl {
  std::vector<RcpAnnotationIndex> nodes;
  std::vector<RcpAttachedProject> edges;
  std::vector<std::vector<Id>> from, to;

  Impl(const RcpAnnotationIndex &root, const RcpAttachmentOptions &opt) {
    require(opt.max_projects != 0, "RCP attachment project limit");
    nodes.push_back(root);
    const auto &file = root.project().source_path();
    std::map<std::filesystem::path, CachedProject> cache;
    cache.emplace(detail::rcp_canonical_file(file), CachedProject{0, {}});
    detail::RcpProjectLoader loader{
        {}, opt.max_child_xml_bytes, opt.max_child_runtimes};
    // Only reuse mappings which also satisfy the child reader limits.
    if (opt.children.load_external_rcs)
      for (auto &scan : root.project().external_rcs_files()) {
        if (scan.rcs &&
            scan.rcs->index().voxels.size() <= opt.children.max_rcs_voxels &&
            scan.rcs->index().other_data_fields.size() <=
                opt.children.max_rcs_other_data_fields)
          loader.scans.emplace(scan.resolved_path, scan.rcs);
      }
    // Breadth first fixes minimum depth for every project. A failed child
    // is also cached so repeated references cannot amplify archive work.
    std::vector<uint32_t> depths{0};
    for (Id owner = 0; owner < nodes.size(); ++owner) {
      const auto directory = nodes[owner].project().source_path().parent_path();
      auto records = nodes[owner].annotations();
      from.emplace_back();
      for (Id j = 0; j < records.size(); ++j) {
        const auto &record = records[j];
        if (record.kind != RcpAnnotationKind::attached_project)
          continue;
        require(edges.size() < opt.max_references,
                "RCP attachment reference limit");
        from.back().push_back(static_cast<Id>(edges.size()));
        auto &edge = edges.emplace_back();
        edge.owner = owner;
        edge.annotation = j;
        if (record.path.value_or("").empty() &&
            record.relative_path.value_or("").empty()) {
          edge.diagnostic = "attached project has no unique saved path";
          continue;
        }
        if (depths[owner] >= opt.max_depth) {
          edge.status = Status::disabled;
          edge.diagnostic = "RCP attachment depth limit";
          continue;
        }
        auto resolved = detail::rcp_resolve_external(
            record.relative_path, record.path, directory,
            opt.children.search_paths, opt.children.remaps);
        edge.status = resolved.status;
        edge.resolved_path = std::move(resolved.path);
        edge.diagnostic = std::move(resolved.diagnostic);
        if (edge.status != Status::loaded)
          continue;
        auto found = cache.find(edge.resolved_path);
        if (found == cache.end()) {
          if (cache.size() >= opt.max_projects) {
            edge.status = Status::disabled;
            edge.diagnostic = "RCP attachment project limit";
            continue;
          }
          found = cache.try_emplace(edge.resolved_path).first;
          try {
            auto child = loader.open(edge.resolved_path, opt.children);
            nodes.emplace_back(child, opt.max_records_per_project,
                               opt.max_annotations_per_project);
            depths.push_back(depths[owner] + 1);
            found->second.target = static_cast<Id>(nodes.size() - 1);
          } catch (const Error &e) {
            found->second.diagnostic = e.what();
          }
        }
        edge.target = found->second.target;
        if (edge.target == none) {
          edge.status = Status::invalid;
          edge.diagnostic = found->second.diagnostic;
        }
      }
    }
    to.resize(nodes.size());
    for (Id i = 0; i < edges.size(); i++)
      if (edges[i].target != none)
        to[edges[i].target].push_back(i);
    mark_cycles();
  }
  // Iterative Kosaraju passes. Diamonds are shared subgraphs, not cycles.
  void mark_cycles() {
    std::vector<Id> order, component(nodes.size(), none);
    std::vector<Frame> stack{{0}};
    std::vector<uint8_t> seen(nodes.size());
    seen[0] = 1;
    while (!stack.empty()) {
      auto &f = stack.back();
      const auto &list = from[f.project];
      if (f.next == list.size()) {
        order.push_back(f.project);
        stack.pop_back();
        continue;
      }
      Id child = edges[list[f.next++]].target;
      if (child != none && !seen[child]) {
        seen[child] = 1;
        stack.push_back({child});
      }
    }
    std::vector<Id> pending;
    for (auto i = order.rbegin(); i != order.rend(); ++i) {
      if (component[*i] != none)
        continue;
      component[*i] = *i;
      pending.push_back(*i);
      while (!pending.empty()) {
        auto child = pending.back();
        pending.pop_back();
        for (auto e : to[child]) {
          Id src = edges[e].owner;
          if (component[src] != none)
            continue;
          component[src] = *i;
          pending.push_back(src);
        }
      }
    }
    for (auto &e : edges)
      e.cyclic = e.target != none && component[e.owner] == component[e.target];
  }
};
RcpAttachmentGraph::RcpAttachmentGraph(const RcpProjectReader &reader,
                                       RcpAttachmentOptions options)
    : impl_(std::make_shared<Impl>(
          RcpAnnotationIndex(reader, options.max_records_per_project,
                             options.max_annotations_per_project),
          options)) {}
RcpAttachmentGraph::RcpAttachmentGraph(const RcpAnnotationIndex &root,
                                       RcpAttachmentOptions options)
    : impl_(std::make_shared<Impl>(root, options)) {}
std::span<const RcpAnnotationIndex>
RcpAttachmentGraph::projects() const noexcept {
  return impl_->nodes;
}
std::span<const RcpAttachedProject>
RcpAttachmentGraph::references() const noexcept {
  return impl_->edges;
}
std::span<const Id> RcpAttachmentGraph::outgoing(Id project) const {
  require(project < impl_->from.size(), "RCP attachment owner out of range");
  return impl_->from[project];
}
std::span<const Id> RcpAttachmentGraph::incoming(Id project) const {
  require(project < impl_->to.size(), "RCP attachment target out of range");
  return impl_->to[project];
}
const RcpAnnotation &RcpAttachmentGraph::annotation(Id reference) const {
  require(reference < impl_->edges.size(),
          "RCP attachment reference out of range");
  const auto &e = impl_->edges[reference];
  return impl_->nodes[e.owner].annotations()[e.annotation];
}
std::vector<RcpAttachmentOccurrence>
RcpAttachmentGraph::occurrences(uint32_t limit, uint32_t max_depth) const {
  std::vector<RcpAttachmentOccurrence> result;
  if (!max_depth)
    return result;
  std::vector<uint8_t> active(impl_->nodes.size());
  std::vector<Frame> stack{{0}};
  active[0] = 1;
  while (!stack.empty()) {
    auto &f = stack.back();
    const auto &list = impl_->from[f.project];
    if (f.next == list.size()) {
      active[f.project] = 0;
      stack.pop_back();
      continue;
    }
    require(result.size() < limit, "RCP attachment occurrence limit");
    Id i = list[f.next++];
    const auto &e = impl_->edges[i];
    auto &item = result.emplace_back();
    item.reference = i;
    item.parent = f.parent;
    item.depth = static_cast<uint32_t>(stack.size());
    if (e.target == none)
      continue;
    item.cycle = active[e.target] != 0;
    if (item.cycle || impl_->from[e.target].empty())
      continue;
    if (stack.size() >= max_depth) {
      item.truncated = true;
      continue;
    }
    active[e.target] = 1;
    stack.push_back({e.target, 0, static_cast<Id>(result.size() - 1)});
  }
  return result;
}
} // namespace nwd
