#include "internal.hpp"
#include "nwd/timeliner.hpp"
#include "nwd/animator.hpp"
#include <cmath>
#include <map>
namespace nwd {
namespace {
std::string_view namespace_of(std::string_view chunk) {
  auto split = chunk.rfind('\\');
  return split == chunk.npos ? std::string_view{} : chunk.substr(0, split);
}
template <size_t N>
std::string_view enum_name(const char *const (&names)[N],
                           int32_t value) noexcept {
  return value >= 0 && static_cast<size_t>(value) < N ? names[value] : "";
}
} // namespace
Appearance saved_appearance(const SavedItems &saved, Id object, uint32_t version) {
  const auto &objects = saved.objects.objects;
  detail::require(object < objects.size(), "saved appearance ID");
  auto a = detail::graph_appearance(objects[object], version);
  auto child = [&](Id id, uint32_t flag, uint32_t type) {
    return id == none || ((a.flags & flag) && id < objects.size() &&
                          objects[id].type == type);
  };
  detail::require(child(a.material, 1, 54) &&
                      child(a.asset, 32, detail::protein_asset_wire_type(version)),
                  "saved appearance child");
  return a;
}
SavedMaterialSnapshot saved_material_snapshot(const SavedItems &saved,
                                               Id record, uint32_t version) {
  const auto &graph = saved.objects;
  detail::require(record < graph.objects.size(), "saved material record ID");
  const auto &o = graph.objects[record];
  const bool tail = version >= 438;
  detail::require(o.type == 89 && o.strings.size() == 1 &&
                      o.strings[0] < graph.strings.size() &&
                      graph.strings[o.strings[0]] == "LcOpShadFragMaterialElement" &&
                      !o.integers.empty() && o.integers[0] < o.integers.size() &&
                      o.references.size() == size_t(o.integers[0]) + tail,
                  "saved material element fields");
  const auto *local = legacy_element_copy(graph, record);
  detail::require(
      (version < 34) == bool(local) &&
          (!local || (local->version == version && !local->node_map &&
                      local->material_sets.size() == o.integers[0])),
      "saved material path set count or version");
  SavedMaterialSnapshot result;
  result.groups.reserve(o.integers[0]);
  const bool valid = detail::material_groups(o, [&](Id i, auto links) {
    const auto ref = o.references[i];
    if (ref.graph != 0 || ref.object >= graph.objects.size() ||
        graph.objects[ref.object].type != 55)
      return false;
    if (local) {
      const auto *set = local->material_sets[i].get();
      if (!set)
        return false;
      result.groups.push_back({ref.object, {}, set, links});
    } else {
      result.groups.push_back({ref.object, links, nullptr, {}});
    }
    return true;
  });
  detail::require(valid, "saved material groups");
  if (tail) {
    const auto ref = o.references.back();
    detail::require(ref.graph == 0 &&
                        (ref.object == none || ref.object < graph.objects.size()),
                    "saved material tail");
    result.tail_object = ref.object;
    if (ref.object != none && graph.objects[ref.object].type == 55)
      result.default_appearance = ref.object;
  }
  return result;
}
std::string_view animation_enum_name(AnimationEnum domain,
                                     int32_t value) noexcept {
  static constexpr const char *start[]{"start", "end", "current_position",
                                       "specified_time"};
  static constexpr const char *end[]{"start", "end", "specified_time"};
  static constexpr const char *stop[]{"default_position", "current_position"};
  static constexpr const char *modifier[]{"set_equal_to", "increment_by",
                                          "decrement_by"};
  static constexpr const char *comparison[]{"equal_to",
                                            "not_equal_to",
                                            "greater_than",
                                            "less_than",
                                            "greater_than_or_equal_to",
                                            "less_than_or_equal_to"};
  static constexpr const char *timer[]{"once_after", "continuous"};
  static constexpr const char *transition[]{"starting", "ending"};
  static constexpr const char *key[]{"key_up", "key_down", "key_pressed"};
  static constexpr const char *hotspot[]{"entering", "leaving", "in_range"};
  static constexpr const char *shape[]{"sphere", "sphere_on_selection"};
  switch (domain) {
  case AnimationEnum::play_start:
    return enum_name(start, value);
  case AnimationEnum::play_end:
    return enum_name(end, value);
  case AnimationEnum::stop_animation:
    return enum_name(stop, value);
  case AnimationEnum::variable_modifier:
    return enum_name(modifier, value);
  case AnimationEnum::variable_comparison:
    return enum_name(comparison, value);
  case AnimationEnum::timer:
    return enum_name(timer, value);
  case AnimationEnum::script_trigger:
  case AnimationEnum::animation_trigger:
    return enum_name(transition, value);
  case AnimationEnum::key_trigger:
    return enum_name(key, value);
  case AnimationEnum::hotspot_trigger:
    return enum_name(hotspot, value);
  case AnimationEnum::hotspot_type:
    return enum_name(shape, value);
  }
  return {};
}
std::vector<std::string> split_saved_item_path(std::string_view text,
                                               uint64_t max_parts) {
  detail::require(text.find('\0') == text.npos, "saved item path contains NUL");
  std::vector<std::string> result;
  if (text.empty())
    return result;
  size_t start = 0;
  for (;;) {
    detail::require(max_parts > 0, "saved item path part limit");
    --max_parts;
    const auto end = text.find('\n', start);
    result.emplace_back(
        text.substr(start, end == text.npos ? end : end - start));
    if (end == text.npos)
      break;
    start = end + 1;
  }
  return result;
}
struct SavedItemPathIndex::Impl {
  struct Target {
    Id first = none;
    bool duplicate = false;
  };
  struct Tree {
    Id block = none;
    bool available = false, ambiguous = false;
    // string_view keys in resolve borrow its input; owned keys live here.
    std::map<Id, std::map<std::string, Target, std::less<>>> named;
    std::map<Id, Target> null_names;
  };
  std::map<std::string, std::map<std::string, Tree, std::less<>>, std::less<>>
      trees;
};
SavedItemPathIndex::SavedItemPathIndex(const ProductData &products,
                                       uint64_t max_items) {
  detail::require(products.chunks.size() == products.blocks.size(),
                  "saved path index chunk table mismatch");
  auto index = std::make_shared<Impl>();
  for (size_t block = 0; block < products.blocks.size(); ++block) {
    const auto &b = products.blocks[block];
    const auto *saved = std::get_if<SavedItems>(&b.value);
    detail::require(block < none, "saved path index block limit");
    auto chunk = std::string_view(products.chunks[block].name);
    const auto split = chunk.rfind('\\');
    const auto element = split == chunk.npos ? chunk : chunk.substr(split + 1);
    auto &scope = index->trees[std::string(namespace_of(chunk))];
    auto [it, inserted] = scope.try_emplace(std::string(element));
    auto &tree = it->second;
    if (!inserted) {
      tree.ambiguous = true;
      continue;
    }
    tree.block = static_cast<Id>(block);
    if (b.status != ProductStatus::decoded || !saved)
      continue;
    detail::require(saved->items.size() <= max_items &&
                        saved->items.size() < none,
                    "saved path index item limit");
    max_items -= saved->items.size();
    std::vector<bool> visible(saved->items.size());
    for (Id id = 0; id < saved->items.size(); ++id) {
      const auto &item = saved->items[id];
      detail::require(item.parent == none || item.parent < id,
                      "saved path index parent order");
      detail::require(item.name.find('\0') == item.name.npos &&
                          (!item.name_is_null || item.name.empty()),
                      "saved path index invalid name");
      if (!saved->in_loaded_list(item) ||
          (item.parent != none && !visible[item.parent]))
        continue;
      visible[id] = true;
      auto &target = item.name_is_null ? tree.null_names[item.parent]
                                       : tree.named[item.parent][item.name];
      if (target.first == none)
        target.first = id;
      else
        target.duplicate = true;
    }
    tree.available = true;
  }
  impl_ = std::move(index);
}

SavedItemPathResult animator_play_target(const SavedItemPathIndex &paths,
                                          std::string_view owner_chunk,
                                          const AnimationPlayRecord &action,
                                          SavedItemPathSemantics semantics) {
  if (action.animation_path_nulls[1])
    return {};
  return paths.resolve(owner_chunk, "LcAnSavedAnimationsElement",
                       action.animation_path.second, semantics);
}

SavedItemPathResult SavedItemPathIndex::resolve(
    std::string_view owner_chunk, std::string_view element_name,
    std::string_view path, SavedItemPathSemantics semantics) const {
  detail::require(semantics == SavedItemPathSemantics::require_context ||
                      semantics == SavedItemPathSemantics::modern ||
                      semantics == SavedItemPathSemantics::legacy_stop_at_empty,
                  "invalid saved item path semantics");
  detail::require(element_name.find('\0') == element_name.npos &&
                      path.find('\0') == path.npos,
                  "saved item reference contains NUL");
  SavedItemPathResult out;
  if (element_name.empty())
    return out;
  auto scope = impl_->trees.find(namespace_of(owner_chunk));
  if (scope == impl_->trees.end())
    return out;
  auto found = scope->second.find(element_name);
  if (found == scope->second.end())
    return out;
  const auto &tree = found->second;
  if (tree.ambiguous) {
    out.status = SavedItemPathStatus::ambiguous_element;
    return out;
  }
  out.block = tree.block;
  if (!tree.available) {
    out.status = SavedItemPathStatus::unavailable;
    return out;
  }
  if (path.empty()) {
    out.status = SavedItemPathStatus::element_root;
    return out;
  }
  Id parent = none;
  size_t start = 0;
  for (;;) {
    auto end = path.find('\n', start);
    auto component = path.substr(start, end == path.npos ? end : end - start);
    const Impl::Target *target = nullptr;
    if (component.empty()) {
      if (semantics == SavedItemPathSemantics::require_context) {
        out.status = SavedItemPathStatus::context_required;
        return out;
      }
      if (semantics == SavedItemPathSemantics::legacy_stop_at_empty) {
        out.item = parent;
        out.status = parent == none ? SavedItemPathStatus::element_root
                                    : SavedItemPathStatus::resolved;
        return out;
      }
      const auto null = tree.null_names.find(parent);
      if (null != tree.null_names.end())
        target = &null->second;
    }
    if (!target) {
      auto children = tree.named.find(parent);
      if (children != tree.named.end()) {
        auto child = children->second.find(component);
        if (child != children->second.end())
          target = &child->second;
      }
    }
    if (!target)
      return out;
    out.duplicate_names |= target->duplicate;
    parent = target->first;
    if (end == path.npos)
      break;
    start = end + 1;
  }
  out.status = SavedItemPathStatus::resolved;
  out.item = parent;
  return out;
}
std::optional<std::array<std::array<double, 3>, 8>>
ZoneCuboid::corners() const noexcept {
  for (size_t i = 0; i < 3; ++i)
    if (!(minimum[i] <= maximum[i]) || !std::isfinite(minimum[i]) ||
        !std::isfinite(maximum[i]))
      return std::nullopt;
  std::array<std::array<double, 3>, 8> out{};
  for (size_t k = 0; k < out.size(); ++k) {
    for (size_t row = 0; row < 3; ++row) {
      double v = affine[9 + row];
      for (size_t axis = 0; axis < 3; ++axis)
        v += affine[axis * 3 + row] *
             ((k & (1u << axis)) ? maximum[axis] : minimum[axis]);
      if (!std::isfinite(v))
        return std::nullopt;
      out[k][row] = v;
    }
  }
  return out;
}
std::optional<ZoneSelectionResult>
resolve_zone_selection(const SavedItemPathIndex &index,
                       std::string_view owner_chunk, const SavedSelection &v,
                       uint64_t max_paths) {
  if (v.kind != 2)
    return std::nullopt;
  detail::require(v.item_paths.size() <= max_paths, "zone path limit");
  detail::require(v.item_path_nulls.empty() ||
                      v.item_path_nulls.size() == v.item_paths.size(),
                  "zone path null table mismatch");
  ZoneSelectionResult out;
  out.valid_spec = v.item_path_mode != 0;
  if (v.item_path_mode == 1 || v.item_path_mode == 2)
    out.contained_only = v.item_path_mode == 1;
  out.slots.reserve(v.item_paths.size());
  for (size_t i = 0; i < v.item_paths.size(); ++i) {
    const auto &[element, path] = v.item_paths[i];
    auto &slot = out.slots.emplace_back();
    slot.valid_path = element == "LcOpZoneElement" &&
                      path.find('\0') == path.npos &&
                      (v.item_path_nulls.empty() ||
                       (!v.item_path_nulls[i][0] && !v.item_path_nulls[i][1]));
    if (slot.valid_path)
      slot.target = index.resolve(owner_chunk, element, path,
                                 SavedItemPathSemantics::legacy_stop_at_empty);
    else
      out.valid_spec = false;
  }
  return out;
}
std::optional<int64_t> TimeLinerSimulationSettings::step_seconds(
    std::optional<int64_t> span_seconds) const noexcept {
  if (!interval_unit || interval_size < 0)
    return {};
  if (*interval_unit == TimeLinerIntervalUnit::percent) {
    if (!span_seconds || *span_seconds < 0)
      return {};
    // Match the simulation helper's operation order and truncation.
    const double step = (static_cast<double>(interval_size) / 100.0) *
                        static_cast<double>(*span_seconds);
    if (step >= 0x1p63)
      return {};
    return static_cast<int64_t>(step);
  }
  constexpr std::array<int64_t, 6> factors{0, 604800, 86400, 3600, 60, 1};
  const auto unit = static_cast<uint32_t>(*interval_unit);
  if (unit >= factors.size() || interval_size > INT64_MAX / factors[unit])
    return {};
  return interval_size * factors[unit];
}
TimeLinerSimulationSettings TimeLinerSimulation::settings() const & {
  const auto m = module_version.value_or(8);
  const bool overlay = m >= 4, placement = m >= 6, link = m >= 7;
  const bool view = link && wire_version >= 56;
  const bool font = link && wire_version >= 85;
  const bool italic = link && wire_version >= 89;
  const bool animation = link && wire_version >= 95;
  detail::require(
      m <= 8 && times.size() == (font ? 4u : 2u) &&
          integers.size() == 2u + placement + view + 2u * font + animation &&
          booleans.size() == 0u + overlay + link + 2u * font + italic &&
          strings.size() == 0u + overlay + font &&
          animation_path.has_value() == animation,
      "incomplete TimeLiner simulation fields");
  TimeLinerSimulationSettings out;
  out.duration_seconds = times[0];
  out.interval_size = times[1];
  out.interval_unit_code = integers[0];
  out.parameter = integers[1];
  if (integers[0] >= 0 && integers[0] <= 5)
    out.interval_unit = static_cast<TimeLinerIntervalUnit>(integers[0]);
  if (overlay) {
    const auto code = placement ? integers[2] : int(booleans[0]);
    if (code >= 0 && code <= 2)
      out.overlay = static_cast<TimeLinerOverlay>(code);
    if (!string_nulls[0])
      out.overlay_text = strings[0];
  }
  if (link) {
    const auto code = animation ? integers[6] : int(booleans[1]);
    if (code >= 0 && code <= 2)
      out.animation = static_cast<TimeLinerAnimation>(code);
  }
  if (view && integers[3] >= 0 && integers[3] <= 4)
    out.view = static_cast<TimeLinerView>(integers[3]);
  if (font) {
    if (!string_nulls[1])
      out.font_face = strings[1];
    out.font_points = integers[4];
    out.font_weight = integers[5];
    out.start_time = times[2];
    out.end_time = times[3];
    out.override_dates = booleans[2];
    out.show_tasks_in_interval = booleans[3];
  }
  if (italic)
    out.font_italic = booleans[4];
  return out;
}
std::optional<uint32_t> LegacyTimeLinerState::appearance_mode() const noexcept {
  const auto [mode, variant, index] = parameters;
  if (!flag && mode == 0 && variant == 0 && index == -1)
    return 0;
  if (flag && mode == 1 && variant == 1 && index == -1)
    return 1;
  if (flag && mode == 2 && variant == 0 && index == -1)
    return 2;
  if (flag && mode == 3 && variant == 2 && index >= 0)
    return 3;
  return {};
}
TimeLinerSchedule SavedItems::timeliner_schedule(Id item) const {
  using detail::require;
  require(item < items.size() && items[item].complete && items[item].type == 61,
          "expected a complete TimeLiner task");
  const auto *task = std::get_if<TimeLinerTask>(&items[item].timeliner);
  require(task, "missing TimeLiner task data");
  if (legacy_timeliner)
    require(legacy_timeliner->tasks.size() == items.size(),
            "legacy TimeLiner task count");
  auto range = [&](const std::array<int64_t, 2> &dates,
                   const std::array<bool, 3> &flags) {
    TimeLinerDateRange out;
    if (legacy_timeliner) {
      if (dates[0])
        out.start = dates[0];
      if (dates[1])
        out.end = dates[1];
      out.enabled = out.start && out.end;
      if (out.enabled && *out.start > *out.end) {
        out.start = out.end;
        out.start_adjusted = true;
      }
    } else {
      out.enabled = flags[0];
      if (flags[1])
        out.start = dates[0];
      if (flags[2])
        out.end = dates[1];
    }
    return out;
  };
  TimeLinerSchedule out;
  out.actual = range(task->actual_dates, task->actual_flags);
  if (!legacy_timeliner || legacy_timeliner->tasks[item].outline_level)
    out.planned = range(task->planned_dates, task->planned_flags);
  return out;
}
TimeLinerTaskStatus TimeLinerSchedule::status() const noexcept {
  using S = TimeLinerTaskStatus;
  const bool has_plan = planned.start && planned.end;
  if (!actual.start || !actual.end)
    return has_plan ? S::planned_only : S::incomplete;
  if (!has_plan)
    return S::actual_only;
  if (*actual.end < *planned.start)
    return S::entirely_before;
  if (*actual.start > *planned.end)
    return S::entirely_after;
  if (*actual.start < *planned.start) {
    if (*actual.end < *planned.end)
      return S::both_early;
    return *actual.end > *planned.end ? S::early_start_late_finish
                                      : S::early_start;
  }
  if (*actual.start > *planned.start) {
    if (*actual.end < *planned.end)
      return S::late_start_early_finish;
    return *actual.end > *planned.end ? S::both_late : S::late_start;
  }
  if (*actual.end < *planned.end)
    return S::early_finish;
  return *actual.end > *planned.end ? S::late_finish : S::on_schedule;
}
namespace {
std::string_view tl_element(const ProductData &data, Id b) {
  std::string_view name = data.chunks[b].name;
  return name.substr(name.rfind('\\') + 1);
}
struct LegacyTableTarget {
  using Status = LegacyTimeLinerLinkStatus;
  Id block = none;
  size_t size = 0;
  Status status = Status::missing;
  void add(const ProductData &data, Id b, std::string_view kind) {
    if (status != Status::missing) {
      *this = {none, 0, Status::ambiguous};
      return;
    }
    block = b;
    status = Status::unavailable;
    const auto &candidate = data.blocks[b];
    if (candidate.status != ProductStatus::decoded)
      return;
    if (kind == "LcTlExternalLinksElement") {
      auto *links = std::get_if<SavedItems>(&candidate.value);
      if (!links || !links->legacy_timeliner ||
          links->legacy_timeliner->sources.size() != links->items.size())
        return;
      size = links->items.size();
    } else {
      auto *defs = std::get_if<LegacyTimeLinerDefinitions>(&candidate.value);
      if (!defs)
        return;
      size = kind == "LcTlTaskTypeDefinitionsElement" ? defs->task_types.size()
                                                      : defs->appearances.size();
    }
    status = Status::resolved;
  }
  LegacyTimeLinerLink at(int32_t index) const {
    if (index == -1)
      return {};
    if (status != Status::resolved)
      return {status, block};
    if (index < 0 || size_t(index) >= size)
      return {Status::missing, block};
    return {Status::resolved, block, static_cast<Id>(index)};
  }
};
} // namespace
std::vector<LegacyTimeLinerAppearanceLink>
legacy_timeliner_appearance_links(const ProductData &data, Id definition_block,
                                  uint64_t max_states) {
  using detail::require;
  require(data.chunks.size() == data.blocks.size() &&
              data.blocks.size() < none && definition_block < data.blocks.size(),
          "legacy TimeLiner definition block ID");
  const auto &block = data.blocks[definition_block];
  const auto kind = tl_element(data, definition_block);
  const bool single = kind == "LcTlDefaultStatusElement";
  const auto *defs = std::get_if<LegacyTimeLinerDefinitions>(&block.value);
  require(block.status == ProductStatus::decoded && defs &&
              (single || kind == "LcTlTaskTypeDefinitionsElement") &&
              defs->default_status.has_value() == single,
          "expected decoded legacy TimeLiner status definitions");
  const auto scope = namespace_of(data.chunks[definition_block].name);
  LegacyTableTarget appearances;
  for (Id b = 0; b < data.blocks.size(); ++b) {
    const auto name = tl_element(data, b);
    if (name == "LcTlAppearanceDefinitionsElement" &&
        namespace_of(data.chunks[b].name) == scope)
      appearances.add(data, b, name);
  }
  std::vector<LegacyTimeLinerAppearanceLink> out;
  auto add = [&](const LegacyTimeLinerState &s, Id type, Id slot) {
    require(out.size() < max_states, "legacy TimeLiner status limit");
    auto &row = out.emplace_back();
    row.task_type = type;
    row.state = slot;
    row.mode = s.appearance_mode();
    if (row.mode == 3)
      row.appearance = appearances.at(s.parameters[2]);
  };
  if (single) {
    add(*defs->default_status, none, none);
  } else {
    require(defs->task_types.size() < none, "legacy TimeLiner task type count");
    for (Id i = 0; i < defs->task_types.size(); ++i) {
      const auto &states = defs->task_types[i].states;
      require(states.size() <= 5, "legacy TimeLiner state count");
      for (Id j = 0; j < states.size(); ++j)
        add(states[j], i, j);
    }
  }
  return out;
}
static std::vector<LegacyTimeLinerTaskLinks>
tl_legacy_links(const ProductData &data, Id task_block, uint64_t max_tasks,
                bool resolve_selections, const SavedItems *candidate = nullptr) {
  using Status = LegacyTimeLinerLinkStatus;
  using detail::require;
  require(data.chunks.size() == data.blocks.size() &&
              data.blocks.size() < none && task_block < data.blocks.size(),
          "legacy TimeLiner block ID");
  const auto &block = data.blocks[task_block];
  auto *saved = candidate ? candidate : std::get_if<SavedItems>(&block.value);
  require(tl_element(data, task_block) == "LcTlTasksElement" &&
              (candidate || block.status == ProductStatus::decoded) && saved &&
              saved->legacy_timeliner,
          "expected decoded legacy task table");
  const auto &tasks = saved->legacy_timeliner->tasks;
  require(tasks.size() == saved->items.size() && tasks.size() <= max_tasks &&
              tasks.size() < none,
          "legacy TimeLiner task count");
  const auto scope = namespace_of(data.chunks[task_block].name);
  LegacyTableTarget types, sources;
  for (Id b = 0; b < data.blocks.size(); ++b) {
    if (namespace_of(data.chunks[b].name) != scope)
      continue;
    auto kind = tl_element(data, b);
    if (kind == "LcTlExternalLinksElement")
      sources.add(data, b, kind);
    else if (kind == "LcTlTaskTypeDefinitionsElement")
      types.add(data, b, kind);
  }
  std::vector<LegacyTimeLinerTaskLinks> out(tasks.size());
  std::map<int32_t, Id> ids;
  for (Id i = 0; i < tasks.size(); ++i) {
    const auto &t = tasks[i];
    out[i].task_type = types.at(t.task_type_index);
    out[i].data_source = sources.at(t.data_source_index);
    if (t.id && *t.id != -1) {
      auto [it, unique] = ids.try_emplace(*t.id, i);
      if (!unique)
        out[i].duplicate_id = out[it->second].duplicate_id = true;
    }
  }
  std::optional<SelectionSetIndex> selections;
  std::vector<Id> levels;
  for (Id i = 0; i < tasks.size(); ++i) {
    const auto &t = tasks[i];
    if (resolve_selections && t.selection_set && !t.selection_set->empty() &&
        !t.selection_set_is_null) {
      if (!selections)
        selections.emplace(data);
      SelectionLocator locator;
      locator.paths.push_back({"lcop_selection_set_tree", {*t.selection_set}});
      auto found = selections->resolve(data.chunks[task_block].name, locator);
      const auto &hit = found.targets.front();
      auto &selection = out[i].selection_set;
      selection.block = hit.block;
      if (hit.status == SelectionTargetStatus::resolved)
        selection = {Status::resolved, hit.block, hit.item};
      else if (hit.status == SelectionTargetStatus::ambiguous)
        selection.status = Status::ambiguous;
      else if (hit.status == SelectionTargetStatus::unavailable)
        selection.status = Status::unavailable;
      else
        selection.status = Status::missing;
    }
    if (data.version < 84 && t.outline_level) {
      // Old rows are preorder. Do not create synthetic IDs or silently
      // attach a level jump to the last valid ancestor.
      const auto depth = *t.outline_level;
      if (depth < 0 || static_cast<size_t>(depth) > levels.size()) {
        out[i].parent = {Status::missing, task_block};
        if (depth < 0)
          levels.clear();
      } else {
        levels.resize(static_cast<size_t>(depth));
        if (depth)
          out[i].parent = {Status::resolved, task_block, levels.back()};
        levels.push_back(i);
      }
      continue;
    }
    const auto id = t.parent_id;
    if (!id || *id == -1)
      continue;
    const auto it = ids.find(*id);
    if (it == ids.end())
      out[i].parent = {Status::missing, task_block};
    else if (out[it->second].duplicate_id)
      out[i].parent = {Status::ambiguous, task_block};
    else
      out[i].parent = {Status::resolved, task_block, it->second};
  }
  // No recursion or reordering, including for forward and cyclic parents.
  std::vector<uint8_t> state(tasks.size());
  std::vector<Id> chain;
  for (Id i = 0; i < tasks.size(); ++i) {
    if (state[i])
      continue;
    Id at = i;
    while (state[at] == 0 && out[at].parent.status == Status::resolved) {
      state[at] = 1;
      chain.push_back(at);
      at = out[at].parent.index;
    }
    const bool cycle = state[at] == 1;
    bool in_cycle = cycle;
    const bool invalid = cycle || (out[at].parent.status != Status::resolved &&
                                   out[at].parent.status != Status::absent);
    while (!chain.empty()) {
      const Id row = chain.back();
      chain.pop_back();
      state[row] = 2;
      if (invalid)
        out[row].parent = {in_cycle ? Status::cycle : Status::invalid_ancestor,
                           task_block};
      if (row == at)
        in_cycle = false;
    }
    state[at] = 2;
  }
  return out;
}
std::vector<LegacyTimeLinerTaskLinks>
legacy_timeliner_links(const ProductData &data, Id task_block,
                       uint64_t max_tasks) {
  return tl_legacy_links(data, task_block, max_tasks, true);
}
static const SavedItems &tl_candidate(const ProductData &data, Id block,
                                      LegacyTaskLayout layout) {
  using detail::require;
  require((data.version == 56 || data.version == 57) &&
              block < data.blocks.size(),
          "expected wire 56/57 legacy task block");
  const auto &b = data.blocks[block];
  const auto &both = b.legacy_task_alternatives;
  require(b.status == ProductStatus::partial && both &&
              (layout == LegacyTaskLayout::with_planned ||
               layout == LegacyTaskLayout::without_planned),
          "expected ambiguous legacy task table and valid layout");
  return layout == LegacyTaskLayout::with_planned ? both->with_planned
                                                 : both->without_planned;
}
std::vector<LegacyTimeLinerTaskLinks>
legacy_timeliner_candidate_links(const ProductData &data, Id block,
                                 LegacyTaskLayout layout, uint64_t max_tasks) {
  return tl_legacy_links(data, block, max_tasks, true,
                         &tl_candidate(data, block, layout));
}

std::vector<LegacyTaskOutlineRow>
legacy_timeliner_outline(const SavedItems &saved, uint64_t max_tasks) {
  using detail::require;
  const auto &table = saved.legacy_timeliner;
  require(table && table->sources.empty() && !table->task_table_flag &&
              table->tasks.size() == saved.items.size() &&
              saved.items.size() < none && saved.items.size() <= max_tasks &&
              saved.items.size() <= INT32_MAX,
          "expected pre-84 legacy task table within limit");
  std::vector<LegacyTaskOutlineRow> rows(table->tasks.size());
  for (Id i = 0; i < rows.size(); ++i) {
    const auto &t = table->tasks[i];
    const auto &item = saved.items[i];
    require(item.complete && item.type == 61 && !t.id && !t.parent_id &&
                std::holds_alternative<TimeLinerTask>(item.timeliner),
            "expected pre-84 legacy task row");
    rows[i].stored = t.outline_level.has_value();
    rows[i].level = t.outline_level.value_or(0);
  }
  // A frame consumes rows strictly deeper than its parent's stored level.
  // Enter the next frame only on a lookahead of parent level + 2. A jump
  // can therefore yield siblings even when their saved levels differ.
  std::vector<Id> parents;
  for (Id i = 0; i < rows.size(); ++i) {
    auto &row = rows[i];
    if (row.level < 0)
      break;
    while (!parents.empty() && row.level <= rows[parents.back()].level)
      parents.pop_back();
    row.id = i;
    row.depth = static_cast<Id>(parents.size());
    if (!parents.empty())
      row.parent = parents.back();
    const int64_t level = parents.empty() ? -1 : rows[row.parent].level;
    if (i + 1 < rows.size() && rows[i + 1].level == level + 2)
      parents.push_back(i);
  }
  return rows;
}
namespace {
constexpr std::string_view tl_root_id = "ROOT-375208E7-EBD5-4FDD-A620-982BA3C05030";

const SavedItems &task_items(const ProductData &data, Id task_block) {
  using detail::require;
  require(data.blocks.size() == data.chunks.size() && task_block < data.blocks.size(),
          "TimeLiner task block ID");
  const auto &block = data.blocks[task_block];
  const auto *saved = std::get_if<SavedItems>(&block.value);
  const bool legacy = tl_element(data, task_block) == "LcTlTasksElement";
  require(block.status == ProductStatus::decoded && saved &&
              (legacy || tl_element(data, task_block) == "LcTlTimelinerElement") &&
              bool(saved->legacy_timeliner) == legacy,
          "expected decoded TimeLiner task block");
  return *saved;
}
struct TaskRows {
  std::vector<LegacyTimeLinerTaskLinks> links;
  std::vector<Id> row;
  Id count = 0;
};
TaskRows task_rows(const ProductData &data, Id task_block, const SavedItems &saved,
                   uint64_t max_items, bool candidate = false) {
  using detail::require;
  TaskRows rows;
  auto &[links, row, count] = rows;
  const bool legacy = bool(saved.legacy_timeliner);
  const auto &items = saved.items;
  require(items.size() < none && items.size() <= max_items,
          "TimeLiner task item limit");
  if (legacy)
    links = tl_legacy_links(data, task_block, max_items, false,
                            candidate ? &saved : nullptr);

  // Keep compact task rows even when definitions and folders dominate.
  row.resize(items.size(), none);
  for (Id i = 0; i < items.size(); ++i) {
    const auto &item = items[i];
    require(item.complete && (item.parent == none || item.parent < i),
            "invalid TimeLiner item order");
    if (item.type == 61) {
      require(std::holds_alternative<TimeLinerTask>(item.timeliner),
              "expected TimeLiner task");
      row[i] = count++;
    } else
      require(!legacy && (item.parent == none || row[item.parent] == none),
              "non-task child in TimeLiner task hierarchy");
  }
  return rows;
}
bool legacy_marker(const SavedItem &item, const TimeLinerTask &t) {
  return item.name == "LcTlLinkRoot" && t.synchronization_id == "LcTlLinkRoot";
}
bool named_source(const ProductData &data, const LegacyTimeLinerLink &source) {
  const auto &table = std::get<SavedItems>(data.blocks[source.block].value);
  const auto &entry = table.items[source.index];
  detail::require(entry.complete && entry.type == 60, "invalid TimeLiner source row");
  return !entry.name_is_null && !entry.name.empty() && entry.name.front() != '\0';
}

void merge_dates(TimeLinerDateRange &parent, const TimeLinerDateRange &child) {
  if (child.start && (!parent.start || *child.start < *parent.start))
    parent.start = child.start;
  if (child.end && (!parent.end || *child.end > *parent.end))
    parent.end = child.end;
}
void finish_dates(TimeLinerDateRange &range) {
  if (range.start && range.end && *range.start > *range.end) {
    range.start = range.end;
    range.start_adjusted = true;
  }
}
void tl_begin_summary(TimeLinerSchedule &schedule, TimeLinerCosts &costs,
                      const SavedItems &saved, Id item, bool has_children) {
  const auto original = saved.timeliner_schedule(item);
  if (has_children) {
    // Start with empty endpoints but retain the parent's enable flags.
    schedule.actual.enabled = original.actual.enabled;
    schedule.planned.enabled = original.planned.enabled;
  } else {
    schedule = original;
    costs = std::get<TimeLinerTask>(saved.items[item].timeliner).saved_costs();
  }
}
template <class Row>
void tl_end_summary(Row &v, bool has_children, Row *parent) {
  if (has_children)
    for (size_t k = 0; k < 4; ++k)
      if (!v.costs.present[k])
        v.costs.values[k] = 0;
  if (parent) {
    auto &p = *parent;
    merge_dates(p.schedule.actual, v.schedule.actual);
    merge_dates(p.schedule.planned, v.schedule.planned);
    for (size_t k = 0; k < 4; ++k) {
      p.costs.values[k] += v.costs.values[k];
      p.costs.present[k] |= v.costs.present[k];
    }
  }
  // The recursive reader passes the unclamped extrema up the tree,
  // then writes the locally ordered pair into each summary task.
  if (has_children) {
    finish_dates(v.schedule.actual);
    finish_dates(v.schedule.planned);
  }
}
} // namespace
bool TimeLinerTask::is_data_source_root() const noexcept {
  return synchronization_id == tl_root_id && !data_source_is_null &&
         !data_source.empty() && data_source.front() != '\0';
}
static std::vector<TimeLinerTaskSummary>
tl_summaries(const ProductData &data, Id task_block, uint64_t max_items,
             std::optional<LegacyTaskLayout> layout) {
  using Status = LegacyTimeLinerLinkStatus;
  const auto *saved = layout ? &tl_candidate(data, task_block, *layout)
                             : &task_items(data, task_block);
  const auto &items = saved->items;
  const bool legacy = bool(saved->legacy_timeliner);
  auto [links, row, count] =
      task_rows(data, task_block, *saved, max_items, layout.has_value());
  std::vector<TimeLinerTaskSummary> out(count);
  struct Edges {
    Id parent = none, first = none, next = none;
  };
  std::vector<Edges> edges(count);
  for (Id i = 0; i < items.size(); ++i) {
    if (row[i] == none)
      continue;
    auto &summary = out[row[i]];
    summary.item = i;
    if (legacy) {
      summary.parent_status = links[i].parent.status;
      if (summary.parent_status == Status::resolved)
        summary.parent = links[i].parent.index;
    } else if (items[i].parent != none && row[items[i].parent] != none) {
      summary.parent = items[i].parent;
      summary.parent_status = Status::resolved;
    }
  }
  // Prepend in reverse file order so floating-point sums use sibling order.
  for (Id i = count; i-- > 0;) {
    if (out[i].parent == none)
      continue;
    auto &edge = edges[i];
    edge.parent = row[out[i].parent];
    edge.next = edges[edge.parent].first;
    edges[edge.parent].first = i;
    ++out[edge.parent].child_count;
  }
  auto task = [&](Id item) -> const TimeLinerTask & {
    return std::get<TimeLinerTask>(items[item].timeliner);
  };
  auto enter = [&](Id i) {
    auto &v = out[i];
    const Id id = v.item;
    tl_begin_summary(v.schedule, v.costs, *saved, id, v.child_count != 0);
    const auto &t = task(id);
    if (v.parent != none)
      v.source_root = out[edges[i].parent].source_root;
    bool root = t.is_data_source_root();
    if (legacy) {
      const auto &source = links[id].data_source;
      const bool marker = legacy_marker(items[id], t);
      v.unlinked_root = marker && source.status == Status::absent;
      root = false;
      if (source.status == Status::resolved) {
        root = (marker || t.synchronization_id == tl_root_id) &&
               named_source(data, source);
        v.unlinked_root = marker && !root;
        if (v.source_root != none && !t.synchronization_id.empty())
          v.source_conflict = links[v.source_root].data_source.index != source.index;
      }
    } else if (v.source_root != none && !t.data_source_is_null &&
               !t.data_source.empty()) {
      v.source_conflict = t.data_source != task(v.source_root).data_source;
    }
    if (root)
      v.source_root = id;
    else if (v.unlinked_root)
      v.source_root = none;
  };
  auto leave = [&](Id i) {
    auto &v = out[i];
    tl_end_summary(v, v.child_count != 0,
                   v.parent == none ? nullptr : &out[edges[i].parent]);
  };
  // Walk both forward and backward legacy references without recursion.
  for (Id root = 0; root < count; ++root) {
    if (edges[root].parent != none)
      continue;
    Id i = root;
    for (;;) {
      enter(i);
      if (edges[i].first != none) {
        i = edges[i].first;
        continue;
      }
      for (;;) {
        leave(i);
        if (i == root || edges[i].next != none)
          break;
        i = edges[i].parent;
      }
      if (i == root)
        break;
      i = edges[i].next;
    }
  }
  return out;
}
std::vector<TimeLinerTaskSummary>
timeliner_task_summaries(const ProductData &data, Id task_block,
                         uint64_t max_items) {
  return tl_summaries(data, task_block, max_items, {});
}
std::vector<TimeLinerTaskSummary>
legacy_timeliner_candidate_summaries(const ProductData &data, Id block,
                                     LegacyTaskLayout layout,
                                     uint64_t max_tasks) {
  return tl_summaries(data, block, max_tasks, layout);
}
namespace {
using TlNames = std::map<std::string_view, Id, std::less<>>;
void tl_add_name(TlNames &names, std::string_view name, Id index) {
  if (name.empty() || name.front() == '\0')
    return;
  auto [it, inserted] = names.try_emplace(name, index);
  if (!inserted)
    it->second = none;
}

std::string_view tl_alias(std::string_view id, TimeLinerProviderProfile profile) {
  if (id == "Autodesk.Navisworks.Timeliner.PrimaverP6")
    return "TimelinerDataSource_P6WebServices.Navisworks";
  if (id == "Autodesk.Navisworks.Timeliner.PrimaverP6.V7")
    return "TimelinerDataSource_P6WebServices7.Navisworks";
  if (profile == TimeLinerProviderProfile::freedom_2013) {
    if (id == "Autodesk.Navisworks.Timeliner.PrimaverP6.V8")
      return "TimelinerDataSource_P6WebServices8.Navisworks";
    if (id == "NWTLPrimevaraPM")
      return "TimelinerDataSource_PrimaveraPM.Navisworks";
    if (id == "MSProjectMPX")
      return "TimelinerDataSource_MSProjectMPX.Navisworks";
    if (id == "NwTlCSV")
      return "TimelinerDataSource_CSV.Navisworks";
  } else if (id == "Autodesk.Navisworks.Timeliner.PrimaverP6.V82") {
    return "TimelinerDataSource_P6WebServices82.Navisworks";
  }
  return {};
}
} // namespace

TimeLinerSourceInfo timeliner_source_info(const ProductData &data, Id block,
                                         Id item, TimeLinerProviderProfile profile,
                                         uint64_t max_fields) {
  using detail::require;
  using Status = TimeLinerFieldStatus;
  require(profile == TimeLinerProviderProfile::freedom_2013 ||
              profile == TimeLinerProviderProfile::manage_2026,
          "invalid TimeLiner provider profile");
  require(data.blocks.size() == data.chunks.size() && block < data.blocks.size(),
          "TimeLiner source block ID");
  const auto &b = data.blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  const auto kind = tl_element(data, block);
  const bool legacy = kind == "LcTlExternalLinksElement";
  require(b.status == ProductStatus::decoded && saved &&
              (legacy || kind == "LcTlTimelinerElement") &&
              bool(saved->legacy_timeliner) == legacy && item < saved->items.size(),
          "expected decoded TimeLiner source table");
  const auto &row = saved->items[item];
  const auto *v = std::get_if<TimeLinerDataSource>(&row.timeliner);
  require(v && row.complete && row.type == 60, "expected TimeLiner source");
  const auto &catalog = v->available_fields;
  const auto &fixed = v->field_mappings;
  const auto &user = v->user_fields;
  constexpr Id roles = static_cast<Id>(TimeLinerFieldRole::user);
  require(fixed.size() <= roles && catalog.size() < none &&
              user.size() < none - roles &&
              uint64_t(catalog.size()) + user.size() + roles <= max_fields,
          "TimeLiner field limit");
  TimeLinerSourceInfo out;
  out.provider_name = v->provider_name;
  out.provider_id = v->provider_id;
  const LegacyTimeLinerSource *old = nullptr;
  if (legacy) {
    const auto &table = *saved->legacy_timeliner;
    require(table.sources.size() == saved->items.size(),
            "TimeLiner source metadata count");
    old = &table.sources[item];
    if (v->provider_id == "NWTLProject2000.TimeLinerImpl") {
      out.migrated_project = true;
      out.provider_id = "MSProject";
      out.provider_name = "Microsoft Project 2000";
      out.provider_version = 1.0;
    }
    if (table.module_version.value_or(8) >= 3)
      out.provider_version = v->provider_version;
    if (auto alias = tl_alias(out.provider_id, profile); !alias.empty()) {
      out.provider_id = alias;
      out.mapped_alias = true;
    }
  } else if (data.version >= 224) {
    out.provider_version = v->provider_version;
  }

  TlNames ids;
  for (Id i = 0; i < catalog.size(); ++i)
    tl_add_name(ids, catalog[i].first, i);
  out.fields.reserve(roles + user.size());
  auto add = [&](TimeLinerFieldRole role, Id i, const auto &values, bool present) {
    auto &f = out.fields.emplace_back();
    f.role = role;
    if (!present)
      return;
    require(i < values.size(), "incomplete TimeLiner field mapping");
    f.slot = i;
    const auto &[id, name] = values[i];
    const auto match = ids.find(id);
    if (id.empty() || id.front() == '\0')
      f.status = Status::undefined;
    else if (catalog.empty())
      f.status = Status::no_catalog;
    else if (match == ids.end())
      f.status = Status::missing;
    else if (match->second == none)
      f.status = Status::ambiguous;
    else {
      f.status = Status::resolved;
      f.available = match->second;
      f.name_differs = catalog[f.available].second != name;
    }
  };
  for (Id i = 0; i < roles; ++i) {
    const bool present = old ? i < old->mapping_present.size() &&
                                   old->mapping_present[i]
                             : i < fixed.size();
    add(static_cast<TimeLinerFieldRole>(i), i, fixed, present);
  }
  for (Id i = 0; i < user.size(); ++i)
    add(TimeLinerFieldRole::user, i, user, true);
  return out;
}

LegacyTaskTiming legacy_timeliner_timing(const SavedItems &saved, Id item,
                                        uint32_t wire_version) {
  const auto &table = saved.legacy_timeliner;
  detail::require(table && table->tasks.size() == saved.items.size() &&
                      item < saved.items.size() && saved.items[item].complete &&
                      saved.items[item].type == 61,
                  "expected complete legacy TimeLiner task");
  const auto *t = std::get_if<TimeLinerTask>(&saved.items[item].timeliner);
  detail::require(t, "missing legacy TimeLiner task");
  LegacyTaskTiming result;
  result.saved_seconds = table->tasks[item].time;
  result.narrow = wire_version < 90;
  const auto [start, end] = t->actual_dates;
  result.both_present = start && end;
  // Compare the actual wire word, even if signed subtraction would overflow.
  const auto bits = static_cast<uint64_t>(end) - static_cast<uint64_t>(start);
  if (!((start < 0 && end > INT64_MAX + start) ||
        (start > 0 && end < INT64_MIN + start)))
    result.endpoint_difference = end - start;
  result.matches_word = result.narrow
      ? result.saved_seconds == static_cast<int32_t>(bits)
      : result.endpoint_difference == result.saved_seconds;
  return result;
}

namespace {
struct TlFolderSlots {
  using Key = std::pair<bool, std::string_view>;
  std::map<Key, TimeLinerDefinitionSlot> entries;
  Id count = 0;
  static Key key(bool null, std::string_view name) {
    // Wide-string equality distinguishes null from empty and stops at NUL.
    return {null, null ? std::string_view{} : name.substr(0, name.find('\0'))};
  }
  void add(const SavedItem &v, Id item) {
    auto [it, fresh] = entries.try_emplace(key(v.name_is_null, v.name),
                                          TimeLinerDefinitionSlot{count++, item});
    if (!fresh)
      it->second.duplicate = true;
  }
  TimeLinerDefinitionSlot find(bool null, std::string_view name) const {
    const auto it = entries.find(key(null, name));
    return it == entries.end() ? TimeLinerDefinitionSlot{} : it->second;
  }
};
int64_t tl_legacy_word(int64_t value, bool narrow, bool &changed) {
  if (!narrow)
    return value;
  const auto word = static_cast<int32_t>(value);
  changed |= word != value;
  return word;
}
} // namespace

LegacyTimeLinerProjection timeliner_legacy_projection(
    const ProductData &data, Id block, uint32_t version, uint64_t max_items,
    uint64_t max_locator_parts) {
  using detail::require;
  const auto &s = task_items(data, block);
  require(!s.legacy_timeliner && s.items.size() <= max_items &&
              s.items.size() < INT32_MAX,
          "expected modern TimeLiner data within limit");
  LegacyTimeLinerProjection out;
  TlFolderSlots types, sources;
  std::vector<Id> ancestors;
  Id roots = 0;
  const bool narrow = version < 85;
  for (Id i = 0; i < s.items.size(); ++i) {
    const auto &v = s.items[i];
    require(v.complete && (v.parent == none || v.parent < i),
            "invalid TimeLiner item order");
    if (v.parent == none) {
      require(v.type != 61, "TimeLiner task outside task folder");
      if (roots >= 1 && roots <= 3) {
        require(v.type == 4, "expected TimeLiner definition or task folder");
        if (roots == 1)
          out.type_folder = i;
        else if (roots == 2)
          out.source_folder = i;
        else
          out.task_folder = i;
      }
      ++roots;
      ancestors.clear();
      continue;
    }
    if (v.parent == out.type_folder) {
      require(roots == 2 && v.type == 62, "invalid TimeLiner task type slot");
      types.add(v, i);
      continue;
    }
    if (v.parent == out.source_folder) {
      const auto *source = std::get_if<TimeLinerDataSource>(&v.timeliner);
      require(roots == 3 && v.type == 60 && source && data.version >= 224,
              "invalid or unavailable TimeLiner source slot");
      sources.add(v, i);
      auto &link = out.sources.emplace_back();
      link.item = i;
      link.sync_time = tl_legacy_word(source->sync_time, narrow, link.narrowed);
      continue;
    }
    if (v.type != 61 && v.parent != out.task_folder &&
        s.items[v.parent].type != 61) {
      require(roots != 4 && v.type != 60 && v.type != 62,
              "misplaced TimeLiner definition or task");
      continue;
    }
    const auto *t = std::get_if<TimeLinerTask>(&v.timeliner);
    require(v.type == 61 && t && roots == 4, "unexpected TimeLiner task slot");
    while (!ancestors.empty() && out.tasks[ancestors.back()].item != v.parent)
      ancestors.pop_back();
    require(!ancestors.empty() || v.parent == out.task_folder,
            "expected TimeLiner task preorder");
    auto &row = out.tasks.emplace_back();
    row.item = i;
    row.id = static_cast<int32_t>(out.tasks.size());
    if (!ancestors.empty())
      row.parent_id = out.tasks[ancestors.back()].id;
    row.level = static_cast<int32_t>(ancestors.size());
    ancestors.push_back(static_cast<Id>(out.tasks.size() - 1));
    row.task_type = types.find(t->task_type_is_null, t->task_type);
    row.data_source = sources.find(t->data_source_is_null, t->data_source);
    row.source_root = !t->synchronization_id_is_null &&
        TlFolderSlots::key(false, t->synchronization_id).second == tl_root_id &&
        !t->data_source_is_null && !t->data_source.empty() &&
        t->data_source.front() != '\0';
    row.flag = !row.source_root;
    row.marker_collision = !v.name_is_null && !t->synchronization_id_is_null &&
        TlFolderSlots::key(false, v.name).second == "LcTlLinkRoot" &&
        TlFolderSlots::key(false, t->synchronization_id).second == "LcTlLinkRoot";
    auto endpoints = [](const auto &times, const auto &flags) {
      std::array<int64_t, 2> result{};
      for (size_t k = 0; k < 2; ++k)
        if (flags[0] && flags[k + 1] && times[k] > 0)
          result[k] = times[k];
      return result;
    };
    row.actual = endpoints(t->actual_dates, t->actual_flags);
    // Both inputs are nonnegative. Narrow only after computing the delta.
    row.seconds = tl_legacy_word(row.actual[1] - row.actual[0], version < 90,
                                 row.seconds_narrowed);
    auto write_dates = [&](auto &dates) {
      for (auto &d : dates)
        d = tl_legacy_word(d, narrow, row.dates_narrowed);
    };
    write_dates(row.actual);
    if (version >= 58) {
      row.planned = endpoints(t->planned_dates, t->planned_flags);
      write_dates(*row.planned);
    }
    row.implicit_selection = t->implicit_selection.has_value();
    if (!row.implicit_selection && t->find_selection) {
      if (version >= 81) {
        row.find_selection = true;
      } else {
        const auto locator =
            parse_selection_locator(t->find_selection->locator, max_locator_parts);
        for (const auto &path : locator.paths)
          max_locator_parts -= 1 + path.parts.size();
        if (locator.paths.size() == 1) {
          const auto &path = locator.paths.front();
          if (path.root == "lcop_selection_set_tree" && path.parts.size() == 1)
            row.selection_set = path.parts.front();
        }
      }
    }
  }
  require(out.task_folder != none, "missing TimeLiner task folder");
  return out;
}

static TimeLinerSourceTree tl_source_tree(const ProductData &data, Id block,
                                         uint64_t max_items,
                                         const SavedItems &saved, bool candidate) {
  using detail::require;
  using Status = LegacyTimeLinerLinkStatus;
  const auto &items = saved.items;
  const bool legacy = bool(saved.legacy_timeliner);
  auto [links, row, count] = task_rows(data, block, saved, max_items, candidate);
  TimeLinerSourceTree tree;
  auto &nodes = tree.nodes;
  nodes.resize(count);
  TlNames names;
  if (!legacy)
    for (Id i = 0; i < items.size(); ++i)
      if (items[i].type == 60 && !items[i].name_is_null)
        tl_add_name(names, items[i].name, i);
  std::map<Id, Id> roots;
  for (Id i = 0; i < items.size(); ++i) {
    if (row[i] == none)
      continue;
    auto &n = nodes[row[i]];
    n.item = i;
    const auto &v = items[i];
    const auto &t = std::get<TimeLinerTask>(v.timeliner);
    if (!legacy) {
      if (v.parent != none && row[v.parent] != none) {
        n.parent = row[v.parent];
        n.stored_parent = Status::resolved;
      }
      if (!t.data_source_is_null && !t.data_source.empty() &&
          t.data_source.front() != '\0') {
        n.name_candidate = true;
        const auto found = names.find(t.data_source);
        if (found == names.end())
          n.source = {Status::missing, block};
        else if (found->second == none)
          n.source = {Status::ambiguous, block};
        else
          n.source = {Status::resolved, block, found->second};
      }
      if (t.is_data_source_root())
        n.source_root = row[i];
      continue;
    }
    n.stored_parent = links[i].parent.status;
    if (n.stored_parent == Status::resolved)
      n.parent = links[i].parent.index;
    n.source = links[i].data_source;
    const bool marker = legacy_marker(v, t);
    n.linked = n.source.status == Status::resolved &&
               !t.synchronization_id.empty() &&
               t.synchronization_id.front() != '\0' && named_source(data, n.source);
    n.unlinked_root = marker && !n.linked &&
                      (n.source.status == Status::absent ||
                       n.source.status == Status::resolved);
    if (n.linked && (marker || t.synchronization_id == tl_root_id)) {
      n.source_root = i;
      if (n.stored_parent == Status::absent) {
        auto [it, inserted] = roots.try_emplace(n.source.index, i);
        if (!inserted)
          n.duplicate_root = nodes[it->second].duplicate_root = true;
      }
    }
  }

  // Retain existing sibling order, including forward parent references.
  std::vector<Id> tail(count, none);
  Id last_root = none;
  auto append = [&](Id i, Id parent) {
    Id &last = parent == none ? last_root : tail[parent];
    if (last != none)
      nodes[last].next_sibling = i;
    else if (parent == none)
      tree.first_root = i;
    else
      nodes[parent].first_child = i;
    nodes[i].parent = parent;
    last = i;
  };
  for (Id i = 0; i < count; ++i)
    if (nodes[i].parent != none)
      append(i, nodes[i].parent);

  // A single scoped legacy table supplies the source slots. Never collapse
  // distinct slots with identical labels. Moved tasks follow saved children.
  for (Id i = 0; i < count; ++i) {
    if (nodes[i].parent != none)
      continue;
    if (!legacy || !nodes[i].linked || nodes[i].source_root != none ||
        nodes[i].stored_parent != Status::absent) {
      append(i, none);
      continue;
    }
    const auto source = nodes[i].source;
    const Id next = static_cast<Id>(nodes.size());
    auto [it, inserted] = roots.try_emplace(source.index, next);
    if (inserted) {
      require(next < max_items && next < none - 1, "TimeLiner generated root limit");
      auto &root = nodes.emplace_back();
      root.source = source;
      root.linked = true;
      root.source_root = next;
      tail.push_back(none);
      append(next, none);
    }
    append(i, it->second);
  }

  // Walk the projected forest without recursion. An unlinked subtree loses
  // synchronization first, so its nested markers keep their names and sources.
  for (Id i = tree.first_root; i != none;) {
    auto &n = nodes[i];
    const auto *p = n.parent == none ? nullptr : &nodes[n.parent];
    const Id ancestor = p ? p->source_root : none;
    if (legacy && (n.unlinked_root || (p && p->clears_sync && !p->clears_name))) {
      n.clears_sync = true;
      n.source_root = none;
    } else if (legacy && ancestor != none && n.item != none &&
               (n.source_root == i ||
                std::get<TimeLinerTask>(items[n.item].timeliner)
                        .synchronization_id == tl_root_id)) {
      n.clears_sync = n.clears_source = n.clears_name = true;
      n.source_root = ancestor;
    } else if (n.source_root == none) {
      n.source_root = ancestor;
    }
    if (n.first_child != none) {
      i = n.first_child;
    } else {
      while (i != none && nodes[i].next_sibling == none)
        i = nodes[i].parent;
      if (i != none)
        i = nodes[i].next_sibling;
    }
  }
  return tree;
}

TimeLinerSourceTree timeliner_source_tree(const ProductData &data, Id block,
                                          uint64_t max_items) {
  return tl_source_tree(data, block, max_items, task_items(data, block), false);
}

namespace {
std::optional<Id> csv_position(std::string_view id) {
  auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
  while (!id.empty() && space(id.front()))
    id.remove_prefix(1);
  while (!id.empty() && space(id.back()))
    id.remove_suffix(1);
  if (id.starts_with('+'))
    id.remove_prefix(1);
  if (id.empty())
    return {};
  Id value = 0;
  for (char c : id) {
    if (c < '0' || c > '9')
      return {};
    const Id digit = static_cast<Id>(c - '0');
    if (value > (static_cast<Id>(INT32_MAX) - digit) / 10)
      return {};
    value = value * 10 + digit;
  }
  return value;
}
} // namespace
std::optional<TimeLinerCsvMapping>
timeliner_csv_mapping(const TimeLinerDataSource &source) {
  if (!source.csv)
    return {};
  using Status = TimeLinerCsvColumnStatus;
  const auto &fields = source.csv->fields;
  const auto &catalog = source.available_fields;
  auto column = [&](Id label, Id id) {
    TimeLinerCsvColumn out;
    out.label_slot = label;
    out.id_slot = id;
    if (fields[id].empty())
      return out;
    const auto position = csv_position(fields[id]);
    if (!position) {
      out.status = Status::invalid_index;
      return out;
    }
    out.position = *position;
    if (catalog.empty())
      out.status = Status::no_catalog;
    else if (out.position >= catalog.size())
      out.status = Status::out_of_range;
    else {
      out.status = Status::resolved;
      out.available = out.position;
      const auto &[key, name] = catalog[out.available];
      out.label_differs = fields[label] != name;
      out.id_differs = fields[id] != key;
    }
    return out;
  };
  return TimeLinerCsvMapping{column(0, 2), column(1, 3)};
}

namespace {
template <class T>
LegacyTimeLinerLink tl_block(const ProductData &data, Id block,
                             std::string_view kind) {
  using Status = LegacyTimeLinerLinkStatus;
  LegacyTimeLinerLink out{Status::missing};
  const auto scope = namespace_of(data.chunks[block].name);
  detail::require(data.blocks.size() < none, "TimeLiner block limit");
  for (Id b = 0; b < data.blocks.size(); ++b) {
    if (tl_element(data, b) != kind || namespace_of(data.chunks[b].name) != scope)
      continue;
    if (out.block != none)
      return {Status::ambiguous};
    out.block = b;
  }
  if (out.block != none) {
    const auto &b = data.blocks[out.block];
    out.status = b.status == ProductStatus::decoded && std::holds_alternative<T>(b.value)
                     ? Status::resolved : Status::unavailable;
  }
  return out;
}

TimeLinerUserColumns tl_user_columns(const ProductData &data, Id block,
                                    uint64_t max_items) {
  TimeLinerUserColumns out;
  const auto link = tl_block<TimeLinerGui>(data, block, "LcTlGUISettingsElement");
  out.block = link.block;
  out.status = link.status;
  if (link.status != LegacyTimeLinerLinkStatus::resolved)
    return out;
  const auto *gui = &std::get<TimeLinerGui>(data.blocks[link.block].value);
  detail::require(gui->columns.size() < none && gui->columns.size() <= max_items,
                  "TimeLiner user column limit");
  for (Id i = 0; i < gui->columns.size(); ++i) {
    const int32_t key = gui->columns[i].second;
    if (key < 0 || static_cast<size_t>(key) >= out.slots.size()) {
      ++out.unknown_rows;
      continue;
    }
    auto &column = out.slots[static_cast<size_t>(key)];
    if (column.row == none)
      column.row = i;
    else
      column.duplicate = true;
  }
  return out;
}
} // namespace

static TimeLinerSourceReport tl_report(const ProductData &data, Id block,
                                      uint64_t max_items,
                                      const SavedItems &saved, bool candidate) {
  TimeLinerSourceReport report;
  report.tree = tl_source_tree(data, block, max_items, saved, candidate);
  report.user_columns = tl_user_columns(data, block, max_items);
  const auto &legacy = saved.legacy_timeliner;
  const bool has_animation = !legacy ||
      (data.version >= 95 && legacy->module_version.value_or(8) >= 5);
  const auto &nodes = report.tree.nodes;
  auto &rows = report.summaries;
  rows.resize(nodes.size());
  // Postorder in projected sibling order. Generated roots may have a higher
  // array index than their children, and old parent IDs can point forward.
  for (Id i = report.tree.first_root; i != none;) {
    const auto &n = nodes[i];
    auto &v = rows[i];
    if (n.item == none) {
      v.schedule.actual.enabled = v.schedule.planned.enabled = true;
    } else {
      const auto &t = std::get<TimeLinerTask>(saved.items[n.item].timeliner);
      if (has_animation)
        v.animation_code = t.animation_behavior;
      tl_begin_summary(v.schedule, v.costs, saved, n.item,
                       n.first_child != none);
    }
    if (n.first_child != none) {
      i = n.first_child;
      continue;
    }
    while (i != none) {
      const auto &node = nodes[i];
      tl_end_summary(rows[i], node.first_child != none,
                     node.parent == none ? nullptr : &rows[node.parent]);
      if (node.next_sibling != none) {
        i = node.next_sibling;
        break;
      }
      i = node.parent;
    }
  }
  return report;
}

TimeLinerSourceReport timeliner_source_report(const ProductData &data, Id block,
                                              uint64_t max_items) {
  return tl_report(data, block, max_items, task_items(data, block), false);
}

TimeLinerSourceReport legacy_timeliner_candidate_report(
    const ProductData &data, Id block, LegacyTaskLayout layout,
    uint64_t max_items) {
  return tl_report(data, block, max_items, tl_candidate(data, block, layout), true);
}

namespace {
template <class Visit>
void tl_visit(const TimeLinerSourceTree &tree, const SavedItems &saved, Visit visit) {
  const auto &nodes = tree.nodes;
  // Iterate projected siblings, since a generated root may follow its children
  // in storage. The first disabled ancestor suppresses the entire subtree.
  Id disabled = none;
  for (Id i = tree.first_root; i != none;) {
    const auto &n = nodes[i];
    const auto *task = n.item == none ? nullptr :
        &std::get<TimeLinerTask>(saved.items[n.item].timeliner);
    if (disabled == none && task && !task->enabled)
      disabled = i;
    visit(i, task, disabled == none);
    if (n.first_child != none) {
      i = n.first_child;
      continue;
    }
    while (i != none) {
      if (disabled == i)
        disabled = none;
      if (nodes[i].next_sibling != none) {
        i = nodes[i].next_sibling;
        break;
      }
      i = nodes[i].parent;
    }
  }
}

using Endpoint = TimeLinerEndpoint;
using Milestone = TimeLinerMilestoneKind;

std::optional<int64_t> tl_delta(int64_t value, int64_t origin) {
  if ((origin < 0 && value > INT64_MAX + origin) ||
      (origin > 0 && value < INT64_MIN + origin))
    return {};
  return value - origin;
}

template <class Emit>
bool task_milestones(const TimeLinerSchedule &s, TimeLinerView view,
                     bool simple, Emit emit) {
  using V = TimeLinerView;
  using S = TimeLinerTaskStatus;
  const auto &a = s.actual;
  const auto &p = s.planned;
  const bool actual = a.enabled && a.start && a.end;
  const bool planned = p.enabled && p.start && p.end;
  const bool both = view == V::actual_vs_planned;
  const bool use_actual = (both || view == V::actual ||
                           view == V::actual_difference) && actual;
  const bool use_planned = (both || view == V::planned ||
                            view == V::planned_difference) && planned;
  if (!use_actual && !use_planned)
    return false;

  const bool start_a = use_actual && (!use_planned || *a.start < *p.start);
  const bool end_a = use_actual && (!use_planned || *a.end > *p.end);
  emit(Milestone::start, start_a ? Endpoint::actual_start : Endpoint::planned_start,
       start_a ? *a.start : *p.start);

  // Status uses the four presence flags independently of the switches
  // above. Difference views can use dates on the opposite, disabled side.
  const bool diff_a = view == V::actual_difference;
  const bool diff_p = view == V::planned_difference;
  if (diff_a || diff_p || (both && !simple)) {
    const auto status = s.status();
    auto extra = [&](Endpoint which, bool second = false) {
      const auto &v = which == Endpoint::actual_start ? a.start
                      : which == Endpoint::actual_end ? a.end
                      : which == Endpoint::planned_start ? p.start : p.end;
      emit(second ? Milestone::extra_end : Milestone::extra_start, which, *v);
    };
    switch (status) {
    case S::early_start_late_finish:
      if (!diff_p) {
        extra(Endpoint::planned_start);
        extra(Endpoint::planned_end, true);
      }
      break;
    case S::late_start_early_finish:
      if (!diff_a) {
        extra(Endpoint::actual_start);
        extra(Endpoint::actual_end, true);
      }
      break;
    case S::early_start:
    case S::both_early:
      if (!diff_p)
        extra(Endpoint::planned_start);
      if (status == S::both_early && !diff_a)
        extra(Endpoint::actual_end, both);
      break;
    case S::late_finish:
    case S::both_late:
      if (status == S::both_late && !diff_a)
        extra(Endpoint::actual_start);
      if (!diff_p)
        extra(Endpoint::planned_end, both && status == S::both_late);
      break;
    case S::early_finish:
      if (!diff_a)
        extra(Endpoint::actual_end);
      break;
    case S::late_start:
      if (!diff_a)
        extra(Endpoint::actual_start);
      break;
    default:
      break;
    }
  }
  emit(Milestone::end, end_a ? Endpoint::actual_end : Endpoint::planned_end,
       end_a ? *a.end : *p.end);
  return true;
}
} // namespace

namespace {
TimeLinerPlayback tl_playback(const ProductData &data, Id block,
                             TimeLinerPlaybackOptions options,
                             bool keep_undated_windows,
                             const SavedItems &saved, bool candidate) {
  using detail::require;
  using L = LegacyTimeLinerLinkStatus;
  using State = TimeLinerPlaybackStatus;
  using Mode = TimeLinerPlaybackMode;
  using V = TimeLinerView;
  require(options.mode == Mode::detailed || options.mode == Mode::simple_comparison ||
              options.mode == Mode::clash, "invalid TimeLiner playback mode");
  TimeLinerPlayback out;
  out.source = tl_report(data, block, options.max_items, saved, candidate);
  out.clock = tl_block<TimeLinerClock>(data, block, "LcTlSimulateTimeElement");
  if (out.clock.status == L::resolved)
    out.saved_time = std::get<TimeLinerClock>(data.blocks[out.clock.block].value).time;
  out.settings = tl_block<TimeLinerSimulation>(data, block, "LcTlSimulateDurationElement");
  if (out.settings.status != L::resolved)
    return out;
  const auto &record =
      std::get<TimeLinerSimulation>(data.blocks[out.settings.block].value);
  const auto settings = record.settings();
  out.date_override = settings.override_dates.value_or(false);
  out.show_tasks_in_interval = settings.show_tasks_in_interval.value_or(false);
  out.view = settings.view;
  if (record.wire_version < 56 || record.module_version.value_or(8) < 7)
    out.view = V::actual;
  if (!out.view) {
    out.status = State::unknown_view;
    return out;
  }
  const bool planned = *out.view != V::actual && *out.view != V::actual_difference;
  if (options.mode == Mode::clash)
    out.view = planned ? V::planned : V::actual;
  const auto &tree = out.source.tree;
  auto &events = out.milestones;
  auto emit = [&](Id node, Milestone kind, Endpoint endpoint, int64_t time) {
    require(events.size() < options.max_milestones && events.size() < none,
            "TimeLiner milestone limit");
    events.push_back({node, kind, endpoint, time});
    if (!out.start || time < *out.start)
      out.start = time;
    if (!out.end || time > *out.end)
      out.end = time;
  };

  tl_visit(tree, saved, [&](Id i, const TimeLinerTask *task, bool active) {
    const auto &summary = out.source.summaries[i];
    if (!active) {
      ++out.inactive_nodes;
    } else {
      const auto &s = summary.schedule;
      if (!task_milestones(s, *out.view, options.mode == Mode::simple_comparison,
                           [&](Milestone kind, Endpoint end, int64_t time) {
                             emit(i, kind, end, time);
                           }))
        ++out.undated_nodes;
      // Linked animation and script paths use date presence, not the
      // actual/planned enable flag. Comparison mode selects planned dates.
      const auto &dates = planned ? s.planned : s.actual;
      if (task && summary.animation_code && dates.start && dates.end) {
        const bool animation = !task->animation_path_nulls[1];
        const bool script = !task->script_path_nulls[1];
        if (animation || script)
          out.windows.push_back({i, planned, animation, script, *dates.start, *dates.end});
      }
    }
  });
  if (events.empty()) {
    out.status = State::no_dated_tasks;
    if (!keep_undated_windows)
      out.windows.clear();
    return out;
  }
  if (out.date_override) {
    out.start = settings.start_time;
    out.end = settings.end_time;
  }
  return out;
}

void tl_clip(TimeLinerPlayback &out, const TimeLinerSimulationSettings &settings) {
  using State = TimeLinerPlaybackStatus;
  auto &events = out.milestones;
  out.span_seconds = tl_delta(*out.end, *out.start);
  if (*out.start > *out.end || !out.span_seconds) {
    out.status = *out.start > *out.end ? State::inverted_dates : State::span_overflow;
    out.span_seconds.reset();
    events.clear();
    out.windows.clear();
    return;
  }
  out.status = State::ready;
  out.step_seconds = settings.step_seconds(out.span_seconds);
  if (out.saved_time)
    out.current_time = *out.saved_time < *out.start || *out.saved_time > *out.end
                           ? *out.start : *out.saved_time;
  auto last = events.begin();
  for (auto event : events) {
    if (event.time > *out.end)
      continue;
    event.offset_seconds = std::max(*out.start, event.time) - *out.start;
    *last++ = event;
  }
  out.omitted_after_end = static_cast<Id>(events.end() - last);
  events.erase(last, events.end());
  std::stable_sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
    return a.offset_seconds < b.offset_seconds;
  });
  auto &windows = out.windows;
  auto end = windows.begin();
  for (auto w : windows) {
    const auto start = tl_delta(w.start_offset, *out.start);
    const auto finish = tl_delta(w.end_offset, *out.start);
    if (!start || !finish)
      continue;
    w.start_offset = *start;
    w.end_offset = *finish;
    *end++ = w;
  }
  out.window_overflows = static_cast<Id>(windows.end() - end);
  windows.erase(end, windows.end());
}

void tl_finish(const ProductData &data, TimeLinerPlayback &out) {
  if (!out.start)
    return;
  const auto &record = std::get<TimeLinerSimulation>(data.blocks[out.settings.block].value);
  tl_clip(out, record.settings());
}
} // namespace

TimeLinerPlayback timeliner_playback(const ProductData &data, Id block,
                                     TimeLinerPlaybackOptions options) {
  auto out = tl_playback(data, block, options, false, task_items(data, block), false);
  tl_finish(data, out);
  return out;
}

TimeLinerPlayback legacy_timeliner_candidate_playback(
    const ProductData &data, Id block, LegacyTaskLayout layout,
    TimeLinerPlaybackOptions options) {
  auto out = tl_playback(data, block, options, false,
                         tl_candidate(data, block, layout), true);
  tl_finish(data, out);
  return out;
}

namespace {
using Slot = TimeLinerStateSlot;
using EventKind = TimeLinerEventKind;
using Link = LegacyTimeLinerLink;
using LinkStatus = LegacyTimeLinerLinkStatus;

// Indexed by TimeLinerTaskStatus (0..12). The first slot is the start,
// followed by the two possible changes. End always uses the end state.
Slot tl_slot(TimeLinerView view, TimeLinerTaskStatus status, Milestone kind,
             TimeLinerPlaybackMode mode) {
  using V = TimeLinerView;
  constexpr auto S = Slot::start, U = Slot::underrun, O = Slot::overrun;
  if (kind == Milestone::end)
    return Slot::end;
  if (view == V::actual || view == V::planned)
    return S;
  if (view == V::actual_vs_planned && mode == TimeLinerPlaybackMode::simple_comparison)
    return status == TimeLinerTaskStatus::on_schedule ? S : U;
  struct States {
    Slot start, extra = S, last = S;
  };
  static constexpr States actual[] = {
      {S}, {U}, {O}, {U,S,O}, {S}, {U}, {S,O}, {U}, {S,O}, {U}, {S}, {S}, {S}};
  static constexpr States planned[] = {
      {S}, {U}, {O}, {S}, {O,S,U}, {S}, {S}, {S,U}, {O}, {S}, {O}, {S,U}, {O}};
  static constexpr States both[] = {
      {S}, {U}, {O}, {U,S,O}, {O,S,U}, {U}, {S,O}, {U,S,U}, {O,S,O},
      {U}, {O}, {S,U}, {O}};
  auto index = static_cast<uint32_t>(status);
  detail::require(index < std::size(both), "invalid dated task status");
  const auto &row = (view == V::actual_difference ? actual :
                     view == V::planned_difference ? planned : both)[index];
  return kind == Milestone::start ? row.start :
         kind == Milestone::extra_start ? row.extra : row.last;
}

struct TlDefinitions {
  const ProductData &data;
  Id block;
  const SavedItems &saved;
  std::map<std::string_view, std::pair<Id, bool>, std::less<>> types;
  TlNames appearances;
  TimeLinerEventReport &out;
  uint64_t &left;
  uint64_t max_items;
  std::optional<SelectionSetIndex> index;
  std::map<std::pair<bool, std::string_view>, Id> locators;
  bool complete_palette = false;
  LegacyTableTarget legacy_types, legacy_appearances;
  Link model_default{LinkStatus::missing};

  void add_type(std::string_view name, Id slot) {
    auto [it, fresh] = types.try_emplace(name, slot, false);
    if (!fresh)
      it->second.second = true;
  }
  void add_color(Link source, std::string_view name, TimeLinerAppearance value) {
    detail::require(left && out.palette.size() < none - 1,
                    "TimeLiner palette limit");
    --left;
    Id slot = static_cast<Id>(out.palette.size());
    auto &entry = out.palette.emplace_back();
    entry.source = source;
    entry.value = value;
    if (!name.empty()) {
      auto [it, fresh] = appearances.try_emplace(name, slot);
      entry.first = it->second;
      if (!fresh)
        entry.duplicate_name = out.palette[entry.first].duplicate_name = true;
    }
  }
  TlDefinitions(const ProductData &d, Id b, const SavedItems &s,
                TimeLinerEventReport &report, uint64_t &budget, uint64_t limit)
      : data(d), block(b), saved(s), out(report), left(budget), max_items(limit) {
    if (saved.legacy_timeliner) {
      const auto scope = namespace_of(data.chunks[b].name);
      for (Id i = 0; i < data.blocks.size(); ++i) {
        if (namespace_of(data.chunks[i].name) != scope)
          continue;
        auto kind = tl_element(data, i);
        if (kind == "LcTlTaskTypeDefinitionsElement")
          legacy_types.add(data, i, kind);
        if (kind == "LcTlAppearanceDefinitionsElement")
          legacy_appearances.add(data, i, kind);
      }
      if (legacy_appearances.status == LinkStatus::resolved) {
        detail::require(legacy_appearances.size < none && legacy_appearances.size <= limit,
                        "TimeLiner appearance limit");
        const auto owner = legacy_appearances.block;
        const auto &rows = definitions({LinkStatus::resolved, owner}).appearances;
        for (Id i = 0; i < rows.size(); ++i)
          add_color({LinkStatus::resolved, owner, i}, rows[i].name, rows[i].normalized());
      }
      model_default = tl_block<LegacyTimeLinerDefinitions>(
          data, b, "LcTlDefaultStatusElement");
      if (model_default.status == LinkStatus::resolved &&
          !definitions(model_default).default_status)
        model_default.status = LinkStatus::unavailable;
      return;
    }
    // The first two top-level folders hold appearances and task types.
    Id folders[2] = {none, none}, root = 0;
    for (Id i = 0; i < s.items.size(); ++i) {
      const auto &v = s.items[i];
      if (!s.in_loaded_list(v))
        continue;
      if (v.parent == none) {
        if (root < 2 && v.type == 4)
          folders[root] = i;
        if (root == 4 && v.type == 64)
          model_default = {LinkStatus::resolved, b, i};
        if (root == 0)
          complete_palette = v.type == 4;
        ++root;
      } else if (v.parent == folders[0]) {
        auto *color = std::get_if<TimeLinerAppearance>(&v.timeliner);
        if (v.type != 63 || !color) {
          // A mixed folder cannot be compacted into reliable viewer slots.
          complete_palette = false;
          continue;
        }
        add_color({LinkStatus::resolved, b, i},
                  v.name_is_null ? std::string_view{} : std::string_view(v.name),
                  *color);
      } else if (v.parent == folders[1] && v.type == 62 && !v.name_is_null)
        add_type(v.name, i);
    }
  }

  const LegacyTimeLinerDefinitions &definitions(Link link) const {
    return std::get<LegacyTimeLinerDefinitions>(data.blocks[link.block].value);
  }
  Id locate(std::string_view text, bool literal) {
    auto key = std::pair{literal, text};
    if (auto it = locators.find(key); it != locators.end())
      return it->second;
    detail::require(left && out.selections.size() < none,
                    "TimeLiner locator limit");
    --left;
    SelectionLocator locator;
    if (literal) {
      // Pre-81 names are one component, even if they contain separators.
      locator.paths.push_back({"lcop_selection_set_tree", {std::string(text)}});
    } else {
      locator = parse_selection_locator(text, left);
    }
    for (const auto &path : locator.paths) {
      detail::require(left > path.parts.size(), "TimeLiner locator part limit");
      left -= 1 + path.parts.size();
    }
    Id id = static_cast<Id>(out.selections.size());
    if (locator.select_all)
      out.selections.push_back({true, {}});
    else {
      if (!index)
        index.emplace(data, max_items);
      out.selections.push_back(index->resolve(data.chunks[block].name, locator));
    }
    locators.emplace(key, id);
    return id;
  }
  void selection(TimeLinerEventTask &row, Id item, const TimeLinerTask &t) {
    using K = TimeLinerSelectionKind;
    using F = TimeLinerSelectionForm;
    if (t.implicit_selection) {
      row.selection = K::implicit;
      const auto &v = *t.implicit_selection;
      if (saved.items[item].legacy_selection)
        row.form = F::nw3;
      else if (v.kind == 0)
        row.form = F::explicit_paths;
      else if (saved.legacy_timeliner && v.conditions.empty())
        row.form = F::legacy_cache;
      else if (v.kind == 2)
        row.form = F::zones;
      else if (v.kind == 1) {
        row.form = F::search;
        if (!v.locator.empty())
          row.locator = locate(v.locator, false);
      }
    } else if (t.find_selection) {
      row.selection = K::find;
      const auto &v = *t.find_selection;
      row.form = v.locator.empty() ? F::explicit_paths : F::locator;
      if (!v.locator.empty())
        row.locator = locate(v.locator, false);
    } else if (saved.legacy_timeliner) {
      const auto &v = saved.legacy_timeliner->tasks[item];
      if (v.selection_set && !v.selection_set_is_null && !v.selection_set->empty()) {
        row.selection = K::legacy_name;
        row.form = F::locator;
        row.locator = locate(*v.selection_set, true);
      }
    }
  }
  TimeLinerEventTask task(Id item) {
    TimeLinerEventTask row;
    if (item == none)
      return row;
    const auto &t = std::get<TimeLinerTask>(saved.items[item].timeliner);
    selection(row, item, t);
    if (saved.legacy_timeliner) {
      // Conversion makes child names unique before translating saved slots.
      const auto &v = saved.legacy_timeliner->tasks[item];
      row.task_type = legacy_types.at(v.task_type_index);
    } else if (!t.task_type_is_null && !t.task_type.empty()) {
      row.task_type = {LinkStatus::missing, block};
      if (auto it = types.find(t.task_type); it != types.end()) {
        row.task_type = {LinkStatus::resolved, block, it->second.first};
        row.duplicate_type = it->second.second;
      }
    }
    return row;
  }

  TimeLinerEventState state(Link link, Slot slot) const {
    TimeLinerEventState row;
    row.requested = row.effective = slot;
    if (slot != Slot::model_default &&
        (link.status == LinkStatus::absent || link.status == LinkStatus::missing)) {
      row.default_type = true;
      row.mode = 0;
    } else if (link.status != LinkStatus::resolved)
      return row;
    auto read = [&](Slot which) {
      if (row.default_type)
        return;
      auto i = static_cast<size_t>(which);
      if (saved.legacy_timeliner) {
        const auto &defs = definitions(link);
        const LegacyTimeLinerState *v;
        if (which == Slot::model_default)
          v = &*defs.default_status;
        else {
          const auto &states = defs.task_types[link.index].states;
          if (i >= states.size()) {
            // The legacy reader initializes omitted slots to the canonical
            // inactive state before reading the version-dependent tail.
            // Preserve missing entries in malformed newer rows as unknown.
            if ((data.version < 56 && states.size() == 2 && i < 5) ||
                (data.version >= 56 && data.version < 85 &&
                 states.size() == 4 && i == 4))
              row.mode = 0;
            return;
          }
          v = &states[i];
        }
        row.mode = v->appearance_mode();
        if (row.mode == 3) {
          row.appearance = legacy_appearances.at(v->parameters[2]);
          // Legacy conversion assigns unique names in original slot order.
          if (row.appearance.status == LinkStatus::resolved)
            row.viewer_index = row.appearance.index + 1;
        }
      } else {
        const auto &raw = saved.items[link.index].timeliner;
        detail::require(which == Slot::model_default
                            ? std::holds_alternative<TimeLinerStatus>(raw)
                            : std::holds_alternative<TimeLinerTaskType>(raw),
                        "invalid TimeLiner state definition");
        const auto &v = which == Slot::model_default
            ? std::get<TimeLinerStatus>(raw)
            : std::get<TimeLinerTaskType>(raw).states[i];
        row.mode = v.mode;
        if (v.mode == 3 && !v.appearance_is_null && !v.appearance.empty()) {
          auto it = appearances.find(v.appearance);
          if (it == appearances.end()) {
            row.appearance = {LinkStatus::missing, block};
            if (complete_palette)
              row.viewer_index = 0;
          } else {
            const auto &entry = out.palette[it->second];
            row.appearance = entry.duplicate_name
                ? Link{LinkStatus::ambiguous, block} : entry.source;
            if (complete_palette)
              row.viewer_index = it->second + 1;
          }
        }
      }
    };
    read(slot);
    if (row.mode == 0 && (slot == Slot::underrun || slot == Slot::overrun)) {
      row.effective = slot == Slot::underrun ? Slot::start : Slot::end;
      read(row.effective);
    }
    if (row.mode == 1)
      row.viewer_index = 0;
    return row;
  }
};

// Keep occurrence identity even when multiple task slots share one target.
struct TlEvents {
  const ProductData &data;
  const TimeLinerEventOptions &options;
  TimeLinerEventReport &out;
  uint64_t left;
  std::optional<SavedItemPathIndex> paths;
  std::map<Id, std::vector<AnimationItemInfo>> animations;
  std::map<std::pair<Id, Id>, SavedItemPathResult> action_paths;

  void consume(size_t size) {
    detail::require(left && size < none, "TimeLiner event record limit");
    --left;
  }
  TimeLinerEvent &append(EventKind kind, Id node, double offset) {
    consume(out.events.size());
    auto &e = out.events.emplace_back();
    e.kind = kind;
    e.node = node;
    e.offset_seconds = offset;
    return e;
  }
  void animator(Id binding, Id action, double offset) {
    if (offset < 0 || offset > static_cast<double>(*out.playback.span_seconds)) {
      ++out.outside_range;
      return;
    }
    auto window = out.bindings[binding].window;
    auto &e = append(EventKind::animator, out.playback.windows[window].node, offset);
    e.binding = binding;
    e.action = action;
  }
  SavedItemPathResult resolve(Id block, const std::pair<std::string, std::string> &path,
                              std::array<bool, 2> nulls) {
    if (nulls[0] || nulls[1] || path.first.empty())
      return {};
    if (!paths)
      paths.emplace(data, options.playback.max_items);
    return paths->resolve(data.chunks[block].name, path.first, path.second, options.paths);
  }

  SavedItemPathResult animation_path(Id block, const AnimationPlayRecord &play) {
    if (play.animation_path_nulls[1])
      return {};
    if (!paths)
      paths.emplace(data, options.playback.max_items);
    return animator_play_target(*paths, data.chunks[block].name, play, options.paths);
  }
  SavedItemPathResult stop_path(Id block, const AnimationPathRecord &stop) {
    if (!paths)
      paths.emplace(data, options.playback.max_items);
    return paths->resolve(data.chunks[block].name, "LcAnSavedAnimationsElement",
                          stop.item_path_nulls[1] ? std::string_view{} :
                              std::string_view(stop.item_path.second), options.paths);
  }

  void script(Id binding, const SavedItems &saved, const SavedScript &script,
              double time) {
    using A = TimeLinerActionStatus;
    using K = AnimationObjectKind;
    auto block = out.bindings[binding].target.block;
    detail::require(script.actions.size() < none && script.actions.size() <= left,
                    "TimeLiner script action limit");
    for (Id i = 0; i < script.actions.size(); ++i) {
      auto id = script.actions[i];
      consume(out.actions.size());
      auto &row = out.actions.emplace_back();
      row.binding = binding;
      row.slot = i;
      row.object = id;
      if (std::isfinite(time))
        row.offset_seconds = time;
      if (id == none || id >= saved.objects.objects.size())
        continue;
      const auto *a = animation_object(saved.objects, id);
      if (!a)
        continue;
      switch (a->kind) {
      case K::pause: {
        const auto *delay = std::get_if<AnimationTimeRecord>(&a->value);
        if (!delay)
          continue;
        time += delay->delay;
        row.status = std::isfinite(time) ? A::pause : A::invalid_time;
        continue;
      }
      case K::set_variable:
      case K::store_property:
      case K::load_model:
        row.status = A::no_event;
        continue;
      case K::play_animation:
      case K::stop_animation:
      case K::show_viewpoint: {
        auto [it, inserted] = action_paths.try_emplace(std::pair{block, id});
        if (inserted) {
          if (auto p = std::get_if<AnimationPlayRecord>(&a->value))
            it->second = animation_path(block, *p);
          else if (auto p = std::get_if<AnimationPathRecord>(&a->value))
            it->second = a->kind == K::stop_animation
                ? stop_path(block, *p)
                : resolve(block, p->item_path, p->item_path_nulls);
        }
        row.target = it->second;
        if (a->kind == K::play_animation &&
            row.target.status != SavedItemPathStatus::resolved &&
            row.target.status != SavedItemPathStatus::element_root) {
          row.status = A::missing_target;
          continue;
        }
        break;
      }
      case K::message:
        break;
      default:
        continue;
      }
      row.status = row.offset_seconds ? A::event : A::invalid_time;
      if (row.offset_seconds)
        animator(binding, static_cast<Id>(out.actions.size() - 1), time);
    }
  }

  void bind(Id block, Id window, const TimeLinerTask &task, bool animation) {
    using B = TimeLinerBindingStatus;
    using Behavior = TimeLinerAnimationBehavior;
    const auto &w = out.playback.windows[window];
    consume(out.bindings.size());
    auto id = static_cast<Id>(out.bindings.size());
    auto &b = out.bindings.emplace_back();
    b.window = window;
    b.role = animation ? SavedReferenceRole::task_animation : SavedReferenceRole::task_script;
    b.target = animation ? resolve(block, task.animation_path, task.animation_path_nulls)
                         : resolve(block, task.script_path, task.script_path_nulls);
    if (b.target.status != SavedItemPathStatus::resolved)
      return;
    const auto &saved = std::get<SavedItems>(data.blocks[b.target.block].value);
    const auto &item = saved.items[b.target.item];
    b.status = B::unsupported_target;
    const double start = static_cast<double>(w.start_offset);
    const double end = static_cast<double>(w.end_offset);
    if (item.type == 48 && item.script) {
      b.status = B::script;
      script(id, saved, *item.script, start);
      return;
    }
    // Both interface slots use the same dispatch. Section tracks (38) and
    // folders are valid saved paths but have no direct task event.
    if (item.type != 32 && item.type != 36 && item.type != 37)
      return;
    auto [it, inserted] = animations.try_emplace(b.target.block);
    if (inserted)
      it->second = analyze_animation(saved, data.version, options.playback.max_items);
    const auto &info = it->second[b.target.item];
    b.scene = info.scene;
    b.duration = info.duration;
    if (b.scene == none) {
      b.status = B::missing_scene;
      return;
    }
    auto behavior = out.playback.source.summaries[w.node].animation_behavior();
    if (!behavior) {
      b.status = B::unknown_behavior;
      return;
    }
    if (!b.duration) {
      b.status = B::missing_duration;
      return;
    }
    double offset = *behavior == Behavior::end ? end - *b.duration : start;
    if (!std::isfinite(offset)) {
      b.status = B::invalid_time;
      return;
    }
    b.offset_seconds = offset;
    b.status = B::animation;
    animator(id, none, offset);
  }
};

bool tl_starts(EventKind kind) {
  return kind == EventKind::start || kind == EventKind::extra_start;
}
} // namespace

static TimeLinerEventReport tl_events(const ProductData &data, Id block,
                                     TimeLinerEventOptions options,
                                     const SavedItems &saved, bool candidate) {
  using P = SavedItemPathSemantics;
  detail::require(options.paths == P::require_context || options.paths == P::modern ||
                      options.paths == P::legacy_stop_at_empty,
                  "invalid TimeLiner path semantics");
  TimeLinerEventReport out;
  auto &run = out.playback;
  run = tl_playback(data, block, options.playback, true, saved, candidate);
  const auto &tree = run.source.tree;
  const auto &nodes = tree.nodes;
  TlEvents build{data, options, out, options.max_records, {}, {}, {}};
  TlDefinitions defs(data, block, saved, out, build.left, options.playback.max_items);
  out.model_default = defs.model_default;
  out.tasks.resize(nodes.size());
  bool has_initial = false;
  tl_visit(tree, saved, [&](Id i, const TimeLinerTask *, bool active) {
    auto &task = out.tasks[i];
    task = defs.task(nodes[i].item);
    task.active = active;
    task.initial_selection = false;
    if (active && task.selection != TimeLinerSelectionKind::absent) {
      auto mode = defs.state(task.task_type, Slot::simulation_start).mode;
      if (mode)
        task.initial_selection = *mode != 0;
      else
        task.initial_selection.reset();
    }
    has_initial = has_initial || task.initial_selection.value_or(false);
  });
  if (run.status == TimeLinerPlaybackStatus::no_dated_tasks && has_initial) {
    // Nonempty input consisting entirely of task defaults has zero extrema.
    const auto &record = std::get<TimeLinerSimulation>(data.blocks[run.settings.block].value);
    const auto settings = record.settings();
    run.start = run.date_override ? *settings.start_time : 0;
    run.end = run.date_override ? *settings.end_time : 0;
    out.initial_only_range = true;
  }
  tl_finish(data, run);
  if (run.status != TimeLinerPlaybackStatus::ready) {
    run.windows.clear();
    return out;
  }
  build.append(EventKind::initial, none, 0).state =
      defs.state(out.model_default, Slot::model_default);
  if (has_initial && *run.end >= 0) {
    // The task default is stamped at Unix zero before clipping.
    auto offset = *run.start < 0 ? -static_cast<double>(*run.start) : 0.0;
    tl_visit(tree, saved, [&](Id i, const TimeLinerTask *, bool) {
      const auto &task = out.tasks[i];
      if (task.initial_selection.value_or(false))
        build.append(EventKind::initial, i, offset).state =
            defs.state(task.task_type, Slot::simulation_start);
    });
  }
  const auto defaults = out.events.size();
  for (Id i = 0; i < run.milestones.size(); ++i) {
    const auto &m = run.milestones[i];
    auto &e = build.append(static_cast<EventKind>(m.kind), m.node,
                           static_cast<double>(m.offset_seconds));
    e.milestone = i;
    auto status = run.source.summaries[m.node].schedule.status();
    auto slot = tl_slot(*run.view, status, m.kind, options.playback.mode);
    e.state = defs.state(out.tasks[m.node].task_type, slot);
  }
  for (Id i = 0; i < run.windows.size(); ++i) {
    const auto &w = run.windows[i];
    const auto &task = std::get<TimeLinerTask>(saved.items[nodes[w.node].item].timeliner);
    if (w.animation)
      build.bind(block, i, task, true);
    if (w.script)
      build.bind(block, i, task, false);
  }
  // Native equal-time tests favor either start kind over non-starts, but
  // comparing the two start kinds in both directions is not a strict order.
  // Keep emission order within each class, including repeated script actions.
  auto first = out.events.begin();
  auto by_time = [](const TimeLinerEvent &a, const TimeLinerEvent &b) {
    if (a.offset_seconds != b.offset_seconds)
      return a.offset_seconds < b.offset_seconds;
    return tl_starts(a.kind) && !tl_starts(b.kind);
  };
  std::stable_sort(first + defaults, out.events.end(), by_time);
  return out;
}

TimeLinerEventReport timeliner_events(const ProductData &data, Id block,
                                      TimeLinerEventOptions options) {
  return tl_events(data, block, options, task_items(data, block), false);
}

TimeLinerEventReport legacy_timeliner_candidate_events(
    const ProductData &data, Id block, LegacyTaskLayout layout,
    TimeLinerEventOptions options) {
  return tl_events(data, block, options, tl_candidate(data, block, layout), true);
}

struct SavedReferenceIndex::Impl {
  std::vector<SavedReference> rows;
  std::vector<std::vector<SavedItemLocation>> groups;
  std::map<std::pair<Id, Id>, std::vector<Id>> reverse;
};
SavedReferenceIndex::SavedReferenceIndex(const ProductData &data,
                                         SavedItemPathSemantics semantics,
                                         uint64_t max_items,
                                         uint64_t max_references) {
  using Role = SavedReferenceRole;
  using Status = SavedItemPathStatus;
  using detail::require;
  require(semantics == SavedItemPathSemantics::require_context ||
              semantics == SavedItemPathSemantics::modern ||
              semantics == SavedItemPathSemantics::legacy_stop_at_empty,
          "invalid reference path semantics");
  require(data.blocks.size() < none, "saved reference block limit");
  SavedItemPathIndex paths(data, max_items);
  auto result = std::make_shared<Impl>();
  auto &rows = result->rows;
  // These keys borrow the input only during construction. Definitions are
  // local to a TimeLiner block. Clash names search that source's TL blocks.
  using Names = std::map<std::string_view, Id, std::less<>>;
  std::map<std::pair<Id, uint32_t>, Names> definitions;
  // Only index clash keys that actually occur. Repeated events sharing
  // a source and synchronization ID share one candidate group.
  using Text = std::string_view;
  struct ClashKeys {
    Names task, source;
    std::map<std::pair<Text, Text>, Id> sync;
    LegacyTableTarget legacy_sources;
  };
  std::map<Text, ClashKeys, std::less<>> events;
  auto add_candidate = [&](Id &group, Id b, Id i) {
    if (group == none) {
      require(result->groups.size() < none, "saved reference group limit");
      group = static_cast<Id>(result->groups.size());
      result->groups.emplace_back();
    }
    result->groups[group].push_back({b, i});
  };
  uint64_t event_count = 0;
  for (Id b = 0; b < data.blocks.size(); ++b) {
    const auto &block = data.blocks[b];
    const auto *saved = std::get_if<SavedItems>(&block.value);
    if (!saved || block.status != ProductStatus::decoded)
      continue;
    require(saved->items.size() < none && saved->items.size() <= max_items,
            "saved reference item limit");
    max_items -= saved->items.size();
    for (const auto &item : saved->items) {
      const auto *hit = std::get_if<ClashResult>(&item.clash);
      if (!hit || hit->simulation.type != 1)
        continue;
      require(++event_count <= max_references / 3, "saved reference count limit");
      auto &keys = events[namespace_of(data.chunks[b].name)];
      const auto &e = hit->simulation;
      if (!e.name_is_null && !e.name.empty())
        keys.task.try_emplace(e.name, none);
      const auto source = e.task_source(), uid = e.task_sync_id();
      if (source && !source->empty()) {
        keys.source.try_emplace(*source, none);
        if (uid && !uid->empty())
          keys.sync.try_emplace(std::pair{*source, *uid}, none);
      }
    }
  }
  if (!events.empty())
    for (Id b = 0; b < data.blocks.size(); ++b) {
      if (tl_element(data, b) != "LcTlExternalLinksElement")
        continue;
      auto it = events.find(namespace_of(data.chunks[b].name));
      if (it != events.end())
        it->second.legacy_sources.add(data, b, tl_element(data, b));
    }
  for (Id b = 0; b < data.blocks.size(); ++b) {
    const auto &block = data.blocks[b];
    const auto *saved = std::get_if<SavedItems>(&block.value);
    if (!saved || block.status != ProductStatus::decoded)
      continue;
    const auto kind = tl_element(data, b);
    const bool modern = kind == "LcTlTimelinerElement";
    if (!modern && kind != "LcTlTasksElement" && kind != "LcTlExternalLinksElement")
      continue;
    const auto it = events.find(namespace_of(data.chunks[b].name));
    if (!modern && it == events.end())
      continue;
    auto *keys = it == events.end() ? nullptr : &it->second;
    std::vector<bool> visible(saved->items.size());
    for (Id i = 0; i < saved->items.size(); ++i) {
      const auto &v = saved->items[i];
      require(v.parent == none || v.parent < i, "TimeLiner parent order");
      if (!saved->in_loaded_list(v) || (v.parent != none && !visible[v.parent]))
        continue;
      visible[i] = true;
      const bool named = !v.name_is_null && !v.name.empty();
      if (modern && named && (v.type == 60 || v.type == 62 || v.type == 63)) {
        auto &names = definitions[{b, v.type}];
        add_candidate(names.try_emplace(v.name, none).first->second, b, i);
      }
      if (!keys || (v.type != 60 && v.type != 61))
        continue;
      if (named) {
        auto &names = v.type == 60 ? keys->source : keys->task;
        if (auto match = names.find(v.name); match != names.end())
          add_candidate(match->second, b, i);
      }
      const auto *task = std::get_if<TimeLinerTask>(&v.timeliner);
      if (v.type != 61 || !task || task->synchronization_id.empty() ||
          keys->sync.empty())
        continue;
      Text source;
      if (modern) {
        if (!task->data_source_is_null)
          source = task->data_source;
      } else if (const auto &old = saved->legacy_timeliner;
                 old && old->tasks.size() == saved->items.size()) {
        const auto &row = old->tasks[i];
        const auto link = keys->legacy_sources.at(row.data_source_index);
        if (link.status == LegacyTimeLinerLinkStatus::resolved &&
            !row.synchronization_id_is_null) {
          const auto &table = std::get<SavedItems>(data.blocks[link.block].value);
          const auto &entry = table.items[link.index];
          if (entry.type == 60 && !entry.name_is_null)
            source = entry.name;
        }
      }
      if (auto match = keys->sync.find({source, task->synchronization_id});
          match != keys->sync.end())
        add_candidate(match->second, b, i);
    }
  }
  for (Id b = 0; b < data.blocks.size(); ++b) {
    const auto &block = data.blocks[b];
    if (block.status != ProductStatus::decoded)
      continue;
    const auto &chunk = data.chunks[b].name;
    Id i = none;
    auto append = [&](Role role, Id slot,
                      Id object = none) -> SavedReference & {
      require(rows.size() < max_references && rows.size() < none,
              "saved reference count limit");
      auto &row = rows.emplace_back();
      row.role = role;
      row.block = b;
      row.item = i;
      row.slot = slot;
      row.object = object;
      return row;
    };
    auto record = [&](SavedReference &row, const SavedItemPathResult &target) {
      row.target = target;
      if (target.status == Status::resolved ||
          target.status == Status::element_root)
        result->reverse[{target.block, target.item}].push_back(
            static_cast<Id>(rows.size() - 1));
    };
    auto path = [&](Role role, const auto &pair, std::array<bool, 2> nulls,
                    Id slot = none, Id object = none) {
      auto &row = append(role, slot, object);
      row.nulls = nulls;
      if (!nulls[0] && !nulls[1])
        record(row, paths.resolve(chunk, pair.first, pair.second, semantics));
    };
    auto name = [&](Role role, std::string_view text, bool is_null,
                    uint32_t type, Id slot = none) {
      auto &row = append(role, slot);
      row.nulls[0] = is_null;
      if (is_null || text.empty())
        return;
      if (auto it = definitions.find({b, type}); it != definitions.end()) {
        auto match = it->second.find(text);
        if (match != it->second.end())
          row.candidate_group = match->second;
      }
    };
    auto zones = [&](Role role, const std::optional<SavedSelection> &s) {
      if (!s || s->kind != 2)
        return;
      auto resolved = resolve_zone_selection(
          paths, chunk, *s,
          std::min<uint64_t>(max_references, none) - rows.size());
      for (Id j = 0; j < resolved->slots.size(); ++j) {
        auto &row = append(role, j);
        if (!s->item_path_nulls.empty())
          row.nulls = s->item_path_nulls[j];
        record(row, resolved->slots[j].target);
      }
    };
    if (auto sim = std::get_if<TimeLinerSimulation>(&block.value);
        sim && sim->animation_path)
      path(Role::simulation_animation, *sim->animation_path,
           sim->animation_path_nulls);
    const auto *saved = std::get_if<SavedItems>(&block.value);
    if (!saved)
      continue;
    // Shared action/event records may occur in several scripts. Resolve each
    // path once, retaining a distinct row and list slot for every use.
    std::map<Id, Id> script_paths;
    auto script = [&](Role role, Id slot, Id object) {
      if (object == none)
        return;
      auto [it, fresh] = script_paths.try_emplace(object, none);
      if (!fresh) {
        if (it->second != none) {
          auto &row = append(role, slot, object);
          const auto &prior = rows[it->second];
          row.nulls = prior.nulls;
          record(row, prior.target);
        }
        return;
      }
      const auto *a = animation_object(saved->objects, object);
      if (!a)
        return;
      if (auto p = std::get_if<AnimationPathRecord>(&a->value))
        path(role, p->item_path, p->item_path_nulls, slot, object);
      else if (auto play = std::get_if<AnimationPlayRecord>(&a->value))
        path(role, play->animation_path, play->animation_path_nulls, slot,
             object);
      else
        return;
      it->second = static_cast<Id>(rows.size() - 1);
    };
    auto appearance = [&](const TimeLinerStatus &v, Id slot = none) {
      // Other modes can retain an old label or a localized built-in name.
      if (v.mode == 3)
        name(Role::status_appearance, v.appearance, v.appearance_is_null, 63,
             slot);
    };
    for (i = 0; i < saved->items.size(); ++i) {
      const auto &v = saved->items[i];
      zones(Role::selection_zone, v.selection);
      if (auto t = std::get_if<TimeLinerTask>(&v.timeliner)) {
        const auto &legacy = saved->legacy_timeliner;
        if (!legacy) {
          name(Role::task_type, t->task_type, t->task_type_is_null, 62);
          name(Role::task_source, t->data_source, t->data_source_is_null, 60);
        }
        zones(Role::task_zone, t->implicit_selection);
        if (!legacy ||
            (data.version >= 95 && legacy->module_version.value_or(8) >= 5)) {
          path(Role::task_animation, t->animation_path,
               t->animation_path_nulls);
          path(Role::task_script, t->script_path, t->script_path_nulls);
        }
      } else if (auto type = std::get_if<TimeLinerTaskType>(&v.timeliner)) {
        for (Id j = 0; j < type->states.size(); ++j)
          appearance(type->states[j], j);
      } else if (auto state = std::get_if<TimeLinerStatus>(&v.timeliner))
        appearance(*state);
      if (auto test = std::get_if<ClashTest>(&v.clash);
          test && test->simulation_type == 2)
        path(Role::clash_animation, test->animation_path,
             test->animation_path_nulls);
      if (auto hit = std::get_if<ClashResult>(&v.clash)) {
        const auto &e = hit->simulation;
        if (e.type == 1) {
          const auto &keys = events.at(namespace_of(chunk));
          auto candidate = [&](Role role, Id slot, bool null,
                               const auto &table, const auto &key) {
            auto &row = append(role, slot);
            row.nulls[0] = null;
            if (!null)
              if (auto match = table.find(key); match != table.end())
                row.candidate_group = match->second;
          };
          candidate(Role::clash_task_name, none, e.name_is_null, keys.task,
                    e.name);
          candidate(Role::clash_task_source, 0, e.task_name_nulls[0],
                    keys.source, e.task_names[0]);
          candidate(Role::clash_task_sync_id, 1, e.task_name_nulls[1],
                    keys.sync, std::pair{e.task_source().value_or(Text{}),
                                         e.task_sync_id().value_or(Text{})});
        } else if (e.type == 2) {
          for (Id j = data.version >= 98 ? 0 : 1; j < e.item_paths.size(); ++j)
            path(Role::clash_event_path, e.item_paths[j], e.item_path_nulls[j],
                 j);
        }
      }
      if (v.script) {
        const auto &s = *v.script;
        require(s.conditions.size() < none && s.actions.size() < none,
                "script reference slot limit");
        for (Id j = 0; j < s.conditions.size(); ++j)
          script(Role::script_condition, j, s.conditions[j].event);
        for (Id j = 0; j < s.actions.size(); ++j)
          script(Role::script_action, j, s.actions[j]);
      }
    }
  }
  impl_ = std::move(result);
}
std::span<const SavedReference>
SavedReferenceIndex::references() const noexcept {
  return impl_->rows;
}
std::span<const SavedItemLocation>
SavedReferenceIndex::candidates(Id row) const {
  detail::require(row < impl_->rows.size(), "saved reference row ID");
  auto group = impl_->rows[row].candidate_group;
  if (group == none)
    return {};
  return impl_->groups[group];
}
std::span<const Id> SavedReferenceIndex::incoming(Id block,
                                                  Id item) const noexcept {
  auto it = impl_->reverse.find({block, item});
  if (it == impl_->reverse.end())
    return {};
  return it->second;
}
} // namespace nwd
