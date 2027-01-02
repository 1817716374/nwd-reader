#include "internal.hpp"
#include "geometry_stream.hpp"
#include "guid_text.hpp"
#include <nwd/schema.hpp>
#include <map>
namespace nwd {
namespace {
using namespace detail;
uint32_t count(Cursor &r) {
  auto n = r.u32();
  require(n <= 1000000, "schema count limit");
  return n;
}
std::vector<std::string> strings(Cursor &r) {
  std::vector<std::string> out;
  for (auto n = count(r); n; --n)
    out.push_back(r.string());
  return out;
}
void read_guid(Cursor &r, std::array<uint8_t, 16> &out) {
  r.align(4);
  auto b = r.raw(16);
  std::copy(b.begin(), b.end(), out.begin());
}
SchemaValue scalar(Cursor &r, uint32_t type) {
  SchemaValue v;
  v.type = type;
  switch (type) {
  case 0:
    v.number = r.read<double>();
    break;
  case 1:
    read_guid(r, v.guid);
    break;
  case 2:
  case 3:
    v.integer = r.read<int32_t>();
    break;
  case 4:
    v.text = r.string(&v.text_is_null);
    break;
  default:
    r.fail("unknown schema scalar type");
  }
  return v;
}
SchemaField field(Cursor &r, uint32_t type, uint32_t version, unsigned depth,
                  size_t &budget) {
  require(depth < 128 && budget > 0, "schema field resource limit");
  --budget;
  SchemaField f;
  f.type = type;
  f.name = r.string(&f.name_is_null);
  if (version < 419)
    f.display_name = r.string(&f.display_name_is_null);
  if (version >= 413)
    f.concepts = strings(r);
  if (version >= 419)
    f.display_name = r.string(&f.display_name_is_null);
  f.default_value.type = type;
  switch (type) {
  case 0:
    if (version >= 418) {
      f.default_value = scalar(r, type);
      f.qualifier = r.u32();
    }
    break;
  case 1:
    f.qualifier = r.u32();
    f.qualifier_name = r.string(&f.qualifier_name_is_null);
    if (version >= 418)
      f.default_value = scalar(r, type);
    break;
  case 2:
  case 3:
  case 4:
    if (version >= 418)
      f.default_value = scalar(r, type);
    break;
  case 20:
    for (auto n = count(r); n; --n) {
      auto t = r.u32();
      f.children.push_back(field(r, t, version, depth + 1, budget));
    }
    break;
  case 21: {
    auto t = r.u32();
    f.children.push_back(field(r, t, version, depth + 1, budget));
    break;
  }
  default:
    r.fail("unsupported schema field type " + std::to_string(type));
  }
  return f;
}
SchemaValue value(Cursor &r, const SchemaField &f, unsigned depth,
                  size_t &budget) {
  require(depth < 128 && budget > 0, "schema instance resource limit");
  --budget;
  if (f.type <= 4)
    return scalar(r, f.type);
  SchemaValue v;
  v.type = f.type;
  if (f.type == 20) {
    require(f.children.size() <= budget, "schema instance resource limit");
    for (const auto &child : f.children)
      v.children.push_back(value(r, child, depth + 1, budget));
  } else if (f.type == 21) {
    require(f.children.size() == 1, "schema vector element definition");
    auto n = count(r);
    require(n <= budget, "schema instance resource limit");
    for (; n; --n)
      v.children.push_back(value(r, f.children[0], depth + 1, budget));
  } else
    r.fail("unsupported schema value type");
  return v;
}
} // namespace
std::vector<SchemaDefinition> decode_schemas(std::span<const uint8_t> b,
                                             uint32_t version) {
  detail::Cursor r(b, "common schemas");
  std::vector<SchemaDefinition> out;
  size_t budget = 1000000;
  for (auto n = count(r); n; --n) {
    SchemaDefinition s;
    s.names = strings(r);
    s.root = field(r, 20, version, 0, budget);
    out.push_back(std::move(s));
  }
  r.exact();
  return out;
}
const SchemaInstance *schema_attribute(const ObjectGraph &graph, Id owner) {
  const auto &entries = graph.schema_attributes;
  const auto it = std::lower_bound(
      entries.begin(), entries.end(), owner,
      [](const SchemaPropertyAttribute &entry, Id id) { return entry.owner < id; });
  return it != entries.end() && it->owner == owner ? &it->instance : nullptr;
}
bool visit_schema_values(const SchemaField &root, const SchemaValue &value,
                         const SchemaValueVisitor &visitor) {
  std::array<SchemaValueStep, 128> path;
  auto walk = [&](auto &self, const SchemaField &field, const SchemaValue &v,
                  Id index, size_t depth) -> bool {
    detail::require(depth < path.size() && field.type == v.type,
                    "invalid schema value depth or type");
    const auto count = v.children.size();
    const bool vector = field.type == 21;
    detail::require(count <= 1000000 &&
                        (vector ? field.children.size() == 1
                         : field.type == 20 ? field.children.size() == count
                         : field.type <= 4 && !count && field.children.empty()),
                    "invalid schema value shape");
    path[depth] = {&field, &v, index};
    if (!visitor(std::span(path).first(depth + 1)))
      return false;
    for (Id i = 0; i < count; ++i)
      if (!self(self, field.children[vector ? 0 : i], v.children[i], i, depth + 1))
        return false;
    return true;
  };
  return walk(walk, root, value, none, 0);
}
bool visit_schema_values(const SchemaInstance &instance,
                         std::span<const SchemaDefinition> schemas,
                         const SchemaValueVisitor &visitor) {
  if (instance.schema == none)
    return true;
  detail::require(instance.schema < schemas.size(),
                  "schema instance reference outside table");
  return visit_schema_values(schemas[instance.schema].root, instance.value,
                             visitor);
}
namespace {
uint32_t double_property_tag(const SchemaField &field, uint32_t version) {
  switch (field.unit_group(version).value_or(0)) {
  case 0x2000:
    return 6; // length
  case 0x3000:
    return 10; // area
  case 0x4000:
    return 11; // volume
  case 0x8000:
    return 7; // angle
  default:
    return 1;
  }
}
bool project_properties(Id schema, const SchemaValue &value,
                        std::span<const SchemaDefinition> schemas,
                        uint32_t version, const SchemaPropertyVisitor &visitor) {
  if (schema == none)
    return true;
  detail::require(schema < schemas.size(), "schema property reference");
  Id ordinal = 0;
  return visit_schema_values(
      schemas[schema].root, value, [&](std::span<const SchemaValueStep> path) {
        const auto &v = *path.back().value;
        if (v.type > 4)
          return true;
        detail::require(ordinal != none, "schema property count limit");
        const auto &field = *path.back().field;
        SchemaPropertyView p{ordinal++, path, field.display_id(version), v.type,
                             {}};
        switch (v.type) {
        case 0:
          p.tag = double_property_tag(field, version);
          break;
        case 1: {
          const auto text = detail::guid_text(v.guid);
          p.tag = 4;
          p.text = std::string_view(text.data(), text.size());
          return visitor(p);
        }
        case 4:
          if (!v.text_is_null)
            p.text = v.text;
          break;
        }
        return visitor(p);
      });
}
} // namespace
bool visit_schema_properties(const SchemaInstance &instance,
                             std::span<const SchemaDefinition> schemas,
                             uint32_t version,
                             const SchemaPropertyVisitor &visitor) {
  return project_properties(instance.schema, instance.value, schemas, version,
                            visitor);
}
bool visit_schema_properties(const ExternalGeometry &external,
                             std::span<const SchemaDefinition> schemas,
                             uint32_t version,
                             const SchemaPropertyVisitor &visitor) {
  detail::require(external.payload_decoded, "undecoded external schema payload");
  return project_properties(external.schema, external.properties, schemas,
                            version, visitor);
}
namespace {
bool identifier_field(const SchemaField &field) noexcept {
  return field.type == 1 && field.qualifier == 1;
}
std::optional<SchemaIdentifier>
instance_identifier(Id id, const SchemaValue &value,
                    std::span<const SchemaDefinition> schemas) {
  if (id == none)
    return {};
  detail::require(id < schemas.size(), "schema identifier reference");
  const auto &root = schemas[id].root;
  detail::require(root.type == 20 && value.type == 20 &&
                      root.children.size() == value.children.size() &&
                      root.children.size() < none,
                  "schema identifier root");
  std::optional<SchemaIdentifier> result;
  for (Id i = 0; i < root.children.size(); ++i) {
    if (!identifier_field(root.children[i]))
      continue;
    const auto &v = value.children[i];
    detail::require(v.type == 1 && v.children.empty(),
                    "schema identifier value");
    if (result) {
      result->multiple = true;
      break;
    }
    result = SchemaIdentifier{i, v.guid};
  }
  return result;
}
} // namespace
std::optional<SchemaIdentifier>
schema_identifier(const SchemaInstance &instance,
                  std::span<const SchemaDefinition> schemas) {
  return instance_identifier(instance.schema, instance.value, schemas);
}
std::optional<SchemaIdentifier>
schema_identifier(const ExternalGeometry &external,
                  std::span<const SchemaDefinition> schemas) {
  detail::require(external.payload_decoded,
                  "undecoded external schema payload");
  return instance_identifier(external.schema, external.properties, schemas);
}
struct SchemaGuidIndex::Impl {
  using Guid = std::array<uint8_t, 16>;
  struct Group {
    std::vector<Id> fields, identifiers;
  };
  std::vector<SchemaGuidOccurrence> all;
  std::map<Guid, Group> groups;
  uint64_t remaining;
  explicit Impl(uint64_t work) : remaining(work) {}
  void charge(uint64_t count = 1) {
    detail::require(count <= remaining, "schema GUID index work limit");
    remaining -= count;
  }
  void add(SchemaGuidOccurrence at, Id id, const SchemaValue &value,
           std::span<const SchemaDefinition> schemas) {
    charge();
    if (id == none)
      return;
    detail::require(id < schemas.size() && schemas[id].root.type == 20,
                    "schema GUID index root");
    at.schema = id;
    Id ordinal = 0;
    bool found = false;
    visit_schema_values(schemas[id].root, value, [&](auto path) {
      charge();
      const auto &leaf = path.back();
      if (leaf.field->type > 4)
        return true;
      detail::require(ordinal < none, "schema GUID ordinal limit");
      at.ordinal = ordinal++;
      if (leaf.field->type != 1)
        return true;
      at.root_field = path.size() == 2 ? leaf.index : none;
      at.ownership = leaf.field->qualifier;
      at.identifier =
          !found && at.root_field != none && identifier_field(*leaf.field);
      found |= at.identifier;
      at.guid = leaf.value->guid;
      detail::require(all.size() < none, "schema GUID record limit");
      const auto index = static_cast<Id>(all.size());
      all.push_back(at);
      auto &group = groups[at.guid];
      group.fields.push_back(index);
      if (at.identifier && at.guid != Guid{})
        group.identifiers.push_back(index);
      return true;
    });
  }
  void graph(const ObjectGraph &g, SchemaGuidOccurrence at,
             std::span<const SchemaDefinition> schemas) {
    charge();
    for (const auto &entry : g.schema_attributes) {
      detail::require(entry.owner < g.objects.size() &&
                          g.objects[entry.owner].type == 184,
                      "schema GUID attribute owner");
      if (at.block == none)
        at.record.object = entry.owner;
      else
        at.object = entry.owner;
      add(at, entry.instance.schema, entry.instance.value, schemas);
    }
  }
  void models(const Scene &scene) {
    detail::require(scene.models.size() < none, "schema GUID model limit");
    for (Id i = 0; i < scene.models.size(); ++i) {
      const auto &model = scene.models[i];
      charge(model.geometries.size());
      auto external = [&](ModelRecord record, Id, const ExternalGeometry &e) {
        if (e.payload_decoded)
          add({SchemaGuidSource::external_geometry, i, record}, e.schema,
              e.properties, scene.schemas);
      };
      auto visit = [&](const ObjectGraph &g, ModelRecord record) {
        graph(g, {SchemaGuidSource::model_attribute, i, record}, scene.schemas);
        if (g.geometry_arena)
          for (const auto &item : g.geometry_arena->special) {
            charge();
            if (item.data.external) {
              record.object = item.owner;
              external(record, none, *item.data.external);
            }
          }
      };
      detail::visit_model_graphs(model, visit, external);
    }
  }
  void products(const ProductData &data) {
    detail::require(data.blocks.size() < none, "schema GUID block limit");
    for (Id b = 0; b < data.blocks.size(); ++b) {
      charge();
      const auto &block = data.blocks[b];
      if (block.status != ProductStatus::decoded)
        continue;
      std::visit(
          [&](const auto &value) {
            if constexpr (requires { value.objects.schema_attributes; }) {
              SchemaGuidOccurrence at{};
              at.source = SchemaGuidSource::product_attribute;
              at.block = b;
              graph(value.objects, at, data.schemas);
            }
          },
          block.value);
      if (auto *saved = std::get_if<SavedItems>(&block.value)) {
        detail::require(saved->items.size() < none, "schema GUID item limit");
        for (Id i = 0; i < saved->items.size(); ++i) {
          charge();
          const auto &slots = saved->items[i].properties;
          detail::require(slots.size() < none, "schema GUID property limit");
          for (Id j = 0; j < slots.size(); ++j) {
            SchemaGuidOccurrence at{};
            at.source = SchemaGuidSource::saved_property;
            at.block = b;
            at.item = i;
            at.property = j;
            add(at, slots[j].schema, slots[j].value, data.schemas);
          }
        }
      }
    }
  }
};
SchemaGuidIndex::SchemaGuidIndex(const Scene &scene, uint64_t max_work) {
  auto impl = std::make_shared<Impl>(max_work);
  impl->models(scene);
  if (scene.products)
    impl->products(*scene.products);
  impl_ = std::move(impl);
}
SchemaGuidIndex::SchemaGuidIndex(const ProductData &data, uint64_t max_work) {
  auto impl = std::make_shared<Impl>(max_work);
  impl->products(data);
  impl_ = std::move(impl);
}
std::span<const SchemaGuidOccurrence>
SchemaGuidIndex::occurrences() const & noexcept {
  return impl_->all;
}
std::span<const Id> SchemaGuidIndex::fields(const Impl::Guid &guid) const & {
  auto it = impl_->groups.find(guid);
  return it == impl_->groups.end() ? std::span<const Id>{} : it->second.fields;
}
std::span<const Id> SchemaGuidIndex::identifiers(const Impl::Guid &guid) const & {
  auto it = impl_->groups.find(guid);
  return it == impl_->groups.end() ? std::span<const Id>{} : it->second.identifiers;
}
namespace detail {
SchemaInstance read_schema_instance(Cursor &r,
                                    std::span<const SchemaDefinition> schemas,
                                    uint64_t *remaining) {
  SchemaInstance instance;
  auto id = r.u32();
  require(id <= schemas.size(), "schema instance reference outside table");
  if (id) {
    instance.schema = id - 1;
    size_t budget = remaining ? std::min<uint64_t>(*remaining, 1000000) : 1000000;
    const size_t before = budget;
    instance.value = value(r, schemas[instance.schema].root, 0, budget);
    if (remaining)
      *remaining -= before - budget;
  }
  return instance;
}
void read_external_body(Cursor &r, ExternalGeometry &e,
                        std::span<const SchemaDefinition> schemas,
                        uint32_t version) {
  e.schema = none;
  e.properties = {};
  if (version >= 434) {
    auto instance = read_schema_instance(r, schemas);
    e.schema = instance.schema;
    e.properties = std::move(instance.value);
  }
  e.flags = r.u32();
  for (auto &v : e.bounds)
    v = r.read<float>();
  e.flags2 = r.u32();
  e.geometry_kind = r.u32();
  e.payload_decoded = true;
}
void decode_external_payload(ExternalGeometry &e,
                             std::span<const SchemaDefinition> schemas,
                             uint32_t version) {
  // Align relative to the enclosing source stream, not to the saved tail.
  size_t prefix = e.payload_record_offset % 8;
  Bytes b(prefix, 0);
  b.insert(b.end(), e.unparsed_payload.begin(), e.unparsed_payload.end());
  Cursor r(b, "external geometry payload");
  r.pos = prefix;
  read_external_body(r, e, schemas, version);
  r.exact();
}
} // namespace detail
} // namespace nwd
