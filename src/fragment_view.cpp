#include "nwd/primitives.hpp"
#include "internal.hpp"
#include <nwd/fragment_transparency.hpp>
#include <nwd/text.hpp>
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

namespace {
std::optional<bool> combine_highlight(const Model &m, const Instance &i,
                                      PrimitiveTypes types) {
  if (types.surfaces())
    return true;
  if (!types.text())
    return false;
  if (i.geometry_reference == none)
    return {};
  const Id id = m.geometry_references.at(i.geometry_reference).geometry;
  if (id == none)
    return {};
  const auto style = resolve_text_style(m, m.geometries.at(id));
  switch (style.status) {
  case TextStyleStatus::not_text:
  case TextStyleStatus::null_style:
    return false;
  case TextStyleStatus::resolved:
    return text_style_fields(*style.graph, style.object)->filled();
  default:
    return {};
  }
}

FragmentTransparency transparency(const Model &m, const Instance &i,
                                  const Model &arena, Id appearance,
                                  bool replaced, const TransparencyOptions &o) {
  using S = TransparencySource;
  using P = MetadataRegistry;
  require(o.profile == P::freedom_2013 || o.profile == P::exporter_2017 ||
              o.profile == P::manage_2026 || o.profile == P::freedom_2027,
          "invalid transparency profile");
  const auto flags = fragment_flags(m, i);
  const auto types = primitive_types(m, i);
  const Appearance *a =
      appearance == none ? nullptr : &arena.appearances.at(appearance);
  const auto bits = a ? a->loaded_flags() : 0u;
  FragmentTransparency result{};
  result.appearance_replaced = replaced;
  result.shape_transparent = (flags.value & 1u) != 0;
  result.material_transparent =
      (bits & 1) && arena.materials.at(a->material).transparency() > 0;
  if (a)
    result.protein_cache = a->protein_transparent();
  if (const auto index = flags.appearance_index())
    result.viewer_slot = index - 1;
  result.can_combine_highlight = combine_highlight(m, i, types);
  auto answer = [&](S source, std::optional<bool> value = {}) {
    result.source = source;
    result.transparent = value;
    return result;
  };
  if (o.profile == P::freedom_2027 && !types.surfaces() && !types.text())
    return answer(S::primitive_filter, false);
  if (flags.highlighted() || result.viewer_slot) {
    if (!o.viewer)
      return answer(S::viewer_unavailable);
    const auto &v = *o.viewer;
    if (flags.highlighted() && v.combine_highlight &&
        !result.can_combine_highlight)
      return answer(S::text_unavailable);
    if (flags.highlighted() &&
        !(v.combine_highlight && *result.can_combine_highlight)) {
      // A null replacement discards any indexed candidate as well.
      if (v.highlight)
        return answer(S::highlight, v.highlight);
    } else if (result.viewer_slot && *result.viewer_slot < v.indexed.size()) {
      const auto slot = v.indexed[*result.viewer_slot];
      if (slot)
        return answer(S::indexed, slot);
    }
  }
  if (o.use_protein && (bits & 32)) {
    if (o.profile != P::freedom_2013 && result.protein_cache)
      return answer(S::protein_cache, result.protein_cache);
    return answer(S::protein_evaluation);
  }
  if (replaced)
    return answer(S::replacement, result.material_transparent);
  return answer(S::shape, result.shape_transparent);
}
} // namespace

FragmentTransparency fragment_transparency(const Model &m, Id instance,
                                             TransparencyOptions options) {
  const auto &i = m.instances.at(instance);
  return transparency(m, i, m, i.appearance, false, options);
}
FragmentTransparency fragment_transparency(const Project &p, Id node,
                                             Id instance,
                                             TransparencyOptions options) {
  const auto selected = loaded_appearance(p, node, instance);
  const auto &n = p.nodes.at(node);
  const auto &m = p.sources.at(n.source).scene->models.at(n.model);
  const auto &i = m.instances.at(instance);
  const bool replaced = n.source != selected.source || n.model != selected.model ||
                        i.appearance != selected.appearance;
  const auto &arena =
      selected.appearance == none || !replaced ? m : appearance_arena(p, selected);
  return transparency(m, i, arena, selected.appearance, replaced, options);
}
} // namespace nwd
