// Included inside namespace nwd. Source tables are shared by all references;
// only NWF bindings carry occurrence IDs.
struct ProjectOverrideIndex::Impl {
  using Status = NodeOverrideStatus;
  struct Key {
    Id target, graph, id;
    bool node;
    uint8_t domain = 0; // converted, native file/scan/voxel, RFA, FBX
    auto operator<=>(const Key &) const = default;
  };
  struct Layer {
    Id block = none;
    Status status = Status::resolved;
    bool legacy_snapshot = false;
    const NodeOverrides *rows = nullptr;
    size_t seen_paths = 0, seen_nodes = 0;
    std::map<Key, ProjectOverrideMatch> entries;
    void insert(Key key, Id record, uint32_t flags, uint32_t version) {
      auto &hit = entries[key];
      hit.record = record;
      ++hit.count;
      hit.raw = flags;
      enter_override(hit.word, flags, version);
    }
    ProjectOverrideMatch lookup(Key key) const {
      auto it = entries.find(key);
      return it == entries.end() ? ProjectOverrideMatch{} : it->second;
    }
  };
  struct Occurrence {
    Id outer = none;
    const Layer *table = nullptr;
    Id end = none;
  };
  const Project &project;
  std::vector<std::vector<Layer>> scenes;
  std::map<Id, Layer> sets;
  std::map<Id, const Model *> fbx_models;
  std::vector<Occurrence> occurrences;
  uint64_t remaining;

  static Key key(Id occurrence, const Model *m, Id path, bool node) {
    if (!node || !m)
      return {occurrence, none, path, node};
    auto ref = path_reference(*m, path);
    return {occurrence, ref.graph, ref.object, true};
  }
  const Model *model(Id target) const {
    const auto &n = project.nodes.at(target);
    if (n.model == none)
      return nullptr;
    const auto &s = project.sources.at(n.source);
    require(s.scene && n.model < s.scene->models.size(),
            "invalid override occurrence");
    return &s.scene->models[n.model];
  }
  void budget(Layer &layer, const NodeOverrides &rows, uint32_t version) {
    require(rows.mask_value_encoding == (version >= 437) &&
                (rows.mask_value_encoding || rows.nodes.empty()),
            "invalid project override encoding");
    require(rows.paths.size() < none && rows.nodes.size() < none &&
                rows.paths.size() <= remaining &&
                rows.nodes.size() <= remaining - rows.paths.size(),
            "project override record budget");
    remaining -= rows.paths.size() + rows.nodes.size();
    layer.rows = &rows;
    layer.legacy_snapshot = !rows.mask_value_encoding;
    layer.status =
        rows.nodes.empty() ? Status::resolved : Status::unverified_node_scope;
  }
  void scene_layers(const Scene &scene, std::vector<Layer> &layers) {
    override_directory(scene, layers);
    for (Id i = 0; i < layers.size(); ++i) {
      auto &l = layers[i];
      if (l.block == none || (l.status != Status::resolved &&
                              l.status != Status::unverified_node_scope))
        continue;
      const auto &v =
          std::get<NodeOverrides>(scene.products->blocks[l.block].value);
      budget(l, v, scene.version);
      const auto &m = scene.models[i];
      auto put = [&](Id record, Id path, bool node, uint32_t flags) {
        if (path == none)
          return;
        (void)path_object(m, path);
        l.insert(key(none, &m, path, node), record, flags, scene.version);
      };
      for (Id j = 0; j < v.paths.size(); ++j)
        put(j, v.paths[j].path_link, false, v.paths[j].flags);
      for (Id j = 0; j < v.nodes.size(); ++j) {
        require(v.nodes[j].paths.size() == 1,
                "explicit override node selector");
        put(j, v.nodes[j].paths.front(), true, v.nodes[j].flags);
      }
    }
  }
  void set_layer(const ProjectSource &src, Layer &l) {
    if (!src.products) {
      l.status = Status::unavailable;
      return;
    }
    const auto &d = *src.products;
    require(d.chunks.size() == d.blocks.size() && d.blocks.size() < none &&
                d.version == src.version,
            "NWF override directory mismatch");
    for (Id b = 0; b < d.blocks.size(); ++b) {
      auto name = std::string_view(d.chunks[b].name);
      auto split = name.rfind('\\');
      if (name.substr(split == name.npos ? 0 : split + 1) !=
              "LcOpShadOverridesElement" ||
          (split == name.npos ? std::string_view{} : name.substr(0, split)) !=
              src.nwf->path_map_namespace)
        continue;
      if (l.block != none) {
        l.status = Status::ambiguous;
        return;
      }
      l.block = b;
    }
    if (l.block == none)
      return;
    const auto &b = d.blocks[l.block];
    auto v = std::get_if<NodeOverrides>(&b.value);
    if (!v || !v->implicit_node_map || b.status != ProductStatus::decoded) {
      l.status = Status::unavailable;
      return;
    }
    budget(l, *v, d.version);
  }
  bool covers(Id owner, Id target) const {
    return owner <= target && target < occurrences[owner].end;
  }
  Key native_key(const ProductBinding &b, bool node) const {
    require(b.node < project.nodes.size() &&
                project.nodes[b.node].parent == b.owner,
            "invalid native override occurrence");
    if (b.status == ProductBindingStatus::native_cloud) {
      const auto &c = b.cloud;
      require(c.node == b.node && c.kind <= NativeCloudTarget::Kind::voxel,
              "invalid native cloud override");
      return {c.node, c.runtime, c.voxel, node,
              uint8_t(1 + static_cast<unsigned>(c.kind))};
    }
    require(b.status == ProductBindingStatus::native_rfa &&
                b.rfa_target < project.rfa_targets.size() &&
                project.rfa_targets[b.rfa_target].node == b.node &&
                !b.node_scope,
            "invalid native RFA override");
    return {b.node, none, b.rfa_target, node, 4};
  }
  ProjectOverrideResult native_layer(Id i) const {
    require(i < project.product_bindings.size(),
            "native binding outside project");
    const auto &b = project.product_bindings[i];
    require(b.kind == ProductBindingKind::node_override &&
                (b.status == ProductBindingStatus::native_cloud ||
                 b.status == ProductBindingStatus::native_rfa),
            "expected native node override binding");
    const auto &l = sets.at(b.owner);
    ProjectOverrideResult r;
    r.owner = b.owner;
    r.block = b.block;
    if (l.block != b.block || !l.rows) {
      r.status = l.status;
      return r;
    }
    r.legacy_snapshot = l.legacy_snapshot;
    r.path = l.lookup(native_key(b, false));
    if (b.status == ProductBindingStatus::native_cloud)
      r.node = l.lookup(native_key(b, true));
    // A native association supplies no original converted node flags.
    r.status = l.status == Status::resolved ? Status::no_state : l.status;
    return r;
  }
  void bind(const ProductBinding &b, const detail::FbxBindings &fbxs) {
    if (b.kind != ProductBindingKind::node_override)
      return;
    auto found = sets.find(b.owner);
    require(found != sets.end(), "invalid NWF override owner");
    auto &l = found->second;
    if (!l.rows || l.block != b.block)
      return;
    const auto &v = *l.rows;
    auto &seen = b.node_scope ? l.seen_nodes : l.seen_paths;
    // Project::product_bindings follows wire order within each table.
    require(b.record == seen++ &&
                b.record < (b.node_scope ? v.nodes.size() : v.paths.size()),
            "invalid NWF override row");
    if (b.status == ProductBindingStatus::empty)
      return;
    auto flags =
        b.node_scope ? v.nodes[b.record].flags : v.paths[b.record].flags;
    const auto version = project.sources[project.nodes[b.owner].source].version;
    if (b.status == ProductBindingStatus::native_cloud ||
        b.status == ProductBindingStatus::native_rfa) {
      l.insert(native_key(b, b.node_scope), b.record, flags, version);
      return;
    }
    if (b.status == ProductBindingStatus::unresolved && !b.node_scope &&
        !v.embedded_map && v.implicit_node_map) {
      if (auto hit = fbxs.find(b.owner, v.paths[b.record].path_link)) {
        l.insert({hit->node, none, hit->path, false, 5}, b.record, flags,
                 version);
        return;
      }
    }
    if (b.status != ProductBindingStatus::resolved) {
      l.status = Status::unavailable;
      return;
    }
    Id target = b.node, path = b.path;
    if (b.project_root) {
      require(target == b.owner && path == none, "invalid NWF root key");
      target = project.nodes[target].root_overrides.partition_node;
      // A missing reference still leaves a serialized owner-root key.
      // Retain provenance without asserting which partition it denotes.
      if (target == none) {
        target = b.owner;
        l.status = Status::unavailable;
      }
      require(target < occurrences.size(), "override root outside project");
      if (model(target))
        path = 0;
    }
    require(covers(b.owner, target), "NWF override target outside owner");
    auto m = model(target);
    if (m)
      (void)path_object(*m, path);
    else
      require(b.project_root &&
                  (project.nodes[target].root_overrides.generated ||
                   target == b.owner),
              "invalid generated root key");
    l.insert(key(target, m, path, b.node_scope), b.record, flags, version);
  }
  Impl(const Project &p, uint64_t max_records,
       std::span<const AnimatorFbx> inputs = {})
      : project(p), remaining(max_records) {
    require(p.sources.size() < none && p.nodes.size() < none,
            "override project size");
    occurrences.resize(p.nodes.size());
    scenes.resize(p.sources.size());
    // load_project appends complete subtrees in preorder.
    std::vector<Id> stack;
    for (Id i = 0; i < p.nodes.size(); ++i) {
      const auto &n = p.nodes[i];
      auto &occ = occurrences[i];
      while (!stack.empty() && stack.back() != n.parent) {
        occurrences[stack.back()].end = i;
        stack.pop_back();
      }
      require(n.parent == none || !stack.empty(), "invalid project preorder");
      stack.push_back(i);
      if (n.parent != none)
        occ.outer = occurrences[n.parent].outer;
      if (n.source == none)
        continue;
      require(n.source < p.sources.size(), "override source outside project");
      const auto &s = p.sources[n.source];
      if (s.nwf) {
        auto &l = sets[i];
        set_layer(s, l);
        occ.table = &l;
        if (occ.outer == none &&
            (l.block != none || l.status != Status::resolved))
          occ.outer = i;
      } else if (n.model != none) {
        (void)model(i);
        auto &layers = scenes[n.source];
        if (layers.empty())
          scene_layers(*s.scene, layers);
        occ.table = &layers[n.model];
      }
    }
    for (Id i : stack)
      occurrences[i].end = static_cast<Id>(p.nodes.size());
    detail::FbxBindings fbxs;
    fbxs.add(p, inputs, remaining);
    for (const auto &input : inputs) {
      const auto &c = *input.conversion;
      if (c.complete() && !c.links.empty())
        fbx_models.emplace(c.node, &input.merged->models.at(c.model));
    }
    for (const auto &b : p.product_bindings)
      bind(b, fbxs);
    for (auto &[id, l] : sets)
      if (l.rows && (l.seen_paths != l.rows->paths.size() ||
                     l.seen_nodes != l.rows->nodes.size()))
        l.status = Status::unavailable;
  }
  static void charge(uint64_t &left, size_t work) {
    require(work <= left, "project visibility work limit");
    left -= work;
  }
  // Visit inner to outer for one-off queries. A visible node never erases
  // a blocker. An unknown outer state cannot identify the first hidden path.
  ProjectVisibility step(Id target, Id path, ProjectVisibility inner) const {
    auto r = query(none, target, path);
    if (r.flags && !(*r.flags & 1))
      return inner;
    return {r.status, target, path, r.owner, r.block, r.path.record};
  }
  ProjectVisibility parents(Id target, ProjectVisibility inner,
                            uint64_t &left) const {
    for (Id i = project.nodes[target].parent; i != none;
         i = project.nodes[i].parent) {
      charge(left, 1);
      auto &n = project.nodes[i];
      if (!sets.contains(i))
        continue;
      // A single reference aliases the exact partition already visited.
      auto partition = n.root_overrides.partition_node;
      if (partition == none || partition == i)
        inner = step(i, none, inner);
    }
    return inner;
  }
  ProjectVisibility visibility(Id target, Id path, uint64_t &left) const {
    require(target < occurrences.size(), "visibility target outside project");
    ProjectVisibility result{Status::resolved};
    if (path == none) {
      auto partition = project.nodes[target].root_overrides.partition_node;
      if (partition != none) {
        require(partition < occurrences.size(),
                "visibility partition outside project");
        target = partition;
        if (model(target))
          path = 0;
      }
      if (path == none) {
        charge(left, 1);
        return parents(target, step(target, none, result), left);
      }
    }
    auto m = model(target);
    require(m && path < m->paths.size(), "visibility path outside model");
    for (;;) {
      charge(left, 1);
      result = step(target, path, result);
      if (!path)
        break;
      Id parent = m->paths[path].parent;
      require(parent < path, "invalid visibility parent");
      path = parent;
    }
    return parents(target, result, left);
  }
  std::vector<ProjectVisibility> paths(Id target,
                                       SelectionMemberLimits &limits) const {
    require(target < occurrences.size(),
            "visibility occurrence outside project");
    const auto *m = model(target);
    require(m && m->paths.size() < none &&
                m->paths.size() <= limits.max_records,
            "visibility model or record limit");
    auto root = parents(target, {Status::resolved}, limits.max_work);
    charge(limits.max_work, m->paths.size());
    limits.max_records -= m->paths.size();
    std::vector<ProjectVisibility> rows(m->paths.size());
    for (Id i = 0; i < rows.size(); ++i) {
      auto parent = m->paths[i].parent;
      require(i ? parent < i : parent == none, "invalid visibility parent");
      auto outer = i ? rows[parent] : root;
      rows[i] = outer.status == Status::resolved && outer.node == none
                    ? step(target, i, outer)
                    : outer;
    }
    return rows;
  }
  // Cross-document projection is opt-in. The GUID must still select this
  // file uniquely, and every active key for this occurrence must map to
  // exactly one path in its subtree. Never merge by object name or ordinal.
  template <class Lookup>
  ConvertedOverrides project_file(const Scene &scene, Id target, Id model_id,
                                  Id file, SelectionMemberLimits &limits,
                                  Lookup lookup) const {
    ConvertedOverrides out{Status::unavailable, target, model_id, file, {}};
    const auto &n = project.nodes.at(target);
    if (n.status != "loaded" || n.parent == none || !scene.products ||
        n.reference == none || n.legacy_override_patch)
      return out;
    const auto &src = project.sources.at(project.nodes.at(n.parent).source);
    if (!src.nwf || n.reference >= src.nwf->references.size())
      return out;
    const auto &ref = src.nwf->references[n.reference];
    const auto &m = scene.models.at(model_id);
    if (!file || file >= m.paths.size() || m.paths.size() >= none ||
        m.paths[file].parent != 0 || m.missing_partition() ||
        m.inline_projection)
      return out;
    const Id owner = occurrences.at(target).outer;
    if (owner == none)
      return out;
    const auto &l = sets.at(owner);
    if (l.status != Status::resolved) {
      out.status = l.status;
      return out;
    }
    auto &left = limits.max_work;
    charge(left, scene.models.size());
    charge(left, scene.products->chunks.size());
    charge(left, m.paths.size());
    NodeGuidIndex guids(scene);
    std::vector<Id> slots(m.paths.size(), none);
    Id selected = none, count = 0;
    for (Id path = 1; path < m.paths.size(); ++path) {
      auto parent = m.paths[path].parent;
      require(parent < path, "invalid converted parent");
      if (!parent && path_object(m, path).type == 32) {
        auto g = guids.resolve(model_id, path);
        if (g.guid && *g.guid != std::array<uint8_t, 16>{} &&
            (*g.guid == ref.source_guid || *g.guid == ref.reference_guid)) {
          if (selected != none) {
            out.status = Status::ambiguous;
            return out;
          }
          selected = path;
        }
      }
      if (path == file || slots[parent] != none)
        slots[path] = count++;
    }
    if (selected != file)
      return out;
    charge(left, m.paths.size() - file);
    charge(limits.max_records, count);
    out.paths.resize(count);
    for (auto it = l.entries.lower_bound(Key{target, 0, 0, false});
         it != l.entries.end() && it->first.target == target; ++it) {
      charge(left, 1);
      auto path = lookup(it->first);
      if (path >= slots.size() || slots[path] == none || it->first.node) {
        out.paths.clear();
        return out;
      }
      auto &hit = out.paths[slots[path]].state.path;
      if (hit.count) {
        out.paths.clear();
        out.status = Status::ambiguous;
        return out;
      }
      hit = it->second;
    }
    auto root = parents(target, {Status::resolved}, left);
    for (Id i = file; i < m.paths.size(); ++i) {
      if (slots[i] == none)
        continue;
      auto &row = out.paths[slots[i]];
      row.path = i;
      auto &r = row.state;
      r.owner = owner;
      r.block = l.block;
      r.legacy_snapshot = l.legacy_snapshot;
      r.original = node_original_overrides(path_object(m, i), scene.version);
      if (r.original) {
        r.status = Status::resolved;
        r.flags = apply_override(*r.original, l.legacy_snapshot, r.path.word);
      }
      row.visibility =
          i == file ? root : out.paths[slots[m.paths[i].parent]].visibility;
      if (row.visibility.status == Status::resolved &&
          row.visibility.node == none && (!r.flags || (*r.flags & 1)))
        row.visibility = {r.status, target, i, owner, l.block, r.path.record};
    }
    out.status = Status::resolved;
    return out;
  }
  ProjectOverrideResult query(Id owner, Id target, Id path) const {
    ProjectOverrideResult r;
    require(target < occurrences.size(), "override target outside project");
    bool unresolved_root = false;
    if (path == none) {
      auto partition = project.nodes[target].root_overrides.partition_node;
      if (partition == none) {
        if (!sets.contains(target))
          return r;
        unresolved_root = true;
      } else
        target = partition;
      require(target < occurrences.size(),
              "override partition outside project");
      if (model(target))
        path = 0;
    }
    const auto &n = project.nodes[target];
    auto m = model(target);
    if (m) {
      if (path == 0 && m->missing_partition())
        return r;
      auto base = node_original_overrides(
          path_object(*m, path), project.sources[n.source].scene->version);
      if (!base)
        return r;
      r.original = *base;
    } else {
      require(path == none && (n.root_overrides.generated || unresolved_root),
              "expected model path or generated NWF root");
      if (!unresolved_root)
        r.original = n.root_overrides.original;
    }
    // GeneratePartitionForSceneSet swaps in each present outer element
    // as a unit, including an empty dictionary. No per-key fall-through.
    if (owner == none) {
      owner = occurrences[target].outer;
      if (owner == none)
        owner = target;
    }
    require(covers(owner, target) && occurrences[owner].table &&
                (owner == target || project.nodes[owner].model == none),
            "unrelated override layer");
    const auto &l = *occurrences[owner].table;
    r.owner = owner;
    r.block = l.block;
    r.status = unresolved_root ? Status::unavailable : l.status;
    r.legacy_snapshot = l.legacy_snapshot;
    const Id scope = project.nodes[owner].model == none ? target : none;
    r.path = l.lookup(key(scope, m, path, false));
    r.node = l.lookup(key(scope, m, path, true));
    if (r.status == Status::resolved)
      r.flags = apply_override(*r.original, l.legacy_snapshot, r.path.word);
    return r;
  }
};
ProjectOverrideIndex::ProjectOverrideIndex(const Project &p, uint64_t limit)
    : impl_(std::make_shared<Impl>(p, limit)) {}
ProjectOverrideIndex::ProjectOverrideIndex(const Project &p,
                                           std::span<const AnimatorFbx> inputs,
                                           uint64_t limit)
    : impl_(std::make_shared<Impl>(p, limit, inputs)) {}
ProjectOverrideResult ProjectOverrideIndex::resolve(Id target, Id path) const {
  require(bool(impl_), "empty project override index");
  return impl_->query(none, target, path);
}
ProjectOverrideResult ProjectOverrideIndex::layer(Id owner, Id target,
                                                  Id path) const {
  require(impl_ && owner < impl_->occurrences.size(),
          "override owner outside project");
  return impl_->query(owner, target, path);
}
ProjectOverrideResult ProjectOverrideIndex::native_layer(Id binding) const {
  require(bool(impl_), "empty project override index");
  return impl_->native_layer(binding);
}
ProjectVisibility ProjectOverrideIndex::visibility(Id target, Id path,
                                                   uint64_t max_work) const {
  require(bool(impl_), "empty project override index");
  return impl_->visibility(target, path, max_work);
}
std::vector<ProjectVisibility>
ProjectOverrideIndex::visibility_paths(Id target,
                                       SelectionMemberLimits &limits) const {
  require(bool(impl_), "empty project override index");
  return impl_->paths(target, limits);
}
const ConvertedOverridePath *ConvertedOverrides::find(Id path) const noexcept {
  auto it =
      std::lower_bound(paths.begin(), paths.end(), path,
                       [](const auto &row, Id id) { return row.path < id; });
  return it == paths.end() || it->path != path ? nullptr : &*it;
}
ConvertedOverrides
ProjectOverrideIndex::converted(const Scene &scene, const RfaConversion &c,
                                SelectionMemberLimits &limits) const {
  require(bool(impl_), "empty project override index");
  if (c.status != RfaConversion::Status::indexed ||
      !c.refers_to(impl_->project, scene))
    return {};
  const auto &p = impl_->project;
  if (!p.sources.at(p.nodes.at(c.node).source).rfa)
    return {};
  Impl::charge(limits.max_work, c.groups.size());
  using S = RfaConversionGroup::Status;
  for (const auto &group : c.groups)
    if (group.status == S::revision_conflict ||
        group.status == S::identity_conflict)
      return {};
  Impl::charge(limits.max_work, c.links.size());
  Id last = none;
  for (const auto &link : c.links) {
    if (link.target >= p.rfa_targets.size() ||
        p.rfa_targets[link.target].node != c.node ||
        (last != none && link.target <= last))
      return {};
    last = link.target;
  }
  return impl_->project_file(
      scene, c.node, c.model, c.file_path, limits, [&](Impl::Key k) {
        auto it = std::lower_bound(
            c.links.begin(), c.links.end(), k.id,
            [](const auto &link, Id id) { return link.target < id; });
        return k.domain == 4 && it != c.links.end() && it->target == k.id
                   ? it->path
                   : none;
      });
}
ConvertedOverrides
ProjectOverrideIndex::converted(const Project &merged, const CloudConversion &c,
                                SelectionMemberLimits &limits) const {
  require(bool(impl_), "empty project override index");
  if (!c.complete() || c.fragments.empty() ||
      !c.refers_to(impl_->project, merged))
    return {};
  const auto &p = impl_->project;
  const auto &src = p.sources.at(p.nodes.at(c.node).source);
  const auto &n = merged.nodes.at(c.model_node);
  const auto &scene = merged.sources.at(n.source).scene;
  if ((!src.rcs && !src.rcp) || !scene || n.model != c.model)
    return {};
  Impl::charge(limits.max_work, c.fragments.size());
  const auto &paths = scene->models.at(c.model).paths;
  const CloudFragment *prev = nullptr;
  for (const auto &f : c.fragments) {
    if (f.path >= paths.size() || f.scan_path >= paths.size() ||
        paths[f.path].parent != f.scan_path ||
        paths[f.scan_path].parent != c.file_path ||
        (prev &&
         (std::pair{prev->runtime, prev->voxel} >=
              std::pair{f.runtime, f.voxel} ||
          (prev->runtime == f.runtime && prev->scan_path != f.scan_path))))
      return {};
    prev = &f;
  }
  return impl_->project_file(
      *scene, c.node, c.model, c.file_path, limits, [&](Impl::Key k) {
        if (k.domain < 1 || k.domain > 3)
          return none;
        auto hits = c.find(
            {NativeCloudTarget::Kind(k.domain - 1), c.node, k.graph, k.id});
        if (hits.empty())
          return none;
        if (k.domain == 1)
          return c.file_path;
        return k.domain == 2 ? hits.front().scan_path : hits.front().path;
      });
}

ConvertedOverrides
ProjectOverrideIndex::converted(const Scene &scene, const FbxConversion &c,
                                SelectionMemberLimits &limits) const {
  require(bool(impl_), "empty project override index");
  if (!c.complete() || !c.refers_to(impl_->project, scene))
    return {};
  auto it = impl_->fbx_models.find(c.node);
  if (it != impl_->fbx_models.end() && it->second != &scene.models.at(c.model))
    return {};
  return impl_->project_file(
      scene, c.node, c.model, c.file_path, limits,
      [](Impl::Key k) { return k.domain == 5 ? k.id : none; });
}
