// Included inside namespace nwd.
namespace {
std::pair<std::string_view, std::string_view>
sheet_parts(std::string_view name) {
  auto pos = name.rfind('\\');
  if (pos == name.npos)
    return {{}, name};
  return {name.substr(0, pos), name.substr(pos + 1)};
}
bool sheet_product(std::string_view kind) {
  return kind == "LcOpOdyFileInfoChunk" || kind == "LcOpOdyScenePropsChunk" ||
         kind == "LcOpBackgroundElement" || kind == "LcOpThumb:png" ||
         kind == "LcOpCurrentViewElement" || kind == "LcOpLightsElement" ||
         kind == "LcOpHeadlightElement";
}
template <typename T>
const T *sheet_value(const ProductData &data, Id block,
                     std::string_view kind) noexcept {
  if (block >= data.blocks.size() || block >= data.chunks.size() ||
      data.blocks[block].status != ProductStatus::decoded ||
      sheet_parts(data.chunks[block].name).second != kind)
    return nullptr;
  return std::get_if<T>(&data.blocks[block].value);
}
SheetCatalog build_sheets(const ProductData &data, std::span<const Model> models) {
  using detail::require;
  require(data.chunks.size() == data.blocks.size() && data.chunks.size() < none &&
              models.size() < none,
          "invalid sheet directory size");
  SheetCatalog out;
  std::unordered_map<std::string_view, Id> index;
  auto scope = [&](std::string_view name) -> SheetScope & {
    require(out.scopes.size() < none, "sheet namespace limit");
    auto [it, added] = index.emplace(name, static_cast<Id>(out.scopes.size()));
    if (added)
      out.scopes.emplace_back().id = name;
    return out.scopes[it->second];
  };
  for (Id i = 0; i < data.chunks.size(); ++i) {
    const auto &name = data.chunks[i].name;
    auto [prefix, leaf] = sheet_parts(name);
    if (name == "LcOpOdyFileInfoChunk")
      out.file_info_blocks.push_back(i);
    else if (leaf == "LcOpNwfSceneSet")
      scope(prefix).scene_sets.push_back(i);
    else if (leaf == "LcOpNwdGeometry")
      scope(prefix).geometry.push_back(i);
    else if (leaf == "LcOpNwdPartition")
      scope(prefix).partitions.push_back(i);
    else if (leaf == "LcOpOdyScenePropsChunk")
      scope(prefix).scene_properties.push_back(i);
    else if (leaf == "LcOpBackgroundElement")
      scope(prefix).backgrounds.push_back(i);
    else if (leaf == "LcOpThumb:png")
      scope(prefix).thumbnails.push_back(i);
    else if (leaf == "LcOpCurrentViewElement")
      scope(prefix).current_views.push_back(i);
    else if (leaf == "LcOpLightsElement")
      scope(prefix).lights.push_back(i);
    else if (leaf == "LcOpHeadlightElement")
      scope(prefix).headlights.push_back(i);
  }
  for (Id i = 0; i < models.size(); ++i)
    scope(models[i].name).models.push_back(i);
  for (Id block : out.file_info_blocks) {
    auto *saved = sheet_value<SavedItems>(data, block, "LcOpOdyFileInfoChunk");
    if (!saved || saved->items.empty() || saved->root_count != 1 ||
        !saved->items[0].file_info || !saved->items[0].complete) {
      out.default_status = SheetDefaultStatus::incomplete;
      continue;
    }
    require(saved->items.size() < none, "sheet item count limit");
    const auto &file = *saved->items[0].file_info;
    size_t matches = 0;
    for (Id i = 1; i < saved->items.size(); ++i) {
      const auto &item = saved->items[i];
      if (item.parent != 0 || !item.sheet_info || !item.complete)
        continue;
      const auto &name = item.sheet_info->sheet_id;
      scope(name).items.push_back({block, i});
      if (item.sheet_info->sheet_id_is_null == file.default_sheet_id_is_null &&
          name == file.default_sheet_id)
        ++matches;
    }
    if (out.file_info_blocks.size() == 1) {
      if (matches == 1) {
        out.default_scope = index.at(file.default_sheet_id);
        out.default_status = SheetDefaultStatus::matched;
      } else {
        out.default_status = matches == 0 ? SheetDefaultStatus::unmatched
                                          : SheetDefaultStatus::ambiguous;
      }
    }
  }
  if (out.file_info_blocks.size() > 1)
    out.default_status = SheetDefaultStatus::ambiguous;
  return out;
}
} // namespace
SheetCatalog sheet_catalog(const ProductData &data) {
  return build_sheets(data, {});
}
SheetCatalog sheet_catalog(const Scene &scene) {
  detail::require(bool(scene.products), "sheet catalog requires scene products");
  return build_sheets(*scene.products, scene.models);
}
const SheetScope *SheetCatalog::find(std::string_view id) const noexcept {
  for (const auto &s : scopes)
    if (s.id == id)
      return &s;
  return nullptr;
}
const SheetScope *SheetCatalog::saved_default() const noexcept {
  return default_status == SheetDefaultStatus::matched &&
                 default_scope < scopes.size()
             ? &scopes[default_scope]
             : nullptr;
}
const SavedItem *sheet_item(const ProductData &data, SheetItemRef ref) noexcept {
  const auto *s = sheet_value<SavedItems>(data, ref.block, "LcOpOdyFileInfoChunk");
  if (!s || ref.item >= s->items.size())
    return nullptr;
  const auto &item = s->items[ref.item];
  return item.parent == 0 && item.complete && item.sheet_info ? &item : nullptr;
}
struct SheetSourceIndex::Impl {
  using Guid = std::array<uint8_t, 16>;
  struct Context {
    Id block = none;
    bool duplicate = false, loaded = false;
    std::map<Guid, std::vector<Id>> by_source;
  };
  const ProductData &data;
  ExternalReferenceScope scope;
  std::optional<ExternalReferenceIndex> xrefs;
  std::unordered_map<std::string_view, Context> contexts;

  Impl(const ProductData &products, const NwfData *nwf)
      : data(products), scope(external_reference_scope(products)) {
    if (scope.table)
      xrefs.emplace(*scope.table);
    for (Id i = 0; i < data.chunks.size(); ++i) {
      const auto [name, kind] = sheet_parts(data.chunks[i].name);
      if (kind != "LcOpNwfSceneSet")
        continue;
      auto &context = contexts[name];
      if (context.block == none)
        context.block = i;
      else
        context.duplicate = true;
    }
    if (!nwf)
      return;
    auto add = [&](std::string_view name, Id block,
                   const std::vector<NwfReference> &refs) {
      const auto it = contexts.find(name);
      if (it == contexts.end() || it->second.block != block)
        return;
      auto &context = it->second;
      if (context.duplicate || context.loaded) {
        context.duplicate = true;
        return;
      }
      context.loaded = true;
      detail::require(refs.size() < none, "sheet reference count limit");
      for (Id i = 0; i < refs.size(); ++i)
        if (refs[i].source_guid != Guid{})
          context.by_source[refs[i].source_guid].push_back(i);
    };
    add(nwf->path_map_namespace, nwf->scene_set_chunk, nwf->references);
    for (const auto &c : nwf->additional_contexts)
      add(c.name_space, c.scene_set_chunk, c.references);
  }

  const SavedSheetInfo *info(SheetItemRef ref) const {
    auto *item = sheet_item(data, ref);
    if (!item || data.chunks[ref.block].name != "LcOpOdyFileInfoChunk")
      return nullptr;
    const auto &saved = std::get<SavedItems>(data.blocks[ref.block].value);
    if (saved.root_count != 1 || !ref.item || !saved.items[0].complete ||
        !saved.items[0].file_info)
      return nullptr;
    return &*item->sheet_info;
  }
};
SheetSourceIndex::SheetSourceIndex(const ProductData &data, const NwfData *nwf)
    : impl(std::make_shared<Impl>(data, nwf)) {}
SheetInitialPath SheetSourceIndex::initial_path(SheetItemRef ref) const {
  SheetInitialPath result;
  result.scope = impl->scope.status;
  result.xref_block = impl->scope.block;
  const auto *info = impl->info(ref);
  if (!info || !info->initial_file)
    return result;
  ExternalReadPathResolution read;
  if (info->initial_file_is_null || info->legacy_file_and_sheet_is_null) {
    read.status = ExternalReadPathStatus::null_path;
  } else {
    auto source = detail::xref_string(*info->initial_file, true);
    if (!source.valid) {
      read.status = ExternalReadPathStatus::invalid_encoding;
      read.path = std::move(source.value);
    } else if (impl->xrefs) {
      read = impl->xrefs->query_path(source.value);
    } else if (result.scope == ExternalReferenceScopeStatus::absent ||
               source.value.empty()) {
      read.path = std::move(source.value);
    } else {
      return result;
    }
  }
  result.file = std::move(read);
  return result;
}
SheetSourceLink SheetSourceIndex::source_link(SheetItemRef ref) const {
  using Status = SheetSourceStatus;
  SheetSourceLink result;
  const auto *info = impl->info(ref);
  if (!info)
    return result;
  if (info->sheet_id_is_null) {
    result.status = Status::no_scene_set;
    return result;
  }
  const auto it = impl->contexts.find(info->sheet_id);
  if (it == impl->contexts.end()) {
    result.status = Status::no_scene_set;
    return result;
  }
  const auto &context = it->second;
  if (context.duplicate) {
    result.status = Status::duplicate_scene_set;
    return result;
  }
  result.scene_set = context.block;
  if (!context.loaded)
    result.status = Status::context_unavailable;
  else if (!info->source_guid || *info->source_guid == Impl::Guid{})
    result.status = Status::no_source_guid;
  else if (auto match = context.by_source.find(*info->source_guid);
           match != context.by_source.end()) {
    result.references = match->second;
    result.status = result.references.size() == 1 ? Status::unique
                                                  : Status::ambiguous;
  } else
    result.status = Status::unmatched;
  return result;
}
SheetGuidStatus sheet_scene_guid(const ProductData &data, SheetItemRef ref,
                                 Id block) noexcept {
  auto *item = sheet_item(data, ref);
  auto *props = sheet_value<SceneProperties>(data, block, "LcOpOdyScenePropsChunk");
  if (!item || !props || !props->guid || !item->sheet_info->source_guid ||
      sheet_parts(data.chunks[block].name).first != item->sheet_info->sheet_id)
    return SheetGuidStatus::unavailable;
  const auto &a = *item->sheet_info->source_guid;
  const auto &b = *props->guid;
  constexpr std::array<uint8_t, 16> empty{};
  if (a == empty || b == empty)
    return SheetGuidStatus::unavailable;
  return a == b ? SheetGuidStatus::equal : SheetGuidStatus::different;
}
std::optional<MetadataPaperStyleFields>
sheet_paper(const ProductData &data, Id block) noexcept {
  auto *bg = sheet_value<Background>(data, block, "LcOpBackgroundElement");
  if (!bg || bg->paper_style >= bg->objects.objects.size())
    return std::nullopt;
  return metadata_paper_style_fields(bg->objects.objects[bg->paper_style]);
}
