#include "internal.hpp"
#include <nwd/presenter.hpp>
#include <map>
#include <tuple>

namespace nwd {
std::string_view presenter_mapping_key(PresenterMapping mapping) noexcept {
  static constexpr std::string_view keys[]{
      "LcOaPresenterTextureSpaceMappingEnum:0",
      "LcOaPresenterTextureSpaceMappingEnum:1",
      "LcOaPresenterTextureSpaceMappingEnum:2",
      "LcOaPresenterTextureSpaceMappingEnum:3",
      "LcOaPresenterTextureSpaceMappingEnum:4",
      "LcOaPresenterTextureSpaceMappingEnum:5"};
  const auto id = static_cast<uint32_t>(mapping);
  return id < std::size(keys) ? keys[id] : std::string_view{};
}

std::optional<PresenterAttribute> presenter_attribute(const ObjectGraph &g,
                                                       Id owner) {
  using detail::require;
  require(owner < g.objects.size(), "Presenter attribute owner");
  const auto &o = g.objects[owner];
  if (o.type != 97 && o.type != 98)
    return {};
  PresenterAttribute view;
  view.owner = owner;
  if (o.type == 97) {
    view.flags = o.flags;
    for (const auto &s : o.shaders) {
      require(s.slot < view.material.size() && !view.material[s.slot],
              "invalid Presenter material shader slot");
      view.material[s.slot] = &s;
    }
  } else {
    require(o.integers.size() == 1 && o.flags <= 5,
            "invalid Presenter texture space");
    view.flags = o.integers.front();
    view.mapping = static_cast<PresenterMapping>(o.flags);
    const bool shader = o.flags >= 1 && o.flags <= 3;
    require(o.shaders.size() == (shader ? 1u : 0u),
            "invalid Presenter texture space shader");
    if (shader)
      view.texture = &o.shaders.front();
  }
  return view;
}

namespace {
InlineShaderValue shader_word(uint32_t tag, uint32_t word) {
  switch (tag) {
  case 1:
    return std::bit_cast<int32_t>(word);
  case 2:
  case 5:
    return word;
  case 6:
    return word != 0;
  default:
    throw Error("invalid Presenter shader word type");
  }
}
} // namespace

InlineShaderValue inline_shader_value(const ObjectGraph &g,
                                      const ShaderArgument &a) {
  const auto &v = a.value;
  switch (v.tag) {
  case 3:
    return v.number[0];
  case 7:
  case 8:
  case 9:
    return v.number;
  case 10:
    if (v.string == none)
      return {};
    return resolve_string(g, v.string);
  default:
    return shader_word(v.tag, static_cast<uint32_t>(v.integer));
  }
}
InlineShaderValue inline_shader_value(const LegacyShaderArgument &a) {
  if (a.type == 3) {
    if (auto v = std::get_if<double>(&a.value))
      return *v;
  } else if (a.type >= 7 && a.type <= 9) {
    if (auto v = std::get_if<std::vector<double>>(&a.value); v && v->size() == 3)
      return std::array<double, 3>{(*v)[0], (*v)[1], (*v)[2]};
  } else if (a.type == 10) {
    if (a.null_string)
      return {};
    if (auto v = std::get_if<std::string>(&a.value))
      return std::string_view(*v);
  } else if (auto v = std::get_if<uint32_t>(&a.value))
    return shader_word(a.type, *v);
  throw Error("inconsistent legacy Presenter argument");
}

std::string_view presenter_shader_class_name(uint32_t code) noexcept {
  static constexpr std::string_view names[] = {
      "colour",          "reflectance", "transparency", "displacement",
      "texture space",   "foreground",  "background",   "light",
      "reflectance use", "filter",      "all",          "tone",
      "dictionary",      "pipeline",    "vertex"};
  if (code == static_cast<uint32_t>(PresenterShaderClass::interface_shader))
    return "interface";
  const auto i = code - static_cast<uint32_t>(PresenterShaderClass::colour);
  return i < std::size(names) ? names[i] : std::string_view{};
}
const LightWorksArchive *presenter_archive(const Project &p, Id source,
                                           Id block, Id archive) noexcept {
  if (source >= p.sources.size())
    return nullptr;
  const auto &products = p.sources[source].products;
  if (!products || block >= products->blocks.size())
    return nullptr;
  const auto &b = products->blocks[block];
  if (b.status != ProductStatus::decoded && b.status != ProductStatus::partial)
    return nullptr;
  if (const auto *v = std::get_if<PresenterEnvironment>(&b.value))
    return archive == 0 ? &v->archive : nullptr;
  if (const auto *v = std::get_if<RenderStyleData>(&b.value))
    return archive == 0 && v->entity ? &*v->entity : nullptr;
  auto lookup = [archive](const auto *v) -> const LightWorksArchive * {
    return v && archive < v->archives.size() ? &v->archives[archive] : nullptr;
  };
  if (const auto *v = std::get_if<PresenterData>(&b.value))
    return lookup(v);
  if (const auto *v = std::get_if<PresenterLights>(&b.value))
    return lookup(v);
  if (const auto *v = std::get_if<PresenterForeground>(&b.value))
    return lookup(v);
  return lookup(std::get_if<PresenterRpcData>(&b.value));
}

namespace {
const LightWorksField *unique_field(const LightWorksObject &o, Id id,
                                    std::string_view name, bool &conflict) {
  const LightWorksField *found = nullptr;
  for (const auto &field : o.fields) {
    if (field.id != id)
      continue;
    if (found || field.name != name) {
      conflict = true;
      return nullptr;
    }
    found = &field;
  }
  return found;
}
std::optional<std::string_view> string_field(const LightWorksObject &o, Id id,
                                             std::string_view name,
                                             bool &conflict) {
  if (auto f = unique_field(o, id, name, conflict)) {
    if (f->type == 10)
      if (auto text = std::get_if<std::string>(&f->value))
        return *text;
    conflict = true;
  }
  return {};
}
} // namespace

PresenterShaderIndex::PresenterShaderIndex(const LightWorksArchive &a,
                                           uint64_t max_objects) {
  using detail::require;
  const auto &objects = a.objects;
  require(objects.size() < none && objects.size() <= max_objects,
          "Presenter shader object limit");
  nodes_.resize(objects.size());

  for (Id i = 0; i < objects.size(); ++i) {
    const auto &o = objects[i];
    require(o.parent == none || o.parent < i, "Presenter parent order");
    if (o.null_reference) {
      if (o.type == 67 && o.parent != none && nodes_[o.parent].shader != none)
        entries_[nodes_[o.parent].shader].arguments.emplace_back().slot = i;
      continue;
    }
    auto &node = nodes_[i];
    node.target = i;
    if (o.reference != none) {
      require(o.reference < i && objects[o.reference].type == o.type &&
                  nodes_[o.reference].target == o.reference,
              "Presenter reference definition");
      node = nodes_[o.reference];
    }
    if (o.type == 64) {
      if (o.reference == none) {
        node.shader = static_cast<Id>(entries_.size());
        auto &s = entries_.emplace_back().shader;
        s.object = i;
        s.type_name = string_field(o, 3, "type_name", s.conflicting_fields);
        if (auto f = unique_field(o, 2, "class", s.conflicting_fields)) {
          auto code = std::get_if<uint32_t>(&f->value);
          if (code && f->type == 5)
            s.class_code = *code;
          else
            s.conflicting_fields = true;
        }
      }
      entries_[node.shader].slots.push_back(i);
    } else if (o.type == 67) {
      if (o.reference == none) {
        node.argument = static_cast<Id>(parameters_.size());
        auto &arg = parameters_.emplace_back().argument;
        arg.object = i;
        arg.name = string_field(o, 1, "name", arg.conflicting_fields);
        arg.value = unique_field(o, 4, "value", arg.conflicting_fields);
      }
      if (o.parent != none && nodes_[o.parent].shader != none) {
        auto &entry = entries_[nodes_[o.parent].shader];
        entry.arguments.push_back(parameters_[node.argument].argument);
        entry.arguments.back().slot = i;
      }
    }
  }
  // Group by shader before reversing the edges, even for nested shaders.
  for (const auto &entry : entries_)
    for (const auto &arg : entry.arguments) {
      if (arg.object == none)
        continue;
      auto &ids = parameters_[nodes_[arg.object].argument].owners;
      if (ids.empty() || ids.back() != entry.shader.object)
        ids.push_back(entry.shader.object);
    }
}
const PresenterShader *PresenterShaderIndex::shader(Id id) const noexcept {
  if (id >= nodes_.size() || nodes_[id].shader == none)
    return nullptr;
  return &entries_[nodes_[id].shader].shader;
}
std::span<const Id> PresenterShaderIndex::slots(Id id) const noexcept {
  if (!shader(id))
    return {};
  return entries_[nodes_[id].shader].slots;
}
std::span<const PresenterArgument>
PresenterShaderIndex::arguments(Id id) const noexcept {
  if (!shader(id))
    return {};
  return entries_[nodes_[id].shader].arguments;
}
std::span<const Id> PresenterShaderIndex::owners(Id id) const noexcept {
  if (id >= nodes_.size() || nodes_[id].argument == none)
    return {};
  return parameters_[nodes_[id].argument].owners;
}

namespace {
auto binding_key(const PresenterAssignment &a) {
  const auto &b = a.target;
  return std::tuple{a.source, b.block, b.kind, b.record};
}
} // namespace

PresenterBindingIndex::PresenterBindingIndex(const Project &project,
                                             uint64_t max_rows,
                                             uint64_t max_candidates) {
  using detail::require;
  using Kind = ProductBindingKind;
  auto append = [&](Id source, Id binding, const PresenterData &p,
                    const ProductBinding &b) {
    require(rows_.size() < max_rows, "Presenter assignment limit");
    PresenterAssignment a;
    a.source = source;
    a.product_binding = binding;
    a.target = b;
    a.enabled = p.enabled;
    if (b.kind == Kind::presenter_material) {
      require(b.record < p.material_bindings.size(),
              "Presenter material record");
      a.material = p.material_bindings[b.record].material;
      if (a.material != none) {
        require(a.material < p.materials.size(), "Presenter material index");
        a.archive = p.materials[a.material].archive;
      }
    } else {
      require(b.record < p.texture_bindings.size(), "Presenter texture record");
      if (const auto &entity = p.texture_bindings[b.record].entity)
        a.archive = entity->archive;
    }
    rows_.push_back(a);
  };
  require(project.nodes.size() < none && project.product_bindings.size() < none,
          "Presenter project index limit");
  std::map<std::pair<Id, Id>, Id> studio;
  require(project.studio_bindings.size() < none, "Presenter 3DS index limit");
  for (Id i = 0; i < project.studio_bindings.size(); ++i) {
    const auto &c = project.studio_bindings[i];
    auto [it, fresh] = studio.try_emplace(std::pair{c.owner, c.link}, i);
    if (!fresh)
      it->second = none;
  }
  for (Id i = 0; i < project.product_bindings.size(); ++i) {
    const auto &b = project.product_bindings[i];
    if (b.kind != Kind::presenter_material && b.kind != Kind::presenter_texture)
      continue;
    require(b.owner < project.nodes.size(), "Presenter NWF owner");
    const auto sid = project.nodes[b.owner].source;
    require(sid < project.sources.size(), "Presenter NWF source");
    const auto &s = project.sources[sid];
    require(s.nwf && s.products && b.block < s.products->blocks.size(),
            "Presenter NWF block");
    const auto &block = s.products->blocks[b.block];
    auto p = std::get_if<PresenterData>(&block.value);
    require(p && p->selectors_decoded, "Presenter NWF selectors unavailable");
    append(sid, i, *p, b);
    if (studio.empty() || s.version != 72 || p->legacy_version ||
        !p->implicit_node_map || b.block >= s.products->chunks.size())
      continue;
    const std::string_view name = s.products->chunks[b.block].name;
    const auto split = name.rfind('\\');
    const auto prefix =
        split == name.npos ? std::string_view{} : name.substr(0, split);
    if (prefix != s.nwf->path_map_namespace)
      continue;
    const auto &links = b.kind == Kind::presenter_material
                            ? p->material_bindings[b.record].paths
                            : p->texture_bindings[b.record].paths;
    auto &row = rows_.back();
    row.first_candidate = candidates_.size();
    require(links.size() < none, "Presenter 3DS selector limit");
    for (Id slot = 0; slot < links.size(); ++slot) {
      const auto link = links[slot];
      if (!link || link == none)
        continue;
      auto hit = studio.find({b.owner, link});
      if (hit != studio.end() && hit->second != none) {
        require(candidates_.size() < max_candidates,
                "Presenter 3DS candidate limit");
        candidates_.push_back({slot, hit->second});
      }
    }
    row.candidate_count = candidates_.size() - row.first_candidate;
  }
  // Index the actual model occurrences once. Ignore inactive sheet models
  // and preserve shared source data without copying path dictionaries.
  std::map<std::pair<Id, Id>, std::vector<Id>> occurrences;
  for (Id i = 0; i < project.nodes.size(); ++i) {
    const auto &n = project.nodes[i];
    if (n.model != none && n.source < project.sources.size() &&
        project.sources[n.source].scene)
      occurrences[{n.source, n.model}].push_back(i);
  }
  require(project.sources.size() < none, "Presenter source index limit");
  for (Id sid = 0; sid < project.sources.size(); ++sid) {
    const auto &s = project.sources[sid];
    if (!s.scene || !s.products)
      continue;
    const auto &blocks = s.products->blocks;
    require(blocks.size() < none, "Presenter block index limit");
    for (Id id = 0; id < blocks.size(); ++id) {
      const auto &block = blocks[id];
      auto p = std::get_if<PresenterData>(&block.value);
      if (!p || !p->selectors_decoded || p->implicit_node_map ||
          p->model >= s.scene->models.size())
        continue;
      auto it = occurrences.find({sid, p->model});
      if (it == occurrences.end())
        continue;
      const auto &model = s.scene->models[p->model];
      auto collect = [&](Kind kind, const auto &records, const auto &targets) {
        require(records.size() < none, "Presenter record index limit");
        for (Id r = 0; r < records.size(); ++r) {
          const auto &entry = records[r];
          ProductBinding b;
          b.block = id;
          b.record = r;
          b.kind = kind;
          b.node_scope = entry.node_scope;
          Id path = none;
          if (p->legacy_version) {
            if (p->associations_verified && r < targets.size()) {
              path = targets[r];
              if (path == none)
                b.status = ProductBindingStatus::empty;
            }
          } else if (entry.paths.size() == 1) {
            path = entry.paths.front();
            if (path == none)
              b.status = ProductBindingStatus::empty;
          }
          if (path < model.paths.size()) {
            b.path = path;
            b.status = ProductBindingStatus::resolved;
          }
          for (Id owner : it->second) {
            b.owner = owner;
            b.node = b.status == ProductBindingStatus::resolved ? owner : none;
            append(sid, none, *p, b);
          }
        }
      };
      collect(Kind::presenter_material, p->material_bindings,
              p->material_targets);
      collect(Kind::presenter_texture, p->texture_bindings, p->texture_targets);
    }
  }
  std::sort(rows_.begin(), rows_.end(), [](const auto &a, const auto &b) {
    return std::tuple{binding_key(a), a.target.owner, a.product_binding} <
           std::tuple{binding_key(b), b.target.owner, b.product_binding};
  });
}
std::span<const PresenterStudioCandidate>
PresenterBindingIndex::candidates(const PresenterAssignment &a) const {
  detail::require(a.first_candidate <= candidates_.size() &&
                      a.candidate_count <=
                          candidates_.size() - a.first_candidate,
                  "Presenter 3DS candidate range");
  return candidates().subspan(a.first_candidate, a.candidate_count);
}
std::span<const PresenterAssignment>
PresenterBindingIndex::find(Id source, Id block, ProductBindingKind kind,
                            Id record) const noexcept {
  const auto key = std::tuple{source, block, kind, record};
  auto start = std::lower_bound(
      rows_.begin(), rows_.end(), key,
      [](const auto &row, const auto &key) { return binding_key(row) < key; });
  auto end = std::upper_bound(
      start, rows_.end(), key,
      [](const auto &key, const auto &row) { return key < binding_key(row); });
  return {start, end};
}

namespace {
PresenterPathEvidence image_evidence(const InlinePresenterResource &a,
                                     const PresenterResourceReference &b) {
  using E = PresenterPathEvidence;
  if (a.null_path || a.raw_path.empty() || b.raw_path.empty() ||
      a.raw_path.find('\0') != a.raw_path.npos ||
      b.raw_path.find('\0') != b.raw_path.npos)
    return E::unavailable;
  auto slash = [](char c) { return c == '\\' ? '/' : c; };
  if (std::equal(a.raw_path.begin(), a.raw_path.end(), b.raw_path.begin(),
                 b.raw_path.end(), [&](char x, char y) {
                   return slash(x) == slash(y);
                 }))
    return E::same_path;
  if (b.reference && b.reference->embedded && b.reference->embedded->local &&
      b.status == "embedded_resource") {
    std::string_view path = a.raw_path;
    if (auto pos = path.find_last_of("/\\"); pos != path.npos)
      path.remove_prefix(pos + 1);
    auto key = std::string_view(b.reference->embedded->chunk_name);
    if (!path.empty() && key.starts_with("nwd:") && key.substr(4) == path)
      return E::embedded_leaf;
  }
  return E::different_path;
}
} // namespace

PresenterImageIndex::PresenterImageIndex(const Project &p, uint64_t max_rows,
                                         uint64_t max_work) {
  using detail::require;
  auto charge = [&](uint64_t n = 1) {
    require(n <= max_work, "Presenter image join work limit");
    max_work -= n;
  };
  const auto &files = p.inline_presenter_resources;
  require(files.size() < none && p.presenter_resources.size() < none &&
              p.nodes.size() < none,
          "Presenter image ID limit");
  using ModelKey = std::pair<Id, Id>;
  using Key = std::pair<Id, Id>;
  struct Attachments {
    std::vector<Id> nodes;
    std::map<Key, std::vector<Id>> attributes;
  };
  std::map<ModelKey, Attachments> models;
  charge(files.size());
  for (Id i = 0; i < files.size(); ++i) {
    const auto &r = files[i];
    if (r.block != none || r.record.scope != ModelRecordScope::metadata)
      continue;
    charge();
    models[{r.source, r.model}].attributes[{r.record.index, r.record.object}]
        .push_back(i);
  }
  if (models.empty())
    return;
  charge(p.nodes.size());
  for (Id i = 0; i < p.nodes.size(); ++i) {
    const auto &n = p.nodes[i];
    auto model = models.find({n.source, n.model});
    if (model != models.end())
      model->second.nodes.push_back(i);
  }
  for (const auto &[key, entries] : models) {
    if (entries.nodes.empty())
      continue;
    const auto [sid, mid] = key;
    require(sid < p.sources.size() && p.sources[sid].scene &&
                mid < p.sources[sid].scene->models.size(),
            "Presenter image model");
    const auto &m = p.sources[sid].scene->models[mid];
    require(m.paths.size() < none, "Presenter image path limit");
    charge(m.paths.size());
    for (Id path = 0; path < m.paths.size(); ++path) {
      if (!path && m.missing_partition() && m.hierarchy_root_alias == none)
        continue;
      const auto &attrs = path_object(m, path).attributes;
      require(attrs.size() < none, "Presenter image attribute limit");
      charge(attrs.size());
      for (Id slot = 0; slot < attrs.size(); ++slot) {
        const auto ref = attrs[slot];
        auto found = entries.attributes.find({ref.graph, ref.object});
        if (found == entries.attributes.end())
          continue;
        for (Id id : found->second)
          for (Id node : entries.nodes) {
            require(uses_.size() < max_rows, "Presenter image use limit");
            uses_.push_back({id, node, path, slot});
          }
      }
    }
  }
  std::stable_sort(uses_.begin(), uses_.end(), [](const auto &a, const auto &b) {
    return a.resource < b.resource;
  });
  if (uses_.empty() || p.presenter_resources.empty())
    return;

  // A node-level selector must resolve to the very same occurrence.
  // A material override from a parent NWF is not the saved source material.
  using BindingKey = std::tuple<Id, Id, Id>;
  std::map<BindingKey, std::vector<Id>> by_record;
  charge(p.presenter_resources.size());
  for (Id i = 0; i < p.presenter_resources.size(); ++i) {
    const auto &r = p.presenter_resources[i];
    if (r.owner_kind != PresenterResourceOwnerKind::material ||
        r.property_name != "file name" || !models.contains({r.source, r.model}))
      continue;
    charge(r.binding_records.size());
    for (Id b : r.binding_records)
      by_record[{r.source, r.block, b}].push_back(i);
  }
  if (by_record.empty())
    return;
  PresenterBindingIndex bindings(p, max_work, max_work);
  // A node selector identifies a shared object. Keep all paths to that
  // object, but never extend a path-only selector to its siblings.
  auto target_key = [&](Id node, Id path) {
    const auto &n = p.nodes[node];
    const auto &m = p.sources[n.source].scene->models[n.model];
    auto ref = path_reference(m, path);
    return std::tuple{node, ref.graph, ref.object};
  };
  std::map<std::tuple<Id, Id, Id>, std::vector<std::pair<Id, Id>>> targets;
  charge(bindings.assignments().size());
  for (const auto &a : bindings.assignments()) {
    const auto &b = a.target;
    if (b.kind != ProductBindingKind::presenter_material || !b.node_scope ||
        b.status != ProductBindingStatus::resolved || b.project_root ||
        a.product_binding != none || b.node >= p.nodes.size())
      continue;
    auto found = by_record.find({a.source, b.block, b.record});
    if (found == by_record.end())
      continue;
    charge(found->second.size());
    const auto &node = p.nodes[b.node];
    for (Id id : found->second) {
      const auto &r = p.presenter_resources[id];
      if (node.source == r.source && node.model == r.model &&
          a.material == r.entity && a.archive == r.archive)
        targets[target_key(b.node, b.path)].emplace_back(id, b.record);
    }
  }
  std::map<const LightWorksArchive *, PresenterShaderIndex> shaders;
  for (auto &use : uses_) {
    const auto &file = files[use.resource];
    if (file.owner_kind != PresenterResourceOwnerKind::material ||
        file.shader_name.empty())
      continue;
    auto it = targets.find(target_key(use.node, use.path));
    if (it == targets.end())
      continue;
    charge(it->second.size());
    use.first_candidate = candidates_.size();
    for (const auto &[id, record] : it->second) {
      const auto &r = p.presenter_resources[id];
      auto archive = presenter_archive(p, r.source, r.block, r.archive);
      if (!archive)
        continue;
      if (!shaders.contains(archive))
        charge(archive->objects.size());
      const auto &index =
          shaders.try_emplace(archive, *archive, archive->objects.size())
              .first->second;
      auto owners = index.owners(r.object);
      charge(owners.size());
      for (Id owner : owners) {
        const auto *shader = index.shader(owner);
        if (!shader || shader->conflicting_fields ||
            shader->type_name != file.shader_name)
          continue;
        auto args = index.arguments(owner);
        charge(args.size());
        for (const auto &arg : args) {
          if (arg.object != r.object || arg.conflicting_fields ||
              arg.name != r.property_name || !arg.value ||
              arg.value->id != r.value_field)
            continue;
          auto value = std::get_if<std::string>(&arg.value->value);
          if (!value || *value != r.raw_path)
            continue;
          require(candidates_.size() < max_rows, "Presenter image candidate limit");
          candidates_.push_back(
              {id, record, owner, arg.slot, image_evidence(file, r)});
        }
      }
    }
    use.candidate_count = candidates_.size() - use.first_candidate;
  }
}

std::span<const PresenterImageUse>
PresenterImageIndex::find(Id resource) const noexcept {
  auto start = std::lower_bound(uses_.begin(), uses_.end(), resource,
                                [](const auto &r, Id id) { return r.resource < id; });
  auto end = std::upper_bound(start, uses_.end(), resource,
                              [](Id id, const auto &r) { return id < r.resource; });
  return {start, end};
}
std::span<const PresenterImageCandidate>
PresenterImageIndex::candidates(const PresenterImageUse &use) const {
  detail::require(use.first_candidate <= candidates_.size() &&
                      use.candidate_count <= candidates_.size() - use.first_candidate,
                  "Presenter image candidate range");
  return std::span<const PresenterImageCandidate>(candidates_)
      .subspan(use.first_candidate, use.candidate_count);
}

struct PresenterMaterialIndex::Impl {
  using Status = PresenterMaterialStatus;
  using Match = PresenterMaterialMatch;
  using Key = std::tuple<Id, bool, Id, Id>; // occurrence, scope, graph, path/object
  using Origin = std::tuple<Id, Id, Id>; // source, block, material
  struct Files {
    std::vector<Id> external, inlined;
  };
  struct Context {
    Status status = Status::unassigned;
    Id block = none;
    size_t expected = 0;
  };
  struct Occurrence {
    const Model *model = nullptr;
    Id end = none;
    Status status = Status::unassigned;
  };
  const Project &project;
  PresenterBindingIndex bindings;
  std::vector<Occurrence> occurrences;
  std::map<Key, std::vector<Id>> entries;
  std::map<Origin, Files> resources;

  // Check only the active namespace. Archive decoding can be partial while
  // both selector tables are complete and safe to use.
  using Directory = std::map<std::string_view, Context>;
  static Directory directory(const ProjectSource &s) {
    Directory result;
    if (!s.products && !s.scene)
      return result;
    const auto &chunks = s.products ? s.products->chunks : s.scene->chunks;
    detail::require(chunks.size() < none, "Presenter directory limit");
    for (Id i = 0; i < chunks.size(); ++i) {
      std::string_view name = chunks[i].name;
      auto split = name.rfind('\\');
      if (name.substr(split == name.npos ? 0 : split + 1) != "LcOwPresenterElement")
        continue;
      auto prefix = split == name.npos ? std::string_view{} : name.substr(0, split);
      auto [it, inserted] = result.try_emplace(prefix);
      auto &c = it->second;
      if (!inserted) {
        c.status = Status::ambiguous;
        continue;
      }
      c.block = i;
      c.status = Status::incomplete;
      if (!s.products || i >= s.products->blocks.size())
        continue;
      const auto &block = s.products->blocks[i];
      auto p = std::get_if<PresenterData>(&block.value);
      if (!p || !p->selectors_decoded ||
          (block.status != ProductStatus::decoded &&
           block.status != ProductStatus::partial) ||
          (s.scene && (p->implicit_node_map || p->model >= s.scene->models.size() ||
                       s.scene->models[p->model].name != prefix)))
        continue;
      c.expected = p->material_bindings.size();
      c.status = p->enabled.value_or(true) ? Status::unassigned
                                         : Status::disabled_context;
    }
    return result;
  }
  Impl(const Project &p, uint64_t rows, uint64_t candidates, uint64_t files)
      : project(p), bindings(p, rows, candidates), occurrences(p.nodes.size()) {
    using detail::require;
    const auto all = bindings.assignments();
    require(all.size() < none, "Presenter material index limit");
    std::vector<Directory> directories;
    directories.reserve(p.sources.size());
    for (const auto &s : p.sources)
      directories.push_back(directory(s));
    std::vector<Context> contexts(p.nodes.size());
    std::vector<Id> stack;
    for (Id i = 0; i < p.nodes.size(); ++i) {
      const auto &n = p.nodes[i];
      while (!stack.empty() && stack.back() != n.parent) {
        occurrences[stack.back()].end = i;
        stack.pop_back();
      }
      require(n.parent == none || !stack.empty(), "Presenter project preorder");
      stack.push_back(i);
      if (n.source == none)
        continue;
      require(n.source < p.sources.size(), "Presenter occurrence source");
      const auto &s = p.sources[n.source];
      std::string_view prefix;
      if (s.nwf) {
        prefix = s.nwf->path_map_namespace;
        if (!s.products)
          contexts[i].status = Status::incomplete;
      } else if (s.scene && n.model != none) {
        require(n.model < s.scene->models.size(), "Presenter occurrence model");
        const auto &m = s.scene->models[n.model];
        occurrences[i].model = &m;
        prefix = m.name;
      } else {
        continue;
      }
      const auto &dir = directories[n.source];
      if (auto hit = dir.find(prefix); hit != dir.end())
        contexts[i] = hit->second;
    }
    for (Id i = 0; i < all.size(); ++i) {
      const auto &a = all[i];
      const auto &b = a.target;
      if (b.kind != ProductBindingKind::presenter_material)
        continue;
      auto &c = contexts[b.owner];
      if (c.status == Status::ambiguous)
        continue;
      if (c.block != b.block || !c.expected) {
        c.status = Status::incomplete;
        continue;
      }
      --c.expected;
      if (b.status == ProductBindingStatus::empty ||
          b.status == ProductBindingStatus::native_cloud ||
          b.status == ProductBindingStatus::native_rfa)
        continue;
      if (b.status != ProductBindingStatus::resolved) {
        c.status = Status::incomplete;
        continue;
      }
      Id node = b.node, path = b.path;
      if (b.project_root) {
        require(node == b.owner && path == none, "Presenter root target");
        node = p.nodes[node].root_overrides.partition_node;
        if (node == none) {
          c.status = Status::incomplete;
          continue;
        }
        require(node < p.nodes.size(), "Presenter partition target");
        if (occurrences[node].model)
          path = 0;
      }
      require(node < p.nodes.size() && node >= b.owner &&
                  node < occurrences[b.owner].end,
              "Presenter target outside owner");
      entries[key(node, path, b.node_scope)].push_back(i);
    }
    for (Id i = 0; i < p.nodes.size(); ++i) {
      const auto &c = contexts[i];
      const Id parent = p.nodes[i].parent;
      auto status = c.status;
      if (status == Status::unassigned && c.expected)
        status = Status::incomplete;
      if (parent != none && occurrences[parent].status != Status::unassigned)
        status = occurrences[parent].status;
      occurrences[i].status = status;
    }
    for (auto &[k, list] : entries)
      std::sort(list.begin(), list.end(), [&](Id x, Id y) {
        const auto &a = all[x].target, &b = all[y].target;
        return a.owner != b.owner ? a.owner < b.owner : a.record > b.record;
      });
    auto collect = [&](const auto &refs, auto field) {
      require(refs.size() < none, "Presenter resource index limit");
      for (Id i = 0; i < refs.size(); ++i) {
        const auto &r = refs[i];
        if (r.owner_kind != PresenterResourceOwnerKind::material ||
            r.block == none || r.entity == none)
          continue;
        require(files > 0, "Presenter material file limit");
        --files;
        (resources[{r.source, r.block, r.entity}].*field).push_back(i);
      }
    };
    collect(p.presenter_resources, &Files::external);
    collect(p.inline_presenter_resources, &Files::inlined);
  }
  Key key(Id node, Id path, bool shared) const {
    detail::require(node < occurrences.size(), "Presenter query node");
    const auto *m = occurrences[node].model;
    if (!m) {
      detail::require(path == none && project.nodes[node].root_overrides.generated,
                      "Presenter query partition");
      return {node, shared, none, none};
    }
    detail::require(path < m->paths.size(), "Presenter query path");
    if (!shared)
      return {node, false, none, path};
    auto ref = path_reference(*m, path);
    return {node, true, ref.graph, ref.object};
  }
  std::span<const Id> exact(Id node, Id path, bool shared) const {
    auto it = entries.find(key(node, path, shared));
    if (it == entries.end())
      return {};
    return it->second;
  }
  Match level(Id node, Id path, Match inherited = {}) const {
    for (bool shared : {false, true}) {
      auto list = exact(node, path, shared);
      if (list.empty())
        continue;
      const auto &a = bindings.assignments()[list.front()];
      // A null replaces earlier entries at this key only.
      if (a.material == none)
        continue;
      const auto &block = project.sources[a.source].products->blocks[a.target.block];
      const auto &e = std::get<PresenterData>(block.value).materials[a.material];
      auto status = Status::matched;
      if (e.mode_saved && e.mode >= 2)
        status = e.mode == 2 ? Status::stub : Status::unknown_mode;
      return {status, node, path, &a};
    }
    return inherited;
  }
  Match ancestors(Id node) const {
    for (Id i = project.nodes[node].parent; i != none; i = project.nodes[i].parent)
      if (project.nodes[i].root_overrides.generated) {
        auto hit = level(i, none);
        if (hit.assignment)
          return hit;
      }
    return {};
  }
  static Id parent(const Model &model, Id path) {
    Id up = model.paths[path].parent;
    detail::require(path ? up < path : up == none, "Presenter path parent");
    return up;
  }
};
PresenterMaterialIndex::PresenterMaterialIndex(const Project &project,
                                               uint64_t rows, uint64_t candidates,
                                               uint64_t files)
    : impl_(std::make_shared<Impl>(project, rows, candidates, files)) {}
const PresenterBindingIndex &PresenterMaterialIndex::bindings() const noexcept {
  return impl_->bindings;
}
std::span<const Id> PresenterMaterialIndex::exact(Id node, Id path,
                                                   bool shared) const {
  return impl_->exact(node, path, shared);
}
PresenterMaterialMatch PresenterMaterialIndex::resolve(Id node, Id path) const {
  const auto &d = *impl_;
  (void)d.key(node, path, false);
  const auto &occ = d.occurrences[node];
  if (occ.status != PresenterMaterialStatus::unassigned)
    return {occ.status};
  for (;;) {
    auto hit = d.level(node, path);
    if (hit.assignment)
      return hit;
    if (!occ.model || !path)
      break;
    path = Impl::parent(*occ.model, path);
  }
  return d.ancestors(node);
}
std::vector<PresenterMaterialMatch>
PresenterMaterialIndex::paths(Id node, uint64_t max_paths) const {
  const auto &d = *impl_;
  detail::require(node < d.occurrences.size() && d.occurrences[node].model,
                  "Presenter paths model");
  const auto &occ = d.occurrences[node];
  const auto &m = *occ.model;
  detail::require(m.paths.size() <= max_paths && m.paths.size() < none,
                  "Presenter path limit");
  std::vector<PresenterMaterialMatch> out(m.paths.size(), {occ.status});
  if (occ.status != PresenterMaterialStatus::unassigned || d.entries.empty())
    return out;
  const auto root = d.ancestors(node);
  for (Id path = 0; path < m.paths.size(); ++path) {
    auto up = Impl::parent(m, path);
    out[path] = d.level(node, path, up == none ? root : out[up]);
  }
  return out;
}
PresenterMaterialFiles
PresenterMaterialIndex::files(const PresenterAssignment &a) const noexcept {
  if (a.target.kind == ProductBindingKind::presenter_material && a.material != none) {
    auto it = impl_->resources.find({a.source, a.target.block, a.material});
    if (it != impl_->resources.end())
      return {it->second.external, it->second.inlined};
  }
  return {};
}
} // namespace nwd
