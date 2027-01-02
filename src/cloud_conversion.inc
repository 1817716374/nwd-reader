std::span<const CloudFragment>
CloudConversion::find(NativeCloudTarget key) const noexcept {
  using Kind = NativeCloudTarget::Kind;
  if (status != Status::indexed || key.node != node)
    return {};
  if (key.kind == Kind::file)
    return key.runtime == none && key.voxel == none
               ? std::span<const CloudFragment>(fragments)
               : std::span<const CloudFragment>{};
  if (key.kind != Kind::scan && key.kind != Kind::voxel)
    return {};
  if ((key.kind == Kind::scan) != (key.voxel == none))
    return {};
  auto lo = std::pair{key.runtime, key.voxel == none ? Id(0) : key.voxel};
  auto hi = std::pair{key.runtime, key.voxel};
  auto first = std::lower_bound(
      fragments.begin(), fragments.end(), lo,
      [](auto &x, auto k) { return std::pair{x.runtime, x.voxel} < k; });
  auto last = std::upper_bound(first, fragments.end(), hi, [](auto k, auto &x) {
    return k < std::pair{x.runtime, x.voxel};
  });
  return {first, last};
}

bool CloudConversion::refers_to(const Project &p,
                                const Project &merged) const noexcept {
  if (node >= p.nodes.size() || model_node >= merged.nodes.size())
    return false;
  auto &n = p.nodes[node];
  auto &mn = merged.nodes[model_node];
  if (&n != native_ || &mn != merged_ || n.source >= p.sources.size() ||
      mn.source >= merged.sources.size() || mn.model != model)
    return false;
  auto &src = p.sources[n.source];
  auto &scene = merged.sources[mn.source].scene;
  return src.rcs.get() == rcs_ && src.rcp.get() == rcp_ && scene &&
         model < scene->models.size() && &scene->models[model] == model_;
}

CloudConversion cloud_conversion(const Project &native, Id node,
                                 const Project &merged, Id model_node,
                                 const Options &options) {
  using Status = CloudConversion::Status;
  using Reason = CloudIssue::Reason;
  CloudConversion out;
  out.node = node;
  out.model_node = model_node;
  auto &n = native.nodes.at(node);
  auto &mn = merged.nodes.at(model_node);
  out.model = mn.model;
  if (n.status != "loaded" || n.parent == none || n.source == none ||
      n.reference == none || mn.status != "loaded" || mn.model == none ||
      mn.source == none)
    return out;
  auto &source = native.sources.at(n.source);
  auto &scene = merged.sources.at(mn.source).scene;
  auto &owner = native.sources.at(native.nodes.at(n.parent).source).nwf;
  if (!scene || !scene->products || !owner || (!source.rcs && !source.rcp))
    return out;
  auto &ref = owner->references.at(n.reference);
  auto &m = scene->models.at(mn.model);
  if (ref.plugin != "LcNwcLoaderPlugin:lcldrc" || !ref.partition.empty() ||
      m.paths.empty() || m.missing_partition() || m.inline_projection)
    return out;
  Budget budget{options.max_objects, options.max_decoded_chunk};
  budget.take(m.paths.size(), 8 * sizeof(Id));
  budget.take(m.instances.size(), sizeof(Id));
  budget.take(scene->models.size(), 128);
  budget.take(scene->products->chunks.size(), 64);
  NodeGuidIndex guids(*scene);
  ModelIndex idx(m);
  auto guid = [&](Id path) {
    auto g = guids.resolve(mn.model, path);
    return g.status == NodeGuidStatus::resolved ? *g.guid : Guid{};
  };
  for (Id path : idx.children(0)) {
    if (path_object(m, path).type != 32)
      continue;
    auto id = guid(path);
    if (id == Guid{} || (id != ref.reference_guid && id != ref.source_guid))
      continue;
    budget.take(owner->references.size(), 1);
    if (out.file_path != none ||
        std::any_of(owner->references.begin(), owner->references.end(),
                    [&](const auto &r) {
                      return &r != &ref && (id == r.source_guid ||
                                           id == r.reference_guid);
                    })) {
      out.file_path = none;
      out.status = Status::ambiguous_file;
      return out;
    }
    out.file_path = path;
  }
  if (out.file_path == none) {
    out.status = Status::missing_file;
    return out;
  }
  out.native_ = &n;
  out.merged_ = &mn;
  out.rcs_ = source.rcs.get();
  out.rcp_ = source.rcp.get();
  out.model_ = &m;
  out.status = Status::indexed;
  auto issue = [&](Reason r, Id path, Id runtime = none, Id voxel = none) {
    budget.take(1, sizeof(CloudIssue));
    out.issues.push_back({r, path, runtime, voxel});
  };
  // Index only direct geometry slots. Nested and graph-only records cannot
  // be substituted for the descriptor attached to a converted instance.
  budget.take(merged.external_geometry_files.size(), 64);
  std::map<Id, Id> files;
  // Adjacent voxels generally reuse a path. Retain just one borrowed key.
  std::string_view previous_path;
  Prefix prefix;
  for (Id i = 0; i < merged.external_geometry_files.size(); ++i) {
    auto &f = merged.external_geometry_files[i];
    if (f.source == mn.source && f.model == mn.model && f.geometry != none &&
        f.record == ModelRecord{ModelRecordScope::geometry, f.geometry, none}) {
      auto [at, fresh] = files.emplace(f.geometry, i);
      if (!fresh)
        at->second = none;
    }
  }
  budget.take(idx.children(out.file_path).size(), 80);
  std::map<Guid, Id> scans;
  if (!idx.instances(out.file_path).empty())
    issue(Reason::unsupported_tree, out.file_path);
  for (Id path : idx.children(out.file_path)) {
    auto id = guid(path);
    if (path_object(m, path).type != 53 || id == Guid{}) {
      issue(Reason::unsupported_tree, path);
      continue;
    }
    auto [it, first] = scans.emplace(id, path);
    if (!first)
      it->second = none;
  }
  auto scan = [&](Id runtime, const RcsReader *reader,
                  const std::filesystem::path &resource) {
    if (!reader || !reader->index().scan_guid ||
        *reader->index().scan_guid == Guid{}) {
      issue(Reason::missing_scan, none, runtime);
      return;
    }
    auto &index = reader->index();
    auto id = *index.scan_guid;
    auto it = scans.find(id);
    if (it == scans.end()) {
      issue(Reason::missing_scan, none, runtime);
      return;
    }
    auto root = it->second;
    scans.erase(it);
    if (root == none) {
      issue(Reason::ambiguous_scan, none, runtime);
      return;
    }
    if (!idx.instances(root).empty())
      issue(Reason::unsupported_tree, root, runtime);
    budget.take(index.voxels.size(), sizeof(CloudFragment));
    std::vector<CloudFragment> slots(index.voxels.size());
    for (Id path : idx.children(root)) {
      auto entries = idx.instances(path);
      if (path_object(m, path).type != 22 || !idx.children(path).empty() ||
          entries.size() != 1) {
        issue(Reason::unsupported_tree, path, runtime);
        continue;
      }
      auto instance = entries.front();
      auto &ins = m.instances.at(instance);
      if (ins.geometry_reference >= m.geometry_references.size()) {
        issue(Reason::missing_fragment, path, runtime);
        continue;
      }
      auto &gr = m.geometry_references[ins.geometry_reference];
      auto at = files.find(gr.geometry);
      if (at == files.end() || at->second == none ||
          gr.geometry >= m.geometries.size()) {
        issue(at != files.end() && at->second == none
                  ? Reason::ambiguous_fragment
                  : Reason::missing_resource,
              path, runtime);
        continue;
      }
      auto &f = merged.external_geometry_files[at->second];
      auto &g = m.geometries[gr.geometry].external;
      if (!g || g.get() != external_descriptor(m, f.record) ||
          g->loader != "lcldrc" || g->format != "VXL" ||
          f.content_status != ExternalGeometryFile::ContentStatus::loaded ||
          !f.rcs || f.vxl.status != VxlStatus::resolved ||
          f.vxl.saved_guid != id || f.vxl.voxel != f.rcs_voxel ||
          f.vxl.saved_voxel < 0 || Id(f.vxl.saved_voxel) != f.rcs_voxel ||
          f.rcs_voxel >= slots.size()) {
        issue(Reason::descriptor_mismatch, path, runtime);
        continue;
      }
      // Recheck the saved v1 fields against this exact geometry. An index
      // from another model may still refer to a valid voxel of the same scan.
      RcsScanView view{index.scan_guid, slots.size()};
      auto wire = f.rcp ? f.rcp->resolve_vxl(*g, scene->schemas)
                        : resolve_vxl(*g, scene->schemas, std::span(&view, 1));
      if (wire.status != VxlStatus::resolved || wire.saved_guid != id ||
          wire.voxel != f.rcs_voxel || wire.scan != f.vxl.scan ||
          wire.saved_scan != f.vxl.saved_scan) {
        issue(Reason::descriptor_mismatch, path, runtime);
        continue;
      }
      auto v = f.rcs_voxel;
      auto &slot = slots[v];
      if (slot.path != none) {
        slot.instance = none;
        issue(Reason::ambiguous_fragment, path, runtime, v);
        continue;
      }
      slot.path = path;
      auto &other = f.rcs->index();
      auto *location = f.reference ? &f.reference->file : nullptr;
      if (f.rcp) {
        auto runs = f.rcp->external_rcs_files();
        location = f.vxl.scan < runs.size() &&
                           runs[f.vxl.scan].scan_guid_matches == true &&
                           runs[f.vxl.scan].rcs == f.rcs
                       ? &runs[f.vxl.scan].resolved_path
                       : nullptr;
      }
      if (!location || location->empty() || resource != *location ||
          other.scan_guid != index.scan_guid ||
          other.voxels.size() != slots.size()) {
        issue(Reason::different_resource, path, runtime, v);
        continue;
      }
      auto &desc = index.voxels[v];
      auto &box = desc.primary_bounds;
      bool ok = desc.point_count && ins.primitive_count == desc.point_count &&
                other.voxels[v].point_count == desc.point_count &&
                other.voxels[v].primary_bounds == box;
      for (size_t j = 0; j < 3 && ok; ++j) {
        double width = box[j + 3] - box[j];
        ok = width > 0 && width <= std::numeric_limits<float>::max() &&
             gr.origin[j] == box[j] && gr.bounds[j] == 0 &&
             gr.bounds[j + 3] == float(width);
      }
      if (!ok) {
        issue(Reason::fragment_mismatch, path, runtime, v);
        continue;
      }
      slot = {runtime,          v,          root, path, instance, at->second,
              desc.point_count, gr.checksum};
      if (g->source_path != previous_path) {
        previous_path = g->source_path;
        prefix = vxl_prefix(previous_path);
      }
      if (prefix)
        slot.computed_checksum = vxl_checksum(
            *prefix, g->schema, static_cast<Id>(wire.saved_scan), id, v,
            g->flags, g->bounds, g->flags2, g->geometry_kind);
    }
    for (Id v = 0; v < slots.size(); ++v) {
      if (slots[v].instance != none) {
        budget.take(1, sizeof(CloudFragment));
        out.fragments.push_back(slots[v]);
      } else if (slots[v].path == none && index.voxels[v].point_count)
        issue(Reason::missing_fragment, root, runtime, v);
    }
  };
  if (source.rcs)
    scan(none, source.rcs.get(), source.path);
  else {
    auto runs = source.rcp->external_rcs_files();
    budget.take(runs.size(), sizeof(Id));
    for (Id i = 0; i < runs.size(); ++i) {
      auto &r = runs[i];
      if (!r.runtime_guid || r.scan_guid_matches != true) {
        issue(Reason::missing_scan, none, i);
        continue;
      }
      auto match = source.rcp->find_scan(*r.runtime_guid);
      if (match.status != RcpScanMatch::Status::matched || match.runtime != i) {
        issue(Reason::ambiguous_scan, none, i);
        continue;
      }
      scan(i, r.rcs.get(), r.resolved_path);
    }
  }
  for (auto &[id, path] : scans)
    issue(path == none ? Reason::ambiguous_scan : Reason::missing_scan, path);
  if (out.fragments.empty() && out.issues.empty())
    issue(Reason::missing_fragment, out.file_path);
  return out;
}
