// Inside Loader. Reuse project path policy, XRef tables and byte caches.
// Asset IDs and file ordinals never cross a graph boundary.
void light_resources() {
  using Use = LightResourceUse;
  auto result = std::make_shared<LightResources>();
  uint64_t remaining = std::min<uint64_t>(options.reader.max_objects, none - 1);
  auto debit = [&](uint64_t n) {
    require(n <= remaining, "light resource record limit");
    remaining -= n;
  };
  auto add_use = [](LightResourceAsset &a, std::string_view property) -> Use & {
    auto &u = a.uses.emplace_back();
    u.property = property;
    if (property == "lightProfileFileName")
      u.role = Use::Role::profile;
    else if (property == "projMap")
      u.role = Use::Role::projection;
    else if (property == "shadowColMap")
      u.role = Use::Role::shadow_color;
    return u;
  };
  ExternalReferenceTable empty_table;
  ExternalReferenceIndex empty_xrefs(empty_table);
  auto scopes = project_light_scopes(out, remaining);
  for (auto &scope : scopes) {
    const auto sid = scope.source;
    const auto &source = out.sources.at(sid);
    LightResources::Scope group;
    group.source = sid;
    group.model = scope.model;
    auto collect = [&](const ObjectGraph &g, Id gid, Id block,
                       const SavedItems *saved) {
      const size_t start = group.assets.size();
      std::map<Id, size_t> positions;
      auto user = [&](Id item, Id light) {
        if (light == none)
          return;
        const auto &o = g.objects.at(light);
        if (o.references.empty() || o.references.front().object == none)
          return;
        const auto ref = o.references.front();
        require(o.references.size() == 1 && ref.graph == gid &&
                    ref.object < g.objects.size(),
                "light asset outside graph");
        auto [it, fresh] =
            positions.try_emplace(ref.object, group.assets.size());
        if (fresh) {
          debit(1);
          auto &a = group.assets.emplace_back();
          a.block = block;
          a.asset = ref;
          a.protein = g.objects[ref.object].type == 182;
        }
        debit(1);
        group.assets[it->second].users.push_back({item, light});
      };
      if (saved) {
        for (Id i = 0; i < saved->items.size(); ++i)
          if (const auto &l = saved->items[i].light)
            user(i, l->object);
      } else {
        for (Id i = 0; i < g.objects.size(); ++i)
          if (g.objects[i].type >= 27 && g.objects[i].type <= 29)
            user(none, i);
      }
      auto resolve = [&](LightResourceFile &f, unsigned mode, bool null = false,
                         const ProteinUriReadResolution *uri = nullptr) {
        if (f.embedded != none) {
          auto *bytes = &g.embedded_files.at(f.embedded).bytes;
          if (saved)
            f.bytes = {source.products, bytes};
          else
            f.bytes = {source.scene, bytes};
          f.status = "embedded";
          return;
        }
        f.reference = file_reference(sid, f.requested_path, mode, null, uri);
        f.status = f.reference->status;
        if (f.reference->resource_blocks.size() > 1) {
          f.status = "ambiguous_resource";
          return;
        }
        if (options.load_textures) {
          try {
            f.bytes = reference_bytes(*f.reference);
          } catch (const std::exception &e) {
            f.status = "resource_read_error";
            f.diagnostic = e.what();
          }
        }
      };
      if (positions.empty())
        return;
      // Index embedded slots once per graph, including interleaved owners.
      std::map<Id, std::vector<Id>> embedded;
      if (source.version >= 443) {
        debit(g.embedded_files.size());
        for (Id i = 0; i < g.embedded_files.size(); ++i) {
          Id owner = g.embedded_files[i].owner;
          if (positions.contains(owner))
            embedded[owner].push_back(i);
        }
      }
      std::optional<ProteinGraphIndex> index;
      for (auto &a : std::span(group.assets).subspan(start)) {
        const auto owner = a.asset.object;
        if (a.protein) {
          if (!index)
            index.emplace(g, gid);
          auto &context = file_context(source.path, source.embedded_blocks);
          const auto &xrefs = context.xrefs ? *context.xrefs : empty_xrefs;
          for (auto node : index->reachable(owner)) {
            debit(1);
            for (const auto &slot : index->uris(node.object)) {
              debit(3);
              const auto &property =
                  g.objects.at(slot.owner).protein_properties.at(slot.property);
              auto &u = add_use(a, resolve_string(g, property.name));
              u.owner = slot.owner;
              u.parameter = slot.property;
              u.ordinal = slot.ordinal;
              u.reachable = true;
              u.enabled_path = node.enabled_path;
              u.value = resolve_string(g, slot.string);
              u.first = static_cast<Id>(a.targets.size());
              u.count = 1;
              a.targets.push_back(static_cast<Id>(a.files.size()));
              auto &f = a.files.emplace_back();
              f.alias = f.requested_path = u.value;
              const auto uri = xrefs.resolve_protein_uri(
                  *index, slot.owner, slot.property, slot.ordinal,
                  options.protein_protocols, options.protein_url_generation);
              if (uri.embedded)
                f.embedded = slot.embedded_file;
              resolve(f, 3, slot.string == none, &uri);
            }
          }
          continue;
        }
        auto data = light_asset_files(g, owner, source.version, embedded[owner],
                                      remaining, a.diagnostic);
        auto &links = data.values.graph;
        debit(links.candidates.size());
        a.targets = std::move(links.candidates);
        for (const auto &slot : data.files) {
          auto &f = a.files.emplace_back();
          f.slot = static_cast<Id>(a.files.size() - 1);
          f.embedded = slot.embedded;
          f.alias = resolve_string(g, slot.name);
          f.requested_path = resolve_string(g, slot.path);
          if (f.embedded == none && !a.diagnostic.empty())
            f.status = "invalid_asset";
          else
            resolve(f, 1, slot.path == none);
        }
        std::map<std::string_view, Id> direct;
        for (size_t i = 0; i < links.uris.size(); ++i) {
          const auto &uri = links.description.uris[i];
          auto &u = add_use(a, uri.property);
          u.value = uri.value;
          u.owner = uri.owner;
          u.parameter = uri.parameter;
          u.ordinal = uri.ordinal;
          const auto &node = links.nodes.at(uri.owner);
          u.reachable = node.reachable;
          u.enabled_path = node.enabled_path;
          const auto &match = links.uris[i];
          u.first = match.first;
          u.count = match.count;
          if (match.status != AssetUriMatch::Status::missing)
            continue;
          auto [it, fresh] =
              direct.try_emplace(uri.value, static_cast<Id>(a.targets.size()));
          u.first = it->second;
          u.count = 1;
          if (fresh) {
            debit(2);
            a.targets.push_back(static_cast<Id>(a.files.size()));
            auto &f = a.files.emplace_back();
            f.requested_path = uri.value;
            resolve(f, 2);
          }
        }
      }
    };
    if (scope.model != none && !source.studio) {
      const auto &graphs = source.scene->models.at(scope.model).graphs;
      for (Id i = 0; i < graphs.size(); ++i)
        collect(graphs[i], i, none, nullptr);
    }
    for (Id bi : scope.lights) {
      const auto &b = source.products->blocks.at(bi);
      if (b.status == ProductStatus::decoded)
        if (auto *saved = std::get_if<SavedItems>(&b.value))
          collect(saved->objects, 0, bi, saved);
    }
    if (!group.assets.empty()) {
      group.nodes = std::move(scope.nodes);
      result->scopes.push_back(std::move(group));
    }
  }
  out.light_resources = std::move(result);
}
