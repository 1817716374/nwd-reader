#include "nwd/primitives.hpp"
#include "internal.hpp"
#include <tuple>
namespace nwd {
using detail::require;
namespace {
// Loader::textures appends in source, model, asset order, with a single
// appearance arena for each NWF source. Equal keys form one contiguous range.
template <class T>
std::span<const T> resources(const std::vector<T> &items,
                             ProjectAppearance selected, Id asset) {
  const auto key = std::tuple{selected.source, selected.model, asset};
  auto id = [](const T &t) { return std::tuple{t.source, t.model, t.asset}; };
  auto first =
      std::lower_bound(items.begin(), items.end(), key,
                       [&](const auto &t, const auto &k) { return id(t) < k; });
  auto end =
      std::upper_bound(first, items.end(), key,
                       [&](const auto &k, const auto &t) { return k < id(t); });
  return {first, end};
}
} // namespace
FragmentView fragment_view(const Project &p, Id node, Id instance) {
  const auto &n = p.nodes.at(node);
  const auto &s = p.sources.at(n.source);
  require(s.scene && n.model != none, "fragment target is not a model");
  const auto &m = s.scene->models.at(n.model);
  const auto &i = m.instances.at(instance);
  FragmentView out;
  out.node = node;
  out.instance = instance;
  out.source = n.source;
  out.model = n.model;
  out.path = i.path;
  if (i.path != none && !m.paths.empty() &&
      (i.path || !m.missing_partition() || m.hierarchy_root_alias != none)) {
    out.path_object = path_reference(m, i.path);
    (void)resolve_object(m, out.path_object);
  }
  out.fragment = &i;
  out.geometry_reference = i.geometry_reference;
  if (i.geometry_reference != none) {
    out.reference = &m.geometry_references.at(i.geometry_reference);
    out.geometry = out.reference->geometry;
    if (out.geometry != none)
      out.data = &m.geometries.at(out.geometry);
  }
  out.selected = loaded_appearance(p, node, instance);
  if (out.selected.appearance == none)
    return out;
  const auto &arena = appearance_arena(p, out.selected);
  const auto &a = arena.appearances.at(out.selected.appearance);
  out.appearance = &a;
  if (a.material != none)
    out.material = &arena.materials.at(a.material);
  if (a.asset != none) {
    out.asset = &arena.assets.at(a.asset);
    out.textures = resources(p.textures, out.selected, a.asset);
    out.texture_uses = resources(p.texture_uses, out.selected, a.asset);
  }
  return out;
}
} // namespace nwd
