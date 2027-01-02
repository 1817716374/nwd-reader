#include "internal.hpp"
#include "inline_instances.hpp"
#include <nwd/presenter.hpp>
#include <map>
#include <tuple>
#include <unordered_set>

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

bool PresenterTimeDate::valid() const noexcept {
  if (month < 1 || month > 12 || !day || hour > 23 || minute > 59 ||
      second > 59 || zone < -12 || zone > 12)
    return false;
  constexpr uint32_t days[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  return day <= days[month - 1] + (month == 2 && leap);
}

namespace {
struct ArchiveFields {
  const LightWorksObject &object;
  bool &conflict;

  std::optional<uint32_t> word(Id id, std::string_view name,
                               uint32_t type) const {
    if (auto f = unique_field(object, id, name, conflict)) {
      if (auto value = std::get_if<uint32_t>(&f->value); value && f->type == type)
        return *value;
      conflict = true;
    }
    return {};
  }
  std::optional<double> scalar(Id id, std::string_view name) const {
    if (auto f = unique_field(object, id, name, conflict)) {
      if (auto value = std::get_if<double>(&f->value); value && f->type == 3)
        return *value;
      conflict = true;
    }
    return {};
  }
};
} // namespace

std::optional<PresenterTimeDate> presenter_time_date(const LightWorksObject &o) {
  if (o.type != 68 || o.reference != none || o.null_reference)
    return {};
  bool conflict = false;
  ArchiveFields fields{o, conflict};
  auto sec = fields.word(1, "sec", 2), min = fields.word(3, "min", 2),
       hour = fields.word(4, "hour", 2), day = fields.word(5, "day", 2),
       month = fields.word(6, "mon", 2), year = fields.word(7, "year", 1),
       zone = fields.word(8, "tz", 1);
  if (conflict || !sec || !min || !hour || !day || !month || !year || !zone)
    return {};
  return PresenterTimeDate{std::bit_cast<int32_t>(*year),
                           std::bit_cast<int32_t>(*zone), *month, *day,
                           *hour, *min, *sec};
}
std::optional<std::string_view>
PresenterArchiveEntity::display_name() const noexcept {
  return packed_texture_name ? std::string_view("Texture Space") : name;
}

struct PresenterArchiveIndex::Impl {
  static constexpr Id entity_type = 1507338, item_type = 1507340,
                      material_type = 1507345, desc_type = 1507429;
  struct Node {
    Id target = none, owner = none, entity = none;
    Id offset = 0, count = 0;
  };
  struct Attachments {
    std::vector<Id> images, shaders;
    Id shared = none;
    std::string_view expected;
    bool item_incomplete = false, item_conflict = false;
    bool body_incomplete = false, body_conflict = false;
  };
  const LightWorksArchive &archive;
  PresenterShaderIndex shaders;
  std::vector<Node> nodes;
  std::vector<Id> slots;
  std::vector<PresenterArchiveEntity> entities;
  std::vector<Attachments> attached;

  Id definition(Id id) const noexcept {
    return id < nodes.size() ? nodes[id].target : none;
  }
  Id entity_id(Id slot) const noexcept {
    Id id = definition(slot);
    return id == none ? none : nodes[id].entity;
  }
  std::span<const Id> children(Id id) const noexcept {
    Id target = definition(id);
    if (target == none)
      return {};
    const auto &n = nodes[target];
    return std::span<const Id>(slots).subspan(n.offset, n.count);
  }

  // A shared Entity is resolved once. Do not recursively expand nested
  // Entity references or guess an owner for a shared shader definition.
  Impl(const LightWorksArchive &a, uint64_t limit)
      : archive(a), shaders(a, limit), nodes(a.objects.size()) {
    const auto &objects = a.objects;
    for (Id i = 0; i < nodes.size(); ++i) {
      const auto &o = objects[i];
      auto &n = nodes[i];
      if (o.parent != none) {
        auto &parent = nodes[o.parent]; // parent order checked by shader index
        detail::require(parent.target == o.parent, "Presenter reference child");
        ++parent.count;
        n.owner = parent.entity != none ? parent.entity : parent.owner;
      }
      if (o.null_reference)
        continue;
      n.target = o.reference == none ? i : o.reference;
      if (n.target == i && o.type == entity_type) {
        n.entity = static_cast<Id>(entities.size());
        entities.emplace_back().object = i;
      }
    }
    Id count = 0;
    for (auto &n : nodes) {
      count += n.count;
      n.offset = count;
    }
    slots.resize(count);
    for (size_t i = nodes.size(); i-- > 0;) {
      Id parent = objects[i].parent;
      if (parent != none)
        slots[--nodes[parent].offset] = static_cast<Id>(i);
    }
    attached.resize(entities.size());
    // Each Item or payload definition has one first user. Keep slot
    // ownership independent of this cache, including on backward references.
    detail::require(objects.size() < none - 2, "Presenter wrapper index limit");
    std::vector<Id> first(objects.size(), none);
    for (Id i = 0; i < entities.size(); ++i)
      read_entity(i, first);
    for (Id i = 0; i < entities.size(); ++i) {
      auto &e = entities[i];
      if (e.payload == none || objects[e.payload].type != material_type)
        continue;
      auto &body = attached[first[e.payload]];
      if (first[e.payload] == i) {
        auto data = e;
        data.incomplete = body.body_incomplete || !archive.complete;
        data.conflicting = body.body_conflict;
        read_channels(data);
        body.body_incomplete = data.incomplete;
        body.body_conflict = data.conflicting;
        e.channels = data.channels;
      } else
        e.channels = entities[first[e.payload]].channels;
      e.incomplete |= body.body_incomplete;
      e.conflicting |= body.body_conflict;
    }
    // A malformed outer name or item affects this entity only.
    for (auto &e : entities)
      if (e.payload != none && objects[e.payload].type == material_type &&
          (e.incomplete || e.conflicting))
        for (auto &c : e.channels)
          if (c.status == PresenterChannelStatus::absent)
            c.status = PresenterChannelStatus::incomplete;
  }
  const Attachments &links_for(Id id) const noexcept {
    Id shared = attached[id].shared;
    return attached[shared == none ? id : shared];
  }
  Id single_child(Id parent, Id type, PresenterArchiveEntity &e) const {
    Id result = none;
    for (Id slot : children(parent)) {
      if (type != none && archive.objects[slot].type != type)
        continue;
      if (result != none) {
        e.conflicting = true;
        return none;
      }
      if (definition(slot) == none)
        e.incomplete = true;
      result = slot;
    }
    if (result == none)
      e.incomplete = true;
    return result;
  }
  void read_entity(Id id, std::vector<Id> &first) {
    auto &e = entities[id];
    auto &links = attached[id];
    const auto &objects = archive.objects;
    e.incomplete = !archive.complete;
    e.name = string_field(objects[e.object], 1, "name", e.conflicting);
    e.item_slot = single_child(e.object, item_type, e);
    e.item = definition(e.item_slot);
    if (e.item == none)
      return;
    Id &item_user = first[e.item];
    if (item_user == none) {
      item_user = id;
      const auto &item = objects[e.item];
      e.class_name = string_field(item, 1, "class_name", links.item_conflict);
      ArchiveFields header{item, links.item_conflict};
      e.flags = header.word(2, "flags", 39);
      e.id = header.word(3, "id", 2);
      e.user_spec = header.word(4, "user_spec", 2);
      e.version = header.word(5, "version", 2);
      PresenterArchiveEntity check;
      e.payload_slot = single_child(e.item, none, check);
      links.item_conflict |= check.conflicting;
      links.item_incomplete = check.incomplete;
    } else {
      const auto &prior = entities[item_user];
      e.class_name = prior.class_name;
      e.flags = prior.flags;
      e.id = prior.id;
      e.user_spec = prior.user_spec;
      e.version = prior.version;
      e.payload_slot = prior.payload_slot;
    }
    e.conflicting |= attached[item_user].item_conflict;
    e.incomplete |= attached[item_user].item_incomplete;
    e.payload = definition(e.payload_slot);
    if (e.payload == none)
      return;
    if (objects[e.payload].type == item_type ||
        objects[e.payload].type == desc_type) {
      e.conflicting = true;
      e.payload = none;
      return;
    }
    Id &user = first[e.payload];
    if (user == none) {
      user = id;
      read_payload(e, links, first);
    } else {
      links.shared = user;
      const auto &prior = entities[user];
      e.scale = prior.scale;
      e.material_flags = prior.material_flags;
      e.texture_flags = prior.texture_flags;
      e.light_flags = prior.light_flags;
      e.light_usage = prior.light_usage;
      e.style_flags = prior.style_flags;
      e.user_image = prior.user_image;
    }
    const auto &body = attached[user];
    e.incomplete |= body.body_incomplete || !e.class_name;
    e.conflicting |= body.body_conflict ||
                     (e.class_name && !body.expected.empty() &&
                      *e.class_name != body.expected);
    // A narrow literal was passed as UTF-16 to the entity constructor.
    // Only recognize the exact UTF-8 signature and matching payload.
    constexpr std::string_view packed =
        "\xe6\x95\x94\xe7\x91\xb8\xe7\x89\xb5\xe2\x81\xa5\xe7\x81\x93\xe6\x8d\xa1\x65";
    e.packed_texture_name = !e.incomplete && !e.conflicting &&
                            objects[e.payload].type == 1507347 && e.name == packed &&
                            archive.engine_version == 0x08030000 &&
                            archive.encoding == 1;
  }
  void read_payload(PresenterArchiveEntity &e, Attachments &links,
                    std::vector<Id> &first) const {
    const auto &objects = archive.objects;
    const auto &payload = objects[e.payload];
    ArchiveFields fields{payload, links.body_conflict};
    Id image_field = none;
    auto &expected = links.expected;
    switch (payload.type) {
    case material_type:
      expected = "material";
      e.scale = fields.scalar(1, "scale");
      e.material_flags = fields.word(2, "mat_flags", 39);
      image_field = 3;
      break;
    case 1507346:
      expected = "shader";
      break;
    case 1507347:
      expected = "texture-space";
      e.texture_flags = fields.word(1, "tex_space_flags", 39);
      break;
    case 1507348:
      expected = "foreground";
      break;
    case 1507349:
      expected = "background";
      image_field = 1;
      break;
    case 1507350:
      expected = "light";
      e.light_flags = fields.word(1, "light_flags", 39);
      e.light_usage = fields.word(2, "light_usage", 39);
      break;
    case 1507352:
      expected = "render-style";
      e.style_flags = fields.word(1, "style_flags", 39);
      image_field = 2;
      break;
    case 1507355:
      expected = "environment";
      break;
    default:
      links.body_incomplete = true;
    }
    if (image_field != none) {
      if (auto flag = fields.word(image_field, "user_image", 6)) {
        if (*flag <= 1)
          e.user_image = *flag != 0;
        else
          links.body_conflict = true;
      }
    }
    for (Id slot : children(e.payload)) {
      switch (objects[slot].type) {
      case 18:
        links.images.push_back(slot);
        break;
      case 64:
        links.shaders.push_back(slot);
        break;
      case desc_type:
        if (objects[slot].flags || definition(slot) == none) {
          links.body_incomplete = true;
          break;
        }
        // A ShaderDesc wraps one Shader and optional ShaderEntityArg
        // records. Cache the slot, including missing or conflicting cases,
        // so a shared descriptor never multiplies the work or storage.
        {
          Id &cached = first[definition(slot)];
          constexpr Id missing = none - 1, conflict = none - 2;
          if (cached == none) {
            cached = missing;
            for (Id child : children(slot)) {
              if (objects[child].type != 64 || objects[child].flags)
                continue;
              if (cached != missing) {
                cached = conflict;
                break;
              }
              cached = child;
            }
          }
          if (cached == conflict)
            links.body_conflict = true;
          else if (cached == missing || definition(cached) == none)
            links.body_incomplete = true;
          else
            links.shaders.push_back(cached);
        }
        break;
      }
    }
  }
  void read_channels(PresenterArchiveEntity &e) const {
    using S = PresenterChannelStatus;
    constexpr auto first = static_cast<Id>(PresenterShaderClass::colour);
    const auto flags = e.material_flags.value_or(0);
    const bool reliable = e.material_flags && !e.conflicting;
    for (Id i = 0; i < e.channels.size(); ++i) {
      auto &c = e.channels[i];
      if (!reliable)
        c.status = S::incomplete;
      else if (flags & (0x100u << i))
        c.status = S::skipped;
      else if ((flags & (1u << i)) || e.incomplete)
        c.status = S::incomplete;
    }
    // Nested entities consume the next set, non-skipped low bit.
    // Direct Shader children select a channel by class instead of position.
    Id cursor = 0;
    auto next_nested = [&] {
      while (cursor < e.channels.size()) {
        Id i = cursor++;
        if ((flags & (1u << i)) && !(flags & (0x100u << i)))
          return i;
      }
      return none;
    };
    for (Id slot : children(e.payload)) {
      auto type = archive.objects[slot].type;
      Id channel = none, entity = none, shader_slot = slot;
      if (type == entity_type) {
        if (!reliable)
          continue;
        channel = next_nested();
        if (channel == none) {
          e.conflicting = true;
          continue;
        }
        shader_slot = none;
        if (Id id = entity_id(slot); id != none) {
          const auto &child = entities[id];
          entity = child.object;
          if (child.payload != none && !child.incomplete && !child.conflicting &&
              (archive.objects[child.payload].type == 1507346 ||
               archive.objects[child.payload].type == 1507347) &&
              links_for(id).shaders.size() == 1)
            shader_slot = links_for(id).shaders.front();
        }
      } else if (type != 64)
        continue;
      const auto *s = shaders.shader(shader_slot);
      if (type == 64) {
        if (!s || !s->class_code || s->conflicting_fields) {
          if (s && s->conflicting_fields)
            e.conflicting = true;
          e.incomplete = true;
          continue;
        }
        channel = *s->class_code - first;
        if (channel >= e.channels.size()) {
          e.incomplete = true;
          continue;
        }
      }
      auto &c = e.channels[channel];
      if (c.slot != none || c.status == S::skipped ||
          (type == 64 && reliable && (flags & (1u << channel)))) {
        c.status = S::conflicting;
        e.conflicting = true;
        continue;
      }
      c.slot = slot;
      c.entity = entity;
      if (!s || !s->class_code) {
        c.status = S::incomplete;
        continue;
      }
      c.shader = s->object;
      if (s->conflicting_fields || *s->class_code != first + channel) {
        c.status = S::conflicting;
        e.conflicting = true;
      } else
        c.status = type == 64 ? S::direct : S::nested;
    }
    for (const auto &c : e.channels)
      if (c.status == S::incomplete)
        e.incomplete = true;
    if (e.incomplete || e.conflicting)
      for (auto &c : e.channels)
        if (c.status == S::absent)
          c.status = S::incomplete;
  }
};

PresenterArchiveIndex::PresenterArchiveIndex(const LightWorksArchive &a,
                                             uint64_t max_objects)
    : impl_(std::make_shared<Impl>(a, max_objects)) {}
const PresenterShaderIndex &PresenterArchiveIndex::shaders() const noexcept {
  return impl_->shaders;
}
std::span<const PresenterArchiveEntity>
PresenterArchiveIndex::entities() const noexcept {
  return impl_->entities;
}
const PresenterArchiveEntity *
PresenterArchiveIndex::entity(Id slot) const noexcept {
  Id id = impl_->entity_id(slot);
  return id == none ? nullptr : &impl_->entities[id];
}
const PresenterArchiveEntity *
PresenterArchiveIndex::owner(Id slot) const noexcept {
  if (slot >= impl_->nodes.size())
    return nullptr;
  Id id = impl_->nodes[slot].owner;
  return id == none ? nullptr : &impl_->entities[id];
}
Id PresenterArchiveIndex::definition(Id slot) const noexcept {
  return impl_->definition(slot);
}
std::span<const Id> PresenterArchiveIndex::children(Id slot) const noexcept {
  return impl_->children(slot);
}
std::span<const Id> PresenterArchiveIndex::images(Id slot) const noexcept {
  Id id = impl_->entity_id(slot);
  if (id == none)
    return {};
  return impl_->links_for(id).images;
}
std::span<const Id> PresenterArchiveIndex::shader_slots(Id slot) const noexcept {
  Id id = impl_->entity_id(slot);
  if (id == none)
    return {};
  return impl_->links_for(id).shaders;
}

namespace {
template <class Result>
void descriptor_child(const PresenterArchiveIndex &index,
                      const LightWorksArchive &archive, Result &out,
                      PresenterLink &child, Id type) {
  out.incomplete |= !archive.complete;
  for (Id slot : index.children(out.object)) {
    const auto &o = archive.objects[slot];
    if (o.type != type || o.flags)
      continue;
    if (child.slot != none) {
      out.conflicting = true;
      child.object = none;
      return;
    }
    child = {slot, index.definition(slot)};
  }
  out.incomplete |= child.object == none;
}
} // namespace

std::optional<PresenterShaderDescriptor>
PresenterArchiveIndex::shader_descriptor(Id slot) const {
  const auto &a = impl_->archive;
  Id id = definition(slot);
  if (id == none || a.objects[id].type != 1507429)
    return {};
  PresenterShaderDescriptor out;
  out.slot = slot;
  out.object = id;
  ArchiveFields fields{a.objects[id], out.conflicting};
  out.version = fields.word(1, "shader_version", 5);
  descriptor_child(*this, a, out, out.shader, 64);
  return out;
}

std::optional<PresenterShaderEntityArgument>
PresenterArchiveIndex::shader_entity_argument(Id slot) const {
  const auto &a = impl_->archive;
  Id id = definition(slot);
  if (id == none || a.objects[id].type != 1507430)
    return {};
  PresenterShaderEntityArgument out;
  out.slot = slot;
  out.object = id;
  ArchiveFields fields{a.objects[id], out.conflicting};
  out.index = fields.word(1, "arg_index", 2);
  out.name = string_field(a.objects[id], 2, "arg_name", out.conflicting);
  out.incomplete = !out.name && (!out.index || *out.index > 0xffff);
  descriptor_child(*this, a, out, out.entity, 1507338);
  return out;
}

std::string_view presenter_property_name(uint32_t code) noexcept {
  // Only label exact built-in codes. Extension bits and user-declared
  // properties retain their original number.
  switch (code) {
  case 0x101:
    return "contents";
  case 0x102:
    return "flags";
  case 0x104:
    return "id";
  case 0x105:
    return "next";
  case 0x106:
    return "polys";
  case 0x107:
    return "parent";
  case 0x109:
    return "npolys";
  case 0x10a:
    return "verts";
  case 0x10b:
    return "bounds";
  case 0x10c:
    return "edges";
  case 0x10d:
    return "nverts";
  case 0x10e:
    return "nedges";
  case 0x124:
    return "prefs";
  case 0x125:
    return "nprefs";
  case 0x127:
    return "procclass";
  case 0x128:
    return "procdata";
  case 0x129:
    return "retained";
  case 0x12b:
    return "line_width";
  case 0x144:
    return "ancestors";
  case 0x145:
    return "tag";
  case 0x14f:
    return "internal_flags";
  case 0x201:
    return "prim";
  case 0x202:
    return "vrefs";
  case 0x203:
    return "vrefsclip";
  case 0x204:
    return "next";
  case 0x205:
    return "nverts";
  case 0x206:
    return "plane";
  case 0x207:
    return "planeptr";
  case 0x208:
    return "prev";
  case 0x209:
    return "area";
  case 0x20a:
    return "centre";
  case 0x20b:
    return "flags";
  case 0x211:
    return "edges";
  case 0x215:
    return "sqrtarea";
  case 0x216:
    return "angle";
  case 0x301:
    return "next";
  case 0x302:
    return "flags";
  case 0x303:
    return "vrefs";
  case 0x304:
    return "polys";
  case 0x305:
    return "length";
  case 0x306:
    return "centre";
  case 0x307:
    return "edges";
  case 0x308:
    return "vrefsclip";
  case 0x401:
    return "world";
  case 0x402:
    return "next";
  case 0x403:
    return "screen";
  case 0x404:
    return "colour";
  case 0x405:
    return "covert";
  case 0x406:
    return "normal";
  case 0x407:
    return "parametriccoords";
  case 0x408:
    return "parametricchange";
  case 0x409:
    return "parametricderivs";
  case 0x40a:
    return "texcoords";
  case 0x40b:
    return "transparency";
  case 0x40c:
    return "flags";
  case 0x413:
    return "parametricderivs2";
  case 0x414:
    return "gaussian_curvature";
  case 0x415:
    return "mean_curvature";
  case 0x416:
    return "absolute_curvature";
  case 0x417:
    return "minimum_curvature";
  case 0x418:
    return "maximum_curvature";
  default:
    return {};
  }
}

namespace {
struct SavedArgument {
  uint32_t type;
  const LightWorksValue *value;

  std::optional<uint32_t> word(uint32_t wanted) const {
    if (type == wanted && value)
      if (auto p = std::get_if<uint32_t>(value))
        return *p;
    return {};
  }
  std::optional<bool> boolean() const {
    if (auto v = word(6); v && *v <= 1)
      return *v != 0;
    return {};
  }
  std::optional<double> number() const {
    if (type == 3 && value)
      if (auto p = std::get_if<double>(value))
        return *p;
    return {};
  }
  std::optional<std::array<double, 3>> triple(uint32_t wanted) const {
    if (type == wanted && value)
      if (auto v = std::get_if<std::vector<double>>(value); v && v->size() == 3)
        return std::array<double, 3>{(*v)[0], (*v)[1], (*v)[2]};
    return {};
  }
};

template <class Result> struct NamedArguments {
  Result &out;
  uint32_t seen = 0;
  explicit NamedArguments(Result &result) : out(result) {}

  template <class T>
  void read(unsigned i, std::optional<T> &dest, std::optional<T> value) {
    const uint32_t mask = 1u << i;
    if (seen & mask) {
      out.conflicting = true;
      dest.reset();
      return;
    }
    seen |= mask;
    dest = value;
    if (!dest)
      out.incomplete = true;
  }
};

struct LightArguments : NamedArguments<PresenterLight> {
  using NamedArguments::NamedArguments;
  void add(std::string_view name, uint32_t type, const LightWorksValue *value,
           std::optional<PresenterTimeDate> time = {}) {
    SavedArgument arg{type, value};
    if (name == "location")
      read(0, out.location, arg.triple(9));
    else if (name == "to")
      read(1, out.to, arg.triple(9));
    else if (name == "colour")
      read(2, out.colour, arg.triple(7));
    else if (name == "intensity")
      read(3, out.intensity, arg.number());
    else if (name == "cone angle")
      read(4, out.cone_angle, arg.number());
    else if (name == "altitude")
      read(5, out.altitude, arg.number());
    else if (name == "azimuth")
      read(6, out.azimuth, arg.number());
    else if (name == "latitude")
      read(7, out.latitude, arg.number());
    else if (name == "longitude")
      read(8, out.longitude, arg.number());
    else if (name == "mode")
      read(9, out.mode, arg.word(39));
    else if (name == "shadow type")
      read(10, out.shadow_type, arg.word(5));
    else if (name == "shadows") {
      read(11, out.shadows, arg.boolean());
    } else if (name == "time") {
      read(12, out.time, time);
      if (time && !time->valid())
        out.incomplete = true;
    } else
      ++out.other_arguments;
  }
};
} // namespace

PresenterLight presenter_legacy_light(const LegacyShader &shader) {
  PresenterLight out;
  out.type_name = shader.name;
  LightArguments args{out};
  for (const auto &arg : shader.arguments)
    args.add(arg.name, arg.type, &arg.value);
  return out;
}

std::optional<PresenterLight> PresenterArchiveIndex::light(Id id) const {
  const auto &objects = impl_->archive.objects;
  auto e = entity(id);
  if (!e || e->payload == none || objects[e->payload].type != 1507350)
    return {};
  PresenterLight out;
  out.entity = e->object;
  out.flags = e->light_flags;
  out.usage = e->light_usage;
  out.incomplete = e->incomplete;
  out.conflicting = e->conflicting;

  auto link = [&](PresenterLightLink &result, Id type, uint32_t bit) {
    result.expected = (out.flags.value_or(0) & bit) != 0;
    for (Id slot : children(e->payload)) {
      if (objects[slot].type != type)
        continue;
      if (!result.expected || result.slot != none) {
        result.conflicting = out.conflicting = true;
        result.object = none;
      } else {
        result.object = definition(slot);
      }
      if (result.slot == none)
        result.slot = slot;
    }
    if (result.expected && result.object == none)
      out.incomplete = true;
  };
  link(out.transform, 0xf0001, 0x10000);
  link(out.primitive, 0x20001, 0x20000);

  auto slots = shader_slots(id);
  if (slots.size() != 1) {
    out.incomplete = true;
    out.conflicting |= slots.size() > 1;
    return out;
  }
  const auto *s = shaders().shader(slots.front());
  if (!s || !s->class_code || s->conflicting_fields) {
    out.incomplete = true;
    out.conflicting |= s && s->conflicting_fields;
    return out;
  }
  if (*s->class_code != static_cast<uint32_t>(PresenterShaderClass::light)) {
    out.conflicting = true;
    return out;
  }
  out.shader = s->object;
  out.type_name = s->type_name;
  if (!out.type_name)
    out.incomplete = true;
  LightArguments args{out};
  for (const auto &arg : shaders().arguments(out.shader)) {
    if (!arg.name || arg.conflicting_fields) {
      out.incomplete = true;
      out.conflicting |= arg.conflicting_fields;
      if (!arg.name)
        continue;
    }
    std::optional<PresenterTimeDate> time;
    auto v = arg.conflicting_fields ? nullptr : arg.value;
    if (*arg.name == "time") {
      const auto parts = children(arg.object);
      if (v || parts.size() > 1)
        out.conflicting = true;
      else if (parts.size() == 1 && !arg.conflicting_fields)
        if (Id o = definition(parts.front()); o != none)
          time = presenter_time_date(objects[o]);
    }
    args.add(*arg.name, v ? v->type : 0, v ? &v->value : nullptr, time);
  }
  return out;
}

namespace {
struct SceneArguments : NamedArguments<PresenterSceneSettings> {
  using NamedArguments::NamedArguments;

  void add(std::string_view name, Id id, SavedArgument v, bool null = false) {
    if (name == "file name") {
      if (seen & 1) {
        out.conflicting = true;
        out.file_argument = none;
        out.file_name.reset();
        out.null_file = false;
        return;
      }
      seen |= 1;
      out.file_argument = id;
      out.null_file = null;
      if (v.type == 10 && v.value)
        if (auto p = std::get_if<std::string>(v.value))
          out.file_name = *p;
      if (!out.file_name)
        out.incomplete = true;
    } else if (out.kind == PresenterResourceOwnerKind::render_style) {
      if (name == "anti aliasing")
        read(1, out.anti_aliasing, v.boolean());
      else if (name == "anti alias edges")
        read(2, out.anti_alias_edges, v.boolean());
      else if (name == "anti alias reflections")
        read(3, out.anti_alias_reflections, v.boolean());
      else if (name == "anti alias shadows")
        read(4, out.anti_alias_shadows, v.boolean());
      else if (name == "texture quality")
        read(5, out.texture_quality, v.word(5));
      else if (name == "min refraction ray contribution")
        read(6, out.min_refraction_ray_contribution, v.number());
      else
        ++out.other_arguments;
    } else if (name == "colour")
      read(7, out.colour, v.triple(7));
    else if (name == "top colour")
      read(8, out.top_colour, v.triple(7));
    else if (name == "bottom colour")
      read(9, out.bottom_colour, v.triple(7));
    else
      ++out.other_arguments;
  }
};

void scene_archive(PresenterSceneSettings &out, const LightWorksArchive &a,
                   uint64_t max_objects) {
  using K = PresenterResourceOwnerKind;
  using C = PresenterShaderClass;
  PresenterArchiveIndex index(a, max_objects);
  const PresenterArchiveEntity *root = nullptr;
  for (const auto &e : index.entities()) {
    if (index.owner(e.object))
      continue;
    if (root) {
      out.conflicting = true;
      return;
    }
    root = &e;
  }
  if (!root || root->payload == none) {
    out.incomplete = true;
    out.conflicting |= root && root->conflicting;
    return;
  }
  out.incomplete |= root->incomplete;
  out.conflicting |= root->conflicting;
  out.entity = root->object;
  out.name = root->name;
  out.user_image = root->user_image;
  const auto &body = a.objects[root->payload];
  Id payload = 1507349;
  std::optional<C> expected = C::background;
  if (out.kind == K::foreground) {
    payload = 1507348;
    expected = C::foreground;
  } else if (out.kind == K::render_style) {
    payload = 1507352;
    expected = C::interface_shader;
  } else if (out.kind == K::environment) {
    payload = 1507355;
    expected.reset();
  }
  if (body.type != payload || out.conflicting) {
    out.conflicting = true;
    return;
  }
  out.style_flags = root->style_flags;
  if (out.kind == K::environment) {
    ArchiveFields fields{body, out.conflicting};
    out.environment_flags = fields.word(1, "envmp_flags", 39);
    out.size = fields.scalar(3, "size");
    out.resolution = fields.word(4, "resolution", 2);
    if (auto f = unique_field(body, 2, "centre", out.conflicting)) {
      out.centre = SavedArgument{f->type, &f->value}.triple(9);
      out.conflicting |= !out.centre;
    }
  }
  auto slots = index.shader_slots(root->object);
  if (slots.size() != 1) {
    out.incomplete = true;
    out.conflicting |= !slots.empty();
    return;
  }
  for (Id slot : index.children(root->payload)) {
    if (a.objects[slot].type != 1507429 || a.objects[slot].flags)
      continue;
    if (out.descriptor_slot != none) {
      out.conflicting = true;
      return;
    }
    out.descriptor_slot = slot;
  }
  out.shader_slot = slots.front();
  if (out.descriptor_slot != none) {
    auto desc = index.shader_descriptor(out.descriptor_slot);
    if (!desc || desc->incomplete || desc->conflicting ||
        desc->shader.slot != out.shader_slot) {
      out.incomplete = true;
      out.conflicting |= desc && (desc->conflicting ||
                                  desc->shader.slot != out.shader_slot);
      return;
    }
  }
  auto shader = index.shaders().shader(out.shader_slot);
  if (!shader || !shader->class_code || shader->conflicting_fields) {
    out.incomplete = true;
    out.conflicting |= shader && shader->conflicting_fields;
    return;
  }
  out.shader = shader->object;
  out.shader_class = shader->class_code;
  out.type_name = shader->type_name;
  out.incomplete |= !out.type_name;
  if (expected && *out.shader_class != static_cast<uint32_t>(*expected)) {
    out.conflicting = true;
    return;
  }
  SceneArguments args(out);
  for (const auto &arg : index.shaders().arguments(out.shader)) {
    out.conflicting |= arg.conflicting_fields;
    if (!arg.name) {
      out.incomplete = true;
      continue;
    }
    const auto *f = arg.conflicting_fields ? nullptr : arg.value;
    args.add(*arg.name, arg.object, {f ? f->type : 0, f ? &f->value : nullptr});
  }
}

// Resource identity is source/block/role plus the physical argument. Never
// fall back to a filename match, even within the same project.
void scene_file(PresenterSceneSettings &out, const Project &project) {
  if (!out.file_name || out.file_argument == none || out.conflicting)
    return;
  auto bind = [&](Id &id, size_t i) {
    if (id != none || i >= none) {
      out.conflicting = true;
      id = none;
      return false;
    }
    id = static_cast<Id>(i);
    return true;
  };
  auto matches = [&](const auto &r) {
    return r.source == out.source && r.block == out.block &&
           r.owner_kind == out.kind && r.entity == none && r.model == out.model &&
           r.raw_path == *out.file_name;
  };
  if (out.storage == PresenterSceneSettings::Storage::legacy) {
    for (size_t i = 0; i < project.inline_presenter_resources.size(); ++i) {
      const auto &r = project.inline_presenter_resources[i];
      if (r.argument == out.file_argument && r.slot == none && matches(r) &&
          r.null_path == out.null_file && r.shader_name == out.type_name &&
          !bind(out.inline_resource, i))
        break;
    }
  } else {
    for (size_t i = 0; i < project.presenter_resources.size(); ++i) {
      const auto &r = project.presenter_resources[i];
      if (r.object == out.file_argument && r.archive == out.archive &&
          r.object_type == 67 && r.name_field == 1 && r.value_field == 4 &&
          r.property_name == "file name" && matches(r) && !bind(out.resource, i))
        break;
    }
  }
}
} // namespace

std::optional<PresenterSceneSettings>
presenter_scene_settings(const Project &project, Id source, Id block,
                         uint64_t max_objects) {
  using K = PresenterResourceOwnerKind;
  using Storage = PresenterSceneSettings::Storage;
  if (source >= project.sources.size())
    return {};
  const auto &products = project.sources[source].products;
  if (!products || block >= products->blocks.size())
    return {};
  const auto &b = products->blocks[block];
  if (b.status != ProductStatus::decoded && b.status != ProductStatus::partial)
    return {};
  PresenterSceneSettings out;
  out.source = source;
  out.block = block;
  out.incomplete = b.status == ProductStatus::partial;
  const LegacyShader *legacy = nullptr;
  auto record = [&](const PresenterEntity &e) {
    if (e.mode_saved)
      out.mode = e.mode;
    out.archive = e.archive;
    if (e.legacy_shader)
      legacy = &*e.legacy_shader;
  };
  if (auto p = std::get_if<PresenterData>(&b.value)) {
    out.model = p->model;
    out.enabled = p->enabled;
    if (p->legacy_version == 1)
      return out;
    record(p->background);
  } else if (auto f = std::get_if<PresenterForeground>(&b.value)) {
    out.kind = K::foreground;
    record(f->foreground);
  } else if (auto s = std::get_if<RenderStyleData>(&b.value)) {
    out.kind = K::render_style;
    out.saved_style = s->saved_style;
    out.auto_exposure = s->auto_exposure;
    if (s->entity)
      out.archive = 0;
    if (s->legacy_shader)
      legacy = &*s->legacy_shader;
  } else if (std::holds_alternative<PresenterEnvironment>(b.value)) {
    out.kind = K::environment;
    out.archive = 0;
  } else
    return {};

  if (out.mode == 2 || out.saved_style == 2) {
    out.storage = Storage::stub;
    out.conflicting = legacy || out.archive != none;
    return out;
  }
  if (legacy && out.archive != none) {
    out.conflicting = true;
    return out;
  }
  if (legacy) {
    out.storage = Storage::legacy;
    out.type_name = legacy->name;
    detail::require(legacy->arguments.size() <= max_objects &&
                        legacy->arguments.size() < none,
                    "Presenter scene argument limit");
    SceneArguments args(out);
    for (Id i = 0; i < legacy->arguments.size(); ++i) {
      const auto &arg = legacy->arguments[i];
      args.add(arg.name, i, {arg.type, &arg.value}, arg.null_string);
    }
  } else if (out.archive != none) {
    out.storage = Storage::archive;
    if (auto a = presenter_archive(project, source, block, out.archive))
      scene_archive(out, *a, max_objects);
    else
      out.incomplete = true;
  } else
    out.incomplete = true;
  scene_file(out, project);
  return out;
}

std::optional<PresenterTransform> PresenterArchiveIndex::transform(Id slot) const {
  const auto &a = impl_->archive;
  Id id = definition(slot);
  if (id == none || a.objects[id].type != 0xf0001)
    return {};
  PresenterTransform out;
  out.object = id;
  out.incomplete = !a.complete;
  ArchiveFields fields{a.objects[id], out.conflicting};
  out.flags = fields.word(1, "flags", 39);
  auto parts = children(id);
  if (!out.flags) {
    out.incomplete = true;
    return out;
  }
  const uint32_t kind = *out.flags & 3u;
  if (!kind) {
    out.conflicting |= !parts.empty();
    return out;
  }
  if (kind == 2 || parts.size() != 1) {
    out.incomplete = true;
    out.conflicting |= parts.size() > 1;
    return out;
  }
  out.payload = definition(parts.front());
  if (out.payload == none) {
    out.incomplete = true;
    return out;
  }
  if (a.objects[out.payload].type != (kind == 1 ? 0xf0002u : 0xf0003u)) {
    out.conflicting = true;
    return out;
  }
  auto nested = children(out.payload);
  if (kind == 3) {
    out.members = nested;
    for (Id member : nested) {
      if (definition(member) == none)
        out.incomplete = true;
      if (a.objects[member].type != 0xf0001)
        out.conflicting = true;
    }
    return out;
  }
  if (nested.size() != 1) {
    out.incomplete = true;
    out.conflicting |= nested.size() > 1;
    return out;
  }
  out.matrix_slot = nested.front();
  Id matrix = definition(out.matrix_slot);
  if (matrix != none && a.objects[matrix].type == 97) {
    auto field = unique_field(a.objects[matrix], 0, "", out.conflicting);
    if (field && field->type == 26)
      if (auto v = std::get_if<std::vector<double>>(&field->value);
          v && v->size() == 16)
        out.matrix = *v;
  } else if (matrix != none)
    out.conflicting = true;
  if (out.matrix.empty())
    out.incomplete = true;
  return out;
}

std::optional<PresenterPrimitive> PresenterArchiveIndex::primitive(Id slot) const {
  const auto &a = impl_->archive;
  Id id = definition(slot);
  if (id == none || a.objects[id].type != 0x20001)
    return {};
  PresenterPrimitive out;
  out.object = id;
  out.incomplete = !a.complete;
  const auto &obj = a.objects[id];
  out.flags = ArchiveFields{obj, out.conflicting}.word(1, "prim_flags", 39);
  if (auto f = unique_field(obj, 2, "props", out.conflicting)) {
    if (auto v = std::get_if<std::vector<uint32_t>>(&f->value);
        v && f->type == 24)
      out.properties = *v;
    else
      out.conflicting = true;
  }
  // The property mask has four groups of 128 bits. Keep overlong lists
  // available for inspection without scanning them again for each element.
  if (out.flags.has_value() != out.properties.has_value() ||
      (out.properties && out.properties->size() > 4 * 128))
    out.incomplete = true;
  return out;
}

namespace {
Id enclosing_primitive(const LightWorksArchive &archive, Id id) {
  auto parent = archive.objects[id].parent;
  while (parent != none && archive.objects[parent].type != 0x20001)
    parent = archive.objects[parent].parent;
  return parent;
}

bool batched_values(const PresenterPrimitive &prim, Id group) {
  // The reader unions the saved property mask with the primitive defaults.
  // A next pointer moves numeric data into batch columns.
  if (group == 1 || !prim.properties)
    return false;
  auto codes = *prim.properties;
  const auto kind = prim.kind().value_or(none);
  const auto next = group == 2 ? 0x204u : group == 3 ? 0x301u : 0x402u;
  return std::find(codes.begin(), codes.end(), next) != codes.end() ||
         (group == 4 && kind >= 1 && kind <= 6) ||
         (group == 2 && (kind == 3 || kind == 4 || kind == 6));
}

struct Layout {
  uint32_t code, width;
  bool integer = false;
};
std::span<const Layout> batch_order(uint32_t element) {
  static constexpr Layout vertex_order[]{
      {0x401, 3}, {0x403, 4}, {0x404, 3}, {0x406, 3},
      {0x407, 2}, {0x408, 2}, {0x409, 6}, {0x40a, 2},
      {0x40b, 3}, {0x40c, 1, true}, {0x413, 9}, {0x414, 1},
      {0x415, 1}, {0x416, 1}, {0x417, 1}, {0x418, 1}};
  static constexpr Layout polygon_order[]{
      {0x205, 1, true}, {0x206, 4}, {0x209, 1}, {0x20a, 3},
      {0x20b, 1, true}, {0x215, 1}, {0x216, 1}};
  static constexpr Layout edge_order[]{
      {0x302, 1, true}, {0x305, 1}, {0x306, 3}};

  if (element == 0x20004)
    return vertex_order;
  if (element == 0x20005)
    return edge_order;
  return polygon_order;
}
} // namespace

std::string_view PresenterPrimitive::kind_name() const noexcept {
  switch (kind().value_or(none)) {
  case 1:
    return "polygon";
  case 3:
    return "mesh";
  case 5:
    return "polyline";
  case 6:
    return "polyline set";
  case 9:
    return "group";
  case 10:
    return "instance";
  case 15:
    return "procedural";
  default:
    return {};
  }
}

namespace {
std::optional<bool> primitive_bit(const PresenterPrimitive &p, uint32_t mask,
                                  bool inverted = false) noexcept {
  if (!p.flags)
    return {};
  return ((*p.flags & mask) != 0) != inverted;
}
} // namespace

std::optional<bool> PresenterPrimitive::casts_shadows() const noexcept {
  return primitive_bit(*this, 0x4000, true);
}
std::optional<bool> PresenterPrimitive::receives_shadows() const noexcept {
  return primitive_bit(*this, 0x8000, true);
}
std::optional<bool> PresenterPrimitive::backdrop() const noexcept {
  return primitive_bit(*this, 0x10000);
}
std::optional<bool> PresenterPrimitive::sidedness() const noexcept {
  return primitive_bit(*this, 0x40);
}

std::optional<PresenterPrimitiveReferences>
PresenterArchiveIndex::primitive_references(Id slot) const {
  auto id = definition(slot);
  const auto &a = impl_->archive;
  if (id == none || a.objects[id].type != 0x20002)
    return {};
  PresenterPrimitiveReferences out;
  out.object = id;
  out.incomplete = !a.complete;
  auto parts = children(id);
  if (!parts.empty()) {
    const auto &last = a.objects[parts.back()];
    if (last.type == 34 && last.flags == 0xfe) {
      out.embedded = parts.back();
      parts = parts.first(parts.size() - 1);
    }
  }
  if (parts.empty())
    out.incomplete = true;
  for (Id child : parts) {
    if (a.objects[child].type != 0x20001 || a.objects[child].flags) {
      out.conflicting = true;
      return out;
    }
    if (definition(child) == none)
      out.incomplete = true;
  }
  out.slots = parts;
  return out;
}

std::optional<PresenterAdjacency> PresenterArchiveIndex::adjacency(Id slot) const {
  const auto &a = impl_->archive;
  auto id = definition(slot);
  if (id == none)
    return {};
  const auto type = a.objects[id].type;
  if (type != 0x2000b && type != 0x2000c)
    return {};
  PresenterAdjacency out;
  out.object = id;
  out.polygons = type == 0x2000b;
  auto slots = children(id);
  out.incomplete = !a.complete || slots.size() < 2;
  out.conflicting = slots.size() > 2;
  for (size_t i = 0; i < std::min<size_t>(2, slots.size()); ++i) {
    auto child = slots[i];
    const auto &o = a.objects[child];
    if (o.type != (out.polygons ? 0x20006u : 0x20005u) || o.flags)
      out.conflicting = true;
    else
      out.neighbours[i] = {child, definition(child)};
  }
  return out;
}

std::optional<PresenterVertexLoop>
PresenterArchiveIndex::vertex_loop(Id slot, uint64_t max_vertices) const {
  using Status = PresenterVertexLoop::Status;
  const auto &a = impl_->archive;
  const Id start = definition(slot);
  if (start == none || a.objects[start].type != 0x20007)
    return {};
  PresenterVertexLoop out;
  auto parts = children(start);
  if (auto prim = primitive(enclosing_primitive(a, start)); prim && prim->properties) {
    if (prim->conflicting || prim->incomplete) {
      if (prim->conflicting)
        out.status = Status::conflicting;
      return out;
    }
    auto codes = *prim->properties;
    out.linked = std::find(codes.begin(), codes.end(), 0x303u) != codes.end();
  } else {
    // A standalone linked node contains only a next and a vertex slot.
    for (auto child : parts.first(std::min<size_t>(2, parts.size())))
      out.linked |= a.objects[child].type == 0x20007;
  }
  if (!out.linked) {
    for (Id child : parts) {
      if (out.entries.size() == max_vertices) {
        out.status = Status::limit;
        return out;
      }
      if (a.objects[child].type != 0x20004 || a.objects[child].flags) {
        out.status = Status::conflicting;
        return out;
      }
      out.entries.push_back({{slot, start}, {child, definition(child)}});
      if (definition(child) == none)
        return out;
    }
    if (!parts.empty() && a.complete)
      out.status = Status::closed;
    return out;
  }

  // Do not follow vertex references recursively. The Vref nodes themselves
  // form a ring, and the same vertex may occur several times in that ring.
  std::unordered_set<Id> visited;
  for (Id node = start; node != none; node = definition(slot)) {
    if (!visited.insert(node).second) {
      if (node != start)
        out.status = Status::foreign_cycle;
      else if (a.complete)
        out.status = Status::closed;
      return out;
    }
    if (out.entries.size() == max_vertices) {
      out.status = Status::limit;
      return out;
    }
    Id next = none, vertex = none;
    for (Id child : children(node)) {
      const auto &o = a.objects[child];
      if (o.flags || (o.type != 0x20007 && o.type != 0x20004)) {
        out.status = Status::conflicting;
        return out;
      }
      auto &field = o.type == 0x20007 ? next : vertex;
      if (field != none) {
        out.status = Status::conflicting;
        return out;
      }
      field = child;
    }
    if (vertex == none)
      return out;
    out.entries.push_back({{slot, node}, {vertex, definition(vertex)}});
    if (definition(vertex) == none)
      return out;
    slot = next;
  }
  return out;
}

const PresenterElementProperty *
PresenterElement::find(uint32_t code) const & noexcept {
  for (const auto &p : properties)
    if (p.code == code)
      return &p;
  return nullptr;
}
std::optional<bool> PresenterElement::visible() const noexcept {
  auto p = find(0x14f);
  if (p && p->value)
    if (auto flags = std::get_if<uint32_t>(&p->value->value))
      return !(*flags & 8u);
  return {};
}

namespace {
// A PrimProps, Poly, Edge or Vert object stores its own property children in
// declaration order. The mapped array layout is shared with primitive_batch.
struct PropertyTarget {
  uint32_t type = 0, width = 0;
};

PropertyTarget property_target(uint32_t code) {
  switch (code) {
  case 0x105:
  case 0x107:
  case 0x201:
    return {0x20001};
  case 0x124:
  case 0x129:
  case 0x144:
    return {0x20002};
  case 0x127:
    return {0x2000d};
  case 0x128:
    return {0x2000e};
  case 0x202:
  case 0x203:
  case 0x303:
  case 0x308:
    return {0x20007};
  case 0x208:
    return {0x20006};
  case 0x211:
    return {0x20005};
  case 0x304:
    return {0x2000b};
  case 0x307:
    return {0x2000c};
  case 0x405:
    return {0x20004};
  case 0x109:
  case 0x10d:
  case 0x10e:
  case 0x125:
  case 0x12b:
  case 0x145:
    return {2, 1};
  case 0x10b:
    return {117, 6};
  case 0x14f:
    return {13, 1};
  default:
    return {};
  }
}

bool valid_property(const LightWorksField &v, PropertyTarget target) {
  switch (target.type) {
  case 2:
  case 13:
    return v.type == (target.type == 2 ? 2u : 39u) &&
           std::holds_alternative<uint32_t>(v.value);
  case 4:
    return v.type == 3 && std::holds_alternative<double>(v.value);
  case 117: {
    auto numbers = std::get_if<std::vector<double>>(&v.value);
    return v.type == 25 && numbers && numbers->size() == target.width;
  }
  default:
    return false;
  }
}
} // namespace

std::optional<PresenterElement> PresenterArchiveIndex::element(Id slot) const {
  const auto &a = impl_->archive;
  auto id = definition(slot);
  if (id == none)
    return {};
  const auto type = a.objects[id].type;
  if (type < 0x20003 || type > 0x20006)
    return {};
  PresenterElement out;
  out.object = id;
  // A reference does not re-encode its target in the caller's layout.
  out.primitive = enclosing_primitive(a, id);
  auto prim = primitive(out.primitive);
  if (!prim || !prim->properties || !prim->flags || prim->incomplete ||
      prim->conflicting) {
    out.incomplete = true;
    out.conflicting = prim && prim->conflicting;
    return out;
  }
  const Id group = type == 0x20003 ? 1 : type == 0x20006 ? 2 :
                   type == 0x20005 ? 3 : 4;
  auto codes = *prim->properties;
  const auto next = group == 2 ? 0x204u : group == 3 ? 0x301u : 0x402u;
  const bool batched = batched_values(*prim, group);
  auto parts = children(id);
  std::array<bool, 128> seen{};
  size_t cursor = 0;
  for (uint32_t code : codes) {
    const auto key = presenter_property_code(code);
    if (key.group != group)
      continue;
    if (key.index >= seen.size() || presenter_property_name(code).empty()) {
      out.incomplete = true;
      break;
    }
    if (seen[key.index]) {
      out.conflicting = true;
      break;
    }
    seen[key.index] = true;
    if ((group == 1 && (code == 0x106 || code == 0x10a || code == 0x10c)) ||
        (group != 1 && code == next))
      continue;
    auto target = property_target(code);
    if (group != 1) {
      auto order = batch_order(type);
      auto found = std::find_if(order.begin(), order.end(),
                                [=](const auto &v) { return v.code == code; });
      if (found != order.end()) {
        if (batched)
          continue;
        if (found->integer)
          target = {code == 0x205 ? 2u : 13u, 1};
        else
          target = {found->width == 1 ? 4u : 117u, found->width};
      } else if (code == 0x405 && batched)
        continue;
    }
    if (!target.type || cursor == parts.size()) {
      out.incomplete = true;
      break;
    }
    const auto child = parts[cursor++];
    const auto &o = a.objects[child];
    if (o.type != target.type || o.flags) {
      out.conflicting = true;
      break;
    }
    const Id object = definition(child);
    PresenterElementProperty p{code, {child, object}};
    if (target.width) {
      if (object == none) {
        out.incomplete = true;
        break;
      }
      p.value = unique_field(a.objects[object], 0, "", out.conflicting);
      if (!p.value || !valid_property(*p.value, target)) {
        out.incomplete = true;
        break;
      }
    }
    out.properties.push_back(p);
  }
  if (!out.incomplete && cursor != parts.size())
    out.conflicting = true;
  if (out.incomplete || out.conflicting)
    out.properties.clear();
  return out;
}

std::optional<PresenterPrimitiveBatch>
PresenterArchiveIndex::primitive_batch(Id slot) const {
  const auto &a = impl_->archive;
  Id id = definition(slot);
  if (id == none)
    return {};
  const auto &obj = a.objects[id];
  const Id type = obj.type;
  if (type < 0x20008 || type > 0x2000a)
    return {};
  auto prim = primitive(a.objects[slot].parent);
  if (!prim)
    return {};
  PresenterPrimitiveBatch out;
  out.slot = slot;
  out.object = id;
  out.incomplete = prim->incomplete;
  out.conflicting = prim->conflicting;
  const bool vertices = type == 0x20008, edges = type == 0x20009;
  ArchiveFields fields{obj, out.conflicting};
  out.count = fields.word(1, vertices ? "verts" : edges ? "edges" : "polys", 2);
  if (vertices)
    out.coverts = fields.word(2, "coverts", 2);
  if (!out.count || (vertices && !out.coverts)) {
    out.incomplete = true;
    return out;
  }
  const uint64_t total = uint64_t(*out.count) + out.coverts.value_or(0);
  const auto parts = children(slot);
  const Id element = vertices ? 0x20004 : edges ? 0x20005 : 0x20006;
  if (total > parts.size()) {
    out.incomplete = true;
    return out;
  }
  out.elements = parts.first(static_cast<size_t>(total));
  for (Id child : out.elements) {
    if (a.objects[child].type != element)
      out.conflicting = true;
    if (definition(child) == none)
      out.incomplete = true;
  }
  if (out.conflicting || out.incomplete)
    return out;
  if (out.coverts.value_or(0)) {
    auto extra = out.covert_slots();
    if ((extra.size() & 1u) || !*out.count ||
        !prim->properties ||
        std::find(prim->properties->begin(), prim->properties->end(), 0x405u) ==
            prim->properties->end()) {
      out.conflicting = true;
    } else {
      auto main = out.primary_elements();
      size_t i = 0;
      for (size_t j = 0; j < extra.size(); j += 2) {
        while (i < main.size() && definition(main[i]) != definition(extra[j]))
          ++i;
        if (i == main.size()) {
          out.conflicting = true;
          break;
        }
        ++i;
      }
    }
  }
  if (out.conflicting)
    return out;
  // Non-batched writers can store a single object without any arrays.
  // For batches, check declared columns even when all of them are missing.
  if (total == parts.size() &&
      (!*out.count || (*out.count == 1 &&
                        !batched_values(*prim, vertices ? 4 : edges ? 3 : 2))))
    return out;
  // Once arrays start, their roles depend on the enclosing contents mask.
  if (!prim->properties || !*out.count) {
    out.incomplete = true;
    return out;
  }
  auto order = batch_order(element);
  auto arrays = parts.subspan(out.elements.size());
  size_t cursor = 0;
  for (const auto &layout : order) {
    auto codes = *prim->properties;
    if (std::find(codes.begin(), codes.end(), layout.code) == codes.end())
      continue;
    if (cursor >= arrays.size()) {
      out.incomplete = true;
      break;
    }
    auto &v = out.arrays.emplace_back();
    v.slot = arrays[cursor++];
    v.object = definition(v.slot);
    v.code = layout.code;
    v.components = layout.width;
    if (v.object == none) {
      out.incomplete = true;
      break;
    }
    const auto &array = a.objects[v.object];
    if (array.type != (layout.integer ? 115u : 117u)) {
      out.conflicting = true;
      break;
    }
    const auto *f = unique_field(array, 0, "", out.conflicting);
    if (f && f->type == 24 && layout.integer) {
      if (auto p = std::get_if<std::vector<uint32_t>>(&f->value))
        v.words = *p;
    } else if (f && f->type == 25 && !layout.integer) {
      if (auto p = std::get_if<std::vector<double>>(&f->value))
        v.reals = *p;
    }
    if (v.words.size() + v.reals.size() != uint64_t(*out.count) * v.components) {
      out.incomplete = true;
      break;
    }
  }
  if (!out.incomplete && cursor != arrays.size())
    out.conflicting = true;
  // A displaced or omitted column can shift all following roles.
  if (out.conflicting || out.incomplete)
    out.arrays.clear();
  return out;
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
    if (!path && m.missing_partition() && m.hierarchy_root_alias == none)
      return std::tuple{node, none, none};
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
    const auto role = presenter_inline_class(file.slot);
    if (file.owner_kind != PresenterResourceOwnerKind::material ||
        file.shader_name.empty() || !role)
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
            shader->class_code != static_cast<uint32_t>(*role) ||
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

namespace detail {
struct PresenterDictionary {
  using Status = PresenterMaterialStatus;
  using Key = std::tuple<Id, bool, Id, Id>; // occurrence, scope, graph, path/object
  using Origin = std::tuple<Id, Id, Id>; // source, block, material/texture slot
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
  std::shared_ptr<const PresenterBindingIndex> shared;
  const PresenterBindingIndex &bindings;
  std::vector<Occurrence> occurrences;
  std::map<Key, std::vector<Id>> entries;
  std::map<Origin, Files> resources;

  // Check only the active namespace. Archive decoding can be partial while
  // both selector tables are complete and safe to use.
  using Directory = std::map<std::string_view, Context>;
  static Directory directory(const ProjectSource &s, bool texture) {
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
      c.expected = texture ? p->texture_bindings.size()
                           : p->material_bindings.size();
      c.status = p->enabled.value_or(true) ? Status::unassigned
                                         : Status::disabled_context;
    }
    return result;
  }
  PresenterDictionary(const Project &p,
                      std::shared_ptr<const PresenterBindingIndex> index,
                      bool texture, uint64_t files)
      : project(p), shared(std::move(index)), bindings(*shared),
        occurrences(p.nodes.size()) {
    const auto kind = texture ? ProductBindingKind::presenter_texture
                              : ProductBindingKind::presenter_material;
    const auto owner_kind = texture ? PresenterResourceOwnerKind::texture_binding
                                    : PresenterResourceOwnerKind::material;
    using detail::require;
    const auto all = bindings.assignments();
    require(all.size() < none, "Presenter dictionary index limit");
    std::vector<Directory> directories;
    directories.reserve(p.sources.size());
    for (const auto &s : p.sources)
      directories.push_back(directory(s, texture));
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
      if (b.kind != kind)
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
      if (texture && !b.node_scope && b.status != ProductBindingStatus::resolved)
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
      if ((occurrences[node].model && occurrences[node].model->paths.empty()) ||
          (b.node_scope && missing_root(node, path))) {
        c.status = Status::incomplete;
        continue;
      }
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
        if (r.owner_kind != owner_kind || r.block == none || r.entity == none)
          continue;
        require(files > 0, "Presenter dictionary file limit");
        --files;
        (resources[{r.source, r.block, r.entity}].*field).push_back(i);
      }
    };
    collect(p.presenter_resources, &Files::external);
    collect(p.inline_presenter_resources, &Files::inlined);
  }
  bool missing_root(Id node, Id path) const {
    if (path || node >= occurrences.size())
      return false;
    auto m = occurrences[node].model;
    return m && !m->paths.empty() && m->missing_partition() &&
           m->hierarchy_root_alias == none;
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
    if (shared && missing_root(node, path))
      return {};
    auto it = entries.find(key(node, path, shared));
    if (it == entries.end())
      return {};
    return it->second;
  }
  PresenterMaterialFiles lookup_files(const PresenterAssignment &a, Id id) const {
    if (id != none) {
      auto it = resources.find({a.source, a.target.block, id});
      if (it != resources.end())
        return {it->second.external, it->second.inlined};
    }
    return {};
  }
};
} // namespace detail

struct PresenterMaterialIndex::Impl : detail::PresenterDictionary {
  using Match = PresenterMaterialMatch;
  Impl(const Project &p, uint64_t rows, uint64_t candidates, uint64_t files)
      : PresenterDictionary(p, std::make_shared<PresenterBindingIndex>(
                                    p, rows, candidates),
                            false, files) {}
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
const Project &PresenterMaterialIndex::project() const noexcept {
  return impl_->project;
}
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
  if (a.target.kind == ProductBindingKind::presenter_material)
    return impl_->lookup_files(a, a.material);
  return {};
}

namespace {
using Props = PresenterVertexProperties;
void texture_work(uint64_t &budget, size_t n = 1) {
  detail::require(n <= budget, "Presenter texture work limit");
  budget -= n;
}
Props vertex_properties(const Model &m, const Geometry &g, uint64_t &budget) {
  constexpr auto all = Props::normal | Props::colour | Props::uv;
  const Geometry *geometry = &g;
  GeometryObjectView child;
  if (g.type == 101) {
    if (!g.billboard)
      return {};
    child = billboard_child(m, g);
    size_t depth = 1;
    while (child.special && child.special->type == 101) {
      texture_work(budget);
      detail::require(depth++ <= child.graph->objects.size(),
                      "cyclic Presenter billboard");
      child = billboard_child(child);
    }
    if (child.primitive) {
      uint32_t mask = child.attributes[0] ? Props::uv : 0;
      if (child.attributes[1])
        mask |= Props::normal;
      if (child.attributes[2])
        mask |= Props::colour;
      return {mask, all};
    }
    if (!child.special)
      return {0, all};
    geometry = child.special;
  }
  switch (geometry->type) {
  case 94:
  case 95:
  case 96: {
    uint32_t mask = 0;
    texture_work(budget, geometry->attributes.size());
    for (const auto &a : geometry->attributes) {
      if (a.type == 61)
        mask |= Props::uv;
      else if (a.type == 59 || a.type == 100)
        mask |= Props::normal;
      else if (a.type >= 56 && a.type <= 58)
        mask |= Props::colour;
      else
        return {};
    }
    return {mask, all};
  }
  case 103: {
    auto style = child.special ? resolve_graph_text_style(m, child)
                               : resolve_text_style(m, g);
    if (style.status == TextStyleStatus::null_style)
      return {0, all};
    if (style.status == TextStyleStatus::resolved) {
      const auto &words = style.graph->objects[style.object].integers;
      if (words.size() >= 4)
        return {words[3] == 0 ? Props::normal : 0, all};
    }
    return {0, Props::colour | Props::uv};
  }
  case 104:
  case 105:
    return {Props::normal, all};
  case 172:
  case 175:
    // Drawing brushes and point-segment colors belong to the plot graph.
    return geometry->plot ? Props{0, all} : Props{};
  case 181:
    if (geometry->external && geometry->external->payload_decoded)
      return {geometry->external->flags & all, all};
    return {};
  default:
    return {};
  }
}
} // namespace

PresenterVertexProperties presenter_vertex_properties(const Model &m,
                                                       const Geometry &g) {
  uint64_t unlimited = ~uint64_t{};
  return vertex_properties(m, g, unlimited);
}

struct PresenterTextureIndex::Impl : detail::PresenterDictionary {
  using Result = PresenterTextureStatus;
  enum class UV : uint8_t { all, unknown, missing };
  struct Summary {
    Id first = none, count = 0;
    UV uv = UV::all;
    void add(UV other, Id n) {
      count += n;
      uv = std::max(uv, other);
    }
  };
  struct Table {
    std::vector<Summary> paths;
    std::vector<Props> geometry;
  };
  std::map<const Model *, Table> tables;
  std::vector<const Table *> by_node;

  // The dictionary is keyed by shared node. The fallback uses its first
  // path's subtree, not the union of all instances of that node.
  static Table summarize(const Model &m, uint64_t &work) {
    using detail::require;
    require(m.paths.size() < none && m.instances.size() < none &&
                m.geometries.size() < none,
            "Presenter texture model limit");
    texture_work(work, m.paths.size());
    texture_work(work, m.instances.size());
    texture_work(work, m.geometries.size());
    Table table;
    auto &result = table.paths;
    result.resize(m.paths.size());
    std::vector<Id> first;
    require(m.hierarchy_graph < m.graphs.size() || result.size() <= 1,
            "Presenter texture hierarchy");
    if (result.size() > 1) {
      auto n = m.graphs[m.hierarchy_graph].objects.size();
      texture_work(work, n);
      first.resize(n, none);
    }
    bool complete = !m.inline_partition && !m.inline_projection;
    if (!result.empty() && m.inline_projection && m.inline_partition) {
      texture_work(work, m.inline_projection->instances.size());
      complete = detail::validate_inline_instances(m) == 0;
    }
    if (!result.empty() && m.legacy_fragments) {
      const auto &legacy = *m.legacy_fragments;
      complete &= legacy.hierarchy_loaded &&
                  legacy.instance_ordinals.size() == m.instances.size();
      for (size_t i = 0; complete && i < m.instances.size(); ++i) {
        Id ordinal = legacy.instance_ordinals[i];
        require(ordinal < legacy.ordinals.size(), "Presenter fragment ordinal");
        const auto &entry = legacy.ordinals[ordinal];
        complete = entry.count == 1 && entry.offset < legacy.path_candidates.size() &&
                   legacy.path_candidates[entry.offset] == m.instances[i].path;
      }
    }
    for (Id i = 0; i < result.size(); ++i) {
      auto &r = result[i];
      r.first = i;
      if (!i)
        continue;
      const auto &path = m.paths[i];
      require(path.parent < i && path.object < first.size(),
              "Presenter texture path");
      auto &id = first[path.object];
      if (id == none)
        id = i;
      r.first = id;
    }
    // Geometry is shared even when paths, fragment slots or references repeat.
    auto &cache = table.geometry;
    cache.resize(m.geometries.size());
    std::vector<bool> visited(cache.size());
    for (const auto &instance : m.instances) {
      const bool bound = instance.path < result.size();
      if (!bound) {
        require(result.empty() || instance.path == none,
                "Presenter texture fragment path");
        complete = false;
      }
      UV value = UV::missing;
      if (instance.geometry_reference != none) {
        require(instance.geometry_reference < m.geometry_references.size(),
                "Presenter texture geometry reference");
        Id id = m.geometry_references[instance.geometry_reference].geometry;
        if (id != none) {
          require(id < cache.size(), "Presenter texture geometry");
          if (!visited[id]) {
            cache[id] = vertex_properties(m, m.geometries[id], work);
            visited[id] = true;
          }
          const auto props = cache[id];
          value = !(props.known & Props::uv) ? UV::unknown
                  : props.mask & Props::uv   ? UV::all
                                            : UV::missing;
        }
      }
      if (bound)
        result[instance.path].add(value, 1);
    }
    for (size_t i = result.size(); i-- > 1;) {
      auto &parent = result[m.paths[i].parent];
      parent.add(result[i].uv, result[i].count);
    }
    // A legacy projection can omit paths or attach an ordinal to multiple
    // candidates. Its fragment coverage cannot establish this fallback.
    if (!complete)
      for (auto &r : result)
        r.uv = UV::unknown;
    return table;
  }
  Impl(const Project &project, std::shared_ptr<const PresenterBindingIndex> index,
       uint64_t work, uint64_t files)
      : PresenterDictionary(project, std::move(index), true, files),
        by_node(occurrences.size()) {
    for (Id i = 0; i < occurrences.size(); ++i) {
      auto model = occurrences[i].model;
      if (!model)
        continue;
      auto [it, fresh] = tables.try_emplace(model);
      if (fresh)
        it->second = summarize(*model, work);
      by_node[i] = &it->second;
    }
  }
  PresenterTextureMatch resolve(Id node, Id path) const {
    detail::require(node < by_node.size() && by_node[node] &&
                        path < by_node[node]->paths.size(),
                    "Presenter texture model path");
    const auto &table = by_node[node]->paths;
    PresenterTextureMatch out;
    out.first_path = table[path].first;
    const auto &r = table[out.first_path];
    out.fragments = r.count;
    switch (occurrences[node].status) {
    case Status::ambiguous:
      out.status = Result::ambiguous;
      return out;
    case Status::disabled_context:
      out.status = Result::disabled_context;
      return out;
    case Status::unassigned:
      break;
    default:
      return out;
    }
    if (missing_root(node, path))
      return out;
    auto list = exact(node, path, true);
    if (!list.empty()) {
      const auto &a = bindings.assignments()[list.front()];
      const auto &block = project.sources[a.source].products->blocks[a.target.block];
      auto &b = std::get<PresenterData>(block.value).texture_bindings[a.target.record];
      out.assignment = &a;
      out.binding = &b;
      if (b.mapping <= static_cast<uint32_t>(PresenterMapping::explicit_uv))
        out.mapping = static_cast<PresenterMapping>(b.mapping);
      out.status = !out.mapping || *out.mapping == PresenterMapping::unknown_4
                       ? Result::unknown_mapping
                       : Result::bound;
    } else if (r.uv != UV::unknown) {
      out.mapping = r.uv == UV::all ? PresenterMapping::explicit_uv
                                    : PresenterMapping::box;
      out.status = Result::inferred;
    }
    return out;
  }
};
PresenterTextureIndex::PresenterTextureIndex(const Project &p, uint64_t work,
                                             uint64_t rows, uint64_t candidates,
                                             uint64_t files)
    : impl_(std::make_shared<Impl>(
          p, std::make_shared<PresenterBindingIndex>(p, rows, candidates), work,
          files)) {}
PresenterTextureIndex::PresenterTextureIndex(const PresenterMaterialIndex &m,
                                             uint64_t work, uint64_t files)
    : impl_(std::make_shared<Impl>(m.impl_->project, m.impl_->shared, work,
                                   files)) {}
const PresenterBindingIndex &PresenterTextureIndex::bindings() const noexcept {
  return impl_->bindings;
}
std::span<const Id> PresenterTextureIndex::exact(Id node, Id path,
                                                 bool shared) const {
  return impl_->exact(node, path, shared);
}
PresenterTextureMatch PresenterTextureIndex::resolve(Id node, Id path) const {
  return impl_->resolve(node, path);
}
PresenterFragmentTexture PresenterTextureIndex::fragment(Id node, Id id) const {
  detail::require(node < impl_->by_node.size() && impl_->by_node[node],
                  "Presenter texture model");
  const auto &m = *impl_->occurrences[node].model;
  detail::require(id < m.instances.size(), "Presenter texture instance");
  const auto &i = m.instances[id];
  PresenterFragmentTexture out;
  out.path = i.path;
  out.path_bound = i.path < m.paths.size();
  if (out.path_bound)
    out.node_mapping = impl_->resolve(node, i.path);
  if (i.geometry_reference == none)
    return out;
  out.geometry = m.geometry_references[i.geometry_reference].geometry;
  if (out.geometry == none)
    return out;
  const auto &cache = impl_->by_node[node]->geometry;
  const auto &props = cache[out.geometry];
  out.properties = props;
  if (props.known & Props::uv)
    out.has_uv = (props.mask & Props::uv) != 0;
  if (!out.path_bound || impl_->missing_root(node, i.path))
    return out;
  const auto &match = out.node_mapping;
  if (match.status == PresenterTextureStatus::bound &&
      match.mapping != PresenterMapping::explicit_uv)
    out.space = PresenterFragmentSpace::saved_mapping;
  else if (out.has_uv && impl_->occurrences[node].status ==
                             PresenterMaterialStatus::unassigned &&
           (!match.assignment || match.mapping == PresenterMapping::explicit_uv))
    out.space = *out.has_uv ? PresenterFragmentSpace::vertex_uv
                            : PresenterFragmentSpace::local_auto_axis;
  return out;
}
std::vector<PresenterTextureMatch>
PresenterTextureIndex::paths(Id node, uint64_t max_paths) const {
  detail::require(node < impl_->by_node.size() && impl_->by_node[node],
                  "Presenter texture model");
  auto size = impl_->by_node[node]->paths.size();
  detail::require(size <= max_paths, "Presenter texture path limit");
  std::vector<PresenterTextureMatch> out;
  out.reserve(size);
  for (Id i = 0; i < size; ++i)
    out.push_back(impl_->resolve(node, i));
  return out;
}
PresenterMaterialFiles
PresenterTextureIndex::files(const PresenterAssignment &a) const noexcept {
  if (a.target.kind == ProductBindingKind::presenter_texture)
    return impl_->lookup_files(a, a.target.record);
  return {};
}

namespace {
using Parameters = PresenterTextureParameters;
struct TextureArguments {
  Parameters &p;
  std::string_view name;
  uint32_t type;

  template <class T>
  void take(std::optional<T> &slot, const T *value, uint32_t tag) {
    if (slot || !value || type != tag)
      p.conflict = true;
    else
      slot = *value;
  }
  void read(const double *number, const Parameters::Triple *triple) {
    if (name == "origin")
      take(p.origin, triple, 9);
    else if (name == "centre point")
      take(p.centre_point, triple, 9);
    else if (name == "normal vector")
      take(p.normal_vector, triple, 8);
    else if (name == "up")
      take(p.up, triple, 8);
    else if (name == "axis direction")
      take(p.axis_direction, triple, 8);
    else if (name == "scale")
      take(p.scale, number, 3);
    else if (name == "aspect ratio")
      take(p.aspect_ratio, number, 3);
    else if (name == "scale around axis")
      take(p.scale_around_axis, number, 3);
    else if (name == "scale along axis")
      take(p.scale_along_axis, number, 3);
    else if (name == "latitude scale")
      take(p.latitude_scale, number, 3);
    else if (name == "longitude scale")
      take(p.longitude_scale, number, 3);
  }
  void read(const LightWorksValue &value) {
    if (auto v = std::get_if<std::vector<double>>(&value); v && v->size() == 3) {
      Parameters::Triple triple{(*v)[0], (*v)[1], (*v)[2]};
      read(nullptr, &triple);
    } else
      read(std::get_if<double>(&value), nullptr);
  }
};
bool texture_shader(Parameters &p, std::string_view name) {
  const auto mapping = p.mapping;
  if ((mapping == PresenterMapping::plane && name == "arbitrary plane") ||
      (mapping == PresenterMapping::cylinder && name == "cylindrical") ||
      (mapping == PresenterMapping::sphere && name == "spherical"))
    return true;
  p.conflict = true;
  return false;
}
void bound_parameters(Parameters &p, const Project &project,
                      const PresenterTextureMatch &hit, uint64_t &work) {
  p.mapping = hit.mapping;
  if (!hit.binding->entity) {
    p.incomplete = !p.mapping || p.mapping == PresenterMapping::plane ||
                   p.mapping == PresenterMapping::cylinder ||
                   p.mapping == PresenterMapping::sphere;
    return;
  }
  const auto &a = *hit.assignment;
  const auto &entity = *hit.binding->entity;
  if (entity.legacy_shader) {
    const auto &s = *entity.legacy_shader;
    if (entity.archive != none || !texture_shader(p, s.name)) {
      p.conflict = true;
      return;
    }
    texture_work(work, s.arguments.size());
    for (const auto &arg : s.arguments)
      TextureArguments{p, arg.name, arg.type}.read(arg.value);
    return;
  }
  auto archive = presenter_archive(project, a.source, a.target.block, a.archive);
  if (!archive) {
    p.incomplete = true;
    return;
  }
  p.incomplete = !archive->complete;
  texture_work(work, archive->objects.size());
  PresenterShaderIndex shaders(*archive, archive->objects.size());
  for (size_t i = 0; i < shaders.size(); ++i) {
    const auto &s = shaders.at(i);
    if (s.conflicting_fields || !s.class_code) {
      p.incomplete = true;
      continue;
    }
    if (*s.class_code != static_cast<uint32_t>(PresenterShaderClass::texture_space))
      continue;
    if (p.shader != none) {
      p.conflict = true;
      return;
    }
    p.shader = s.object;
  }
  if (p.shader == none || !shaders.shader(p.shader)->type_name) {
    p.incomplete = true;
    return;
  }
  if (!texture_shader(p, *shaders.shader(p.shader)->type_name))
    return;
  for (const auto &arg : shaders.arguments(p.shader)) {
    if (arg.conflicting_fields || !arg.name || !arg.value) {
      p.incomplete = true;
      continue;
    }
    TextureArguments{p, *arg.name, arg.value->type}.read(arg.value->value);
  }
}
} // namespace

PresenterTextureSources PresenterTextureIndex::parameters(
    Id node, Id path, uint64_t work) const {
  PresenterTextureSources result;
  result.match = impl_->resolve(node, path);
  if (result.match.binding)
    bound_parameters(result.saved.emplace(), impl_->project, result.match, work);
  const auto &m = *impl_->occurrences[node].model;
  if (impl_->missing_root(node, path)) {
    result.missing_attributes = true;
    return result;
  }
  const auto &attributes = path_object(m, path).attributes;
  detail::require(attributes.size() < none, "Presenter attribute slot limit");
  texture_work(work, attributes.size());
  for (Id i = 0; i < attributes.size(); ++i) {
    auto ref = attributes[i];
    if (ref.graph >= m.graphs.size() ||
        ref.object >= m.graphs[ref.graph].objects.size()) {
      result.missing_attributes = true;
      continue;
    }
    const auto &graph = m.graphs[ref.graph];
    if (graph.objects[ref.object].type != 98)
      continue;
    auto view = presenter_attribute(graph, ref.object);
    auto &row = result.attributes.emplace_back();
    row.slot = i;
    row.attribute = ref;
    auto &p = row.parameters;
    p.mapping = view->mapping;
    if (!view->texture)
      continue;
    const auto &s = *view->texture;
    if (!texture_shader(p, resolve_string(graph, s.name)))
      continue;
    texture_work(work, s.arguments.size());
    for (const auto &arg : s.arguments) {
      auto value = inline_shader_value(graph, arg);
      TextureArguments{p, resolve_string(graph, arg.name), arg.value.tag}.read(
          std::get_if<double>(&value), std::get_if<Parameters::Triple>(&value));
    }
  }
  return result;
}
} // namespace nwd
