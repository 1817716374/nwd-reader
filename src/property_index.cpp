#include "internal.hpp"
#include <nwd/attributes.hpp>
#include <nwd/presenter.hpp>
#include "schema_property.hpp"
#include <cmath>
#include <map>
namespace nwd {
namespace {
using Name = std::pair<std::string, std::string>;
using Key = std::pair<Id, Id>;
Name property_name(const ObjectGraph &g, Id id) {
  const auto value = metadata_name(g, id);
  // Preserve null vs allocated empty for fields with no native fallback.
  std::string internal(
      1, static_cast<char>((value.display ? 0 : 1) | (value.internal ? 0 : 2)));
  if (value.internal)
    internal.append(*value.internal);
  return {std::string(value.display.value_or("")), std::move(internal)};
}
Name generated_name(std::string display, std::string_view internal) {
  return {std::move(display), std::string(1, '\0').append(internal)};
}
std::string string_label(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') {
      if (i + 1 < s.size() && s[i + 1] == '\n')
        ++i;
      out.push_back(' ');
    } else
      out.push_back(s[i] == '\n' ? ' ' : s[i]);
  }
  return out;
}
std::optional<std::string> legacy_label(const ObjectGraph &g, const Value &v) {
  if (v.tag != 4)
    return {};
  return string_label(resolve_string(g, v.string));
}
// A display collision must not merge distinct typed source values.
std::string string_key(uint32_t tag, bool is_null, std::string_view text) {
  std::string key;
  key.append(reinterpret_cast<const char *>(&tag), sizeof(tag));
  key.append(reinterpret_cast<const char *>(&is_null), sizeof(is_null));
  key.append(text);
  return key;
}
// Length-prefix the display component. The second component already
// encodes missing strings. A null reference has no components at all.
std::string name_key(const Name &name) {
  const auto size = name.first.size();
  auto key = string_key(8, false, {});
  key.append(reinterpret_cast<const char *>(&size), sizeof(size));
  key.append(name.first);
  key.append(name.second);
  return key;
}
std::optional<std::string> value_key(const ObjectGraph &g, const Value &v) {
  if (v.tag == 4 || v.tag == 9)
    return string_key(v.tag, v.string == none, resolve_string(g, v.string));
  std::string key;
  auto put = [&](const auto &x) {
    key.append(reinterpret_cast<const char *>(&x), sizeof(x));
  };
  put(v.tag);
  switch (v.tag) {
  case 0:
    break;
  case 2:
  case 3:
  case 5:
  case 14:
  case 15:
  case 16:
    put(v.integer);
    break;
  case 8:
    put(v.reference.graph);
    put(v.reference.object);
    break;
  default:
    detail::require(v.tag == 1 || v.tag == 6 || v.tag == 7 || v.tag == 10 ||
                        v.tag == 11 || v.tag == 12 || v.tag == 13,
                    "property index unknown value type");
    for (unsigned i = 0, n = v.tag == 12   ? 3
                             : v.tag == 13 ? 2
                                           : 1;
         i < n; ++i) {
      double x = v.number[i] == 0 ? 0 : v.number[i];
      if (!std::isfinite(x))
        return {};
      put(x);
    }
  }
  return key;
}
} // namespace
struct PropertyLocatorIndex::Impl {
  struct Values {
    bool ambiguous = false;
    std::string key;
    std::vector<PropertyReference> records;
  };
  struct PropertyGroup {
    std::vector<PropertyReference> records;
    std::map<std::string, Values, std::less<>> values;
    bool incomplete_labels = false;
    bool unsupported_values = false;
  };
  struct Category {
    std::vector<PropertyReference> records;
    std::map<Name, PropertyGroup> properties;
    bool incomplete_names = false;
  };
  std::map<Key, std::vector<Id>> owners;
  std::map<Name, Category> categories;
};
PropertyLocatorIndex::PropertyLocatorIndex(const Model &m,
                                           PropertyIndexOptions options) {
  auto out = std::make_shared<Impl>();
  const auto &schema = options.schema;
  std::string_view default_category;
  if (schema) {
    detail::require(schema->source_version && schema->schemas,
                    "schema index requires a stream version and table");
    if (schema->default_category_display) {
      default_category = default_attribute_category(184, schema->profile);
      detail::require(!default_category.empty(),
                      "unknown schema default category");
    }
  }
  const auto &mapping = options.presenter_mapping;
  std::string_view mapping_category;
  if (mapping && mapping->default_category_display) {
    mapping_category = default_attribute_category(98, mapping->profile);
    detail::require(!mapping_category.empty(),
                    "unknown Presenter mapping default category");
  }
  const auto &scalars = options.scalars;
  if (scalars)
    detail::require(scalars->source_version &&
                        !metadata_registry(scalars->profile).empty(),
                    "scalar index requires a stream version and profile");
  uint64_t remaining = options.max_entries;
  uint64_t remaining_bytes = options.max_label_bytes;
  auto charge_bytes = [&](size_t size) {
    detail::require(size <= remaining_bytes, "property index label byte limit");
    remaining_bytes -= size;
  };
  auto charge_name = [&](const Name &name) {
    charge_bytes(name.first.size());
    charge_bytes(name.second.size());
  };
  auto charge = [&] {
    detail::require(remaining > 0, "property index resource limit");
    --remaining;
  };
  detail::require(m.paths.size() < none, "property index path limit");
  for (Id path = 0; path < m.paths.size(); ++path) {
    if (path == 0 && m.missing_partition() && m.hierarchy_root_alias == none)
      continue;
    const auto &node = path_object(m, path);
    for (Reference ref : node.attributes) {
      if (ref.object == none)
        continue;
      const auto &attribute = resolve_object(m, ref);
      auto flags = attribute.flags;
      if (attribute.type == 98) {
        if (!mapping)
          continue;
        // The mapping enum occupies Object::flags for this type.
        flags = presenter_attribute(m.graphs[ref.graph], ref.object)->flags;
      } else if (attribute.type == 184) {
        if (!schema)
          continue;
      } else if (attribute.type != 84 && attribute.type != 86) {
        if (!scalars)
          continue;
        if (attribute.type == 64 || attribute.type == 66 || attribute.type == 67) {
          if (!scalars->nat64_display)
            continue;
        } else if ((attribute.type != 74 && attribute.type != 76) ||
                   !scalars->text_display)
          continue;
        if (attribute.type == 76 && *scalars->source_version < 5 &&
            !scalar_attribute(m.graphs[ref.graph], ref.object,
                              *scalars->source_version, scalars->profile))
          continue;
      }
      if (!options.include_internal && (flags & 0x20000))
        continue;
      if (attribute.class_name == none &&
          (attribute.type != 184 || default_category.empty()) &&
          (attribute.type != 98 || mapping_category.empty()))
        continue;
      auto &owners = out->owners[{ref.graph, ref.object}];
      if (owners.empty() || owners.back() != path) {
        charge();
        owners.push_back(path);
      }
    }
  }
  for (const auto &[id, paths] : out->owners) {
    Reference ref{id.first, id.second};
    const auto &g = m.graphs[ref.graph];
    const auto &a = g.objects[ref.object];
    auto category_name = [&] {
      if (a.class_name != none)
        return property_name(g, a.class_name);
      if (a.type == 98)
        return generated_name(*mapping->default_category_display,
                              mapping_category);
      return generated_name(*schema->default_category_display, default_category);
    }();
    if (out->categories.find(category_name) == out->categories.end())
      charge_name(category_name);
    auto &category = out->categories[std::move(category_name)];
    charge();
    category.records.push_back({ref, none});
    auto group = [&](PropertyReference source,
                     Name name) -> Impl::PropertyGroup & {
      if (category.properties.find(name) == category.properties.end())
        charge_name(name);
      auto &property = category.properties[std::move(name)];
      charge();
      property.records.push_back(source);
      return property;
    };
    auto add = [&](Impl::PropertyGroup &property, std::optional<std::string> label,
                   std::optional<std::string> key) {
      const auto source = property.records.back();
      if (!label) {
        property.incomplete_labels = true;
        return;
      }
      if (!key) {
        property.unsupported_values = true;
        return;
      }
      if (property.values.find(*label) == property.values.end()) {
        charge_bytes(label->size());
        charge_bytes(key->size());
      }
      auto [value, fresh] = property.values.try_emplace(std::move(*label));
      if (fresh)
        value->second.key = std::move(*key);
      else if (value->second.key != *key)
        value->second.ambiguous = true;
      charge();
      value->second.records.push_back(source);
    };
    if (a.type == 98) {
      auto &property = group(
          {ref, none, ScalarField::presenter_mapping},
          generated_name(mapping->property_display, presenter_mapping_property));
      const auto mode = *presenter_attribute(g, ref.object)->mapping;
      const auto &label = mapping->value_display[static_cast<size_t>(mode)];
      std::optional<std::string> typed;
      if (label)
        typed = name_key(generated_name(*label, presenter_mapping_key(mode)));
      add(property, label, std::move(typed));
      continue;
    }
    if (a.type == 184) {
      const auto *instance = schema_attribute(g, ref.object);
      detail::require(instance != nullptr, "missing schema attribute");
      visit_schema_properties(
          *instance, *schema->schemas, *schema->source_version,
          [&](const SchemaPropertyView &p) {
            // A leaf is addressed by its displayed field ID. A vector index
            // distinguishes occurrences but is never part of that name.
            const auto key = p.display_id.value_or("");
            std::optional<std::string> display;
            if (detail::valid_schema_key(key)) {
              if (schema->display_name)
                display = schema->display_name(key);
              else if (detail::ascii_schema_key(key))
                display = key;
            }
            if (!display) {
              charge();
              category.incomplete_names = true;
              return true;
            }
            PropertyReference source{ref, none, ScalarField::none, p.ordinal};
            auto &property =
                group(source, generated_name(std::move(*display), key));
            std::optional<std::string> label, typed;
            if (schema->format_value)
              label = schema->format_value(m, source, p);
            else if (p.tag == 4)
              label = string_label(p.text.value_or(""));
            if (label) {
              if (p.tag == 4)
                typed = string_key(4, !p.text, p.text.value_or(""));
              else
                typed = value_key(g, detail::schema_numeric_value(p));
            }
            add(property, std::move(label), std::move(typed));
            return true;
          });
      continue;
    }
    if (a.type != 84 && a.type != 86) {
      const auto field = scalar_attribute(g, ref.object, *scalars->source_version,
                                          scalars->profile);
      detail::require(field.has_value(), "missing scalar attribute");
      const bool numeric = field->field == ScalarField::nat64_value;
      const auto &display =
          numeric ? *scalars->nat64_display : *scalars->text_display;
      const auto text = field->text();
      // A generated string uses the same tag and null marker as a stored
      // string. Keep the unflattened text for detecting label collisions.
      auto key = string_key(4, !text, text.value_or(""));
      auto &property = group(
          {ref, none, field->field},
          generated_name(display, field->property_key()));
      add(property, string_label(text.value_or("")), std::move(key));
      continue;
    }
    detail::require(a.properties.size() < none,
                    "property index property limit");
    for (Id i = 0; i < a.properties.size(); ++i) {
      const auto &p = a.properties[i];
      if (p.name == none)
        continue;
      PropertyReference source{ref, i};
      auto &property = group(source, property_name(g, p.name));
      auto label = options.format_value ? options.format_value(m, source)
                                        : legacy_label(g, p.value);
      if (p.value.tag == 8 && options.name_values) {
        const auto target = p.value.reference;
        std::optional<std::string> typed;
        if (target.object == none) {
          if (!options.format_value)
            label.emplace();
          typed = string_key(8, true, {});
        } else {
          resolve_object(m, target);
          auto name = property_name(m.graphs[target.graph], target.object);
          if (!options.format_value)
            label = name.first;
          if (label)
            typed = name_key(name);
        }
        add(property, std::move(label), std::move(typed));
        continue;
      }
      auto key = label ? value_key(g, p.value) : std::nullopt;
      add(property, std::move(label), std::move(key));
    }
  }
  impl_ = std::move(out);
}
PropertyLocatorResult
PropertyLocatorIndex::resolve(const SelectionLocatorPath &path) const {
  using Status = PropertyLocatorStatus;
  if (path.root != "lcop_property_tree")
    return {Status::unsupported_root, {}};
  if (path.parts.empty())
    return {Status::tree_root, {}};
  if (path.parts.size() > 3)
    return {Status::unsupported_path, {}};
  auto category = impl_->categories.lower_bound({path.parts[0], {}});
  if (category == impl_->categories.end() ||
      category->first.first != path.parts[0])
    return {};
  auto next = std::next(category);
  if (next != impl_->categories.end() && next->first.first == path.parts[0])
    return {Status::ambiguous, {}};
  if (path.parts.size() == 1)
    return {Status::resolved, category->second.records};
  if (category->second.incomplete_names)
    return {Status::display_context_required, {}};
  const auto &properties = category->second.properties;
  auto property = properties.lower_bound({path.parts[1], {}});
  if (property == properties.end() || property->first.first != path.parts[1])
    return {};
  auto after = std::next(property);
  if (after != properties.end() && after->first.first == path.parts[1])
    return {Status::ambiguous, {}};
  if (path.parts.size() == 2)
    return {Status::resolved, property->second.records};
  if (property->second.unsupported_values)
    return {Status::unsupported_value, {}};
  if (property->second.incomplete_labels)
    return {Status::display_context_required, {}};
  auto value = property->second.values.find(path.parts[2]);
  if (value == property->second.values.end())
    return {};
  if (value->second.ambiguous)
    return {Status::ambiguous, {}};
  return {Status::resolved, value->second.records};
}
std::span<const Id> PropertyLocatorIndex::owners(Reference attribute) const {
  auto found = impl_->owners.find({attribute.graph, attribute.object});
  if (found == impl_->owners.end())
    return {};
  return found->second;
}
} // namespace nwd
