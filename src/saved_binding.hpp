#pragma once
#include "internal.hpp"

namespace nwd::detail {
// Saved links in an NWF are local to an owner occurrence and a block.
// Direct scene IDs are usable only after the block has passed model binding.
struct SavedPathContext {
  const Scene *scene = nullptr;
  const Project *project = nullptr;
  Id owner = none;

  const ProjectSource &source(Id node) const {
    require(node < project->nodes.size(), "invalid saved path occurrence");
    Id id = project->nodes[node].source;
    require(id < project->sources.size(), "missing saved path source");
    return project->sources[id];
  }
  const ProductData &products() const {
    auto *p = project ? source(owner).products.get() : scene->products.get();
    require(p, "missing saved path products");
    return *p;
  }
  const Scene *target(Id node) const {
    return project ? source(node).scene.get() : scene;
  }
  struct Binding {
    ProductBindingStatus status = ProductBindingStatus::unresolved;
    Id node = none, model = none, path = none;
    bool project_root = false;
    NativeCloudTarget cloud{};
    Id rfa_target = none;
  };
  Binding bind(Id block, const SavedItems &saved, Id link,
               Id *binding = nullptr) const {
    if (binding)
      *binding = none;
    if (link == none)
      return {ProductBindingStatus::empty};
    Id node = owner, model = saved.model, path = link;
    if (project && source(owner).nwf) {
      if (!saved.implicit_node_map || project->nodes[owner].model != none)
        return {};
      const auto *b = saved_path_binding(*project, owner, block, link);
      if (b && binding) {
        auto index =
            static_cast<size_t>(b - project->saved_path_bindings.data());
        require(index < none, "saved path binding index");
        *binding = static_cast<Id>(index);
      }
      if (!b || b->status == ProductBindingStatus::unresolved)
        return {};
      if (b->status == ProductBindingStatus::empty)
        return {ProductBindingStatus::empty};
      if (b->status == ProductBindingStatus::native_rfa)
        return {b->status, b->node, none, none, false, {}, b->rfa_target};
      if (b->status == ProductBindingStatus::native_cloud)
        return {b->status, b->node, none, none, false, b->cloud};
      if (b->project_root)
        return {ProductBindingStatus::resolved, owner, none, none, true};
      require(b->node < project->nodes.size(), "invalid saved path target");
      node = b->node;
      model = project->nodes[node].model;
      path = b->path;
    } else if (!saved.associations_verified || saved.implicit_node_map ||
               (project && project->nodes[owner].model != model)) {
      return {};
    }
    const auto *s = target(node);
    if (!s || model >= s->models.size() ||
        path >= s->models[model].paths.size())
      return {};
    return {ProductBindingStatus::resolved, node, model, path};
  }
};
} // namespace nwd::detail
