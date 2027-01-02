namespace {
void material_work(SelectionMemberLimits &limits, size_t n = 1) {
  require(n <= limits.max_work, "material trace work limit");
  limits.max_work -= n;
}
void material_row(SelectionMemberLimits &limits, size_t size) {
  require(limits.max_records && size < none - 1, "material trace record limit");
  --limits.max_records;
}
Id material_path(const Model &model, Id instance) {
  require(instance < model.instances.size() && !model.missing_partition(),
          "material instance");
  auto path = model.instances[instance].path;
  require(path < model.paths.size(), "material instance path");
  return path;
}
} // namespace

SavedMaterialOverlay SavedMaterialTrace::filtered() const noexcept {
  auto result = raw;
  if (result.diffuse == std::array<float, 3>{-1, -1, -1})
    result.diffuse.reset();
  if (result.transparency && *result.transparency < 0)
    result.transparency.reset();
  if (result.polygon_mode == UINT32_MAX)
    result.polygon_mode.reset();
  return result;
}
Material SavedMaterialTrace::over(Material base_material) const noexcept {
  auto layer = filtered();
  if (layer.diffuse) {
    std::copy_n(layer.diffuse->begin(), 3, base_material.values.begin());
    std::copy_n(layer.diffuse->begin(), 3, base_material.values.begin() + 3);
  }
  if (layer.transparency)
    base_material.values[13] = *layer.transparency;
  return base_material;
}
SavedMaterialIndex::SavedMaterialIndex(const SavedMaterialMap &map,
                                       SelectionMemberLimits limits)
    : map_(&map) {
  require(map.records.size() < none && map.groups.size() < none,
          "material index size");
  material_work(limits, map.records.size());
  size_t next = 0;
  for (Id id = 0; id < map.records.size(); ++id) {
    auto &r = map.records[id];
    require(r.first == next && r.count <= map.groups.size() - next &&
                (r.default_appearance == none ||
                 r.default_appearance < map.appearances.size()),
            "material record range");
    next += r.count;
    material_work(limits, r.count);
    for (Id g = r.first; g < next; ++g) {
      auto &group = map.groups[g];
      auto &targets = group.fragments.targets;
      require(group.appearance < map.appearances.size() &&
                  targets.size() < none,
              "material group");
      if (!group.complete()) {
        material_row(limits, incomplete_.size());
        incomplete_.push_back(g);
      }
      material_work(limits, targets.size());
      for (Id t = 0; t < targets.size(); ++t) {
        auto &v = targets[t];
        require(v.first <= map.instances.size() &&
                    v.count <= map.instances.size() - v.first &&
                    v.model != none && v.path != none &&
                    (v.node == none) == (map.owner == none) &&
                    ((v.family != none) + (v.cloud != none) + (v.fbx != none) <=
                     1) &&
                    (v.fbx == none) == (v.fbx_group == none) &&
                    (v.family == none) == (v.conversion_group == none) &&
                    (v.cloud == none) == (v.cloud_fragment == none),
                "material target");
        if (!v.count)
          continue;
        material_row(limits, rows_.size());
        rows_.push_back({{id, v.node, v.model, v.path, v.family, v.cloud,
                          v.family != none ? v.conversion_group
                          : v.fbx != none  ? v.fbx_group
                                           : v.cloud_fragment,
                          v.fbx},
                         {g, t}});
      }
    }
  }
  require(next == map.groups.size(), "material group coverage");
  std::sort(rows_.begin(), rows_.end());
}
SavedMaterialTrace
SavedMaterialIndex::trace(const Scene &s, Id model, Id instance,
                          std::span<const SavedMaterialStep> steps,
                          SelectionMemberLimits limits) const {
  require(map_->owner == none && model < s.models.size(),
          "material scene model");
  auto &m = s.models[model];
  return resolve(
      {none, none, model, material_path(m, instance), none, none, none}, &m,
      steps, limits);
}
SavedMaterialTrace
SavedMaterialIndex::trace(const Project &p, Id node, Id instance,
                          std::span<const SavedMaterialStep> steps,
                          SelectionMemberLimits limits) const {
  require(map_->owner < p.nodes.size() && node < p.nodes.size(),
          "material project occurrence");
  for (Id i = node; i != map_->owner;) {
    material_work(limits);
    auto parent = p.nodes[i].parent;
    require(parent < i, "material occurrence outside owner");
    i = parent;
  }
  auto &n = p.nodes[node];
  auto *s = detail::SavedPathContext{nullptr, &p, map_->owner}.target(node);
  require(s && n.model < s->models.size(), "material occurrence model");
  auto &m = s->models[n.model];
  return resolve(
      {none, node, n.model, material_path(m, instance), none, none, none}, &m,
      steps, limits);
}
SavedMaterialTrace
SavedMaterialIndex::trace_converted(Id group, Id target,
                                    std::span<const SavedMaterialStep> steps,
                                    SelectionMemberLimits limits) const {
  require(map_->owner != none && group < map_->groups.size(),
          "material conversion group");
  auto &targets = map_->groups[group].fragments.targets;
  require(target < targets.size(), "material conversion target");
  auto &v = targets[target];
  require(v.count && (v.family != none || v.cloud != none || v.fbx != none),
          "expected converted material target");
  return resolve({none, v.node, v.model, v.path, v.family, v.cloud,
                  v.family != none ? v.conversion_group
                  : v.fbx != none  ? v.fbx_group
                                   : v.cloud_fragment,
                  v.fbx},
                 nullptr, steps, limits);
}
SavedMaterialTrace
SavedMaterialIndex::resolve(Key key, const Model *model,
                            std::span<const SavedMaterialStep> steps,
                            SelectionMemberLimits limits) const {
  using Kind = SavedMaterialAction::Kind;
  using Reason = SavedMaterialIssue::Reason;
  using Base = SavedMaterialPlan::Base;
  require(steps.size() < none, "material step count");
  material_work(limits, steps.size());
  SavedMaterialTrace out;
  auto &map = *map_;
  std::vector<Match> matches;
  const Id leaf = key.path;
  for (Id step = 0; step < steps.size(); ++step) {
    auto [use, options] = steps[step];
    require(use < map.uses.size(), "material use");
    key.record = map.uses[use].record;
    require(key.record < map.records.size(), "material record");
    auto &record = map.records[key.record];
    auto plan = record.plan(options);
    auto issue = [&](Reason reason, Id group = none) {
      material_row(limits, out.issues.size());
      out.issues.push_back({reason, step, group});
    };
    auto action = [&](Kind kind, Id appearance = none, Id group = none,
                      Id count = 0) {
      material_row(limits, out.actions.size());
      Id id = static_cast<Id>(out.actions.size());
      out.actions.push_back({kind, step, use, group, appearance,
                             static_cast<Id>(out.targets.size()) - count,
                             count});
      switch (kind) {
      case Kind::replace:
      case Kind::reset:
        out.base = id;
        out.reset_color_transparency = none;
        break;
      case Kind::reset_color_transparency:
        out.reset_color_transparency = id;
        break;
      case Kind::clear_overlay:
        out.material = out.polygon = none;
        out.raw = {};
        break;
      case Kind::overlay: {
        auto overlay = map.appearances[appearance].overlay();
        if (overlay.diffuse) {
          out.material = id;
          out.raw.diffuse = overlay.diffuse;
          out.raw.transparency = overlay.transparency;
        }
        if (overlay.polygon_mode) {
          out.polygon = id;
          out.raw.polygon_mode = overlay.polygon_mode;
        }
        break;
      }
      }
    };
    // Resolve explicit targets independently of the default's partition.
    matches.clear();
    bool in_scope = record.project_root;
    for (key.path = leaf;;) {
      material_work(limits);
      if (model && record.model == key.model && key.node == map.owner &&
          record.partition_path == key.path)
        in_scope = true;
      auto it = std::lower_bound(rows_.begin(), rows_.end(), key,
                                 [](auto &row, auto k) { return row.key < k; });
      for (; it != rows_.end() && it->key == key; ++it) {
        material_work(limits);
        require(matches.size() < limits.max_records, "material match limit");
        matches.push_back(it->match);
      }
      if (!model)
        break;
      auto parent = model->paths[key.path].parent;
      if (parent == none)
        break;
      require(parent < key.path, "material path ancestry");
      key.path = parent;
    }
    if (!record.project_root &&
        (record.model == none || record.partition_path == none))
      issue(Reason::unknown_scope);
    if (plan.base == Base::unknown)
      issue(Reason::unknown_tail);
    else if (in_scope) {
      switch (plan.base) {
      case Base::replace:
        action(Kind::replace, record.default_appearance);
        break;
      case Base::reset:
        action(Kind::reset);
        break;
      case Base::overlay:
        action(Kind::overlay, record.default_appearance);
        break;
      case Base::clear_overlay:
        action(Kind::clear_overlay);
        break;
      case Base::unknown:
        break;
      }
      if (plan.reset_mask == 3)
        action(Kind::reset_color_transparency);
    }
    for (auto it = std::lower_bound(incomplete_.begin(), incomplete_.end(),
                                    record.first);
         it != incomplete_.end() && *it < record.first + record.count; ++it) {
      material_work(limits);
      issue(Reason::incomplete_group, *it);
    }
    std::sort(matches.begin(), matches.end());
    for (size_t i = 0; i < matches.size();) {
      Id group = matches[i].group;
      size_t start = i;
      do {
        material_row(limits, out.targets.size());
        out.targets.push_back(matches[i++].target);
      } while (i < matches.size() && matches[i].group == group);
      action(plan.overlay_groups ? Kind::overlay : Kind::replace,
             map.groups[group].appearance, group, static_cast<Id>(i - start));
    }
  }
  return out;
}
