#include "internal.hpp"
#include <nwd/attributes.hpp>
#include <nwd/presenter.hpp>
#include "schema_property.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <set>
namespace nwd {
namespace {
using Name = std::pair<std::string, std::string>;
using Key = std::pair<Id, Id>;
Name encode_name(const MetadataName &value) {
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
bool integer_tag(uint32_t tag) { return tag == 2 || (tag >= 14 && tag <= 16); }
std::string decimal(const Value &v) {
  return v.tag == 14 || v.tag == 16 ? std::to_string(v.unsigned_integer())
                                     : std::to_string(v.integer);
}
// Parse only the final canonical suffix. Brackets inside the value remain
// literal. Native displays the counter as a signed decimal int.
std::optional<uint32_t> split_count(std::string_view &label) {
  if (!label.ends_with(']'))
    return {};
  const auto start = label.rfind(" [");
  if (start == label.npos)
    return {};
  const auto digits = label.substr(start + 2, label.size() - start - 3);
  if (digits.empty() || digits.front() == '0')
    return {};
  uint32_t count = 0;
  const auto end = digits.data() + digits.size();
  const auto parsed = std::from_chars(digits.data(), end, count);
  if (parsed.ec != std::errc{} || parsed.ptr != end ||
      count > uint32_t(std::numeric_limits<int32_t>::max()))
    return {};
  label = label.substr(0, start);
  return count;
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
std::optional<std::string> value_key(const ObjectGraph &g, const Value &v,
                                     bool counted) {
  // The modern value cache compares integer magnitudes across signedness
  // and width. Preserve the original tags in the source records.
  if (counted && v.tag == 3)
    return string_key(3, v.integer != 0, {});
  if (counted && integer_tag(v.tag))
    return string_key(2, false, decimal(v));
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
// Use an exact ordered map for representatives. The native comparison is
// directional and not transitive, so it cannot be the map comparator.
// Within a single floating tag two positive representatives at or above
// tolerance are separated by more than tolerance. Below it compare is exact.
struct DecimalRow {
  double number;
  PropertyReference source;
  Id first, count;
  uint32_t tag;
  Value value() const {
    Value v;
    v.tag = tag;
    v.number[0] = number;
    return v;
  }
};
template <class T>
auto representative(std::map<double, T> &groups, const DecimalRow &row,
                    const SearchNumericContext &context) {
  auto it = groups.lower_bound(row.number);
  const auto v = row.value();
  auto other = v;
  if (it != groups.begin()) {
    const auto prev = std::prev(it);
    other.number[0] = prev->first;
    if (context.compare(other, v) == 0)
      return std::pair{prev, false};
  }
  if (it != groups.end()) {
    other.number[0] = it->first;
    if (context.compare(v, other) == 0)
      return std::pair{it, false};
  }
  return std::pair{groups.try_emplace(it, row.number), true};
}
} // namespace
struct PropertyLocatorIndex::Impl {
  std::optional<PropertyDecimalOptions> decimals;
  std::optional<PropertyDecimalFormat> format;
  std::optional<SearchNumericContext> numeric;
  struct Values {
    bool ambiguous = false, local_reference = false;
    uint64_t occurrences = 0;
    std::string key;
    std::vector<PropertyReference> records;
  };
  struct Numbers {
    std::vector<DecimalRow> rows;
    struct Group {
      double representative;
      Values value;
    };
    using Label = std::pair<std::string, uint64_t>;
    std::multimap<Label, Group> labels;

    const Values *find(std::string_view text, uint64_t expected,
                       uint64_t weight = 1) const {
      std::string label(text);
      const auto first = labels.lower_bound({label, 0});
      if (first == labels.end() || first->first.first != text)
        return nullptr;
      auto next = std::next(first);
      if (next == labels.end() || next->first.first != text)
        return &first->second.value; // Keep the actual count for mismatch diagnostics.
      if (expected % weight == 0) {
        auto [a, b] = labels.equal_range({label, expected / weight});
        if (a != b && std::next(a) == b)
          return &a->second.value;
      }
      // Multiple matches, or several counts and no matching suffix.
      static const Values conflict{true, false, 0, {}, {}};
      return &conflict;
    }
  };
  struct PropertyGroup {
    std::unique_ptr<Numbers> numbers;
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
  bool counted = false, incomplete_categories = false;
  uint64_t entries = 0, bytes = 0;
  std::map<Key, std::vector<Id>> owners;
  std::map<Name, Category> categories;
};
PropertyLocatorIndex::PropertyLocatorIndex(const Model &m,
                                           PropertyIndexOptions options) {
  auto out = std::make_shared<Impl>();
  out->counted = options.counted_values;
  if (auto &o = options.decimals) {
    out->decimals = o;
    out->format.emplace(*o, options.resources ? &*options.resources : nullptr);
    if (out->counted)
      out->numeric.emplace(o->world_units, o->display_units,
                           static_cast<int32_t>(o->decimal_places));
  }
  auto resource = [&](std::string_view key) -> std::optional<std::string_view> {
    return options.resources ? options.resources->display(key) : std::nullopt;
  };
  auto unresolved = [&](std::string_view key) {
    return options.resources && options.resources->raw(key) && !resource(key);
  };
  auto localized = [&](const ObjectGraph &graph, Id id) {
    auto n = metadata_name(graph, id);
    if (n.internal)
      if (auto text = resource(*n.internal))
        n.display = *text;
    return n;
  };
  std::array<std::optional<std::string_view>, 2> booleans;
  if (options.boolean_values) {
    for (unsigned i = 0; i < 2; ++i) {
      auto key = i ? "LcOaDataBooleanTrue" : "LcOaDataBooleanFalse";
      if (!unresolved(key))
        booleans[i] = resource(key).value_or(i ? "Yes" : "No");
    }
  }
  auto fill = [&](std::optional<std::string> &label, std::string_view key) {
    if (!label)
      if (auto text = resource(key))
        label.emplace(*text);
  };
  if (options.resources) {
    if (auto &s = options.scalars) {
      fill(s->text_display, "LcOaTextAttributeText");
      fill(s->nat64_display, "LcOaNat64AttributeValue");
    }
    if (auto &s = options.schema)
      fill(s->default_category_display, default_attribute_category(184, s->profile));
    if (auto &p = options.presenter_mapping) {
      fill(p->default_category_display, default_attribute_category(98, p->profile));
      if (p->property_display.empty())
        if (auto text = resource(presenter_mapping_property))
          p->property_display = *text;
      for (size_t i = 0; i < p->value_display.size(); ++i)
        fill(p->value_display[i],
             presenter_mapping_key(static_cast<PresenterMapping>(i)));
    }
  }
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
  auto category_of = [&](const ObjectGraph &g, const Object &a) {
    if (a.class_name != none)
      return localized(g, a.class_name);
    MetadataName name;
    if (a.type == 98) {
      name.display = *mapping->default_category_display;
      name.internal = mapping_category;
    } else {
      name.display = *schema->default_category_display;
      name.internal = default_category;
    }
    return name;
  };
  detail::require(m.paths.size() < none, "property index path limit");
  for (Id path = 0; path < m.paths.size(); ++path) {
    if (path == 0 && m.missing_partition() && m.hierarchy_root_alias == none)
      continue;
    const auto &node = path_object(m, path);
    using Text = std::optional<std::string_view>;
    std::set<std::pair<Text, Text>> seen;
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
      // The value cache fetches one attribute for each category in node
      // order, then visits every matching property in its vector.
      if (out->counted && node.attributes.size() > 1) {
        // Borrow source strings for this path, including explicit nulls.
        auto name = category_of(m.graphs[ref.graph], attribute);
        if (!seen.emplace(name.display, name.internal).second)
          continue;
      }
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
    auto cls = category_of(g, a);
    if (a.class_name != none && cls.internal && unresolved(*cls.internal)) {
      out->incomplete_categories = true;
      continue;
    }
    auto category_name = encode_name(cls);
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
    auto queue_decimal = [&](Impl::PropertyGroup &property, const Value &v) {
      if (!out->numeric || !out->numeric->tolerance(v.tag))
        return false;
      if (!std::isfinite(v.number[0])) {
        property.unsupported_values = true;
        return true;
      }
      // A mixed-dimension field can break the search tree's monotonicity.
      // Do not infer a cross-unit representative from a tag alone.
      if (!property.numbers)
        property.numbers = std::make_unique<Impl::Numbers>();
      auto &rows = property.numbers->rows;
      if (!rows.empty() && rows.front().tag != v.tag)
        property.unsupported_values = true;
      charge();
      rows.push_back({v.number[0], property.records.back(), paths.front(),
                      static_cast<Id>(paths.size()), v.tag});
      return true;
    };
    auto add = [&](Impl::PropertyGroup &property, std::optional<std::string> label,
                   std::optional<std::string> key, bool local = false) {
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
      if (out->counted) {
        auto &count = value->second.occurrences;
        detail::require(paths.size() <=
                            std::numeric_limits<uint64_t>::max() - count,
                        "property occurrence overflow");
        count += paths.size();
      }
      value->second.local_reference |= local;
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
        typed = out->counted
                    ? string_key(8, false, *label)
                    : name_key(generated_name(*label, presenter_mapping_key(mode)));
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
              else if (auto text = resource(key))
                display.emplace(*text);
              else if (!unresolved(key) && detail::ascii_schema_key(key))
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
            else if (queue_decimal(property, detail::schema_numeric_value(p)))
              return true;
            else if (p.tag == 4)
              label = string_label(p.text.value_or(""));
            else if (p.tag == 3)
              label = booleans[p.value().integer != 0];
            else if (options.integer_values && integer_tag(p.tag))
              label = decimal(detail::schema_numeric_value(p));
            else if (out->format && p.tag != 12)
              label = out->format->label(detail::schema_numeric_value(p));
            if (label) {
              if (p.tag == 4)
                typed = string_key(4, !p.text, p.text.value_or(""));
              else
                typed = value_key(g, detail::schema_numeric_value(p),
                                  out->counted);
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
      auto field = localized(g, p.name);
      if (field.internal && unresolved(*field.internal)) {
        charge();
        category.incomplete_names = true;
        continue;
      }
      auto &property = group(source, encode_name(field));
      std::optional<std::string> label;
      if (options.format_value)
        label = options.format_value(m, source);
      else if (queue_decimal(property, p.value))
        continue;
      else if (p.value.tag == 3)
        label = booleans[p.value.integer != 0];
      else if (p.value.tag == 4)
        label = string_label(resolve_string(g, p.value.string));
      else if (options.integer_values && integer_tag(p.value.tag))
        label = decimal(p.value);
      else if (out->format)
        label = out->format->label(p.value);
      if (p.value.tag == 8 && options.name_values) {
        const auto target = p.value.reference;
        std::optional<std::string> typed;
        if (target.object == none) {
          if (!options.format_value)
            label.emplace();
          typed = string_key(8, true, {});
        } else {
          resolve_object(m, target);
          auto name = localized(m.graphs[target.graph], target.object);
          if (name.internal && unresolved(*name.internal))
            label.reset();
          else if (!options.format_value)
            label.emplace(name.display.value_or(""));
          if (label)
            typed = out->counted
                        ? string_key(8, !name.display, name.display.value_or(""))
                        : name_key(encode_name(name));
        }
        add(property, std::move(label), std::move(typed));
        continue;
      }
      auto key = label ? value_key(g, p.value, out->counted) : std::nullopt;
      add(property, std::move(label), std::move(key), p.value.tag == 8);
    }
  }
  if (out->numeric) {
    for (auto &[category_key, category] : out->categories)
      for (auto &[property_key, property] : category.properties) {
        if (!property.numbers || property.unsupported_values)
          continue;
        auto &numbers = *property.numbers;
        // Source graph IDs need not follow hierarchy traversal. Stable ties
        // preserve vector order, and repeated owners only affect counts.
        auto before = [](const DecimalRow &a, const DecimalRow &b) {
          return a.first < b.first;
        };
        if (!std::is_sorted(numbers.rows.begin(), numbers.rows.end(), before))
          std::stable_sort(numbers.rows.begin(), numbers.rows.end(), before);
        std::map<double, Impl::Values> groups;
        for (const auto &row : numbers.rows) {
          auto [pos, fresh] = representative(groups, row, *out->numeric);
          auto &value = pos->second;
          if (fresh) {
            auto label = out->format->label(row.value());
            if (!label) {
              property.incomplete_labels = true;
              break;
            }
            charge_bytes(label->size());
            value.key = std::move(*label);
          }
          value.occurrences += row.count;
          value.records.push_back(row.source);
        }
        for (auto &[number, value] : groups) {
          auto key = std::pair{std::move(value.key), value.occurrences};
          numbers.labels.emplace(
              std::move(key), Impl::Numbers::Group{number, std::move(value)});
        }
      }
  }
  out->entries = options.max_entries - remaining;
  out->bytes = options.max_label_bytes - remaining_bytes;
  impl_ = std::move(out);
}
uint64_t PropertyLocatorIndex::entry_count() const noexcept {
  return impl_->entries;
}
uint64_t PropertyLocatorIndex::label_bytes() const noexcept {
  return impl_->bytes;
}
struct PropertyLocatorIndex::Match {
  PropertyLocatorResult result;
  // Even when the leaf is absent, a matching prefix may collide with a
  // different category or property of the same display name in another model.
  const Name *category = nullptr, *property = nullptr;
  const Impl::Numbers *numbers = nullptr;
  const Impl::Values *value = nullptr;
  std::optional<uint32_t> expected;
};
PropertyLocatorIndex::Match
PropertyLocatorIndex::lookup(const SelectionLocatorPath &path,
                             PropertyLocatorKeys keys) const {
  using Status = PropertyLocatorStatus;
  Match match;
  auto finish = [&](Status status, std::span<const PropertyReference> rows = {}) {
    match.result.status = status;
    match.result.records = rows;
    return match;
  };
  if (path.root != "lcop_property_tree")
    return finish(Status::unsupported_root);
  if (path.parts.size() > 3 || (keys.category && path.parts.empty()) ||
      (keys.property && path.parts.size() < 2))
    return finish(Status::unsupported_path);
  if (path.parts.empty())
    return finish(Status::tree_root);

  auto find = [&](const auto &table, const std::string &display,
                  std::optional<std::string_view> internal) {
    if (internal) {
      auto key = generated_name(display, *internal);
      auto named = table.find(key);
      if (display.empty()) {
        // A null display and an allocated empty display are distinct names.
        key.second[0] = 1;
        auto unnamed = table.find(key);
        if (named == table.end())
          return unnamed;
        if (unnamed != table.end())
          match.result.status = Status::ambiguous;
      }
      return named;
    }
    auto it = table.lower_bound({display, {}});
    if (it == table.end() || it->first.first != display)
      return table.end();
    auto next = std::next(it);
    if (next != table.end() && next->first.first == display)
      match.result.status = Status::ambiguous;
    return it;
  };
  if (impl_->incomplete_categories)
    return finish(Status::display_context_required);
  auto category = find(impl_->categories, path.parts[0], keys.category);
  if (category == impl_->categories.end() ||
      match.result.status == Status::ambiguous)
    return match;
  match.category = &category->first;
  if (path.parts.size() == 1)
    return finish(Status::resolved, category->second.records);
  if (category->second.incomplete_names)
    return finish(Status::display_context_required);
  const auto &properties = category->second.properties;
  auto property = find(properties, path.parts[1], keys.property);
  if (property == properties.end() || match.result.status == Status::ambiguous)
    return match;
  match.property = &property->first;
  if (path.parts.size() == 2)
    return finish(Status::resolved, property->second.records);
  if (property->second.unsupported_values)
    return finish(Status::unsupported_value);
  if (property->second.incomplete_labels)
    return finish(Status::display_context_required);
  std::string_view label = path.parts[2];
  if (impl_->counted) {
    match.expected = split_count(label);
    if (!match.expected)
      return match;
  }
  match.numbers = property->second.numbers.get();
  auto value = property->second.values.find(label);
  if (value == property->second.values.end())
    return match;
  if (value->second.ambiguous)
    return finish(Status::ambiguous);
  match.value = &value->second;
  if (impl_->counted)
    match.result.occurrences = value->second.occurrences;
  return finish(Status::resolved, value->second.records);
}
PropertyLocatorResult
PropertyLocatorIndex::resolve(const SelectionLocatorPath &path) const {
  return resolve_named(path, {});
}
PropertyLocatorResult
PropertyLocatorIndex::resolve_named(const SelectionLocatorPath &path,
                                    PropertyLocatorKeys keys) const {
  auto hit = lookup(path, keys);
  if (hit.numbers) {
    auto label = std::string_view(path.parts[2]);
    split_count(label);
    if (auto value = hit.numbers->find(label, *hit.expected)) {
      if (value->ambiguous ||
          hit.result.status != PropertyLocatorStatus::missing)
        return {PropertyLocatorStatus::ambiguous, {}, {}};
      hit.result = {PropertyLocatorStatus::resolved, value->records,
                    value->occurrences};
    }
  }
  if (hit.result.occurrences && hit.result.occurrences != hit.expected) {
    hit.result.status = PropertyLocatorStatus::count_mismatch;
    hit.result.records = {};
  }
  return hit.result;
}
std::vector<PropertyNumericGroup> PropertyLocatorIndex::numeric_candidates(
    const SelectionLocatorPath &path, PropertyLocatorKeys keys,
    uint64_t max_groups) const {
  auto hit = lookup(path, keys);
  std::vector<PropertyNumericGroup> groups;
  if (!hit.numbers)
    return groups;
  auto text = std::string_view(path.parts[2]);
  split_count(text);
  const auto &numbers = *hit.numbers;
  const auto [first, last] =
      numbers.labels.equal_range({std::string(text), *hit.expected});
  for (auto it = first; it != last; ++it) {
    detail::require(groups.size() < max_groups, "numeric candidate limit");
    const auto &group = it->second;
    groups.push_back({numbers.rows.front().tag, group.representative,
                      group.value.occurrences, group.value.records});
  }
  return groups;
}
PropertyLocatorBatch PropertyLocatorIndex::resolve_across(
    std::span<const PropertyLocatorIndex> indexes,
    const SelectionLocatorPath &path, PropertyLocatorKeys keys) {
  return resolve_weighted(indexes, {}, path, keys);
}
PropertyLocatorBatch PropertyLocatorIndex::resolve_weighted(
    std::span<const PropertyLocatorIndex> indexes,
    std::span<const uint64_t> placements, const SelectionLocatorPath &path,
    PropertyLocatorKeys keys, uint64_t max_replay_records) {
  using Status = PropertyLocatorStatus;
  detail::require(placements.empty() || placements.size() == indexes.size(),
                  "property placement count size");
  PropertyLocatorBatch out;
  std::optional<uint32_t> expected;
  uint64_t total = 0;
  out.sources.reserve(indexes.size());
  const Name *category = nullptr, *property = nullptr;
  const Impl::Values *value = nullptr, *local = nullptr;
  bool collision = false, unsupported = false, incomplete = false;
  std::vector<std::pair<size_t, const Impl::Numbers *>> numeric;
  auto compare = [&](const Name *&first, const Name *current) {
    if (first && current && *first != *current)
      collision = true;
    if (!first)
      first = current;
  };
  for (const auto &index : indexes) {
    detail::require(index.impl_->counted == indexes.front().impl_->counted,
                    "inconsistent property count modes");
    const uint64_t weight =
        placements.empty() ? 1 : placements[out.sources.size()];
    detail::require(weight != 0, "empty property placement");
    auto hit = index.lookup(path, keys);
    if (hit.numbers)
      numeric.emplace_back(out.sources.size(), hit.numbers);
    if (hit.result.occurrences) {
      expected = hit.expected;
      const auto count = *hit.result.occurrences;
      detail::require(count <= (std::numeric_limits<uint64_t>::max() - total) /
                                   weight,
                      "property occurrence overflow");
      total += weight * count;
    }
    out.sources.push_back(hit.result);
    compare(category, hit.category);
    compare(property, hit.property);
    if (hit.value && hit.value->local_reference) {
      // A formatter can label raw graph-local references. Their numeric
      // positions do not identify the same value in independent indexes.
      if (local && local != hit.value)
        unsupported = true;
      local = hit.value;
    } else if (hit.value) {
      if (value && value != hit.value && value->key != hit.value->key)
        collision = true;
      value = hit.value;
    }
    switch (hit.result.status) {
    case Status::missing:
      break;
    case Status::ambiguous:
      collision = true;
      break;
    case Status::display_context_required:
      incomplete = true;
      break;
    case Status::unsupported_value:
      unsupported = true;
      break;
    default:
      out.status = hit.result.status;
      break;
    }
  }
  if (!numeric.empty() && !collision && !unsupported && !incomplete) {
    auto label = std::string_view(path.parts[2]);
    auto suffix = split_count(label);
    const auto first = numeric.front().first;
    const auto &base = *indexes[first].impl_;
    const auto tag = numeric.front().second->rows.front().tag;
    auto assign = [&](size_t slot, std::span<const PropertyReference> records,
                      uint64_t count) {
      auto &source = out.sources[slot];
      if (source.status != Status::missing || value || local) {
        collision = true;
        return;
      }
      source = {Status::resolved, records, count};
      out.status = Status::resolved;
      expected = suffix;
      const uint64_t weight = placements.empty() ? 1 : placements[slot];
      detail::require(count <= (std::numeric_limits<uint64_t>::max() - total) /
                                   weight,
                      "property occurrence overflow");
      total += weight * count;
    };
    if (numeric.size() == 1) {
      const auto weight = placements.empty() ? 1 : placements[first];
      if (auto found = numeric.front().second->find(label, *suffix, weight)) {
        if (found->ambiguous)
          collision = true;
        else
          assign(first, found->records, found->occurrences);
      }
    } else {
      // A local group can split when an earlier model supplies a different
      // representative. Replay the original rows, never the local totals.
      // Group zero represents a different label. Store candidate rows
      // sparsely so colliding labels never allocate a models x groups table.
      std::map<double, size_t> groups;
      std::vector<uint64_t> totals(1);
      struct Candidate {
        size_t slot, group;
        const DecimalRow *row;
      };
      std::vector<Candidate> candidates;
      for (const auto &[slot, numbers] : numeric) {
        const auto &impl = *indexes[slot].impl_;
        if (impl.decimals != base.decimals || numbers->rows.front().tag != tag) {
          unsupported = true;
          break;
        }
        detail::require(numbers->rows.size() <=
                            max_replay_records - out.replayed_records,
                        "property decimal replay limit");
        out.replayed_records += numbers->rows.size();
        const auto weight = placements.empty() ? 1 : placements[slot];
        if (slot != first) {
          auto probe = numbers->rows.front().value();
          if (impl.format->label(probe) != base.format->label(probe)) {
            incomplete = true;
            break;
          }
        }
        for (const auto &row : numbers->rows) {
          auto [pos, fresh] = representative(groups, row, *base.numeric);
          if (fresh) {
            auto text = impl.format->label(row.value());
            if (!text) {
              incomplete = true;
              break;
            }
            if (*text == label) {
              pos->second = totals.size();
              totals.push_back(0);
            }
          }
          if (auto id = pos->second) {
            auto &sum = totals[id];
            detail::require(row.count <= (UINT64_MAX - sum) / weight,
                            "property occurrence overflow");
            sum += row.count * weight;
            candidates.push_back({slot, id, &row});
          }
        }
        if (incomplete)
          break;
      }
      size_t target = 0;
      for (size_t id = 1; id < totals.size(); ++id) {
        if (totals.size() == 2 || totals[id] == *suffix) {
          if (target)
            collision = true;
          target = id;
        }
      }
      if (!target && totals.size() > 2)
        collision = true;
      if (target && !collision && !incomplete && !unsupported) {
        auto rows =
            std::make_shared<std::vector<std::vector<PropertyReference>>>(
                indexes.size());
        std::vector<uint64_t> counts(indexes.size());
        for (auto &[slot, id, row] : candidates) {
          if (id == target) {
            (*rows)[slot].push_back(row->source);
            counts[slot] += row->count;
          }
        }
        for (size_t slot = 0; slot < counts.size(); ++slot)
          if (counts[slot])
            assign(slot, (*rows)[slot], counts[slot]);
        out.regrouped = std::move(rows);
      }
    }
  }
  if (collision)
    out.status = Status::ambiguous;
  else if (unsupported || (local && value))
    out.status = Status::unsupported_value;
  else if (incomplete)
    out.status = Status::display_context_required;
  else if (expected) {
    out.occurrences = total;
    if (total != *expected)
      out.status = Status::count_mismatch;
  }
  return out;
}
std::span<const Id> PropertyLocatorIndex::owners(Reference attribute) const {
  auto found = impl_->owners.find({attribute.graph, attribute.object});
  if (found == impl_->owners.end())
    return {};
  return found->second;
}
} // namespace nwd
