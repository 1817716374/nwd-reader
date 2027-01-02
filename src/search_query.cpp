#include "internal.hpp"
#include <nwd/search.hpp>
#include "guid_text.hpp"
#include "search_name_value.hpp"
#include "schema_property.hpp"
#include "group_class.hpp"
#include <nwd/attributes.hpp>
#include <nwd/presenter.hpp>
#include <unordered_set>
namespace nwd {
using detail::require;
namespace {
using Status = NodeMatch;
struct Name {
  NodeNameView value;
  bool available = true, display_known = true;
};
Name name(const ObjectGraph &graph, Id id) {
  const auto value = metadata_name(graph, id);
  return {{value.display, value.internal, {}}};
}
bool unavailable(const Model &model, Reference ref) {
  return model.paged_metadata && ref.graph >= 2 &&
         ref.graph - 2 < model.paged_metadata->pages.size() &&
         model.paged_metadata->pages[ref.graph - 2].status !=
             PropertyPage::Status::decoded;
}
bool known(Status s) { return s == Status::match || s == Status::no_match; }
std::optional<bool> material_attribute(uint32_t type) {
  // Native FindAttribute tests runtime ancestry, not a name containing
  // "Material". Keep unverified/extension classes explicit as unknown.
  switch (type) {
  case 31:
    return true;
  case 35:
  case 38:
  case 39:
  case 40:
  case 41:
  case 64:
  case 66:
  case 67: // Legacy anonymous Nat64 registration shares the Nat64 parent.
  case 68:
  case 70:
  case 74:
  case 76:
  case 77:
  case 79:
  case 84:
  case 86:
  case 88:
  case 92:
  case 97:
  case 98:
  case 106:
  case 180:
  case 184:
  case 200:
    return false;
  default:
    return {};
  }
}
Status negate(Status s) {
  return s == Status::match      ? Status::no_match
         : s == Status::no_match ? Status::match
                                 : s;
}
NodeMatchResult result(Status status) { return {status, none, {}}; }
NodeMatchResult truth(bool value) {
  return result(value ? Status::match : Status::no_match);
}
Status status(SearchValueStatus s) {
  switch (s) {
  case SearchValueStatus::match:
    return Status::match;
  case SearchValueStatus::no_match:
    return Status::no_match;
  case SearchValueStatus::text_context_required:
    return Status::text_context;
  case SearchValueStatus::numeric_context_required:
    return Status::numeric_context;
  case SearchValueStatus::unsupported_operation:
    return Status::unsupported_condition;
  case SearchValueStatus::unsupported_value:
    return Status::unsupported_value;
  }
  return Status::unsupported_value;
}
static constexpr std::string_view item_names[]{
    "LcOaSceneBaseUserName",  "LcOaSceneBaseClassUserName",
    "LcOaSceneBaseClassName", "LcOaNodeGuid",
    "LcOaNodeIcon",           "LcOaNodeHidden",
    "LcOaNodeRequired",       "LcOaPartitionSourceFilename",
    "LcOaNodeMaterial",       "LcOaNodeSourceFile",
    "LcOaNodeLayer",          "LcOaPartitionFilename",
    "LcOpItemPropCreator",    "LcOaUnit"};
constexpr unsigned nat64_name = std::size(item_names) + 1;
constexpr unsigned text_name = nat64_name + 1;
constexpr unsigned mapping_name = text_name + 1;
} // namespace
std::optional<NodeIcon> node_icon(const Model &model, Id path,
                                  uint32_t version) {
  auto ref = path_reference(model, path);
  if (!path && model.missing_partition())
    return {};
  const auto &o = resolve_object(model, ref);
  if (o.type == 32)
    return NodeIcon::partition;
  if (geometry_node_type(o.type))
    return NodeIcon::geometry;
  if (o.type != 25 && o.type != 53)
    return {};
  using detail::GroupClass;
  switch (detail::group_class(o.flags, version)) {
  case GroupClass::layer:
    return NodeIcon::layer;
  case GroupClass::collection:
    return NodeIcon::collection;
  case GroupClass::composite:
    return NodeIcon::composite;
  case GroupClass::insert:
    if (o.children.size() == 1) {
      const auto &child =
          resolve_object(model, {ref.graph, o.children.front()});
      if (geometry_node_type(child.type))
        return NodeIcon::single_geometry_insert;
    }
    return NodeIcon::insert;
  default:
    return NodeIcon::group;
  }
}
std::string_view node_icon_key(NodeIcon icon) {
  static constexpr std::string_view keys[] = {
      "LcOaNodeIcon:0", "LcOaNodeIcon:1", "LcOaNodeIcon:2",
      "LcOaNodeIcon:3", "LcOaNodeIcon:4", "LcOaNodeIcon:5",
      "LcOaNodeIcon:6", "LcOaNodeIcon:7", "LcOaNodeIcon:8"};
  auto i = static_cast<unsigned>(icon);
  require(i < std::size(keys), "invalid node icon");
  return keys[i];
}
struct NodeQuery::Impl {
  struct Condition {
    SearchCondition source;
    std::optional<Name> category, property;
    Status dispatch = Status::match;
    unsigned item = 0;
    SearchValueOptions values;
    std::optional<detail::SearchNameLabel> target_label;
  };
  const ObjectGraph *graph = nullptr;
  NodeSearchOptions options;
  std::vector<Condition> conditions;

  bool needs_guid = false, needs_state = false;
  std::unique_ptr<ObjectGraph> icons, mappings;
  using EnumLabels = std::vector<detail::SearchNameLabel>;
  EnumLabels icon_labels, mapping_labels;
  std::array<Name, mapping_name + 1> standards;
  // Only the modern name profile supplies type-specific default categories.
  std::vector<Name> defaults;
  enum class NameUse { item_category, category, property };
  Name normalize(Name input, bool explicit_label = false) const {
    if (options.resources && input.value.internal) {
      const auto key = *input.value.internal;
      if (auto label = options.resources->display(key)) {
        if (!explicit_label)
          input.value.display = label;
        input.value.flags = input.value.flags.value_or(0) | 1u;
        input.display_known = true;
      } else if (!explicit_label && options.resources->raw(key))
        input.display_known = false;
    }
    if (options.resolve_name) {
      auto resolved = options.resolve_name(input.value);
      if (!resolved)
        return {{}, false, false};
      input = {*resolved};
    }
    return input;
  }
  Status compare(const Name &a, const Name &b, uint32_t flags,
                 NameUse use) const {
    if (!a.available || !b.available)
      return Status::name_context;
    unsigned bits = use == NameUse::property ? ((flags >> 2) & 3) : (flags & 3);
    auto field = [&](bool internal) {
      if (!internal && (!a.display_known || !b.display_known))
        return Status::name_context;
      return (internal ? a.value.internal == b.value.internal
                       : a.value.display == b.value.display)
                 ? Status::match
                 : Status::no_match;
    };
    auto legacy = [&] {
      bool internal = !(bits & 2), display = !(bits & 1);
      if (use == NameUse::category)
        display = (bits & 2) || !(bits & 1);
      if (internal && field(true) == Status::no_match)
        return Status::no_match;
      return display ? field(false) : Status::match;
    };
    auto modern = [&] {
      if (bits & 2)
        return field(false);
      if (bits & 1)
        return field(true);
      if (!a.value.flags || !b.value.flags)
        return Status::name_context;
      if (a.value.flags != b.value.flags)
        return Status::no_match;
      return field((*a.value.flags & 1) != 0);
    };
    if (options.name_profile == NodeNameProfile::legacy_2017)
      return legacy();
    if (options.name_profile == NodeNameProfile::modern_2026)
      return modern();
    auto old = legacy(), recent = modern();
    return old == recent ? old : Status::name_context;
  }
  Status standard(const Name &target, unsigned id, uint32_t flags,
                  NameUse use) const {
    return compare(target, standards[id], flags, use);
  }
  NodeMatchResult value(const Condition &c, const Value &v,
                        const ObjectGraph &strings,
                        std::span<const ObjectGraph> graphs) const {
    const auto op = *c.source.operation();
    if (op == SearchOperator::has_property || op == SearchOperator::no_property)
      return truth(true); // existence, inversion is outside the value phase
    if (op < SearchOperator::same_type)
      return truth(false);
    if (v.tag == 8 && c.target_label) {
      auto candidate = detail::search_name_label(
          {v, strings, graphs}, c.values.max_text_units, &options);
      return result(detail::match_name_labels(op, candidate, *c.target_label));
    }
    return result(status(search_value_match(
        op, {v, strings, graphs}, {c.source.value, *graph, std::span(graph, 1)},
        c.values)));
  }
  NodeMatchResult existing_string(const Condition &c, Id string,
                                  const ObjectGraph &g,
                                  std::span<const ObjectGraph> graphs) const {
    Value v;
    v.tag = 4;
    v.string = string;
    return value(c, v, g, graphs);
  }
  NodeMatchResult generated_string(const Condition &c,
                                   std::optional<std::string_view> text) const {
    const auto op = *c.source.operation();
    if (op == SearchOperator::has_property || op == SearchOperator::no_property)
      return truth(true);
    if (op < SearchOperator::same_type)
      return truth(false);
    return result(status(detail::search_string_value_match(
        op, text, {c.source.value, *graph, std::span(graph, 1)}, c.values)));
  }
  NodeMatchResult
  item(const Condition &c, unsigned item, const Model &model, Reference ref,
       Id path, const std::optional<NodeGuidResult> &guid,
       const std::optional<NodeOverrideResult> &overrides) const {
    const auto &o = resolve_object(model, ref);
    const auto &g = model.graphs[ref.graph];
    if (item == 1) {
      if (o.name == none)
        return truth(false);
      return existing_string(c, o.name, g, model.graphs);
    }
    if (item == 2 || item == 3) {
      if (item == 3) {
        if (!options.include_internal_item)
          return result(Status::property_context);
        if (!*options.include_internal_item)
          return truth(false);
      }
      // Native always creates a tag4 property once the visibility gate passes,
      // including null text. Existence/type do not need runtime fallback text.
      if (*c.source.operation() <= SearchOperator::same_type)
        return generated_string(c, {});
      if (o.class_name == none)
        return result(Status::name_context);
      const auto class_name = normalize(name(g, o.class_name));
      if (!class_name.available || (item == 2 && !class_name.display_known))
        return result(Status::name_context);
      return generated_string(c, item == 2 ? class_name.value.display
                                           : class_name.value.internal);
    }
    if (item == 4) {
      const auto index = node_guid_index(o);
      require(index.has_value(), "query GUID requires a node");
      if (!*index)
        return truth(false); // A path-attached node has no attribute fallback.
      if (!guid)
        return result(Status::property_context);
      require(guid->index == *index && guid->status != NodeGuidStatus::no_index,
              "query GUID result does not match node index");
      if (guid->status != NodeGuidStatus::resolved)
        return result(Status::property_context);
      require(guid->guid != nullptr, "query resolved GUID is null");
      const auto op = *c.source.operation();
      if (op == SearchOperator::has_property ||
          op == SearchOperator::no_property)
        return truth(true);
      if (op < SearchOperator::same_type)
        return truth(false);
      const auto text = detail::guid_text(*guid->guid);
      return generated_string(c, std::string_view(text.data(), text.size()));
    }
    if (item == 5) {
      Value icon;
      icon.tag = 8;
      const auto op = *c.source.operation();
      if (op <= SearchOperator::same_type || c.source.value.tag != 8 ||
          (op != SearchOperator::equals && op != SearchOperator::not_equals))
        return value(c, icon, g, model.graphs);
      if (!options.source_version)
        return result(Status::property_context);
      auto id = node_icon(model, path, *options.source_version);
      if (!id)
        return result(Status::property_context);
      const auto slot = static_cast<Id>(*id);
      if (c.target_label)
        return result(detail::match_name_labels(op, icon_labels.at(slot),
                                                *c.target_label));
      if (!icons || icons->objects[slot].strings.empty())
        return result(Status::name_context);
      icon.reference = {0, slot};
      return value(c, icon, *icons, std::span(icons.get(), 1));
    }
    if (item == 6 || item == 7) {
      if (!overrides)
        return result(Status::property_context);
      require(overrides->model == &model && overrides->path == path,
              "query override state does not match model/path");
      if (overrides->status == NodeOverrideStatus::no_state)
        return truth(false);
      Value boolean;
      boolean.tag = 3;
      if (*c.source.operation() <= SearchOperator::same_type)
        return value(c, boolean, g, model.graphs);
      if (overrides->status != NodeOverrideStatus::resolved)
        return result(Status::property_context);
      boolean.integer = (overrides->flags & (item == 6 ? 1 : 2)) != 0;
      return value(c, boolean, g, model.graphs);
    }
    if (item == 12 || item == 14) {
      if (o.type != 32)
        return truth(false);
      if (!options.file_partition)
        return result(Status::property_context);
      const auto file = options.file_partition(model, path);
      if (!file)
        return result(Status::property_context);
      if (!file->is_file_partition)
        return truth(false);
      if (item == 12) {
        if (!file->filename_known)
          return result(Status::property_context);
        if (!file->filename)
          return truth(false);
        // Native checks the buffer pointer, not string length. Allocated
        // empty text (including a leading NUL) remains a present property.
        return generated_string(c, file->filename);
      }
      // Once the exact file-partition gate passes, units always create tag4.
      // Existence and type do not depend on the localized resource value.
      if (*c.source.operation() <= SearchOperator::same_type)
        return generated_string(c, {});
      if (!file->linear_units)
        return result(Status::property_context);
      for (const auto &[unit, text] : options.linear_unit_display_names)
        if (unit == *file->linear_units)
          return generated_string(
              c, text ? std::optional<std::string_view>(*text) : std::nullopt);
      if (options.resources)
        if (auto text = options.resources->linear_unit(*file->linear_units))
          return generated_string(c, text);
      return result(Status::name_context);
    }
    if (item == 8 || item == 13) {
      if (o.type != 32)
        return truth(false);
      if (item == 13) {
        if (!options.include_internal_item)
          return result(Status::property_context);
        if (!*options.include_internal_item)
          return truth(false);
      }
      const unsigned slot = item == 8 ? 2 : 0;
      require(o.strings.size() > slot, "query incomplete partition strings");
      const auto id = o.strings[slot];
      if (id == none)
        return truth(false);
      const auto text = resolve_string(g, id);
      if (text.empty() || text[0] == '\0')
        return truth(false);
      return existing_string(c, id, g, model.graphs);
    }
    if (item == 9 || item == 10 || item == 11) {
      if (item == 10 && o.type == 32)
        return truth(false);
      uint64_t steps = 0;
      for (Id parent = item == 10 ? model.paths[path].parent : path;
           parent != none; parent = model.paths[parent].parent) {
        require(steps < options.max_parent_steps,
                "query parent traversal limit");
        require(++steps <= model.paths.size(), "query cyclic parent path");
        if (parent == 0 && model.missing_partition())
          return result(Status::property_context);
        const auto owner = path_reference(model, parent);
        const auto &partition = resolve_object(model, owner);
        if (item == 9) {
          for (const auto candidate : partition.attributes) {
            if (candidate.object == none) {
              if (unavailable(model, candidate))
                return result(Status::property_context);
              continue;
            }
            const auto &attribute = resolve_object(model, candidate);
            const auto material = material_attribute(attribute.type);
            if (!material)
              return result(Status::property_context);
            if (!*material)
              continue;
            // First material wins even if unnamed. Native replaces both a
            // null and an empty name with a present allocated-empty string.
            if (attribute.name == none)
              return generated_string(c, std::string_view{});
            return existing_string(c, attribute.name,
                                   model.graphs[candidate.graph], model.graphs);
          }
          continue;
        }
        if (item == 11) {
          const bool old_layer = detail::group_class(partition.flags, 248) ==
                                 detail::GroupClass::layer;
          const bool modern_layer = detail::group_class(partition.flags, 249) ==
                                    detail::GroupClass::layer;
          if (!options.source_version && old_layer != modern_layer)
            return result(Status::property_context);
          const bool layer =
              options.source_version && *options.source_version < 249
                  ? old_layer
                  : modern_layer;
          if (!layer)
            continue;
          // Layer Item exists even if its first matching node's name is null.
          return existing_string(c, partition.name, model.graphs[owner.graph],
                                 model.graphs);
        }
        if (partition.type != 32)
          continue;
        require(partition.strings.size() > 2,
                "query incomplete source partition");
        const auto id = partition.strings[2];
        if (id == none)
          return truth(false);
        const auto base = node_source_basename(
            resolve_string(model.graphs[owner.graph], id), options);
        if (base.status != Status::match)
          return result(base.status);
        if (base.text.empty())
          return truth(false);
        return generated_string(c, base.text);
      }
      return truth(false);
    }
    // The remaining Item values have separate ownership, path, formatting,
    // or localization rules; they must not be fabricated from scalar flags.
    return result(Status::property_context);
  }
  NodeMatchResult finish_property(const Condition &c, NodeMatchResult r) const {
    if (c.source.condition == uint32_t(SearchOperator::no_property))
      r.status = negate(r.status);
    return r;
  }
  NodeMatchResult schema(const Condition &c, const Model &model,
                         Reference attribute) const {
    const auto &g = model.graphs[attribute.graph];
    const auto *instance = schema_attribute(g, attribute.object);
    if (!instance)
      return result(Status::property_context);
    auto best = truth(false);
    if (instance->schema == none)
      return finish_property(c, best);
    if (!options.schemas || !options.source_version)
      return result(Status::property_context);
    visit_schema_properties(
        *instance, *options.schemas, *options.source_version,
        [&](const SchemaPropertyView &p) {
          // The field ID and vector path are not property name components.
          Name n{{p.display_id, p.display_id, {}}};
          if (!detail::valid_schema_key(p.display_id.value_or("")))
            n.available = false;
          else
            n.display_known = detail::ascii_schema_key(*p.display_id);
          auto hit = compare(*c.property, normalize(n), c.source.options,
                             NameUse::property);
          if (hit == Status::no_match)
            return true;
          auto r = result(hit);
          if (hit == Status::match) {
            if (p.tag == 4)
              r = generated_string(c, p.text);
            else {
              auto v = detail::schema_numeric_value(p);
              r = value(c, v, g, model.graphs);
            }
          }
          if (r.status == Status::match ||
              (!known(r.status) && known(best.status))) {
            r.source = PropertyReference{attribute, none, ScalarField::none,
                                         p.ordinal};
            r.schema_ordinal = p.ordinal;
            best = r;
          }
          return r.status != Status::match;
        });
    return finish_property(c, best);
  }
  NodeMatchResult
  one(const Condition &c, const Model &model, Id path,
      const std::optional<NodeGuidResult> &guid,
      const std::optional<NodeOverrideResult> &overrides) const {
    const auto op = c.source.operation();
    if (!op || c.source.unknown_options())
      return result(Status::unsupported_condition);
    if (*op == SearchOperator::never)
      return truth(false);
    const auto flags = c.source.options;
    const auto is_item = c.dispatch;
    if (!known(is_item))
      return result(is_item);
    const auto ref = path_reference(model, path);
    const auto &node = resolve_object(model, ref);
    if (!path && model.missing_partition())
      return result(Status::property_context);
    if (c.item)
      return finish_property(
          c, item(c, c.item, model, ref, path, guid, overrides));
    if (is_item == Status::match) {
      if (*op == SearchOperator::has_category)
        return truth(true);
      if (*op == SearchOperator::no_category)
        return truth(false);
      if (!c.property)
        return truth(false);
      // The application may supply extra Item properties, beyond its fixed
      // fourteen. Their absence cannot be inferred from the serialized node.
      return result(Status::property_context);
    }
    if (!options.serialized_properties && !options.stored_fields_only)
      return result(Status::property_context);
    std::optional<Reference> attribute;
    for (auto candidate : node.attributes) {
      if (candidate.object == none) {
        if (unavailable(model, candidate))
          return result(Status::property_context);
        continue;
      }
      const auto &a = resolve_object(model, candidate);
      if (options.stored_fields_only && a.type != 84 && a.type != 86 &&
          a.type != 184)
        continue;
      Name candidate_name;
      if (a.class_name != none) {
        candidate_name =
            normalize(name(model.graphs[candidate.graph], a.class_name));
      } else {
        if (a.type >= defaults.size() || !defaults[a.type].available)
          return result(Status::name_context);
        candidate_name = defaults[a.type];
      }
      const auto hit =
          compare(*c.category, candidate_name, flags, NameUse::category);
      if (!known(hit))
        return result(hit);
      if (hit == Status::match) {
        attribute = candidate;
        break;
      }
    }
    if (*op == SearchOperator::has_category)
      return truth(attribute.has_value());
    if (*op == SearchOperator::no_category)
      return truth(!attribute);
    if (!c.property || !attribute)
      return truth(false);
    const auto &g = model.graphs[attribute->graph];
    const auto &a = resolve_object(model, *attribute);
    if (a.type == 184)
      return schema(c, model, *attribute);
    const bool numeric = a.type == 64 || a.type == 66 || a.type == 67;
    const bool text = a.type == 74 || a.type == 76;
    if (!numeric && !text && a.type != 98 && a.type != 84 && a.type != 86)
      return result(Status::property_context);
    if (a.type == 76 && a.class_name != none &&
        options.source_version.value_or(0) < 5 &&
        metadata_name(g, a.class_name).internal.value_or("").starts_with(
            "LcOaBinaryAttributeProxy__"))
      return result(Status::property_context);
    const auto synthetic = standard(*c.property, 1, flags, NameUse::property);
    if (!known(synthetic) && a.name != none)
      return result(synthetic);
    if (synthetic == Status::match && a.name != none) {
      auto r = existing_string(c, a.name, g, model.graphs);
      r.source = PropertyReference{*attribute, none};
      return finish_property(c, r);
    }
    if (a.type == 98) {
      const auto hit = standard(*c.property, mapping_name, flags,
                                NameUse::property);
      if (hit != Status::match)
        return finish_property(c, result(hit));
      Value v;
      v.tag = 8;
      NodeMatchResult r;
      if (c.source.value.tag == 8 && (*op == SearchOperator::equals ||
                                      *op == SearchOperator::not_equals)) {
        const auto attr = presenter_attribute(g, attribute->object);
        const auto slot = static_cast<Id>(*attr->mapping);
        if (c.target_label)
          r = result(detail::match_name_labels(*op, mapping_labels.at(slot),
                                               *c.target_label));
        else if (!mappings || mappings->objects[slot].strings.empty())
          return result(Status::name_context);
        else {
          v.reference = {0, slot};
          r = value(c, v, *mappings, std::span(mappings.get(), 1));
        }
      } else
        r = value(c, v, g, model.graphs);
      r.source = PropertyReference{*attribute, none, ScalarField::presenter_mapping};
      return finish_property(c, r);
    }
    if (numeric || text) {
      const auto hit = standard(*c.property, numeric ? nat64_name : text_name,
                                flags, NameUse::property);
      if (hit != Status::match)
        return finish_property(c, result(hit));
      auto r = truth(true);
      if (*op != SearchOperator::has_property &&
          *op != SearchOperator::no_property) {
        auto evaluate = [&](MetadataRegistry profile, uint32_t version) {
          auto field = scalar_attribute(g, attribute->object, version, profile);
          return field ? generated_string(c, field->text())
                       : result(Status::property_context);
        };
        // Until the source version is known, a DWG number may be rendered
        // differently on the two sides of the compatibility boundary.
        const auto profile = options.scalar_profile.value_or(
            MetadataRegistry::manage_2026);
        r = evaluate(profile, options.source_version.value_or(449));
        if (numeric && !options.source_version &&
            (profile == MetadataRegistry::manage_2026 ||
             profile == MetadataRegistry::freedom_2027) &&
            r.status != evaluate(profile, 448).status)
          r = result(Status::property_context);
        if (numeric && !options.scalar_profile &&
            r.status != evaluate(MetadataRegistry::exporter_2017,
                                 options.source_version.value_or(449)).status)
          r = result(Status::property_context);
      }
      r.source = PropertyReference{*attribute, none,
                                   numeric ? ScalarField::nat64_value
                                           : ScalarField::text};
      return finish_property(c, r);
    }
    auto unknown = truth(false);
    for (Id p = 0; p < a.properties.size(); ++p) {
      const auto &property = a.properties[p];
      if (property.name == none)
        continue;
      const auto hit = compare(*c.property, normalize(name(g, property.name)),
                               flags, NameUse::property);
      if (!known(hit)) {
        if (known(unknown.status))
          unknown = {hit, none, PropertyReference{*attribute, p}};
        continue;
      }
      if (hit == Status::no_match)
        continue;
      auto r = value(c, property.value, g, model.graphs);
      r.source = PropertyReference{*attribute, p};
      if (r.status == Status::match)
        return finish_property(c, r);
      if (!known(r.status) && known(unknown.status))
        unknown = r;
    }
    return finish_property(c, unknown);
  }
};
NodeQuery::NodeQuery(const ObjectGraph &graph,
                     std::span<const SearchCondition> source,
                     NodeSearchOptions options) {
  require(source.size() <= options.max_conditions && source.size() < none,
          "node query condition limit");
  if (options.scalar_profile)
    require(!metadata_registry(*options.scalar_profile).empty(),
            "invalid scalar query profile");
  auto out = std::make_shared<Impl>();
  out->graph = &graph;
  out->options = std::move(options);
  {
    std::unordered_set<uint32_t> units;
    for (const auto &[unit, text] : out->options.linear_unit_display_names)
      require(units.insert(unit).second, "duplicate query unit display name");
  }
  std::unordered_map<std::string_view, std::string_view> labels;
  for (const auto &[key, label] : out->options.standard_display_names) {
    auto [it, inserted] = labels.emplace(key, label);
    require(inserted || it->second == label, "conflicting query display names");
  }
  auto standard = [&](std::string_view key) {
    Name n;
    n.value.internal = key;
    n.display_known = false;
    if (auto label = labels.find(key); label != labels.end()) {
      n.value.display = label->second;
      n.display_known = true;
    }
    return out->normalize(n, n.display_known);
  };
  auto enum_labels = [&](Id size, auto key_at, Impl::EnumLabels &resolved) {
    if (out->options.values.profile == SearchValueProfile::modern_2026) {
      resolved.reserve(size);
      for (Id j = 0; j < size; ++j) {
        auto key = key_at(j);
        auto n = standard(key);
        if (!n.available || !n.display_known ||
            (!n.value.display && !labels.contains(key)))
          resolved.push_back({NodeMatch::name_context, {}});
        else
          resolved.push_back(detail::search_label(
              n.value.display, out->options.values.max_text_units));
      }
      return std::unique_ptr<ObjectGraph>{};
    }
    std::unique_ptr<ObjectGraph> graph;
    for (Id j = 0; j < size; ++j) {
      auto key = key_at(j);
      auto label = labels.find(key);
      std::optional<std::string_view> display;
      if (label != labels.end())
        display = label->second;
      else if (out->options.resources)
        display = out->options.resources->display(key);
      if (!display)
        continue;
      if (!graph) {
        graph = std::make_unique<ObjectGraph>();
        graph->objects.resize(size);
      }
      auto n = static_cast<Id>(graph->strings.size());
      graph->strings.emplace_back(*display);
      graph->strings.emplace_back(key);
      graph->objects[j].type = 52;
      graph->objects[j].strings = {n, n + 1};
    }
    return graph;
  };
  auto mapping_key = [](Id i) {
    return presenter_mapping_key(static_cast<PresenterMapping>(i));
  };
  out->standards[0] = standard("LcOaNode");
  for (unsigned i = 1; i < nat64_name; ++i)
    out->standards[i] = standard(item_names[i - 1]);
  if (out->options.serialized_properties && !out->options.stored_fields_only) {
    out->standards[nat64_name] = standard("LcOaNat64AttributeValue");
    out->standards[text_name] = standard("LcOaTextAttributeText");
    out->standards[mapping_name] = standard(presenter_mapping_property);
    if (out->options.values.profile != SearchValueProfile::modern_2026)
      out->mappings = enum_labels(6, mapping_key, out->mapping_labels);
    if (out->options.name_profile == NodeNameProfile::modern_2026) {
      out->defaults.resize(201);
      for (Id i = 0; i < out->defaults.size(); ++i) {
        auto key = default_attribute_category(i, MetadataRegistry::manage_2026);
        if (key.empty())
          out->defaults[i].available = false;
        else
          out->defaults[i] = standard(key);
      }
    }
  }
  out->conditions.reserve(source.size());
  for (const auto &c : source) {
    Impl::Condition v;
    v.source = c;
    v.values = out->options.values;
    if (v.values.profile == SearchValueProfile::modern_2026 &&
        c.value.tag == 8 && (c.operation() == SearchOperator::equals ||
                             c.operation() == SearchOperator::not_equals))
      v.target_label = detail::search_name_label(
          {c.value, graph, std::span(&graph, 1)}, v.values.max_text_units,
          &out->options);
    if (c.category != none)
      v.category = out->normalize(name(graph, c.category));
    if (c.property != none)
      v.property = out->normalize(name(graph, c.property));
    v.values.text = {c.has_option(SearchOption::ignore_value_case),
                     c.has_option(SearchOption::ignore_value_accents),
                     c.has_option(SearchOption::ignore_value_character_widths)};
    // These comparisons depend on condition names and the fixed resource
    // profile only. Compile them once rather than per path occurrence.
    if (v.category)
      v.dispatch = out->standard(*v.category, 0, c.options,
                                 Impl::NameUse::item_category);
    if (v.dispatch == Status::match && v.property) {
      for (unsigned i = 1; i < nat64_name; ++i) {
        auto hit =
            out->standard(*v.property, i, c.options, Impl::NameUse::property);
        if (!known(hit)) {
          v.dispatch = hit;
          break;
        }
        if (hit == Status::match) {
          v.item = i;
          if (i == 5 && !out->icons && out->icon_labels.empty() &&
              (v.target_label ||
               v.values.profile != SearchValueProfile::modern_2026))
            out->icons = enum_labels(
                9, [](Id j) { return node_icon_key(static_cast<NodeIcon>(j)); },
                out->icon_labels);
          out->needs_guid |= i == 4;
          out->needs_state |= i == 6 || i == 7;
          break;
        }
      }
    }
    if (v.target_label && v.dispatch == Status::no_match && v.property &&
        out->options.serialized_properties && !out->options.stored_fields_only &&
        out->mapping_labels.empty() &&
        out->standard(*v.property, mapping_name, c.options,
                      Impl::NameUse::property) == Status::match)
      out->mappings = enum_labels(6, mapping_key, out->mapping_labels);
    out->conditions.push_back(std::move(v));
  }
  impl_ = std::move(out);
}
bool NodeQuery::uses_guid() const noexcept {
  return impl_ && impl_->needs_guid;
}
bool NodeQuery::uses_overrides() const noexcept {
  return impl_ && impl_->needs_state;
}
NodeMatchResult
NodeQuery::match(const Model &model, Id path,
                 std::optional<NodeGuidResult> guid,
                 std::optional<NodeOverrideResult> overrides) const {
  require(bool(impl_), "moved-from node query");
  (void)path_object(model, path);
  auto group = truth(true), any_unknown = truth(false);
  for (Id i = 0; i < impl_->conditions.size(); ++i) {
    const auto &c = impl_->conditions[i];
    if (i && c.source.has_option(SearchOption::start_group)) {
      if (group.status == Status::match)
        return group;
      if (!known(group.status) && known(any_unknown.status))
        any_unknown = group;
      group = truth(true);
    }
    if (group.status == Status::no_match)
      continue;
    auto r = impl_->one(c, model, path, guid, overrides);
    r.condition = i;
    if (c.source.has_option(SearchOption::negate))
      r.status = negate(r.status);
    if (r.status == Status::no_match || group.status == Status::match)
      group = r;
  }
  if (group.status == Status::match || !known(group.status))
    return group;
  return known(any_unknown.status) ? group : any_unknown;
}
} // namespace nwd
