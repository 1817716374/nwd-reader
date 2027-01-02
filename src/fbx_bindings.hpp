#pragma once
#include "internal.hpp"
#include <nwd/fbx.hpp>
#include <map>

namespace nwd::detail {
// Key by owning project placement and global PathMap ID. Never reuse a
// numeric link from a different owner, embedded dictionary or source.
class FbxBindings {
public:
  struct Hit {
    Id input, node, model, path, fbx_node;
  };

private:
  std::map<std::pair<Id, Id>, Hit> links_;
  std::map<Id, Id> inputs_;

public:
  void add(const Project &p, std::span<const AnimatorFbx> inputs,
           uint64_t &left, Id owner = none) {
    require(inputs.size() < none && inputs.size() <= left,
            "FBX binding input limit");
    left -= inputs.size();
    for (Id i = 0; i < inputs.size(); ++i) {
      const auto &item = inputs[i];
      require(item.merged && item.conversion, "missing FBX conversion");
      const auto &c = *item.conversion;
      const auto &n = p.nodes.at(c.node);
      require(n.parent != none && (owner == none || n.parent == owner) &&
                  p.sources.at(n.source).fbx &&
                  inputs_.try_emplace(c.node, i).second,
              "invalid or duplicate FBX occurrence");
      if (!c.complete())
        continue;
      require(c.refers_to(p, *item.merged) && c.links.size() <= left,
              "FBX conversion identity or link limit");
      left -= c.links.size();
      const auto &m = item.merged->models.at(c.model);
      const auto &src = p.sources.at(p.nodes.at(n.parent).source).nwf;
      require(bool(src), "FBX conversion owner");
      for (const auto &row : c.links) {
        if (row.status != FbxConversion::Link::Status::resolved)
          continue;
        require(row.link && row.link < src->paths.size() &&
                    row.path < m.paths.size() &&
                    row.fbx_node < c.nodes.size() &&
                    c.nodes[row.fbx_node].path == row.path,
                "FBX converted path identity");
        auto [it, fresh] =
            links_.try_emplace(std::pair{n.parent, row.link},
                               Hit{i, c.node, c.model, row.path, row.fbx_node});
        require(fresh, "conflicting FBX converted paths");
      }
    }
  }
  const Hit *find(Id owner, Id link) const {
    auto it = links_.find({owner, link});
    return it == links_.end() ? nullptr : &it->second;
  }
  // Only supplement an unresolved global slot. An embedded table, a
  // different namespace or a stale resolved binding must not be retried.
  const Hit *saved(const Project &p, Id binding, const SavedItems &items,
                   const ProductData &data) const {
    if (binding == none || links_.empty() || !items.implicit_node_map ||
        items.embedded_path_map())
      return nullptr;
    const auto &b = p.saved_path_bindings.at(binding);
    if (b.status != ProductBindingStatus::unresolved ||
        b.block >= data.chunks.size())
      return nullptr;
    auto hit = find(b.owner, b.path_link);
    if (!hit)
      return nullptr;
    const auto &owner = p.sources.at(p.nodes.at(b.owner).source);
    std::string_view name = data.chunks[b.block].name;
    auto split = name.rfind('\\');
    auto ns = split == name.npos ? std::string_view{} : name.substr(0, split);
    return owner.nwf && ns == owner.nwf->path_map_namespace ? hit : nullptr;
  }
  Id input(Id node) const {
    auto it = inputs_.find(node);
    return it == inputs_.end() ? none : it->second;
  }
};
} // namespace nwd::detail
