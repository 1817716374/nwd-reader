// Included after animator.inc to share occurrence expansion and limits.
namespace {
SavedMaterialMap material_map(detail::SavedPathContext context, Id block,
                              SelectionMemberLimits limits,
                              std::span<const AnimatorFamily> families,
                              std::span<const AnimatorCloud> clouds,
                              std::span<const AnimatorFbx> fbxs) {
  MembershipReader reader(context, limits);
  auto &data = reader.data;
  require(block < data.blocks.size(), "saved material block ID");
  auto &b = data.blocks[block];
  auto *saved = std::get_if<SavedItems>(&b.value);
  require(saved && b.status == ProductStatus::decoded &&
              saved->items.size() < none,
          "expected decoded saved items");
  AnimatorReader expansion(reader, families, clouds, fbxs);
  SavedMaterialMap out;
  out.owner = expansion.out.owner = context.owner;
  out.block = expansion.out.block = block;
  expansion.prepare_conversions();
  auto &objects = saved->objects.objects;
  std::map<Id, Id> records, appearances;
  auto appearance = [&](Id id) -> Id {
    if (id == none)
      return none;
    auto [it, inserted] =
        appearances.try_emplace(id, static_cast<Id>(out.appearances.size()));
    if (inserted) {
      reader.record(out.appearances.size());
      auto &a = out.appearances.emplace_back();
      a.object = id;
      a.value = saved_appearance(*saved, id, data.version);
      if (a.value.material != none) {
        auto &v = objects.at(a.value.material).numbers;
        auto &m = a.material.emplace();
        require(v.size() == m.values.size(), "saved material components");
        for (size_t i = 0; i < v.size(); ++i) {
          require(std::isfinite(v[i]) &&
                      std::abs(v[i]) <= std::numeric_limits<float>::max(),
                  "saved material number");
          m.values[i] = static_cast<float>(v[i]);
        }
      }
    }
    return it->second;
  };
  const bool nwf = context.project && context.source(context.owner).nwf;
  const bool active =
      reader.active_namespace({block, none}, *saved) &&
      (!nwf || context.project->nodes.at(context.owner).model == none);
  const auto *scene = nwf ? nullptr : context.target(context.owner);
  Id model = none;
  if (scene && !saved->implicit_node_map) {
    if (saved->model != none)
      model = saved->model;
    else {
      reader.work(scene->models.size());
      require(scene->models.size() < none, "saved material models");
      auto name = namespace_of(data.chunks[block].name);
      for (Id i = 0; i < scene->models.size(); ++i)
        if (scene->models[i].name == name) {
          if (model != none) {
            model = none;
            break;
          }
          model = i;
        }
    }
    if (model >= scene->models.size() ||
        (context.project &&
         context.project->nodes.at(context.owner).model != model) ||
        scene->models[model].paths.empty() ||
        scene->models[model].missing_partition())
      model = none;
  }
  // Only a resolved private path may bypass the block's direct-link binding.
  SavedItems local_scope, unbound;
  local_scope.model = model;
  local_scope.associations_verified = model != none;
  reader.work(saved->items.size());
  for (Id item = 0; item < saved->items.size(); ++item) {
    auto &view = saved->items[item];
    if (view.type != 0)
      continue;
    require(view.complete &&
                view.element_records.size() == view.element_record_count &&
                view.element_records.size() < none,
            "saved material view");
    reader.work(view.element_records.size());
    for (Id ordinal = 0; ordinal < view.element_records.size(); ++ordinal) {
      auto id = view.element_records[ordinal];
      if (id == none)
        continue;
      require(id < objects.size() && objects[id].type == 89,
              "saved material element");
      auto &obj = objects[id];
      if (obj.strings.empty() ||
          resolve_string(saved->objects, obj.strings[0]) !=
              "LcOpShadFragMaterialElement")
        continue;
      auto [it, first] =
          records.try_emplace(id, static_cast<Id>(out.records.size()));
      reader.record(out.uses.size());
      out.uses.push_back({item, ordinal, it->second});
      if (!first)
        continue;
      reader.record(out.records.size());
      reader.work(obj.integers.size());
      require(!obj.integers.empty() &&
                  obj.integers[0] <= reader.limits.max_records,
              "saved material group limit");
      auto snapshot = saved_material_snapshot(*saved, id, data.version);
      auto &r = out.records.emplace_back();
      r.object = id;
      r.tail_object = snapshot.tail_object;
      if (r.tail_object != none)
        r.tail_type = objects.at(r.tail_object).type;
      r.default_appearance = appearance(snapshot.default_appearance);
      r.first = static_cast<Id>(out.groups.size());
      r.count = static_cast<Id>(snapshot.groups.size());
      r.model = model;
      SavedElementTargets local;
      if (data.version < 34) {
        if (model != none) {
          auto *copy = legacy_element_copy(saved->objects, id);
          if (copy->partition)
            reader.work(copy->partition->nodes.size());
          for (auto &set : copy->material_sets)
            reader.work(set->paths.size());
          reader.work(scene->models[model].paths.size());
          local = resolve_saved_element_paths(*scene, model, *saved, id);
          r.partition_path = local.partition_path;
        }
      } else {
        r.project_root = nwf && active;
        if (model != none)
          r.partition_path = 0;
      }
      for (Id i = 0; i < r.count; ++i) {
        auto &group = snapshot.groups[i];
        reader.record(out.groups.size());
        auto &result = out.groups.emplace_back();
        result.appearance = appearance(group.appearance);
        result.private_paths = group.implicit_set != nullptr;
        auto links =
            result.private_paths ? group.local_paths : group.path_links;
        require(links.size() < none &&
                    links.size() <= reader.limits.max_records,
                "saved material selector limit");
        auto &sel = expansion.out.selections.groups.emplace_back();
        expansion.out.groups.emplace_back();
        for (Id j = 0; j < links.size(); ++j) {
          auto link = links[j];
          const SavedItems *scope = active ? saved : &unbound;
          if (result.private_paths) {
            scope = &local_scope;
            if (link == none || (!link && !group.implicit_set->kind))
              link = none;
            else {
              link = model == none ? none : local.materials.at(i).at(j);
              if (link == none) {
                scope = &unbound;
                link = links[j];
              }
            }
          }
          reader.append(sel, *scope, {block, item}, id, Kind::path, j, link);
          sel.members.back().link = links[j];
        }
        expansion.expand(r.first + i, *saved, item);
        result.selectors = std::move(sel);
      }
    }
  }
  expansion.finish_targets();
  for (size_t i = 0; i < out.groups.size(); ++i)
    out.groups[i].fragments = std::move(expansion.out.groups[i]);
  out.instances = std::move(expansion.out.instances);
  return out;
}
} // namespace
SavedMaterialMap saved_materials(const Scene &scene, Id block,
                                 SelectionMemberLimits limits) {
  return material_map({&scene}, block, limits, {}, {}, {});
}
SavedMaterialMap saved_materials(const Project &p, Id owner, Id block,
                                 SelectionMemberLimits limits,
                                 std::span<const AnimatorFamily> families,
                                 std::span<const AnimatorCloud> clouds,
                                 std::span<const AnimatorFbx> fbxs) {
  return material_map({nullptr, &p, owner}, block, limits, families, clouds,
                      fbxs);
}
SavedMaterialPlan SavedMaterialRecord::plan(uint32_t options) const noexcept {
  using Base = SavedMaterialPlan::Base;
  const bool overlay = options & 1;
  SavedMaterialPlan result;
  result.overlay_groups = overlay;
  // The native reader casts the tail to an appearance. Known material
  // and asset classes fail that cast and leave the default empty.
  if (tail_object != none && default_appearance == none && tail_type != 54 &&
      tail_type != 182 && tail_type != 185)
    return result;
  if (overlay) {
    result.base =
        default_appearance == none ? Base::clear_overlay : Base::overlay;
    if (options & 2)
      result.reset_mask = 3;
  } else {
    result.base = default_appearance == none ? Base::reset : Base::replace;
    if (result.base == Base::reset)
      result.reset_mask = 15;
  }
  return result;
}
SavedMaterialOverlay SavedMaterialAppearance::overlay() const noexcept {
  SavedMaterialOverlay out;
  if (material && (value.loaded_flags() & 1)) {
    auto d = material->diffuse();
    out.diffuse = std::array<float, 3>{d[0], d[1], d[2]};
    out.transparency = material->transparency();
  }
  out.polygon_mode = value.polygon_mode();
  return out;
}
MaterialEditPattern material_edit_pattern(const Material &before,
                                          const Material &after,
                                          const Appearance &a) {
  MaterialEditPattern result;
  for (size_t i = 0; i < before.values.size(); ++i) {
    require(std::isfinite(before.values[i]) && std::isfinite(after.values[i]),
            "material edit number");
    if (before.values[i] != after.values[i])
      result.differences |= uint16_t(1u << i);
  }
  if (!(a.loaded_flags() & 1) || !a.no_vertex_color() ||
      (result.differences & ~0x203fu))
    return result;
  if (result.differences & 0x3fu) {
    if (!std::equal(after.ambient().begin(), after.ambient().end(),
                    after.diffuse().begin()))
      return result;
    result.color = true;
  }
  result.transparency = (result.differences & 0x2000u) != 0;
  return result;
}
