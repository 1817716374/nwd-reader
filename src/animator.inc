// Included after MembershipReader. Reuse the search budget, scope rules
// and any model indices already built while evaluating legacy zones.
namespace {
struct AnimatorReader {
  MembershipReader &reader;
  std::span<const AnimatorFamily> families;
  std::span<const AnimatorCloud> clouds;
  std::span<const AnimatorFbx> fbxs;
  AnimatorMap out;
  AnimatorReader(MembershipReader &reader,
                 std::span<const AnimatorFamily> families,
                 std::span<const AnimatorCloud> clouds,
                 std::span<const AnimatorFbx> fbxs)
      : reader(reader), families(families), clouds(clouds), fbxs(fbxs) {}
  struct Range {
    Id first = 0, count = 0;
  };
  // Targets refer to their positions, never to vector elements. Process
  // each shared source in first-use order to keep instance offsets stable.
  struct Request {
    Id path, group, target;
  };
  struct Pending {
    const Model *source;
    std::vector<Request> requests;
  };
  std::map<const Model *, size_t> by_model;
  std::vector<Pending> pending;
  Id current_group = none;
  struct FamilyIndex {
    Id input = none;
    bool built = false;
    std::map<Id, Id> paths;
    std::map<Id, std::vector<Id>> groups;
    std::map<Id, Range> intervals;
  };
  std::map<Id, FamilyIndex> by_node;
  using Reason = AnimatorGap::Reason;
  void gap(AnimatorGroup &g, Reason why, Id member, Id node, Id group = none) {
    reader.record(g.gaps.size());
    g.gaps.push_back({why, member, node, group});
  }
  void target(AnimatorGroup &g, Id member, Id node, Id model, Id path, Range r,
              Id family = none, Id group = none) {
    reader.record(g.targets.size());
    g.targets.push_back(
        {member, node, model, path, r.first, r.count, family, group});
  }
  void append(std::span<const Id> ids) {
    auto n = ids.size();
    reader.work(n);
    require(n <= reader.limits.max_records && n < none - out.instances.size(),
            "animation fragment limit");
    reader.limits.max_records -= n;
    out.instances.insert(out.instances.end(), ids.begin(), ids.end());
  }
  void model(AnimatorGroup &g, Id member, Id node, Id model, Id path) {
    auto *s = reader.context.target(node);
    if (!s || model >= s->models.size())
      return gap(g, Reason::unavailable_model, member, node);
    auto &m = s->models[model];
    if (path >= m.paths.size() || m.missing_partition())
      return gap(g, Reason::unavailable_model, member, node);
    // Compact slots and spatial aliases are not logical instances. Keep
    // known shapes even when an unbound definition has no provable subtree.
    if (reader.incomplete_inline(m))
      gap(g, Reason::unbound_inline_shapes, member, node);
    auto [it, first] = by_model.try_emplace(&m, pending.size());
    if (first)
      pending.push_back({&m, {}});
    target(g, member, node, model, path, {});
    pending[it->second].requests.push_back(
        {path, current_group, static_cast<Id>(g.targets.size() - 1)});
  }
  void expand_model(Pending &batch) {
    auto &m = *batch.source;
    reader.work(m.paths.size());
    reader.work(m.instances.size());
    reader.work(batch.requests.size());
    auto &requests = batch.requests;
    if (std::any_of(m.instances.begin(), m.instances.end(),
                    [](auto &x) { return x.path == none; })) {
      for (auto &req : requests) {
        auto &g = out.groups[req.group];
        auto &t = g.targets[req.target];
        gap(g, Reason::unavailable_model, t.member, t.node);
        t.path = none;
      }
      return;
    }
    auto &index = reader.fragments.try_emplace(&m, m).first->second;
    // Parents precede children. Each requested path has one slot, even
    // when several tracks or project occurrences select it. Only store
    // instance IDs below the outermost requested paths.
    std::sort(requests.begin(), requests.end(),
              [](auto &a, auto &b) { return a.path < b.path; });
    std::vector<Id> slots(m.paths.size(), none);
    std::vector<Range> intervals;
    for (auto &req : requests) {
      auto &slot = slots[req.path];
      if (slot == none) {
        slot = static_cast<Id>(intervals.size());
        intervals.push_back({none, 0});
      }
    }
    struct Visit {
      Id path, next;
    };
    std::vector<Visit> stack;
    auto enter = [&](Id id) {
      if (slots[id] != none)
        intervals[slots[id]].first = static_cast<Id>(out.instances.size());
      append(index.instances(id));
      stack.push_back({id, 0});
    };
    for (auto &req : requests) {
      auto &r = intervals[slots[req.path]];
      if (r.first == none) {
        enter(req.path);
        while (!stack.empty()) {
          auto &v = stack.back();
          auto children = index.children(v.path);
          if (v.next < children.size()) {
            auto child = children[v.next++];
            enter(child);
          } else {
            if (slots[v.path] != none) {
              auto &range = intervals[slots[v.path]];
              range.count = static_cast<Id>(out.instances.size()) - range.first;
            }
            stack.pop_back();
          }
        }
      }
      auto &t = out.groups[req.group].targets[req.target];
      t.first = r.first;
      t.count = r.count;
    }
  }
  void build(FamilyIndex &index, const RfaConversion &c, const Model &m) {
    require(c.file_path < m.paths.size(), "animation family file path");
    index.groups.try_emplace(c.file_path);
    reader.work(c.links.size());
    for (auto &link : c.links) {
      require(link.target < reader.context.project->rfa_targets.size(),
              "animation family link");
      auto &native = reader.context.project->rfa_targets[link.target];
      require(native.node == c.node &&
                  (link.path == none || link.path < m.paths.size()) &&
                  index.paths.emplace(link.target, link.path).second,
              "animation family path identity");
      if (link.path != none)
        index.groups.try_emplace(link.path);
    }
    require(c.groups.size() < none, "animation family group count");
    reader.work(c.groups.size());
    Id previous = none;
    for (Id id = 0; id < c.groups.size(); ++id) {
      auto &group = c.groups[id];
      require(group.path < m.paths.size() &&
                  (previous == none || previous < group.path),
              "animation family group order");
      previous = group.path;
      for (Id path = group.path;;) {
        reader.work();
        if (auto at = index.groups.find(path); at != index.groups.end())
          at->second.push_back(id);
        if (path == c.file_path)
          break;
        auto parent = m.paths[path].parent;
        require(parent < path, "animation group outside family");
        path = parent;
      }
      if (group.status != RfaConversionGroup::Status::corroborated)
        continue;
      reader.work(group.instances.size());
      Id prev = none;
      for (Id i : group.instances) {
        require(i < m.instances.size() && m.instances[i].path == group.path &&
                    (prev == none || prev < i),
                "animation family fragment identity");
        prev = i;
      }
    }
    index.built = true;
  }
  void family(AnimatorGroup &g, Id member, Id node, Id native) {
    auto it = by_node.find(node);
    if (it == by_node.end())
      return gap(g, Reason::missing_conversion, member, node);
    auto &index = it->second;
    auto &input = families[index.input];
    auto &c = *input.conversion;
    if (c.status != RfaConversion::Status::indexed)
      return gap(g, Reason::missing_conversion, member, node);
    require(c.model < input.merged->models.size(), "animation family model");
    auto &m = input.merged->models[c.model];
    if (!index.built)
      build(index, c, m);
    auto path = c.file_path;
    if (native != none) {
      auto found = index.paths.find(native);
      if (found == index.paths.end() || found->second == none)
        return gap(g, Reason::unverified_path, member, node);
      path = found->second;
    }
    auto groups = index.groups.find(path);
    if (groups == index.groups.end() || groups->second.empty())
      return gap(g, Reason::unverified_path, member, node);
    reader.work(groups->second.size());
    for (Id id : groups->second) {
      auto &group = c.groups[id];
      if (group.status != RfaConversionGroup::Status::corroborated) {
        gap(g, Reason::unverified_group, member, node, id);
        continue;
      }
      auto [slot, first] = index.intervals.try_emplace(id);
      if (first) {
        slot->second.first = static_cast<Id>(out.instances.size());
        append(group.instances);
        slot->second.count = static_cast<Id>(group.instances.size());
      }
      target(g, member, node, c.model, group.path, slot->second, index.input,
             id);
    }
  }
  struct CloudIndex {
    Id input = none;
    // Allocate once on first use. An input may be referenced by many
    // overlapping file, scan and voxel selections.
    std::vector<Id> slots;
  };
  std::map<Id, CloudIndex> cloud_nodes;
  void cloud(AnimatorGroup &g, Id member, NativeCloudTarget key) {
    auto at = cloud_nodes.find(key.node);
    if (at == cloud_nodes.end())
      return gap(g, Reason::native_cloud, member, key.node);
    auto &index = at->second;
    auto &input = clouds[index.input];
    auto &c = *input.conversion;
    auto rows = c.find(key);
    if (rows.empty())
      return gap(g, Reason::unverified_path, member, key.node);
    // A unique verified voxel is independent of missing siblings. Broader
    // selections retain known contributions and report incomplete coverage.
    if (key.kind != NativeCloudTarget::Kind::voxel && !c.complete())
      gap(g, Reason::incomplete_cloud, member, key.node);
    auto &n = input.merged->nodes.at(c.model_node);
    auto &s = input.merged->sources.at(n.source).scene;
    require(s && n.model == c.model && c.model < s->models.size(),
            "animation cloud model");
    auto &m = s->models[c.model];
    if (index.slots.empty()) {
      reader.work(c.fragments.size());
      index.slots.assign(c.fragments.size(), none);
    }
    reader.work(rows.size());
    for (auto &row : rows) {
      Id id = static_cast<Id>(&row - c.fragments.data());
      auto &slot = index.slots[id];
      if (slot == none) {
        slot = static_cast<Id>(out.instances.size());
        require(row.path < m.paths.size() &&
                    row.instance < m.instances.size() &&
                    m.instances[row.instance].path == row.path &&
                    row.file < input.merged->external_geometry_files.size(),
                "animation cloud fragment identity");
        auto &f = input.merged->external_geometry_files[row.file];
        auto ref = m.instances[row.instance].geometry_reference;
        require(f.source == n.source && f.model == n.model &&
                    f.rcs_voxel == row.voxel &&
                    ref < m.geometry_references.size() &&
                    m.geometry_references[ref].geometry == f.geometry,
                "animation cloud descriptor identity");
        append(std::span(&row.instance, 1));
      }
      target(g, member, key.node, c.model, row.path, {slot, 1});
      g.targets.back().cloud = index.input;
      g.targets.back().cloud_fragment = id;
    }
  }
  struct FbxIndex {
    Id input = none;
    std::vector<Range> intervals;
    std::map<Id, std::vector<Id>> descendants;
  };
  std::map<Id, FbxIndex> fbx_nodes;
  void fbx_file(AnimatorGroup &g, Id member, Id node, Id path = none) {
    auto it = fbx_nodes.find(node);
    if (it == fbx_nodes.end())
      return gap(g, Reason::missing_conversion, member, node);
    auto &index = it->second;
    const auto &input = fbxs[index.input];
    const auto &c = *input.conversion;
    if (!c.complete())
      return gap(g, Reason::unverified_group, member, node);
    const auto &m = input.merged->models.at(c.model);
    if (index.intervals.empty()) {
      reader.work(c.groups.size());
      require(!c.groups.empty() && c.groups.size() <= reader.limits.max_records,
              "animation FBX group limit");
      index.intervals.resize(c.groups.size());
      Id previous = none;
      for (const auto &group : c.groups) {
        require(group.fbx_node < c.nodes.size() &&
                    (previous == none || previous < group.fbx_node) &&
                    group.path < m.paths.size() &&
                    c.nodes[group.fbx_node].path == group.path &&
                    !group.instances.empty(),
                "animation FBX group identity");
        previous = group.fbx_node;
      }
    }
    auto emit = [&](Id i) {
      const auto &group = c.groups[i];
      auto &range = index.intervals[i];
      if (!range.count) {
        reader.work(group.instances.size());
        Id previous = none;
        for (Id id : group.instances) {
          require(id < m.instances.size() &&
                      m.instances[id].path == group.path &&
                      (previous == none || previous < id),
                  "animation FBX fragment identity");
          previous = id;
        }
        auto first = static_cast<Id>(out.instances.size());
        append(group.instances);
        range = {first, static_cast<Id>(group.instances.size())};
      }
      target(g, member, node, c.model, group.path, range);
      g.targets.back().fbx = index.input;
      g.targets.back().fbx_group = i;
    };
    if (path == none || path == c.file_path) {
      reader.work(c.groups.size());
      for (Id i = 0; i < c.groups.size(); ++i)
        emit(i);
      return;
    }
    // Build once on first subtree use. Only materialize instance IDs for
    // selected groups. Overlapping selections reuse the exact same ranges.
    if (index.descendants.empty()) {
      for (Id i = 0; i < c.groups.size(); ++i) {
        for (Id k = c.groups[i].path; k != c.file_path;) {
          reader.work();
          auto &ids = index.descendants[k];
          reader.record(ids.size());
          ids.push_back(i);
          auto parent = m.paths.at(k).parent;
          require(parent < k, "animation group outside FBX");
          k = parent;
        }
      }
    }
    auto found = index.descendants.find(path);
    if (found == index.descendants.end())
      return; // verified empty subtree
    reader.work(found->second.size());
    for (Id i : found->second)
      emit(i);
  }
  void all(AnimatorGroup &g, Id member, const SavedItems &saved, Id item) {
    SavedItemLocation source{out.block, item};
    if (!reader.active_namespace(source, saved))
      return gap(g, Reason::scope, member, out.owner);
    MembershipReader::Roots roots;
    SelectionMembership scope;
    std::vector<Id> external;
    reader.collect_roots(scope, saved, source, true, roots, &external);
    if (!scope.complete())
      gap(g, Reason::scope, member, out.owner);
    for (auto &[key, unused] : roots)
      model(g, member, key.first, key.second, 0);
    for (Id node : external) {
      auto &n = reader.context.project->nodes[node];
      if (n.source == none) {
        gap(g, Reason::scope, member, node);
        continue;
      }
      auto &s = reader.context.source(node);
      if (s.rfa)
        family(g, member, node, none);
      else if (s.fbx)
        fbx_file(g, member, node);
      else if (s.rcs || s.rcp)
        cloud(g, member, {NativeCloudTarget::Kind::file, node});
      else
        gap(g, Reason::unavailable_model, member, node);
    }
  }
  void expand(Id id, const SavedItems &saved, Id item) {
    current_group = id;
    auto &sel = out.selections.groups.at(id);
    auto &g = out.groups.at(id);
    if (sel.select_all)
      return all(g, none, saved, item);
    reader.work(sel.members.size());
    for (Id i = 0; i < sel.members.size(); ++i) {
      auto &m = sel.members[i];
      if (m.covered_by != none)
        continue;
      switch (m.status) {
      case Status::resolved:
        model(g, i, m.node, m.model, m.path);
        break;
      case Status::converted_fbx:
        require(m.fbx < fbxs.size() && fbxs[m.fbx].conversion->node == m.node,
                "animation FBX selection identity");
        fbx_file(g, i, m.node, m.path);
        break;
      case Status::native_rfa:
        family(g, i, m.node, m.rfa_target);
        break;
      case Status::native_cloud:
        require(m.node == m.cloud.node, "animation cloud occurrence mismatch");
        cloud(g, i, m.cloud);
        break;
      case Status::project_root:
        all(g, i, saved, item);
        break;
      case Status::unresolved:
        gap(g, Reason::unbound, i, m.node);
        break;
      case Status::empty:
        break;
      }
    }
  }
  void prepare_conversions(bool bind_saved_paths = true) {
    reader.work(families.size());
    require(families.size() < none, "animation family count");
    for (Id i = 0; i < families.size(); ++i) {
      auto &input = families[i];
      require(input.merged && input.conversion && reader.context.project,
              "animation family input");
      auto node = input.conversion->node;
      require(node < reader.context.project->nodes.size() &&
                  reader.context.source(node).rfa &&
                  reader.context.project->nodes[node].parent == out.owner,
              "animation family occurrence");
      require(input.conversion->status != RfaConversion::Status::indexed ||
                  input.conversion->refers_to(*reader.context.project,
                                              *input.merged),
              "family conversion identity");
      auto [it, fresh] = by_node.try_emplace(node);
      require(fresh, "duplicate animation family");
      it->second.input = i;
    }
    reader.work(clouds.size());
    require(clouds.size() < none, "animation cloud count");
    for (Id i = 0; i < clouds.size(); ++i) {
      auto &input = clouds[i];
      require(input.conversion && input.merged && reader.context.project &&
                  input.conversion->fragments.size() < none,
              "animation cloud input");
      auto node = input.conversion->node;
      require(node < reader.context.project->nodes.size() &&
                  reader.context.project->nodes[node].parent == out.owner &&
                  (reader.context.source(node).rcs ||
                   reader.context.source(node).rcp),
              "animation cloud occurrence");
      require(input.conversion->status != CloudConversion::Status::indexed ||
                  input.conversion->refers_to(*reader.context.project,
                                              *input.merged),
              "cloud conversion identity");
      auto [it, fresh] = cloud_nodes.try_emplace(node);
      require(fresh, "duplicate animation cloud");
      it->second.input = i;
    }
    if (reader.search && !reader.search->fbxs.empty()) {
      auto supplied = reader.search->fbxs;
      require(fbxs.empty() ||
                  (fbxs.size() == supplied.size() &&
                   std::equal(fbxs.begin(), fbxs.end(), supplied.begin(),
                              [](auto &a, auto &b) {
                                return a.merged == b.merged &&
                                       a.conversion == b.conversion;
                              })),
              "conflicting FBX search inputs");
      fbxs = supplied;
    }
    // ClashPathIndex already owns its validated link table.
    if (bind_saved_paths)
      reader.conversions(fbxs);
    for (Id i = 0; i < fbxs.size(); ++i) {
      auto &c = *fbxs[i].conversion;
      require(c.groups.size() < none, "animation FBX group count");
      fbx_nodes[c.node].input = i;
    }
  }
  void finish_targets() {
    for (auto &batch : pending)
      expand_model(batch);
    for (auto &g : out.groups)
      std::erase_if(g.targets, [](auto &t) { return t.path == none; });
  }
  AnimatorMap run(Id block) {
    out.block = block;
    out.owner = reader.context.owner;
    auto &data = reader.data;
    require(block < data.blocks.size(), "animation block ID");
    std::string_view name = data.chunks[block].name;
    require(name.substr(name.rfind('\\') + 1) == "LcAnSavedAnimationsElement",
            "expected Animator block");
    auto &b = data.blocks[block];
    auto *saved = std::get_if<SavedItems>(&b.value);
    require(saved && b.status == ProductStatus::decoded,
            "expected decoded Animator");
    prepare_conversions();
    auto count = saved->items.size();
    require(count <= reader.limits.max_records, "animation item record limit");
    reader.limits.max_records -= count;
    out.items = analyze_animation(*saved, data.version, reader.limits.max_work);
    reader.work(out.items.size());
    out.selections = reader.block_members(block);
    out.groups.resize(out.selections.groups.size());
    std::vector<bool> expanded(out.groups.size());
    std::vector<Id> tracks(out.items.size(), none);
    for (Id i = 0; i < out.selections.uses.size(); ++i) {
      auto &use = out.selections.uses[i];
      if (use.kind != SelectionUseKind::animation_track)
        continue;
      reader.record(out.tracks.size());
      tracks.at(use.item) = static_cast<Id>(out.tracks.size());
      out.tracks.push_back({use.item, i, {}});
      if (!expanded.at(use.group)) {
        expand(use.group, *saved, use.item);
        expanded[use.group] = true;
      }
    }
    for (Id i = 0; i < out.items.size(); ++i) {
      auto &item = saved->items[i];
      if (item.type == 40 && item.parent != none &&
          tracks[item.parent] != none) {
        auto &track = out.tracks[tracks[item.parent]];
        reader.record(track.frames.size());
        track.frames.push_back(i);
      }
    }
    finish_targets();
    return std::move(out);
  }
};
AnimatorMap targets(detail::SavedPathContext context, Id block,
                    const SelectionSearchOptions &options,
                    std::span<const AnimatorFamily> families,
                    std::span<const AnimatorCloud> clouds,
                    std::span<const AnimatorFbx> fbxs) {
  MembershipReader reader(context, options.limits);
  reader.search = &options;
  return AnimatorReader{reader, families, clouds, fbxs}.run(block);
}
} // namespace
AnimatorMap animator_targets(const Scene &scene, Id block,
                             const SelectionSearchOptions &o) {
  return targets({&scene}, block, o, {}, {}, {});
}
AnimatorMap animator_targets(const Project &project, Id owner, Id block,
                             const SelectionSearchOptions &o,
                             std::span<const AnimatorFamily> families,
                             std::span<const AnimatorCloud> clouds,
                             std::span<const AnimatorFbx> fbxs) {
  return targets({nullptr, &project, owner}, block, o, families, clouds, fbxs);
}
