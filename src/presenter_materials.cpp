#include "geometry_stream.hpp"
#include <nwd/presenter_materials.hpp>
#include <algorithm>
#include <map>
#include <tuple>
#include <type_traits>

namespace nwd {
const PresenterMaterialArgument *
PresenterMaterialInput::find(std::string_view name) const & noexcept {
  const PresenterMaterialArgument *result = nullptr;
  for (const auto &arg : arguments) {
    if (arg.name == name) {
      if (result)
        return nullptr;
      result = &arg;
    }
  }
  return result;
}

namespace {
using Input = PresenterMaterialInput;
using Argument = PresenterMaterialArgument;
using Definition = PresenterMaterialDefinition;
using Kind = Input::Kind;
using Storage = Definition::Storage;
using Class = PresenterShaderClass;
constexpr auto first_class = static_cast<uint32_t>(Class::colour);

template <class T>
std::optional<T> parameter(const Input &input, std::string_view name, Id type) {
  if (input.kind == Kind::conflicting)
    return {};
  if (auto arg = input.find(name);
      arg && arg->type == type && !arg->conflicting && !arg->incomplete)
    if (auto p = std::get_if<T>(&arg->value))
      return *p;
  return {};
}
} // namespace

std::optional<double>
PresenterMaterialInput::number(std::string_view name) const noexcept {
  return parameter<double>(*this, name, 3);
}
std::optional<std::array<double, 3>>
PresenterMaterialInput::colour(std::string_view name) const noexcept {
  return parameter<std::array<double, 3>>(*this, name, 7);
}
std::optional<int32_t>
PresenterMaterialInput::integer(std::string_view name) const noexcept {
  return parameter<int32_t>(*this, name, 1);
}
std::optional<uint32_t>
PresenterMaterialInput::enumeration(std::string_view name) const noexcept {
  return parameter<uint32_t>(*this, name, 5);
}
std::optional<bool>
PresenterMaterialInput::boolean(std::string_view name) const noexcept {
  return parameter<bool>(*this, name, 6);
}

const PresenterMaterialInput *
PresenterMaterialDefinition::channel(Class role) const & noexcept {
  const auto i = static_cast<uint32_t>(role) - first_class;
  return i < channels.size() ? &channels[i] : nullptr;
}

std::optional<PresenterReflectance>
PresenterMaterialDefinition::reflectance() const noexcept {
  const auto &s = *channel(Class::reflectance);
  if (!s.type_name || s.conflicting)
    return {};
  PresenterReflectance r;
  r.ambient_factor = s.number("ambient factor");
  r.diffuse_factor = s.number("diffuse factor");
  r.specular_factor = s.number("specular factor");
  r.mirror_factor = s.number("mirror factor");
  r.transmission_factor = s.number("transmission factor");
  r.roughness = s.number("roughness");
  r.refraction = s.number("refraction");
  r.specular_colour = s.colour("specular colour");
  r.absorption_rgb = {s.number("absorption red"), s.number("absorption green"),
                      s.number("absorption blue")};
  r.refraction_rgb = {s.number("refraction red"), s.number("refraction green"),
                      s.number("refraction blue")};
  return r;
}

std::optional<PresenterDisplacement>
PresenterMaterialDefinition::displacement() const noexcept {
  const auto &s = *channel(Class::displacement);
  if (!s.type_name || s.conflicting)
    return {};
  return PresenterDisplacement{
      s.number("amplitude"),        s.number("casting amplitude"),
      s.number("dented amplitude"), s.number("dented scale"),
      s.number("dented threshold"), s.number("scale"),
      s.integer("detail"),          s.integer("sharpness")};
}

std::optional<PresenterSTLayout>
PresenterMaterialDefinition::st_layout() const noexcept {
  auto &s = *channel(Class::texture_space);
  if (s.type_name != "st layout" || s.conflicting)
    return {};
  return PresenterSTLayout{
      s.number("s scale"),         s.number("t scale"),
      s.number("s offset"),        s.number("t offset"),
      s.number("rotation"),        s.boolean("offset centre"),
      s.enumeration("decal mode"), s.enumeration("units scale mode")};
}

namespace {
void charge(uint64_t &work, size_t n = 1) {
  detail::require(n <= work, "Presenter material work limit");
  work -= n;
}

using RecordKey = std::tuple<Id, Id, ModelRecordScope, Id, Id>;
RecordKey attribute_key(Id source, Id model, ModelRecord r) {
  return {source, model, r.scope, r.index, r.object};
}

// Index physical parameter identities, including unbound materials. Resource
// files may share bytes even when used by different shaders in one material.
struct ResourceIndex {
  using Key = std::tuple<Id, Id, Id, Id, Id, Id, ModelRecordScope, Id, Id, Id>;
  std::map<Key, Id> archived, inlined;

  static Key key(Id source, Id model, Id block, Id material, Id archive,
                 Id slot, ModelRecord record, Id argument) {
    return {source, model,        block,        material,      archive,
            slot,   record.scope, record.index, record.object, argument};
  }
  explicit ResourceIndex(const Project &p, uint64_t &work) {
    auto add = [](auto &table, const Key &k, Id id) {
      auto [it, fresh] = table.emplace(k, id);
      if (!fresh)
        it->second = none;
    };
    const auto &a = p.presenter_resources;
    const auto &b = p.inline_presenter_resources;
    detail::require(a.size() < none && b.size() < none, "Presenter file count");
    charge(work, a.size());
    charge(work, b.size());
    for (Id i = 0; i < a.size(); ++i) {
      const auto &r = a[i];
      if (r.owner_kind == PresenterResourceOwnerKind::material &&
          r.object_type == 67 && r.name_field == 1 && r.value_field == 4 &&
          r.property_name == "file name")
        add(archived,
            key(r.source, r.model, r.block, r.entity, r.archive, none, {},
                r.object),
            i);
    }
    for (Id i = 0; i < b.size(); ++i) {
      const auto &r = b[i];
      if (r.owner_kind == PresenterResourceOwnerKind::material)
        add(inlined,
            key(r.source, r.model, r.block, r.entity, none, r.slot, r.record,
                r.argument),
            i);
    }
  }
  void bind(const Project &p, const Definition &d, const Input &c,
            Argument &a) const {
    if (a.name != "file name" || a.type != 10 || a.conflicting || a.incomplete)
      return;
    auto path = std::get_if<std::string_view>(&a.value);
    if (!path && !a.null_string)
      return;
    const bool wire = d.storage == Storage::archive;
    const auto &table = wire ? archived : inlined;
    auto hit =
        table.find(key(d.source, d.model, d.block, d.material, d.archive,
                       c.inline_slot, d.record, wire ? a.object : a.slot));
    if (hit == table.end())
      return;
    Id id = hit->second;
    if (id == none) {
      a.conflicting = true;
    } else if (wire) {
      if (path && *path == p.presenter_resources[id].raw_path)
        a.resource = id;
      else
        a.conflicting = true;
    } else {
      const auto &r = p.inline_presenter_resources[id];
      if (r.shader_name == c.type_name && r.null_path == a.null_string &&
          (path ? *path == r.raw_path : r.raw_path.empty()))
        a.inline_resource = id;
      else
        a.conflicting = true;
    }
  }
};

void archive_argument(Argument &a, const PresenterArgument &arg) {
  a.slot = arg.slot;
  a.object = arg.object;
  a.name = arg.name;
  a.raw = arg.value;
  a.conflicting = arg.conflicting_fields;
  a.incomplete = !a.name || !a.raw;
  if (!a.raw)
    return;
  a.type = a.raw->type;
  if (a.conflicting)
    return;
  const auto &v = a.raw->value;
  if (auto word = std::get_if<uint32_t>(&v)) {
    if (a.type == 1)
      a.value = std::bit_cast<int32_t>(*word);
    else if (a.type == 6 && *word <= 1)
      a.value = *word != 0;
    else if (a.type == 2 || a.type == 5 || a.type == 39 || a.type == 45)
      a.value = *word;
  } else if (auto n = std::get_if<double>(&v);
             n && (a.type == 3 || a.type == 4))
    a.value = *n;
  else if (auto t = std::get_if<std::string>(&v); t && a.type == 10)
    a.value = std::string_view(*t);
  else if (auto c = std::get_if<std::vector<double>>(&v);
           c && c->size() == 3 && a.type >= 7 && a.type <= 9)
    a.value = std::array<double, 3>{(*c)[0], (*c)[1], (*c)[2]};
  if (std::holds_alternative<std::monostate>(a.value))
    a.incomplete = true;
}

void read_archive(Definition &d, const LightWorksArchive &a, uint64_t &work) {
  charge(work, a.objects.size());
  for (auto &o : a.objects)
    charge(work, o.fields.size());
  PresenterArchiveIndex index(a, a.objects.size());
  const PresenterArchiveEntity *root = nullptr;
  for (const auto &e : index.entities()) {
    if (index.owner(e.object))
      continue;
    if (root) {
      d.conflicting = true;
      return;
    }
    root = &e;
  }
  if (!root || root->payload == none) {
    d.incomplete = true;
    d.conflicting = root && root->conflicting;
    return;
  }
  d.entity = root->object;
  d.name = root->name;
  if (a.objects[root->payload].type != 1507345) {
    d.conflicting = true;
    return;
  }
  d.incomplete = root->incomplete;
  d.conflicting = root->conflicting;
  d.material_flags = root->material_flags;
  d.scale = root->scale;
  for (size_t i = 0; i < d.channels.size(); ++i) {
    using Status = PresenterChannelStatus;
    const auto &src = root->channels[i];
    auto &c = d.channels[i];
    c.slot = src.slot;
    c.entity = src.entity;
    c.shader = src.shader;
    switch (src.status) {
    case Status::absent:
      continue;
    case Status::skipped:
      c.kind = Kind::skipped;
      continue;
    case Status::conflicting:
      c.kind = Kind::conflicting;
      c.conflicting = true;
      continue;
    case Status::incomplete:
      c.kind = Kind::incomplete;
      c.incomplete = true;
      continue;
    case Status::direct:
      c.kind = Kind::direct;
      break;
    case Status::nested:
      c.kind = Kind::nested;
      break;
    }
    const auto *shader = index.shaders().shader(c.shader);
    if (!shader || shader->class_code != first_class + i) {
      c.conflicting = true;
      continue;
    }
    c.type_name = shader->type_name;
    c.incomplete = !c.type_name;
    auto args = index.shaders().arguments(c.shader);
    charge(work, args.size());
    c.arguments.reserve(args.size());
    for (auto &arg : args)
      archive_argument(c.arguments.emplace_back(), arg);
  }
}

template <class ShaderType>
void read_inline(Definition &d, const ShaderType &s, Id slot,
                 const ObjectGraph *graph, uint64_t &work) {
  auto role = presenter_inline_class(slot);
  detail::require(role.has_value(), "Presenter inline material slot");
  auto &c = d.channels[static_cast<Id>(*role) - first_class];
  if (c.kind != Kind::absent) {
    c.conflicting = true;
    c.kind = Kind::conflicting;
    return;
  }
  c.inline_slot = slot;
  constexpr bool legacy = std::is_same_v<ShaderType, LegacyShader>;
  c.kind = legacy ? Kind::legacy : Kind::attribute;
  if constexpr (legacy)
    c.type_name = s.name;
  else if (s.name != none)
    c.type_name = resolve_string(*graph, s.name);
  c.incomplete = !c.type_name;
  detail::require(s.arguments.size() < none,
                  "Presenter material argument count");
  charge(work, s.arguments.size());
  c.arguments.reserve(s.arguments.size());
  for (Id i = 0; i < s.arguments.size(); ++i) {
    const auto &v = s.arguments[i];
    auto &a = c.arguments.emplace_back();
    a.slot = i;
    if constexpr (legacy) {
      a.name = v.name;
      a.type = v.type;
      a.null_string = v.null_string;
      a.value = inline_shader_value(v);
      if (a.type == 6 && std::get<uint32_t>(v.value) > 1)
        a.conflicting = true;
    } else {
      if (v.name != none)
        a.name = resolve_string(*graph, v.name);
      a.type = v.value.tag;
      a.null_string = a.type == 10 && v.value.string == none;
      a.value = inline_shader_value(*graph, v);
      if (a.type == 6 && v.value.integer != 0 && v.value.integer != 1)
        a.conflicting = true;
    }
    a.incomplete = !a.name;
  }
}
} // namespace

struct PresenterMaterialLibrary::Impl {
  const Project &project;
  std::vector<Definition> definitions;
  std::map<std::tuple<Id, Id, Id>, Id> saved;
  std::map<RecordKey, Id> attributes;
  using Uses = std::map<Id, std::vector<PresenterMaterialFileUse>>;
  Uses archived_uses, inline_uses;

  static std::span<const PresenterMaterialFileUse> lookup(const Uses &uses,
                                                          Id id) noexcept {
    auto hit = uses.find(id);
    if (hit == uses.end())
      return {};
    return hit->second;
  }

  Impl(const Project &p, uint64_t work, uint64_t max_materials) : project(p) {
    using detail::require;
    ResourceIndex files(p, work);
    auto append = [&]() {
      require(definitions.size() < max_materials && definitions.size() < none,
              "Presenter material definition limit");
      Id id = static_cast<Id>(definitions.size());
      definitions.emplace_back();
      return id;
    };
    auto finish = [&](Id id) {
      auto &d = definitions[id];
      for (Id i = 0; i < d.channels.size(); ++i) {
        auto &c = d.channels[i];
        for (Id j = 0; j < c.arguments.size(); ++j) {
          auto &arg = c.arguments[j];
          if (c.kind != Kind::conflicting)
            files.bind(p, d, c, arg);
          PresenterMaterialFileUse use{id, static_cast<Class>(first_class + i),
                                       j};
          if (arg.resource != none)
            archived_uses[arg.resource].push_back(use);
          if (arg.inline_resource != none)
            inline_uses[arg.inline_resource].push_back(use);
          c.incomplete |= arg.incomplete;
          c.conflicting |= arg.conflicting;
        }
        d.incomplete |= c.incomplete;
        d.conflicting |= c.conflicting;
      }
    };
    require(p.sources.size() < none, "Presenter material source count");
    charge(work, p.sources.size());
    for (Id source = 0; source < p.sources.size(); ++source) {
      const auto &s = p.sources[source];
      if (s.products) {
        const auto &blocks = s.products->blocks;
        require(blocks.size() < none, "Presenter material block count");
        charge(work, blocks.size());
        for (Id b = 0; b < blocks.size(); ++b) {
          const auto &block = blocks[b];
          if (block.status != ProductStatus::decoded &&
              block.status != ProductStatus::partial)
            continue;
          auto data = std::get_if<PresenterData>(&block.value);
          if (!data)
            continue;
          require(data->materials.size() < none, "Presenter material count");
          charge(work, data->materials.size());
          for (Id i = 0; i < data->materials.size(); ++i) {
            const auto &m = data->materials[i];
            Id id = append();
            saved.emplace(std::tuple{source, b, i}, id);
            auto &d = definitions[id];
            d.source = source;
            d.model = data->model;
            d.block = b;
            d.material = i;
            d.archive = m.archive;
            if (m.mode_saved)
              d.mode = m.mode;
            const auto &shaders = m.legacy_material_shaders;
            const bool has_legacy =
                !m.legacy_material_name.empty() ||
                std::any_of(shaders.begin(), shaders.end(),
                            [](const auto &x) { return x.has_value(); });
            if (d.mode == 2) {
              d.storage = Storage::stub;
              d.conflicting = has_legacy || d.archive != none;
            } else if (d.archive != none) {
              if (d.archive < data->archives.size())
                read_archive(d, data->archives[d.archive], work);
              else
                d.incomplete = true;
              d.conflicting |= has_legacy;
            } else {
              d.storage = Storage::legacy;
              d.name = m.legacy_material_name;
              for (Id slot = 0; slot < shaders.size(); ++slot)
                if (shaders[slot])
                  read_inline(d, *shaders[slot], slot, nullptr, work);
            }
            d.incomplete |= (d.mode && *d.mode > 2) ||
                            (block.status == ProductStatus::partial &&
                             !data->selectors_decoded);
            finish(id);
          }
        }
      }
      if (!s.scene)
        continue;
      const auto &models = s.scene->models;
      require(models.size() < none, "Presenter material model count");
      charge(work, models.size());
      for (Id mid = 0; mid < models.size(); ++mid) {
        const auto &m = models[mid];
        auto visit = [&](const ObjectGraph &g, ModelRecord record) {
          require(g.objects.size() < none, "Presenter material graph count");
          charge(work, g.objects.size());
          for (Id i = 0; i < g.objects.size(); ++i) {
            const auto &o = g.objects[i];
            if (o.type != 97)
              continue;
            record.object = i;
            Id id = append();
            attributes.emplace(attribute_key(source, mid, record), id);
            auto &d = definitions[id];
            d.storage = Storage::attribute;
            d.source = source;
            d.model = mid;
            d.record = record;
            d.attribute_flags = o.flags;
            if (o.name != none)
              d.name = resolve_string(g, o.name);
            charge(work, o.shaders.size());
            for (auto &shader : o.shaders)
              read_inline(d, shader, shader.slot, &g, work);
            finish(id);
          }
        };
        charge(work, m.geometries.size());
        charge(work, m.graphs.size());
        detail::visit_model_graphs(m, visit, [](auto, auto, const auto &) {});
      }
    }
  }
};

PresenterMaterialLibrary::PresenterMaterialLibrary(const Project &p,
                                                   uint64_t work,
                                                   uint64_t max_materials)
    : impl_(std::make_shared<Impl>(p, work, max_materials)) {}

std::span<const PresenterMaterialDefinition>
PresenterMaterialLibrary::definitions() const noexcept {
  return impl_->definitions;
}
const PresenterMaterialDefinition *
PresenterMaterialLibrary::saved(Id source, Id block,
                                Id material) const noexcept {
  auto it = impl_->saved.find({source, block, material});
  return it == impl_->saved.end() ? nullptr : &impl_->definitions[it->second];
}
const PresenterMaterialDefinition *
PresenterMaterialLibrary::saved(const PresenterAssignment &a) const noexcept {
  if (a.target.kind != ProductBindingKind::presenter_material)
    return nullptr;
  auto d = saved(a.source, a.target.block, a.material);
  return d && d->archive == a.archive ? d : nullptr;
}
const PresenterMaterialDefinition *
PresenterMaterialLibrary::attribute(Id source, Id model,
                                    ModelRecord r) const noexcept {
  auto it = impl_->attributes.find(attribute_key(source, model, r));
  return it == impl_->attributes.end() ? nullptr
                                       : &impl_->definitions[it->second];
}

std::span<const PresenterMaterialFileUse>
PresenterMaterialLibrary::uses(Id resource) const noexcept {
  return Impl::lookup(impl_->archived_uses, resource);
}
std::span<const PresenterMaterialFileUse>
PresenterMaterialLibrary::inline_uses(Id resource) const noexcept {
  return Impl::lookup(impl_->inline_uses, resource);
}

PresenterAttributeLayers PresenterMaterialLibrary::layers(Id source, Id model,
                                                          uint64_t work) const {
  return build_layers(source, model, work);
}
PresenterAttributeLayers
PresenterMaterialLibrary::build_layers(Id source, Id model,
                                       uint64_t &work) const {
  const auto &p = impl_->project;
  detail::require(source < p.sources.size() && p.sources[source].scene &&
                      model < p.sources[source].scene->models.size(),
                  "Presenter layer model");
  const auto &m = p.sources[source].scene->models[model];
  PresenterAttributeLayers out;
  detail::require(m.paths.size() < none, "Presenter layer path count");
  charge(work, m.paths.size());
  out.paths.resize(m.paths.size());
  for (Id i = 0; i < m.paths.size(); ++i) {
    auto &state = out.paths[i];
    Id up = m.paths[i].parent;
    detail::require(i ? up < i : up == none, "Presenter layer parent");
    if (up != none)
      state = out.paths[up];
    if (!i && m.missing_partition() && m.hierarchy_root_alias == none) {
      state.incomplete = true;
      continue;
    }
    const auto &attrs = path_object(m, i).attributes;
    detail::require(attrs.size() < none, "Presenter layer attribute count");
    charge(work, attrs.size());
    for (Id slot = 0; slot < attrs.size(); ++slot) {
      auto r = attrs[slot];
      if (r.graph >= m.graphs.size() ||
          r.object >= m.graphs[r.graph].objects.size()) {
        state.incomplete = true;
        continue;
      }
      if (m.graphs[r.graph].objects[r.object].type != 97)
        continue;
      auto key = attribute_key(source, model,
                               {ModelRecordScope::metadata, r.graph, r.object});
      auto it = impl_->attributes.find(key);
      detail::require(it != impl_->attributes.end() && out.layers.size() < none,
                      "Presenter material layer index");
      out.layers.push_back({i, slot, state.layer, it->second});
      state.layer = static_cast<Id>(out.layers.size() - 1);
    }
  }
  return out;
}

namespace {
struct ModelPlacements {
  Id source, model;
  const Model &m;
  PresenterAttributeLayers attrs;
  struct Range {
    Id first = 0, direct = 0, total = 0;
  };
  std::vector<Range> ranges;
  std::vector<Id> order;

  ModelPlacements(const Model &input, const ProjectNode &n,
                  PresenterAttributeLayers layers, uint64_t &work)
      : source(n.source), model(n.model), m(input), attrs(std::move(layers)) {
    using detail::require;
    require(m.instances.size() < none, "Presenter placement instance count");
    charge(work, m.instances.size());
    const auto count = m.paths.size();
    if (!count)
      return; // A cache can store fragment path IDs without a tree.
    ranges.resize(count);
    std::vector<Id> first(count, none), next(count, none);
    // Parent-before-child is sufficient. Sibling subtrees may interleave
    // in Model::paths. Compute subtree sizes without recursion.
    Id bound = 0;
    for (auto &i : m.instances) {
      if (i.path == none)
        continue;
      require(i.path < count, "Presenter placement instance path");
      ++ranges[i.path].direct;
      ++bound;
    }
    for (size_t i = count; i-- > 0;) {
      auto &r = ranges[i];
      r.total += r.direct;
      if (i) {
        Id up = m.paths[i].parent; // validated by layers()
        ranges[up].total += r.total;
        next[i] = first[up];
        first[up] = static_cast<Id>(i);
      }
    }
    for (size_t index = 0; index < count; ++index) {
      auto &r = ranges[index];
      Id begin = r.first + r.direct;
      for (Id child = first[index]; child != none; child = next[child]) {
        ranges[child].first = begin;
        begin += ranges[child].total;
      }
      first[index] = r.first;
    }
    order.resize(bound);
    for (Id id = 0; id < m.instances.size(); ++id)
      if (Id path = m.instances[id].path; path != none)
        order[first[path]++] = id;
  }
};

const ProjectNode &placement_node(const Project &p, Id node) {
  detail::require(node < p.nodes.size(), "Presenter placement node");
  auto &n = p.nodes[node];
  detail::require(n.source < p.sources.size() && p.sources[n.source].scene &&
                      !p.sources[n.source].nwf &&
                      n.model < p.sources[n.source].scene->models.size(),
                  "Presenter placement model");
  return n;
}
PresenterFragmentAppearance appearance_slots(const Project &p,
                                             ProjectAppearance slot) {
  PresenterFragmentAppearance out{slot};
  if (slot.appearance != none) {
    const auto &arena = appearance_arena(p, slot);
    detail::require(slot.appearance < arena.appearances.size(),
                    "Presenter placement appearance");
    auto &a = arena.appearances[slot.appearance];
    out.material = a.material;
    out.asset = a.asset;
  }
  return out;
}
} // namespace

struct PresenterMaterialPlacements::Impl {
  const Project &project;
  PresenterMaterialLibrary library;
  PresenterMaterialIndex dictionary;
  Id node;
  std::shared_ptr<const ModelPlacements> table;
  std::vector<PresenterMaterialMatch> matches;
  std::vector<Id> saved;
  std::vector<PresenterMaterialPlacement> rows;
  Impl(const Project &p, const PresenterMaterialLibrary &lib,
       const PresenterMaterialIndex &idx, Id id, uint64_t work,
       std::shared_ptr<const ModelPlacements> shared = {})
      : project(p), library(lib), dictionary(idx), node(id),
        table(std::move(shared)) {
    const auto &n = placement_node(p, node);
    const auto &m = p.sources[n.source].scene->models[n.model];
    if (!table) {
      auto attrs = library.build_layers(n.source, n.model, work);
      table = std::make_shared<ModelPlacements>(m, n, std::move(attrs), work);
    }
    detail::require(n.source == table->source && n.model == table->model,
                    "Presenter placement source mismatch");
    charge(work, m.paths.size());
    charge(work, table->attrs.layers.size());
    matches = dictionary.paths(node, m.paths.size());
    saved.resize(matches.size(), none);
    for (Id i = 0; i < matches.size(); ++i) {
      const auto &match = matches[i];
      if (!match.assignment)
        continue;
      auto d = library.saved(*match.assignment);
      detail::require(d != nullptr, "Presenter placement definition");
      saved[i] = static_cast<Id>(d - library.definitions().data());
      auto r = table->ranges[i];
      rows.push_back({saved[i], i, none, r.first, r.direct});
    }
    for (Id i = 0; i < table->attrs.layers.size(); ++i) {
      auto &l = table->attrs.layers[i];
      auto r = table->ranges[l.path];
      rows.push_back({l.definition, l.path, i, r.first, r.total});
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
      return std::tie(a.definition, a.path, a.layer) <
             std::tie(b.definition, b.path, b.layer);
    });
  }
};

PresenterMaterialPlacements::PresenterMaterialPlacements(
    std::shared_ptr<const Impl> impl)
    : impl_(std::move(impl)) {}
PresenterMaterialPlacements::PresenterMaterialPlacements(
    const PresenterMaterialLibrary &lib, const PresenterMaterialIndex &idx,
    Id node, uint64_t work) {
  const auto &p = lib.impl_->project;
  detail::require(&p == &idx.project(), "Presenter placement project mismatch");
  impl_ = std::make_shared<Impl>(p, lib, idx, node, work);
}
PresenterMaterialPlacements
PresenterMaterialPlacements::rebind(Id node, uint64_t work) const {
  return PresenterMaterialPlacements(
      std::make_shared<Impl>(impl_->project, impl_->library, impl_->dictionary,
                             node, work, impl_->table));
}
Id PresenterMaterialPlacements::node() const noexcept { return impl_->node; }
const PresenterAttributeLayers &
PresenterMaterialPlacements::attributes() const & noexcept {
  return impl_->table->attrs;
}
std::span<const Id>
PresenterMaterialPlacements::instance_order() const noexcept {
  return impl_->table->order;
}
std::span<const PresenterMaterialPlacement>
PresenterMaterialPlacements::uses(Id definition) const noexcept {
  const auto &rows = impl_->rows;
  auto first = std::lower_bound(
      rows.begin(), rows.end(), definition,
      [](const auto &row, Id id) { return row.definition < id; });
  auto end = std::upper_bound(
      first, rows.end(), definition,
      [](Id id, const auto &row) { return id < row.definition; });
  return {first, end};
}
PresenterFragmentMaterial PresenterMaterialPlacements::fragment(Id id) const {
  auto &t = *impl_->table;
  const auto &m = t.m;
  detail::require(id < m.instances.size(), "Presenter placement instance");
  const auto &i = m.instances[id];
  PresenterFragmentMaterial out;
  out.node = impl_->node;
  out.instance = id;
  out.path = i.path;
  out.geometry_reference = i.geometry_reference;
  if (i.geometry_reference != none) {
    detail::require(i.geometry_reference < m.geometry_references.size(),
                    "Presenter placement geometry reference");
    out.geometry = m.geometry_references[i.geometry_reference].geometry;
    detail::require(out.geometry == none || out.geometry < m.geometries.size(),
                    "Presenter placement geometry");
  }
  const auto &p = impl_->project;
  out.base = appearance_slots(p, {t.source, t.model, i.appearance});
  out.loaded = p.nodes[out.node].appearance_owner == none
                   ? out.base
                   : appearance_slots(p, loaded_appearance(p, out.node, id));
  out.path_bound = i.path < m.paths.size();
  if (out.path_bound) {
    out.match = impl_->matches[i.path];
    out.definition = impl_->saved[i.path];
    out.attributes = t.attrs.paths[i.path];
  } else {
    out.match.status = PresenterMaterialStatus::incomplete;
    out.attributes.incomplete = true;
  }
  return out;
}
} // namespace nwd
