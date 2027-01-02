// Same roots, binding policy, conversions and per-model subtree walk as
// Animator and saved material targets. No second membership traversal.
namespace {
// SelectFragIt tests the entire path chain. Compute inheritance in
// parent-first order once per shared source, never across placements.
void timeline_visibility(MembershipReader &reader, TimeLinerTargets &result) {
  auto &visibility = result.source_visibility;
  reader.work(result.instances.size());
  require(result.instances.size() <= reader.limits.max_records,
          "TimeLiner visibility limit");
  reader.limits.max_records -= result.instances.size();
  visibility.resize(result.instances.size());
  std::map<const Model *, std::pair<Id, Id>> seen;
  for (const auto &t : result.scope.targets) {
    if (!t.count || t.family != none || t.cloud != none || t.fbx != none)
      continue;
    auto &scene = *reader.context.target(t.node);
    auto &m = scene.models.at(t.model);
    auto [it, fresh] = seen.try_emplace(&m, t.first, t.count);
    require(it->second.first == t.first && it->second.second == t.count &&
                t.path == 0,
            "TimeLiner source range mismatch");
    if (!fresh)
      continue;
    reader.work(m.paths.size());
    auto &index =
        reader.overrides
            .try_emplace(&scene, scene, reader.search->max_override_records)
            .first->second;
    std::vector<TimeLinerVisibility> paths(m.paths.size());
    for (Id i = 0; i < m.paths.size(); ++i) {
      if (i) {
        auto parent = m.paths[i].parent;
        require(parent < i, "TimeLiner path order");
        const auto &outer = paths[parent];
        if (outer.hidden_by != none ||
            outer.status != NodeOverrideStatus::resolved) {
          paths[i] = outer;
          continue;
        }
      }
      auto state = index.resolve(t.model, i);
      paths[i].status = state.status;
      if (state.status == NodeOverrideStatus::resolved && (state.flags & 1))
        paths[i].hidden_by = i;
    }
    for (Id j = t.first; j < t.first + t.count; ++j)
      visibility[j] = paths.at(m.instances.at(result.instances[j]).path);
  }
}
void timeline_project_visibility(MembershipReader &reader,
                                 TimeLinerTargets &result,
                                 std::span<const AnimatorFamily> families,
                                 std::span<const AnimatorCloud> clouds,
                                 std::span<const AnimatorFbx> fbxs) {
  std::map<Id, ConvertedOverrides> converted;
  auto &index = reader.project_index();
  auto &runs = result.project_visibility;
  auto &targets = result.scope.targets;
  reader.work(targets.size());
  require(targets.size() < none, "TimeLiner project scope limit");
  for (Id i = 0; i < targets.size(); ++i) {
    const auto &t = targets[i];
    if (!t.count)
      continue;
    require(t.count < none - t.first &&
                t.first + t.count <= result.instances.size(),
            "TimeLiner project range");
    if (t.fbx != none) {
      require(t.fbx < fbxs.size() && reader.fbx_links.input(t.node) == t.fbx,
              "TimeLiner FBX input");
      auto &state = reader.fbx_overrides(t.node);
      auto row = state.find(t.path);
      ProjectVisibility v;
      if (row)
        v = row->visibility;
      else if (state.status != NodeOverrideStatus::resolved)
        v.status = state.status;
      reader.record(runs.size());
      runs.push_back({i, t.first, t.count, v});
      continue;
    }
    if (t.cloud != none || t.family != none) {
      auto [it, fresh] = converted.try_emplace(t.node);
      if (fresh) {
        auto project = [&](const auto &input) {
          require(input.conversion && input.merged &&
                      input.conversion->node == t.node,
                  "TimeLiner converted occurrence");
          return index.converted(*input.merged, *input.conversion,
                                 reader.limits);
        };
        if (t.cloud != none) {
          require(t.cloud < clouds.size(), "TimeLiner cloud input");
          it->second = project(clouds[t.cloud]);
        } else {
          require(t.family < families.size(), "TimeLiner family input");
          it->second = project(families[t.family]);
        }
      }
      const auto &state = it->second;
      auto row = state.find(t.path);
      ProjectVisibility v;
      if (row)
        v = row->visibility;
      else if (state.status != NodeOverrideStatus::resolved)
        v.status = state.status;
      reader.record(runs.size());
      runs.push_back({i, t.first, t.count, v});
      continue;
    }
    const auto &n = reader.context.project->nodes.at(t.node);
    require(t.path == 0 && n.model == t.model, "TimeLiner project occurrence");
    const auto &m = reader.context.target(t.node)->models.at(t.model);
    reader.work(t.count);
    // Scratch rows die after each placement. Their work is cumulative,
    // their storage is bounded by the remaining record budget.
    auto scratch = reader.limits;
    auto paths = index.visibility_paths(t.node, scratch);
    reader.limits.max_work = scratch.max_work;
    for (Id j = t.first; j < t.first + t.count; ++j) {
      const auto &v = paths.at(m.instances.at(result.instances[j]).path);
      if (j > t.first && runs.back().visibility == v)
        ++runs.back().count;
      else {
        reader.record(runs.size());
        runs.push_back({i, j, 1, v});
      }
    }
  }
}
TimeLinerTargets timeline_targets(detail::SavedPathContext context, Id block,
                                  const SelectionSearchOptions &options,
                                  TimeLinerEventOptions events,
                                  std::span<const AnimatorFamily> families,
                                  std::span<const AnimatorCloud> clouds,
                                  std::span<const AnimatorFbx> fbxs) {
  MembershipReader reader(context, options.limits);
  reader.search = &options;
  TimeLinerTargets result;
  AnimatorReader expansion(reader, families, clouds, fbxs);
  expansion.out.owner = context.owner;
  expansion.prepare_conversions();
  result.membership = reader.tasks(block, events);
  auto &membership = result.membership;
  auto &timeline = membership.timeline;
  const auto &saved = std::get<SavedItems>(reader.data.blocks.at(block).value);
  auto &map = expansion.out;
  result.owner = map.owner = context.owner;
  result.block = map.block = block;
  map.selections.groups = std::move(membership.groups);
  auto count = map.selections.groups.size();
  require(count < none, "TimeLiner group count");
  map.groups.resize(count);
  std::vector<bool> done(count);
  reader.work(membership.task_groups.size());
  for (size_t i = 0; i < membership.task_groups.size(); ++i) {
    Id group = membership.task_groups[i];
    if (group == none || done.at(group))
      continue;
    expansion.expand(group, saved,
                     timeline.playback.source.tree.nodes.at(i).item);
    done[group] = true;
  }
  // Include the full model in the same batch. The default is the complement
  // of task initial selections, not an extra write on every selected object.
  bool ready = timeline.playback.status == TimeLinerPlaybackStatus::ready;
  if (ready) {
    reader.record(count);
    expansion.current_group = static_cast<Id>(count);
    expansion.all(map.groups.emplace_back(), none, saved, none);
  }
  expansion.finish_targets();
  if (ready) {
    result.scope = std::move(map.groups.back());
    map.groups.pop_back();
  }
  membership.groups = std::move(map.selections.groups);
  result.groups = std::move(map.groups);
  result.instances = std::move(map.instances);
  if (ready && (options.source_overrides ||
                (options.project_overrides && !context.project)))
    timeline_visibility(reader, result);
  if (ready && options.project_overrides && context.project)
    timeline_project_visibility(reader, result, families, clouds,
                                expansion.fbxs);
  result.stats = std::move(reader.stats);
  return result;
}
} // namespace
TimeLinerTargets timeliner_targets(const Scene &scene, Id block,
                                   const SelectionSearchOptions &options,
                                   TimeLinerEventOptions events) {
  return timeline_targets({&scene}, block, options, events, {}, {}, {});
}
TimeLinerTargets timeliner_targets(const Project &project, Id owner, Id block,
                                   const SelectionSearchOptions &options,
                                   TimeLinerEventOptions events,
                                   std::span<const AnimatorFamily> families,
                                   std::span<const AnimatorCloud> clouds,
                                   std::span<const AnimatorFbx> fbxs) {
  return timeline_targets({nullptr, &project, owner}, block, options, events,
                          families, clouds, fbxs);
}
