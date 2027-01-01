// The appearance ID, the material's inline asset and the merged asset
// live in different namespaces. Keep all keys scoped to their own tables.
namespace {
// Compare values only when their representation and units are known.
// A property name can survive conversion even if the value changes.
std::optional<double> native_length(const RfaAssetProperty &p) {
  auto number = std::get_if<double>(&p.value);
  if (!number || !std::isfinite(*number))
    return {};
  if (p.unit == u"autodesk.unit.unit:millimeters-1.0.1")
    return *number * .001;
  if (p.unit == u"autodesk.unit.unit:inches-1.0.1")
    return *number * .0254;
  return {};
}
std::optional<bool> compare_field(const RfaAssetProperty &p,
                                  const AssetValues &v, Id node, Id parameter,
                                  Budget &budget) {
  const auto &target =
      v.graph.description.nodes.at(node).parameters.at(parameter);
  auto values = v.elements(node, parameter);
  if (values.empty())
    return {};
  auto close = [](double a, double b) {
    return std::isfinite(a) && std::isfinite(b) &&
           std::abs(a - b) <= 1e-9 * std::max({1., std::abs(a), std::abs(b)});
  };
  if (auto str = std::get_if<std::u16string>(&p.value)) {
    if (target.category != "strings" && target.category != "uris" &&
        target.category != "uuids")
      return {};
    bool labels = (p.name == u"category" || p.name == u"keyword") &&
                  str->starts_with(u":");
    if (!labels && values.size() != 1)
      return {};
    std::u16string text;
    for (auto &item : values) {
      auto raw = std::get_if<std::string>(&item);
      if (!raw)
        return {};
      budget.bytes((raw->size() + 1) * sizeof(char16_t) * 2);
      auto decoded = detail::search_utf16(*raw, raw->size());
      if (!decoded)
        return {};
      if (labels)
        text.push_back(u':');
      text += *decoded;
    }
    return text == *str;
  }
  if (values.size() != 1)
    return {};
  const auto &value = values.front();
  if (!p.unit.empty() || (target.units && !target.units->empty())) {
    auto a = native_length(p), b = v.meters(node, parameter);
    if (a && b)
      return close(*a, *b);
    return {};
  }
  if (auto b = std::get_if<bool>(&p.value)) {
    if (auto x = std::get_if<bool>(&value))
      return *x == *b;
  } else if (auto color = std::get_if<std::vector<double>>(&p.value)) {
    if (auto c = std::get_if<AssetRgba>(&value); c && color->size() == 4)
      return close(c->r, (*color)[0]) && close(c->g, (*color)[1]) &&
             close(c->b, (*color)[2]) && close(c->a, (*color)[3]);
  } else if (auto integer = std::get_if<int32_t>(&p.value)) {
    if (auto x = std::get_if<int64_t>(&value))
      return *x == *integer;
    if (auto x = std::get_if<uint64_t>(&value))
      return *integer >= 0 && *x == static_cast<uint64_t>(*integer);
  } else if (auto number = std::get_if<double>(&p.value)) {
    if (auto x = std::get_if<double>(&value))
      return close(*number, *x);
    if (auto x = std::get_if<int64_t>(&value))
      return close(*number, static_cast<double>(*x));
    if (auto x = std::get_if<uint64_t>(&value))
      return close(*number, static_cast<double>(*x));
  }
  return {};
}
struct FamilyMaterials {
  ConversionContext &context;
  RfaMaterialMap &result;
  Budget &budget;
  std::map<Id, Id> sources, appearances, assets;
  std::map<std::pair<Id, Id>, Id> matches;

  Id append_record(Id index, RfaProperties &&p) {
    budget.take(1, 2 * sizeof(RfaMaterialRecord));
    auto id = static_cast<Id>(result.records.size());
    result.records.push_back({index, std::move(p)});
    return id;
  }
  Id source(Id material) {
    auto [it, fresh] =
        sources.try_emplace(material, static_cast<Id>(result.sources.size()));
    if (!fresh)
      return it->second;
    budget.take(1, 2 * sizeof(RfaMaterialSource) + 128);
    auto &entry = context.materials.at(material);
    check(bool(entry.properties) && entry.properties->material.has_value(),
          "missing RFA material projection");
    auto &source = result.sources.emplace_back();
    auto id = entry.properties->material->appearance;
    source.record = append_record(entry.element, std::move(*entry.properties));
    auto &link = source.appearance;
    link = rfa_appearance_link(context.data, 0, 0, id);
    if (link.status != RfaElementLink::Status::resolved)
      return it->second;
    auto [cached, first] = appearances.try_emplace(link.element, none);
    if (first) {
      RfaAssembly a;
      a.definitions.push_back({link.element, {}});
      if (equal_definitions(context.data, a, budget)) {
        auto &e = context.doc.elements.at(link.element);
        cached->second = append_record(
            link.element, read_material_record(context.data, e, budget));
      }
    }
    source.appearance_record = cached->second;
    source.revision_conflict = cached->second == none;
    return it->second;
  }
  Id asset(Id id) {
    auto [it, fresh] = assets.try_emplace(id, none);
    if (!fresh)
      return it->second;
    budget.take(1, 2 * sizeof(RfaConvertedAsset) + 64);
    auto &raw = context.m.assets.at(id);
    if (raw.protein || raw.json.empty())
      return none;
    budget.bytes(raw.json.size());
    auto v = asset_values(raw, budget.objects);
    auto &g = v.graph;
    budget.take(g.nodes.size(), sizeof(AssetNode) + sizeof(AssetNodeLinks) +
                                    sizeof(AssetValueNode));
    budget.take(v.parameters.size(),
                sizeof(AssetParameter) + sizeof(AssetValueRange));
    budget.take(v.values.size(), sizeof(AssetValue));
    budget.take(g.connections.size(), sizeof(AssetConnection));
    budget.take(g.description.uris.size(),
                sizeof(AssetUri) + sizeof(AssetUriMatch));
    budget.take(g.files.size(), sizeof(AssetFileSlot) + sizeof(Id));
    budget.take(g.roots.size(), sizeof(Id) + sizeof(std::string));
    it->second = static_cast<Id>(result.assets.size());
    result.assets.push_back({id, std::move(v)});
    return it->second;
  }
  bool same(std::string_view text, std::u16string_view expected) {
    if (expected.empty() || text.empty())
      return false;
    budget.bytes(text.size() * sizeof(char16_t));
    auto s = detail::search_utf16(text, text.size());
    return s && *s == expected;
  }
  bool string_field(const AssetValues &v, Id node, std::string_view name,
                    std::u16string_view expected) {
    auto param = v.find(node, "strings", name);
    if (param == none)
      return false;
    auto values = v.elements(node, param);
    if (values.size() != 1)
      return false;
    auto s = std::get_if<std::string>(&values.front());
    return s && same(*s, expected);
  }
  void bind_assets(RfaMaterialMatch &match, const RfaProperties &p,
                   const AssetValues &v) {
    auto &g = v.graph;
    if (!p.appearance || g.roots.size() != 1 || g.roots.front() == none)
      return;
    Id root = g.roots.front();
    if (v.find(root, "strings", "UIName") == none || p.appearance->name.empty())
      return;
    match.asset_name = string_field(v, root, "UIName", p.appearance->name);
    if (!*match.asset_name)
      return;
    // A library preset may only have a name, with no serialized property
    // tree. Only follow connections with matching names and explicit schemas.
    std::map<Id, Id> by_object, properties;
    auto index = [&](auto &table, const auto &items) {
      budget.take(items.size(), 64);
      for (Id i = 0; i < items.size(); i++) {
        auto [it, first] = table.try_emplace(items[i].object, i);
        if (!first)
          it->second = none;
      }
    };
    index(by_object, p.assets);
    index(properties, p.properties);
    auto base = by_object.find(p.appearance->object);
    if (base == by_object.end() || base->second == none)
      return;
    std::set<std::pair<Id, Id>> visited;
    auto add = [&](Id asset, Id node, Id property, Id connection) {
      if (!visited.emplace(asset, node).second)
        return;
      budget.take(1, 64 + 2 * sizeof(RfaAssetBinding));
      match.bindings.push_back({asset, node, property, connection, {}});
    };
    auto schema = [&](Id asset, Id node) {
      return string_field(v, node, "BaseSchema", p.assets.at(asset).name);
    };
    if (!p.assets[base->second].properties.empty() &&
        !schema(base->second, root))
      return;
    add(base->second, root, none, none);
    for (size_t i = 0; i < match.bindings.size(); i++) {
      auto [native_id, converted_id] =
          std::pair{match.bindings[i].asset, match.bindings[i].node};
      auto &node = g.description.nodes.at(converted_id);
      auto &edges = g.nodes.at(converted_id);
      auto &native = p.assets.at(native_id);
      std::map<std::u16string, Id, std::less<>> params;
      std::map<std::u16string_view, Id> names;
      budget.take(node.parameters.size() + native.properties.size(), 96);
      for (Id j = 0; j < node.parameters.size(); ++j) {
        auto &name = node.parameters[j].name;
        budget.bytes(name.size() * sizeof(char16_t));
        auto key = detail::search_utf16(name, name.size());
        if (!key || key->empty())
          continue;
        auto [it, first] = params.emplace(std::move(*key), j);
        if (!first)
          it->second = none;
      }
      for (Id obj : native.properties) {
        auto it = properties.find(obj);
        if (it == properties.end() || it->second == none)
          continue;
        auto [saved, first] =
            names.emplace(p.properties[it->second].name, it->second);
        if (!first)
          saved->second = none;
      }
      for (auto obj : native.properties) {
        budget.take(1);
        auto prop = properties.find(obj);
        if (prop == properties.end() || prop->second == none)
          continue;
        const auto &slot = p.properties.at(prop->second);
        auto field = params.find(slot.name);
        if (field == params.end() || field->second == none ||
            names.at(slot.name) == none)
          continue;
        budget.take(1, 2 * sizeof(RfaAssetField));
        auto equal =
            compare_field(slot, v, converted_id, field->second, budget);
        match.bindings[i].fields.push_back(
            {prop->second, field->second, equal});
        if (slot.connected.size() != 1)
          continue;
        auto target = by_object.find(slot.connected.front());
        if (target == by_object.end() || target->second == none)
          continue;
        budget.take(edges.count);
        Id found = none;
        for (Id j = 0; j < edges.count; ++j) {
          auto &edge = g.connections.at(edges.first + j);
          if (edge.parameter != field->second)
            continue;
          if (found != none) {
            found = none;
            break;
          }
          found = edges.first + j;
        }
        if (found == none)
          continue;
        auto &edge = g.connections.at(found);
        if (edge.target != none && schema(target->second, edge.target))
          add(target->second, edge.target, prop->second, found);
      }
    }
  }
  Id compare(Id native, Id id) {
    auto [it, first] = matches.try_emplace(
        std::pair{native, id}, static_cast<Id>(result.matches.size()));
    if (!first)
      return it->second;
    budget.take(1, 64 + 2 * sizeof(RfaMaterialMatch));
    auto &match = result.matches.emplace_back();
    match.source = native;
    match.appearance = id;
    if (id == none)
      return it->second;
    auto &appearance = context.m.appearances.at(id);
    auto &source = result.sources.at(native);
    auto &material = *result.records.at(source.record).properties.material;
    if (appearance.loaded_flags() & 1) {
      match.material = appearance.material;
      auto &converted = context.m.materials.at(match.material);
      auto close = [](float a, float b) {
        return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= 1e-6f;
      };
      // Revit stores the display RGB in the low three bytes, red first.
      if (!material.use_render_appearance) {
        if (!(material.color >> 24)) {
          auto rgb = [&](auto values) {
            for (unsigned i = 0; i < 3; i++)
              if (!close(values[i],
                         float((material.color >> (8 * i)) & 255) / 255.f))
                return false;
            return true;
          };
          match.diffuse = rgb(converted.diffuse());
          match.ambient = rgb(converted.ambient());
        }
        if (material.shininess <= 128)
          match.shininess =
              close(converted.shininess(), float(material.shininess) / 128.f);
        if (material.transparency >= 0 && material.transparency <= 1)
          match.transparency =
              close(converted.transparency(), material.transparency);
      }
    }
    if (appearance.loaded_flags() & 32) {
      match.converted_asset = asset(appearance.asset);
      if (match.converted_asset != none && source.appearance_record != none)
        bind_assets(match,
                    result.records.at(source.appearance_record).properties,
                    result.assets.at(match.converted_asset).values);
    }
    return it->second;
  }
};
void collect_materials(ConversionContext &context, const Project &project,
                       Id owner, const NwfData &nwf, RfaMaterialMap &out) {
  auto &budget = context.budget;
  auto &conversion = context.out;
  out.owner = owner;
  FamilyMaterials materials{context, out, budget, {}, {}, {}, {}};
  std::map<Id, std::vector<Id>> descendants;
  for (Id i = 0; i < conversion.groups.size(); ++i) {
    auto &g = conversion.groups[i];
    if (g.status != ConversionStatus::corroborated)
      continue;
    auto native = materials.source(g.material);
    budget.take(1, 2 * sizeof(RfaMaterialGroup));
    auto number = static_cast<Id>(out.groups.size());
    auto &group = out.groups.emplace_back();
    group.group = i;
    budget.take(g.instances.size(), sizeof(Id));
    group.matches.reserve(g.instances.size());
    for (auto id : g.instances)
      group.matches.push_back(
          materials.compare(native, context.m.instances.at(id).appearance));
    for (Id path = g.path; path != none;
         path = context.m.paths.at(path).parent) {
      budget.take(1, 96);
      descendants[path].push_back(number);
    }
  }
  // Snapshot defaults precede selections. Earlier selections remain
  // available as evidence even after a later reset.
  using Action = RfaMaterialGroup::Action;
  const auto *last = nwf.appearance_snapshots.empty()
                         ? nullptr
                         : &nwf.appearance_snapshots.back();
  if (last)
    for (auto &group : out.groups) {
      group.appearance = last->default_appearance;
      group.action =
          group.appearance == none ? Action::reset : Action::default_value;
    }
  std::map<Id, Id> paths;
  for (auto &link : conversion.links) {
    budget.take(1, 64);
    paths.emplace(link.target, link.path);
  }
  using Status = ProductBindingStatus;
  for (Id i = 0; i < project.appearance_bindings.size(); ++i) {
    auto &b = project.appearance_bindings[i];
    if (b.owner != owner || b.duplicate_of != none || b.status == Status::empty)
      continue;
    auto &sel = nwf.appearance_overrides.at(b.selection);
    Id path = none;
    if (b.status == Status::resolved) {
      if (!b.project_root)
        continue;
      path = 0;
    } else if (b.status == Status::native_rfa) {
      if (b.node != conversion.node)
        continue;
      auto it = paths.find(b.rfa_target);
      if (it != paths.end() && b.slot < sel.paths.size() && !sel.implicit_set &&
          project.rfa_targets.at(b.rfa_target).link == sel.paths[b.slot])
        path = it->second;
    } else if (b.status != Status::unresolved)
      continue;
    if (path == none) {
      budget.take(1, 2 * sizeof(Id));
      out.unresolved.push_back(i);
      continue;
    }
    auto it = descendants.find(path);
    if (it == descendants.end())
      continue;
    check(sel.appearance < nwf.appearance_values.appearances.size(),
          "RFA appearance selection index");
    budget.take(it->second.size(), 2 * sizeof(RfaAppearanceLayer));
    for (auto index : it->second) {
      auto &group = out.groups[index];
      group.layers.push_back({i, sel.appearance});
      if (last && b.selection >= last->first_selection &&
          b.selection - last->first_selection < last->selection_count) {
        group.action = Action::selection;
        group.appearance = sel.appearance;
        group.binding = i;
      }
    }
  }
}
} // namespace
