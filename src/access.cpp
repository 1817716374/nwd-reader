#include "geometry_stream.hpp"
#include "xref_string.hpp"
namespace nwd {
struct FileProtocolContext::Impl {
  std::vector<FileProtocolRegistration> registrations;
  std::unordered_map<std::u16string, Id> schemes;
  Id fallback = none;
  std::function<bool(char16_t)> classify_character;
  Impl(std::vector<FileProtocolRegistration> entries,
       const std::optional<std::u16string> &default_scheme,
       std::function<bool(char16_t)> predicate)
      : registrations(std::move(entries)),
        classify_character(std::move(predicate)) {
    detail::require(registrations.size() < none,
                    "file protocol registry limit");
    for (Id i = 0; i < registrations.size(); ++i) {
      auto &entry = registrations[i];
      detail::require(entry.type == FileUrlType::local ||
                          entry.type == FileUrlType::remote,
                      "invalid registered file protocol type");
      if (auto nul = entry.scheme.find(u'\0'); nul != entry.scheme.npos)
        entry.scheme.resize(nul);
      schemes.emplace(entry.scheme, i);
    }
    if (default_scheme) {
      auto key = default_scheme->substr(0, default_scheme->find(u'\0'));
      if (auto it = schemes.find(key); it != schemes.end())
        fallback = it->second;
    }
  }
};
FileProtocolContext::FileProtocolContext(
    std::vector<FileProtocolRegistration> registrations,
    std::optional<std::u16string> default_scheme,
    std::function<bool(char16_t)> predicate)
    : impl(std::make_shared<Impl>(std::move(registrations), default_scheme,
                                  std::move(predicate))) {}
FileUrlClassification
FileProtocolContext::classify(std::optional<std::u16string_view> input,
                              FileUrlGeneration generation) const {
  detail::require(generation == FileUrlGeneration::v2017 ||
                      generation == FileUrlGeneration::v2026,
                  "unverified file URL generation");
  FileUrlClassification out;
  // The newer GetURLType wrapper copies nullptr into an empty std::wstring;
  // the older wrapper passes nullptr directly to Crack, which rejects it.
  if (!input && generation == FileUrlGeneration::v2017) {
    out.status = FileUrlStatus::invalid_url;
    return out;
  }
  auto path = input.value_or(std::u16string_view{});
  path = path.substr(0, path.find(u'\0'));
  if (path.size() >= 8192) {
    out.status = FileUrlStatus::invalid_url;
    return out;
  }
  path = path.substr(0, path.find(u'#'));
  const auto colon = path.find(u':');
  if (colon == 0) {
    out.status = FileUrlStatus::invalid_url;
    return out;
  }
  if (colon != path.npos && path.substr(colon).starts_with(u"://")) {
    bool valid = true, unknown = false;
    for (char16_t c : path.substr(0, colon)) {
      if (c > 127) {
        if (!impl->classify_character)
          unknown = true;
        else if (!impl->classify_character(c))
          valid = false;
      } else if (!((c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z') ||
                   (c >= u'0' && c <= u'9') || c == u'+' || c == u'-' ||
                   c == u'.')) {
        valid = false;
      }
    }
    if (valid) {
      out.scheme = path.substr(0, colon);
      if (unknown) {
        out.status = FileUrlStatus::requires_character_classification;
        return out;
      }
    }
  }
  auto it = impl->schemes.find(out.scheme);
  if (it != impl->schemes.end())
    out.protocol = it->second;
  else if (out.scheme.empty() && impl->fallback != none) {
    out.protocol = impl->fallback;
    out.used_default = true;
  }
  if (out.protocol != none) {
    out.type = impl->registrations[out.protocol].type;
    out.status = FileUrlStatus::classified;
  }
  return out;
}
std::optional<EmbeddedReference>
parse_embedded_reference(std::u16string_view path) {
  path = path.substr(0, path.find(u'\0'));
  if (!path.starts_with(u"nwd:///"))
    return {};
  // CrackEmbedded starts at length - 2, so a final '#' is part of the
  // resource name only when there is another separator before it.
  const auto separator = path.rfind(u'#', path.size() - 2);
  if (separator == path.npos)
    return {};
  return EmbeddedReference{std::u16string(path.substr(7, separator - 7)),
                           "nwd:" +
                               detail::xref_utf8(path.substr(separator + 1)),
                           path.starts_with(u"nwd:///.#")};
}
struct EmbeddedResourceIndex::Impl {
  std::unordered_map<std::string_view, std::vector<Id>> entries;
  explicit Impl(std::span<const Chunk> chunks) {
    detail::require(chunks.size() < none, "embedded resource directory limit");
    for (Id i = 0; i < chunks.size(); ++i) {
      auto name = std::string_view(chunks[i].name);
      name = name.substr(0, name.find('\0'));
      if (name.starts_with("nwd:"))
        entries[name].push_back(i);
    }
  }
};
EmbeddedResourceIndex::EmbeddedResourceIndex(std::span<const Chunk> chunks)
    : impl(std::make_shared<Impl>(chunks)) {}
EmbeddedResourceLookup
EmbeddedResourceIndex::find(std::string_view chunk_name) const {
  chunk_name = chunk_name.substr(0, chunk_name.find('\0'));
  const auto found = impl->entries.find(chunk_name);
  if (found == impl->entries.end())
    return {};
  return {found->second.front(), found->second};
}
namespace {
ExternalReferenceScope reference_scope(std::span<const Chunk> chunks,
                                       const ProductData *products) {
  ExternalReferenceScope out;
  detail::require(chunks.size() < none, "XRef directory entry limit");
  for (Id i = 0; i < chunks.size(); ++i) {
    if (chunks[i].name != "LcOpXRefTable")
      continue;
    if (out.block != none)
      return {ExternalReferenceScopeStatus::ambiguous, none, nullptr};
    out.block = i;
    out.status = ExternalReferenceScopeStatus::unavailable;
  }
  if (out.block == none || !products || out.block >= products->blocks.size() ||
      out.block >= products->chunks.size() ||
      products->chunks[out.block].name != chunks[out.block].name)
    return out;
  const auto &block = products->blocks[out.block];
  if (block.status != ProductStatus::decoded)
    return out;
  out.table = std::get_if<ExternalReferenceTable>(&block.value);
  if (out.table)
    out.status = ExternalReferenceScopeStatus::available;
  return out;
}
} // namespace
ExternalReferenceScope external_reference_scope(const Scene &scene) {
  return reference_scope(scene.chunks, scene.products.get());
}
ExternalReferenceScope external_reference_scope(const ProductData &products) {
  return reference_scope(products.chunks, &products);
}
ExternalReferenceScope external_reference_scope(std::span<const Chunk> chunks) {
  return reference_scope(chunks, nullptr);
}
std::u16string expand_embedded_reference_path(std::u16string_view path,
                                              std::u16string_view filename) {
  path = path.substr(0, path.find(u'\0'));
  filename = filename.substr(0, filename.find(u'\0'));
  if (filename.empty() || !path.starts_with(u"nwd:///.#"))
    return std::u16string(path);
  std::u16string result(u"nwd:///");
  result.append(filename);
  result.push_back(u'#');
  result.append(path.substr(9));
  return result;
}
struct ExternalReferenceIndex::Impl {
  using Paths = std::span<const std::pair<std::string, std::string>>;
  Paths paths;
  std::unordered_map<std::string_view, std::vector<Id>> entries;
  struct ReadEntries {
    std::vector<Id> entries;
    detail::XRefString target;
    bool key_replaced = false;
  };
  std::unordered_map<std::u16string, ReadEntries> read_entries;
  ExternalReadPathResolution query(ExternalReadPathResolution result) const {
    if (result.status != ExternalReadPathStatus::original || result.path.empty())
      return result;
    const auto found = read_entries.find(result.path);
    if (found == read_entries.end())
      return result;
    const auto &read = found->second;
    result.status = ExternalReadPathStatus::remapped;
    result.entry = read.entries.back();
    result.entries = read.entries;
    result.path = read.target.value;
    result.table_encoding_replaced = read.key_replaced || !read.target.valid;
    return result;
  }
  explicit Impl(Paths source) : paths(source) {
    detail::require(paths.size() < none, "XRef index entry limit");
    for (Id i = 0; i < paths.size(); ++i) {
      entries[paths[i].first].push_back(i);
      auto key = detail::xref_string(paths[i].first);
      auto &read = read_entries[std::move(key.value)];
      read.entries.push_back(i);
      read.key_replaced = !key.valid;
      read.target = detail::xref_string(paths[i].second);
    }
  }
};
ExternalReferenceIndex::ExternalReferenceIndex(
    const ExternalReferenceTable &table)
    : impl(std::make_shared<Impl>(table.path_remaps)) {}
ExternalReferenceIndex::ExternalReferenceIndex(const NwfData &data)
    : impl(std::make_shared<Impl>(data.path_remaps)) {}
ExternalPathResolution
ExternalReferenceIndex::resolve(const ExternalGeometry &g) const {
  if (g.null_strings[2])
    return {ExternalPathStatus::null_path, {}, {}};
  ExternalPathResolution result{
      ExternalPathStatus::original, g.source_path, {}};
  // Native ReadEntry bypasses lookup for both null and empty input.
  if (g.source_path.empty())
    return result;
  const auto found = impl->entries.find(g.source_path);
  if (found == impl->entries.end())
    return result;
  result.entries = found->second;
  if (found->second.size() != 1) {
    result.status = ExternalPathStatus::ambiguous;
    return result;
  }
  result.status = ExternalPathStatus::remapped;
  result.path = impl->paths[found->second.front()].second;
  return result;
}
static ExternalReadPathResolution binary_path(std::string_view bytes,
                                              bool is_null) {
  ExternalReadPathResolution result;
  if (is_null) {
    result.status = ExternalReadPathStatus::null_path;
    return result;
  }
  auto source = detail::xref_string(bytes, true);
  result.path = std::move(source.value);
  // ReadWideString sets stream error before ReadEntry can consult the table.
  if (!source.valid)
    result.status = ExternalReadPathStatus::invalid_encoding;
  return result;
}
ExternalReadPathResolution
ExternalReferenceIndex::resolve_read_path(const ExternalGeometry &g) const {
  return impl->query(binary_path(g.source_path, g.null_strings[2]));
}
ExternalReadPathResolution
ExternalReferenceIndex::scene_path(const NwfReference &r) const {
  return impl->query(binary_path(r.original_path, r.original_path_is_null));
}
ExternalReadPathResolution
ExternalReferenceIndex::query_path(std::u16string_view path) const {
  ExternalReadPathResolution result;
  result.path = path.substr(0, path.find(u'\0'));
  return impl->query(std::move(result));
}
namespace {
ProteinUriReadResolution
read_protein_uri(const ObjectGraph &graph, Id owner, Id property, Id ordinal,
                 const ProteinUriSlot *indexed = nullptr) {
  using detail::require;
  require(owner < graph.objects.size(), "Protein URI owner outside graph");
  const auto &object = graph.objects[owner];
  require(property < object.protein_properties.size(),
          "Protein URI property outside object");
  const auto &p = object.protein_properties[property];
  require(p.type == 13 && p.strings.size() == p.count && ordinal < p.count,
          "invalid Protein URI property or ordinal");
  ProteinUriReadResolution out;
  out.string = p.strings[ordinal];
  // File ordinals are local to the property, not the enclosing object.
  // Never search all graph resources by owner/name or merge duplicate URIs.
  if (indexed) {
    out.embedded_file = indexed->embedded_file;
    if (out.embedded_file != none)
      out.embedded = &graph.embedded_files[out.embedded_file];
  } else
    for (const auto id : p.embedded_files) {
      require(id < graph.embedded_files.size(),
              "Protein URI file outside graph");
      const auto &file = graph.embedded_files[id];
      require(file.owner == owner && file.ordinal < p.count,
              "Protein URI embedded ownership mismatch");
      if (file.ordinal == ordinal) {
        require(!out.embedded, "duplicate Protein URI embedded ordinal");
        out.embedded_file = id;
        out.embedded = &file;
      }
    }
  auto &read = out.reference;
  if (out.string == none) {
    read.status = ExternalReadPathStatus::null_path;
    return out;
  }
  require(out.string < graph.strings.size(),
          "Protein URI string outside graph");
  auto source = detail::xref_string(graph.strings[out.string], true);
  read.path = std::move(source.value);
  if (!source.valid) {
    read.status = ExternalReadPathStatus::invalid_encoding;
    return out;
  }
  return out;
}
} // namespace
ProteinUriReadResolution
ExternalReferenceIndex::query_protein(ProteinUriReadResolution out,
                                      FileUrlType url_type) const {
  auto &read = out.reference;
  if (out.embedded || read.status != ExternalReadPathStatus::original)
    return out;
  const auto &path = read.path;
  // LcUSysFile::IsAbsoluteW, verified in both generations. It deliberately
  // accepts any first UTF-16 unit in X:/ and requires two leading backslashes.
  const bool absolute =
      (!path.empty() && path[0] == u'/') ||
      (path.size() >= 3 && path[1] == u':' &&
       (path[2] == u'/' || path[2] == u'\\')) ||
      (path.size() >= 2 && path[0] == u'\\' && path[1] == u'\\');
  out.uses_xref = url_type == FileUrlType::remote ||
                  (url_type == FileUrlType::local && absolute);
  if (out.uses_xref)
    read = impl->query(std::move(read));
  return out;
}
ProteinUriReadResolution
ExternalReferenceIndex::resolve_protein_uri(const ObjectGraph &graph, Id owner,
                                            Id property, Id ordinal,
                                            FileUrlType url_type) const {
  detail::require(url_type == FileUrlType::local ||
                      url_type == FileUrlType::remote ||
                      url_type == FileUrlType::unsupported,
                  "invalid Protein URI protocol classification");
  return query_protein(read_protein_uri(graph, owner, property, ordinal),
                       url_type);
}
ProteinUriReadResolution ExternalReferenceIndex::resolve_protein_uri(
    const ObjectGraph &graph, Id owner, Id property, Id ordinal,
    const FileProtocolContext &context, FileUrlGeneration generation) const {
  auto out = read_protein_uri(graph, owner, property, ordinal);
  if (out.embedded || out.reference.status != ExternalReadPathStatus::original)
    return out;
  out.classification = context.classify(out.reference.path, generation);
  const auto type = out.classification->type;
  return query_protein(std::move(out), type);
}
ProteinUriReadResolution ExternalReferenceIndex::resolve_protein_uri(
    const ProteinGraphIndex &index, Id owner, Id property, Id ordinal,
    const FileProtocolContext &context, FileUrlGeneration generation) const {
  const auto &slot = index.uri(owner, property, ordinal);
  auto out = read_protein_uri(index.graph(), owner, property, ordinal, &slot);
  if (out.embedded || out.reference.status != ExternalReadPathStatus::original)
    return out;
  out.classification = context.classify(out.reference.path, generation);
  const auto type = out.classification->type;
  return query_protein(std::move(out), type);
}
namespace {
template <typename T>
const T *geometry_payload(const std::vector<T> &table, Id id) {
  const auto it = std::lower_bound(
      table.begin(), table.end(), id,
      [](const auto &v, Id key) { return v.owner < key; });
  detail::require(it != table.end() && it->owner == id,
                  "missing geometry payload");
  return &*it;
}
} // namespace
GeometryResultView resolve_geometry_result(const Model &model,
                                           Reference attribute) {
  using detail::require;
  require(attribute.graph == none || attribute.graph < model.graphs.size(),
          "geometry attribute graph outside model");
  const auto &graph = attribute.graph == none ? model.shared_nodes
                                              : model.graphs[attribute.graph];
  require(attribute.object < graph.objects.size(),
          "geometry attribute outside graph");
  const auto fields = metadata_geometry_result(graph.objects[attribute.object]);
  require(fields.has_value(), "expected a geometry result attribute");
  GeometryResultView out;
  out.result = *fields;
  const auto target = fields->geometry_reference;
  if (target.object == none)
    return out;
  require(target.graph == attribute.graph && graph.geometry_arena &&
              target.object < graph.objects.size(),
          "geometry result target outside graph");
  out.reference =
      geometry_payload(graph.geometry_arena->references, target.object);
  const auto &ref = *out.reference;
  if (ref.uses_store) {
    require(ref.data_id && ref.data_id <= model.geometries.size(),
            "geometry result outside page table");
    out.geometry = ref.data_id - 1;
  } else {
    const auto owner = graph.objects[target.object].type == 93
                           ? ref.inline_geometry
                           : target.object;
    require(owner != none, "missing geometry result target");
    out.local = geometry_object_view(graph, owner);
    if (attribute.graph == 0 && model.inline_projection) {
      out.geometry =
          geometry_payload(model.inline_projection->geometries, owner)->value;
      require(out.geometry < model.geometries.size(),
              "geometry result outside inline projection");
    }
  }
  return out;
}
const ObjectGraph *record_graph(const Model &m, ModelRecord record) noexcept {
  const ObjectGraph *graph = nullptr;
  switch (record.scope) {
  case ModelRecordScope::geometry:
    return nullptr;
  case ModelRecordScope::geometry_page:
    if (record.index < m.geometries.size())
      graph = detail::page_graph(m.geometries[record.index]);
    break;
  case ModelRecordScope::metadata:
    if (record.index < m.graphs.size())
      graph = &m.graphs[record.index];
    break;
  case ModelRecordScope::shared_nodes:
    if (record.index == none)
      graph = &m.shared_nodes;
    break;
  }
  return graph && record.object < graph->objects.size() ? graph : nullptr;
}
const ExternalGeometry *external_descriptor(const Model &m,
                                            ModelRecord record) noexcept {
  if (record.scope == ModelRecordScope::geometry)
    return record.index < m.geometries.size() && record.object == none
               ? m.geometries[record.index].external.get()
               : nullptr;
  const auto *graph = record_graph(m, record);
  if (!graph || !graph->geometry_arena ||
      graph->objects[record.object].type != 181)
    return nullptr;
  const auto &table = graph->geometry_arena->special;
  const auto it = std::lower_bound(
      table.begin(), table.end(), record.object,
      [](const GeometrySpecialObject &item, Id id) { return item.owner < id; });
  return it != table.end() && it->owner == record.object
             ? it->data.external.get()
             : nullptr;
}
GeometryObjectView geometry_object_view(const ObjectGraph &graph, Id owner) {
  using detail::require;
  if (owner == none)
    return {};
  require(graph.geometry_arena && owner < graph.objects.size(),
          "geometry object outside graph");
  const auto &arena = *graph.geometry_arena;
  GeometryObjectView out;
  out.graph = &graph;
  out.owner = owner;
  const auto type = graph.objects[owner].type;
  if (type == 12)
    out.primitive = &geometry_payload(arena.legacy_geometries, owner)->primitive;
  else if ((type >= 94 && type <= 96) || type == 62 || type == 80 || type == 81)
    out.primitive = geometry_payload(arena.primitives, owner);
  else {
    out.special = &geometry_payload(arena.special, owner)->data;
    require(out.special->type == type, "geometry class mismatch");
    return out;
  }
  if (out.primitive->coordinates != none)
    out.coordinates =
        geometry_payload(arena.coordinates, out.primitive->coordinates);
  for (size_t i = 0; i < out.attributes.size(); ++i) {
    const Id id = out.primitive->attributes[i];
    if (id != none)
      out.attributes[i] = &geometry_payload(arena.attributes, id)->data;
  }
  return out;
}
GeometryObjectView billboard_child(const Model &model, const Geometry &g) {
  detail::require(g.type == 101 && g.billboard, "expected a billboard");
  const auto &b = *g.billboard;
  if (b.child.object == none)
    return {};
  const ObjectGraph *graph = b.record_graph.get();
  if (!graph) {
    if (b.child.graph == none)
      graph = &model.shared_nodes;
    else {
      detail::require(b.child.graph < model.graphs.size(),
                      "billboard graph outside model");
      graph = &model.graphs[b.child.graph];
    }
  }
  return geometry_object_view(*graph, b.child.object);
}
GeometryObjectView billboard_child(const GeometryObjectView &view) {
  detail::require(view.graph && view.special && view.special->type == 101 &&
                      view.special->billboard,
                  "expected a billboard view");
  return geometry_object_view(*view.graph, view.special->billboard->child.object);
}
static TextStyleResolution text_style(const Model &model, const Geometry &g,
                                      const ObjectGraph *source) {
  if (g.type != 103)
    return {};
  TextStyleResolution out{TextStyleStatus::unavailable};
  const auto *f = g.text_fields.get();
  if (!f || f->uses_shared_nodes) {
    const int64_t index =
        f ? f->shared_node_index
          : (g.text_style == none ? -1 : int64_t(g.text_style));
    if (index < 0)
      return {TextStyleStatus::null_style};
    out.graph = &model.shared_nodes;
    if (uint64_t(index) >= out.graph->roots.size())
      return out;
    out.object = out.graph->roots[size_t(index)];
  } else {
    out.object = f->inline_style.object;
    if (out.object == none)
      return {TextStyleStatus::null_style};
    if (source)
      out.graph = source;
    else if (f->record_graph)
      out.graph = f->record_graph.get();
    else if (f->inline_style.graph == none)
      out.graph = &model.shared_nodes;
    else if (f->inline_style.graph < model.graphs.size())
      out.graph = &model.graphs[f->inline_style.graph];
  }
  if (out.object == none)
    out.status = TextStyleStatus::null_style;
  else if (out.graph && out.object < out.graph->objects.size())
    out.status = out.graph->objects[out.object].type == 102
                     ? TextStyleStatus::resolved
                     : TextStyleStatus::wrong_type;
  return out;
}
TextStyleResolution resolve_text_style(const Model &model, const Geometry &g) {
  return text_style(model, g, nullptr);
}
TextStyleResolution resolve_graph_text_style(const Model &model,
                                             const GeometryObjectView &view) {
  if (!view.special)
    return {};
  return text_style(model, *view.special, view.graph);
}
} // namespace nwd
namespace nwd {
const AnimationObject *animation_object(const ObjectGraph &graph, Id id) {
  detail::require(id < graph.objects.size(), "animation object outside graph");
  if (graph.objects[id].type < 150 || graph.objects[id].type > 167)
    return nullptr;
  const auto &records = graph.animation_objects;
  auto it = std::lower_bound(
      records.begin(), records.end(), id,
      [](const AnimationObject &v, Id owner) { return v.owner < owner; });
  return it != records.end() && it->owner == id ? &*it : nullptr;
}
ModelIndex::ModelIndex(const Model &m) {
  using detail::require;
  require(!m.paths.empty(), "path index requires loaded hierarchy");
  require(m.paths.size() < none && m.instances.size() < none,
          "index exceeds 32-bit IDs");
  size_t n = m.paths.size();
  child_offsets_.resize(n + 1);
  instance_offsets_.resize(n + 1);
  require(m.paths[0].parent == none, "root path has parent");
  for (size_t i = 1; i < n; ++i) {
    auto parent = m.paths[i].parent;
    // The reader emits preorder paths. This also rejects cycles and extra
    // roots.
    require(parent < i, "path parent must precede child");
    ++child_offsets_[parent + 1];
  }
  for (const auto &instance : m.instances) {
    require(instance.path < n, "instance path outside hierarchy");
    ++instance_offsets_[instance.path + 1];
  }
  for (size_t i = 1; i <= n; ++i) {
    child_offsets_[i] += child_offsets_[i - 1];
    instance_offsets_[i] += instance_offsets_[i - 1];
  }
  children_.resize(n - 1);
  instances_.resize(m.instances.size());
  auto next = child_offsets_;
  for (Id i = 1; i < n; ++i)
    children_[next[m.paths[i].parent]++] = i;
  next = instance_offsets_;
  for (Id i = 0; i < m.instances.size(); ++i)
    instances_[next[m.instances[i].path]++] = i;
}
std::span<const Id> ModelIndex::children(Id path) const {
  detail::require(!child_offsets_.empty() && path < child_offsets_.size() - 1,
                  "child query path outside hierarchy");
  return std::span(children_).subspan(
      child_offsets_[path], child_offsets_[path + 1] - child_offsets_[path]);
}
std::span<const Id> ModelIndex::instances(Id path) const {
  detail::require(!instance_offsets_.empty() &&
                      path < instance_offsets_.size() - 1,
                  "instance query path outside hierarchy");
  return std::span(instances_)
      .subspan(instance_offsets_[path],
               instance_offsets_[path + 1] - instance_offsets_[path]);
}
ModelIndex::PathPrimitives ModelIndex::primitives(const Model &model,
                                                 Id path) const {
  PathPrimitives out;
  bool solid = true;
  for (auto id : instances(path)) {
    detail::require(id < model.instances.size() && model.instances[id].path == path,
                    "primitive query requires matching model index");
    const auto &i = model.instances[id];
    const auto types = primitive_types(model, i);
    out.count += i.primitive_count;
    out.types.mask |= types.mask;
    if (types.surfaces() && !fragment_flags(model, i).solid())
      solid = false;
  }
  out.all_surfaces_solid = solid && out.types.surfaces();
  return out;
}
size_t ModelIndex::storage_bytes() const {
  return (child_offsets_.size() + children_.size() + instance_offsets_.size() +
          instances_.size()) *
         sizeof(Id);
}
const Object &resolve_object(const Model &m, Reference r) {
  detail::require(r.graph < m.graphs.size(), "object graph outside model");
  const auto &graph = m.graphs[r.graph];
  detail::require(r.object < graph.objects.size(), "object outside graph");
  return graph.objects[r.object];
}
Reference path_reference(const Model &m, Id path) {
  detail::require(path < m.paths.size(), "path outside hierarchy");
  if (path == 0) {
    if (m.missing_partition()) {
      detail::require(m.hierarchy_root_alias != none,
                      "missing hierarchy alias");
      return {m.hierarchy_graph, m.hierarchy_root_alias};
    }
    detail::require(!m.graphs.empty() && !m.graphs[0].roots.empty(),
                    "missing partition root");
    return {0, m.graphs[0].roots[0]};
  }
  return {m.hierarchy_graph, m.paths[path].object};
}
const Object &path_object(const Model &m, Id path) {
  return resolve_object(m, path_reference(m, path));
}
std::string_view resolve_string(const ObjectGraph &graph, Id id) {
  if (id == none)
    return {};
  detail::require(id < graph.strings.size(), "string outside graph");
  return graph.strings[id];
}
} // namespace nwd
