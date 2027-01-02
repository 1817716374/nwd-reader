#include "internal.hpp"
#include "spatial_rules.hpp"
#include "guid_store.hpp"
#include "light_block.hpp"
#include "nwc_companion.hpp"
#include "xref_string.hpp"
#include <nwd/sheet.hpp>
#include "geometry_stream.hpp"
#include "blowfish.hpp"
#include <cctype>
#include <exception>
#include <map>
#include <zlib.h>
namespace nwd {
namespace detail {
void read_inline_path(Cursor &r, LegacyClashPath &out, uint64_t &budget) {
  out.inline_size = r.read<int32_t>();
  require(out.inline_size >= -1, "inline path size");
  if (out.inline_size <= 0)
    return;
  const auto size = static_cast<uint32_t>(out.inline_size);
  require(size <= 512 && size <= budget, "inline path limit");
  budget -= size;
  out.nodes.emplace_back();
  if (size > 1) {
    out.flags = r.u32();
    require(!(out.flags & ~0x3ffu), "unknown inline path fields");
    // Inline descriptors put terminal bounds before the node identities.
    read_path_bounds(r, out.nodes.front(), out.flags);
    for (Id i = 1; i < size; ++i) {
      auto &node = out.nodes.emplace_back();
      node.parent = i - 1;
      read_path_identity(r, node, out.flags, budget);
    }
  }
}
} // namespace detail
namespace {
using namespace detail;
using Unsupported = UnsupportedLayout;
bool valid_utf8(const std::vector<uint8_t> &bytes) {
  size_t i = 0;
  while (i < bytes.size()) {
    const auto a = bytes[i++];
    if (a < 0x80)
      continue;
    if (a >= 0xc2 && a <= 0xdf) {
      if (i >= bytes.size() || (bytes[i++] & 0xc0) != 0x80)
        return false;
      continue;
    }
    if (a >= 0xe0 && a <= 0xef) {
      if (i + 1 >= bytes.size())
        return false;
      const auto b = bytes[i++], c = bytes[i++];
      if ((c & 0xc0) != 0x80 ||
          (a == 0xe0 ? b < 0xa0 || b > 0xbf
           : a == 0xed ? b < 0x80 || b > 0x9f
                       : (b & 0xc0) != 0x80))
        return false;
      continue;
    }
    if (a >= 0xf0 && a <= 0xf4) {
      if (i + 2 >= bytes.size())
        return false;
      const auto b = bytes[i++], c = bytes[i++], d = bytes[i++];
      if ((c & 0xc0) != 0x80 || (d & 0xc0) != 0x80 ||
          (a == 0xf0 ? b < 0x90 || b > 0xbf
           : a == 0xf4 ? b < 0x80 || b > 0x8f
                       : (b & 0xc0) != 0x80))
        return false;
      continue;
    }
    return false;
  }
  return true;
}
bool cache_document_name(const std::vector<uint8_t> &bytes) {
  if (bytes.size() < 5 || bytes.size() > 4096 || !valid_utf8(bytes))
    return false;
  for (uint8_t c : bytes)
    if (c < 0x20 || c == 0x7f || c == '/' || c == '\\')
      return false;
  auto ends_with_ascii_case_insensitive = [&](std::string_view suffix) {
    if (bytes.size() < suffix.size())
      return false;
    const auto start = bytes.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
      auto c = static_cast<unsigned char>(bytes[start + i]);
      if (std::tolower(c) != std::tolower(static_cast<unsigned char>(suffix[i])))
        return false;
    }
    return true;
  };
  return ends_with_ascii_case_insensitive(".nwd") ||
         ends_with_ascii_case_insensitive(".nwc");
}
uint32_t count(Cursor &r, uint64_t limit) {
  auto n = r.u32();
  require(n <= limit && n <= (r.data.size() - r.pos) / 4,
          "product array count outside stream/resource limit");
  return n;
}
void guid(Cursor &r, std::array<uint8_t, 16> &out) {
  r.align(4);
  auto b = r.raw(out.size());
  std::copy(b.begin(), b.end(), out.begin());
}
bool boolean(Cursor &r) {
  auto v = r.u32();
  require(v <= 1, "product boolean");
  return v != 0;
}
std::pair<std::string, std::string>
string_pair(Cursor &r, std::array<bool, 2> *nulls = nullptr) {
  auto a = r.string(nulls ? &(*nulls)[0] : nullptr);
  auto b = r.string(nulls ? &(*nulls)[1] : nullptr);
  return {std::move(a), std::move(b)};
}
void comments(Cursor &r, std::vector<SavedComment> &out,
              const Options &options, uint32_t version) {
  for (auto n = count(r, options.max_objects); n; --n) {
    SavedComment v;
    v.author = r.string(&v.author_is_null);
    if (version >= 454 && !v.author.empty() && v.author.front() != '\0')
      v.author_id = r.string(&v.author_id_is_null);
    v.text = r.string(&v.text_is_null);
    v.timestamp = version >= 5 ? r.read<int64_t>() : r.read<int32_t>();
    if (version >= 47)
      v.id = r.u64();
    if (version >= 52)
      v.status = r.read<int32_t>();
    out.push_back(std::move(v));
  }
}
void find_selection(Cursor &r, SavedSelection &v, const Options &options,
                    uint32_t version) {
  read_find_selection(r, v, options.max_objects, version);
}
void read_selection_conditions(Cursor &r, SavedSelection &v,
                               ObjectReader &objects, uint64_t limit) {
  for (auto n = count(r, limit); n; --n) {
    SearchCondition c;
    c.category = objects.object(r);
    c.property = objects.object(r);
    c.options = r.u32();
    c.condition = r.u32();
    c.value = read_data_value(
        r, [&] { return objects.string(r); },
        [&] { return Reference{0, objects.object(r)}; });
    v.conditions.push_back(std::move(c));
  }
}
void csv_settings(Cursor &r, TimeLinerCsv &csv, uint32_t version) {
  for (auto &x : csv.fields)
    x = r.string();
  csv.first_row_header = boolean(r);
  csv.custom_date_format = boolean(r);
  csv.date_format = r.string();
  if (version >= 227)
    csv.row_count = r.read<int32_t>();
}
void implicit_selection(Cursor &r, SavedSelection &v, ObjectReader &objects,
                        const Options &options, uint32_t version) {
  v.kind = r.u32();
  if (v.kind == 0) {
    for (auto n = fragment_link_count(r, version, options.max_objects); n; --n)
      v.path_links.push_back(r.u32());
  } else if (v.kind == 1) {
    read_selection_conditions(r, v, objects, options.max_objects);
    read_find_selection(r, v, options.max_objects, version, version >= 60);
    v.search_mode = r.u32();
    v.prune_below_match = boolean(r);
  } else if (v.kind == 2) {
    for (auto n = count(r, options.max_objects); n; --n) {
      auto &nulls = v.item_path_nulls.emplace_back();
      auto &path = v.item_paths.emplace_back();
      path.first = r.string(&nulls[0]);
      path.second = r.string(&nulls[1]);
    }
    v.item_path_mode = r.u32();
  } else
    throw Unsupported("saved selection kind " + std::to_string(v.kind));
}
uint32_t timeliner(Cursor &r, SavedItem &s, uint32_t version,
                   ObjectReader &objects, const Options &options) {
  auto status = [&](TimeLinerStatus &v) {
    v.mode = r.u32();
    v.appearance = r.string(&v.appearance_is_null);
  };
  switch (s.type) {
  case 60: {
    auto &v = s.timeliner.emplace<TimeLinerDataSource>();
    if (version < 224)
      break;
    v.provider_id = r.string();
    v.provider_name = r.string();
    v.provider_version = r.read<double>();
    v.sync_time = r.read<int64_t>();
    v.project = r.string();
    for (auto n = count(r, options.max_objects); n; --n)
      v.available_fields.push_back(string_pair(r));
    for (int i = 0; i < 6; ++i)
      v.field_mappings.push_back(string_pair(r));
    for (auto n = count(r, options.max_objects); n; --n)
      v.user_fields.push_back(string_pair(r));
    if (version >= 226 &&
        (v.provider_id == "TimelinerDataSource_CsvImport_NET.Navisworks" ||
         v.provider_id == "TimelinerDataSource_CSV.Navisworks")) {
      csv_settings(r, v.csv.emplace(), version);
    }
    if (version >= 255)
      for (int i = 0; i < 4; ++i)
        v.field_mappings.push_back(string_pair(r));
    break;
  }
  case 61: {
    auto &v = s.timeliner.emplace<TimeLinerTask>();
    v.enabled = boolean(r);
    v.synchronization_id = r.string(&v.synchronization_id_is_null);
    if (version >= 231)
      v.display_id = r.string(&v.display_id_is_null);
    for (auto &x : v.actual_dates)
      x = r.read<int64_t>();
    for (auto &x : v.actual_flags)
      x = boolean(r);
    for (auto &x : v.planned_dates)
      x = r.read<int64_t>();
    for (auto &x : v.planned_flags)
      x = boolean(r);
    v.task_type = r.string(&v.task_type_is_null);
    v.data_source = r.string(&v.data_source_is_null);
    if (boolean(r))
      implicit_selection(r, v.implicit_selection.emplace(), objects, options,
                         version);
    if (boolean(r))
      find_selection(r, v.find_selection.emplace(), options, version);
    if (version < 229 && boolean(r))
      v.legacy_view = read_viewpoint(r, version);
    comments(r, v.task_comments, options, version);
    for (auto n = count(r, options.max_objects); n; --n)
      v.user_data.push_back(r.string());
    v.animation_behavior = r.u32();
    v.animation_path = string_pair(r, &v.animation_path_nulls);
    v.script_path = string_pair(r, &v.script_path_nulls);
    v.progress_flag = boolean(r);
    v.progress_percent = r.read<double>();
    if (version < 248) {
      auto a = r.string();
      auto b = r.read<double>();
      v.legacy_cost.emplace(std::move(a), b);
    } else
      for (size_t i = 0; i < 4; ++i) {
        v.costs[i] = r.read<double>();
        v.cost_flags[i] = boolean(r);
      }
    return count(r, options.max_objects);
  }
  case 62:
    for (auto &v : s.timeliner.emplace<TimeLinerTaskType>().states)
      status(v);
    break;
  case 63: {
    auto &v = s.timeliner.emplace<TimeLinerAppearance>();
    for (auto &x : v.color)
      x = r.read<double>();
    v.opacity = r.read<double>();
    break;
  }
  case 64:
    status(s.timeliner.emplace<TimeLinerStatus>());
    break;
  }
  return 0;
}
AnimationKeyFrame keyframe(Cursor &r, uint32_t type, uint32_t version) {
  AnimationKeyFrame v;
  v.time = r.read<double>();
  v.interpolate = boolean(r);
  if (type == 39) {
    v.camera = read_camera(r, version);
    if (version >= 102)
      v.focal_distance = r.read<double>();
  } else if (type == 41)
    v.clip_declared_plane_count =
        read_clip_planes(r, v.clip_planes, v.clip_set, version);
  else {
    v.flags = r.u32();
    // Known readers consume only the defined channels. Keep every raw bit.
    if (version > 455 && v.ignored_flags(version))
      throw Unsupported("animation keyframe flags in future version");
    auto read = [&](auto &field) {
      for (auto &x : field.emplace())
        x = r.read<double>();
    };
    if (v.flags & 1)
      read(v.translation);
    if (version < 115) {
      if (v.flags & 2) {
        read(v.rotation);
        read(v.tool_orientation);
        read(v.center);
      }
    } else {
      if (v.flags & 2)
        read(v.rotation);
      if (v.flags & 64)
        read(v.tool_orientation);
      if (v.flags & 32)
        read(v.center);
    }
    if (v.flags & 4) {
      read(v.scale_size);
      read(v.scale_orientation);
    }
    if (v.flags & 8)
      read(v.color);
    if (v.flags & 16)
      v.opacity = r.read<double>();
  }
  return v;
}
Redline redline(Cursor &r, uint32_t version, const Options &options) {
  Redline v;
  auto type = r.u32();
  if (type > 5)
    throw Unsupported("redline type " + std::to_string(type));
  v.type = static_cast<RedlineType>(type);
  auto boolean = [&] {
    auto x = r.u32();
    require(x <= 1, "redline boolean");
    return x != 0;
  };
  auto point = [&] {
    std::array<double, 2> p;
    for (auto &x : p)
      x = r.read<double>();
    v.points.push_back(p);
  };
  if (v.type == RedlineType::text) {
    v.text = r.string(&v.text_is_null);
    point();
  } else if (v.type == RedlineType::cloud) {
    for (auto n = count(r, options.max_objects); n; --n)
      point();
  } else {
    if (v.type == RedlineType::tag) {
      v.tag_ids[0] = r.u64();
      v.tag_extra = r.u32();
    }
    point();
    point();
    if (v.type == RedlineType::tag) {
      v.tag_position_flag = boolean();
      for (auto &x : v.tag_position)
        x = r.read<double>();
    }
  }
  v.width = r.read<int32_t>();
  for (auto &x : v.color)
    x = r.read<double>();
  if (v.type == RedlineType::tag) {
    if (version >= 51) {
      v.tag_bounds_flag = boolean();
      for (auto &x : v.tag_bounds)
        x = r.read<double>();
    }
    if (version >= 86)
      v.tag_ids[1] = r.u64();
  }
  if (version >= 409) {
    r.align(2);
    auto bytes = r.raw(2);
    v.style = static_cast<uint16_t>(bytes[0] | (uint16_t(bytes[1]) << 8));
  }
  return v;
}
Assignee assignee(Cursor &r, uint32_t version) {
  Assignee v;
  v.name = r.string();
  if (version >= 450 && !v.name.empty())
    v.id = r.string();
  return v;
}
ProductRule rule(Cursor &r, ObjectReader &objects, const Options &options) {
  ProductRule v;
  v.plugin = r.string();
  v.enabled = boolean(r);
  v.name = r.string();
  for (auto n = count(r, options.max_objects); n; --n) {
    auto id = r.read<int32_t>();
    auto value = read_data_value(
        r, [&] { return objects.string(r); },
        [&] { return Reference{0, objects.object(r)}; });
    v.parameters.emplace_back(id, std::move(value));
  }
  return v;
}
void issue_view(Cursor &r, SavedItem &s, uint32_t version,
                const Options &options) {
  s.view = read_viewpoint(r, version);
  s.redline_count = count(r, options.max_objects);
  for (uint32_t n = 0; n < s.redline_count; ++n)
    s.redlines.push_back(redline(r, version, options));
}
void read_ignore_plugins(Cursor &r, SavedItems &v, const Options &options) {
  for (auto n = count(r, options.max_objects); n; --n) {
    auto name = r.string();
    auto value = r.read<int32_t>();
    v.ignore_plugins.emplace_back(std::move(name), value);
  }
}
// NW3 stores two counted sections per selection. Preserve empty
// descriptors and keep the private namespace separate from PathLinks.
LegacyClashPath early_path(Cursor &r, const LegacyClashMap *map,
                           uint64_t &budget, bool result_side) {
  require(budget != 0, "NW3 path limit");
  --budget;
  LegacyClashPath out;
  if (map) {
    const auto id = r.read<int32_t>();
    require(id < 0 || size_t(id) < map->paths.size(),
            "NW3 path outside block map");
    require(!result_side || id >= -1, "legacy clash result path ID");
    out.map_id = static_cast<Id>(id);
    return out;
  }
  if (result_side)
    for (auto &x : out.fragment_bounds.emplace())
      x = r.read<double>();
  read_inline_path(r, out, budget);
  return out;
}
void early_selection(Cursor &r, LegacyClashSelection &out,
                     const LegacyClashMap *map, uint64_t &budget) {
  out.flag = boolean(r);
  for (auto n = count(r, budget); n; --n)
    out.paths.push_back(early_path(r, map, budget, false));
  for (auto n = count(r, budget); n; --n)
    out.node_paths.push_back(early_path(r, map, budget, false));
}

// A StreamBlockStore consists of 4064-byte pages followed by a sized tail.
// The nested stream has its own alignment origin and no extension table.
SelectionLocator early_locator(Cursor &outer, std::string &root,
                               uint64_t &budget, uint64_t &root_bytes) {
  auto r = outer;
  constexpr size_t page = 0xfe0;
  auto pages = r.u32();
  require(pages <= (r.data.size() - r.pos) / page,
          "legacy locator page count");
  auto body = r.raw(size_t(pages) * page);
  auto length = r.u32();
  require(length < page, "legacy locator tail size");
  auto tail = r.raw(length);
  SelectionLocator out;
  if (body.empty() && tail.empty()) {
    outer.pos = r.pos;
    return out;
  }
  std::vector<uint8_t> storage;
  if (body.empty())
    body = tail;
  else if (!tail.empty()) {
    storage.reserve(body.size() + tail.size());
    storage.insert(storage.end(), body.begin(), body.end());
    storage.insert(storage.end(), tail.begin(), tail.end());
    body = storage;
  }
  const std::string_view bytes(reinterpret_cast<const char *>(body.data()),
                               body.size());
  auto end = bytes.find('\n');
  require(end != bytes.npos, "missing legacy locator stream header");
  auto header = bytes.substr(0, end);
  if (header.ends_with('\r'))
    header.remove_suffix(1);
  constexpr std::string_view prefix = "#LcUStream-V1.1 binary ";
  if (!header.starts_with(prefix))
    throw Unsupported("legacy clash locator stream encoding");
  header.remove_prefix(prefix.size());
  if (header.starts_with("double ") || header.starts_with("single "))
    header.remove_prefix(7);
  if (header != "release utf8 linull" && header != "release C linull")
    throw Unsupported("legacy clash locator stream configuration");
  Cursor input(body, "legacy clash locator");
  input.pos = end + 1;
  // ReadSync at the end of the binary stream header.
  input.align(8);
  if (input.u32() != 0)
    throw Unsupported("legacy clash locator version");
  root = input.string();
  require(!root.empty(), "empty legacy locator root");
  if (input.u32() != 0)
    throw Unsupported("legacy clash locator path version");
  // The wire root is stored once. Bound amplification when materializing
  // paths for the shared selection-set resolver.
  auto n = count(input, budget);
  require(!n || root.size() <= root_bytes / n,
          "legacy locator repeated root limit");
  root_bytes -= uint64_t(root.size()) * n;
  budget -= n;
  for (; n; --n) {
    if (input.u32() != 0)
      throw Unsupported("legacy clash locator component version");
    auto &path = out.paths.emplace_back();
    path.root = root;
    auto parts = count(input, budget);
    budget -= parts;
    for (; parts; --parts)
      path.parts.push_back(input.string());
  }
  input.exact();
  outer.pos = r.pos;
  return out;
}
// Pre-3 clashes and pre-36 tasks have individual TempPath records.
// Preserve each descriptor and derive a separate chain of binding slots.
// Only the aggregate root can be shared across chains.
void index_inline_path(LegacyClashMap &map, LegacyClashPath &path) {
  if (path.inline_size <= 0)
    return;
  require(path.nodes.size() == size_t(path.inline_size) &&
              map.paths.size() + path.nodes.size() - 1 <= size_t(INT32_MAX) + 1,
          "inline path index limit");
  Id parent = 0;
  for (size_t i = 1; i < path.nodes.size(); ++i) {
    const auto slot = static_cast<Id>(map.paths.size());
    auto &node = map.paths.emplace_back(path.nodes[i]);
    node.parent = parent;
    parent = slot;
    map.inline_masks.push_back(path.flags);
  }
  if (parent) {
    const auto &root = path.nodes.front();
    auto &last = map.paths.back();
    last.terminal = true;
    last.bounds = root.bounds;
    last.bounds_bit16 = root.bounds_bit16;
    last.bounds_bit32 = root.bounds_bit32;
    map.kind = 2;
    map.flags |= path.flags;
  }
  path.inline_id = parent;
}
uint32_t clash(Cursor &r, SavedItem &s, uint32_t version, ObjectReader &objects,
               const Options &options, SavedItems *legacy = nullptr,
               LegacyClashOptions *early = nullptr, uint64_t *budget = nullptr,
               LegacyClashMap *inline_map = nullptr) {
  const bool nw3 = legacy && version < 36;
  if (s.type == 50) {
    auto &v = s.clash.emplace<ClashTest>();
    if (!early)
      v.type = r.u32();
    if (v.type == 4)
      v.custom_test = r.string();
    else {
      for (size_t i = 0; i < 2; ++i) {
        if (nw3) {
          auto &selection = early->selections[i];
          early_selection(r, selection, legacy->legacy_clash_map.get(),
                          *budget);
          if (inline_map) {
            for (auto &path : selection.paths)
              index_inline_path(*inline_map, path);
            for (auto &path : selection.node_paths)
              index_inline_path(*inline_map, path);
          }
        } else
          read_find_selection(r, v.selections[i], options.max_objects, version,
                              !legacy || version >= 60);
        v.self_intersect[i] = boolean(r);
      }
      if (early)
        for (auto &x : early->leading)
          x = r.u32();
      if (!legacy || version >= 76)
        for (auto &x : v.primitive_flags)
          x = r.u32();
      else
        v.primitive_flags.fill(1);
      v.tolerance = r.read<double>();
      if (early) {
        early->ignore_flags = r.u32();
      } else {
        if (!legacy || version >= 94)
          v.simulation_step = r.read<double>();
        if (!legacy || version >= 93)
          v.simulation_type = r.u32();
        else if (version >= 87)
          v.simulation_type = boolean(r);
        if (v.simulation_type > 2)
          throw Unsupported("clash simulation type");
        if (v.simulation_type == 2)
          v.animation_path = string_pair(r, &v.animation_path_nulls);
        for (auto n = count(r, options.max_objects); n; --n)
          v.rules.push_back(rule(r, objects, options));
      }
      if (early || v.type == 1) {
        v.relative_touch = boolean(r);
        v.relative_tolerance = r.read<double>();
        v.absolute_tolerance = r.read<double>();
      }
      if (early) {
        for (auto &x : early->trailing)
          x = r.u32();
        v.type = early->trailing[2] == 1 ? 2u : uint32_t(early->trailing[0] != 0);
      }
    }
    v.status = r.u32();
    if (version >= 304)
      v.run_time = r.read<int64_t>();
    if (version >= 424)
      v.merge_composites = boolean(r);
    if (version >= 450) {
      v.priority = r.read<int32_t>();
      v.assignee = assignee(r, version);
    }
    return count(r, options.max_objects);
  }
  if (s.type == 52) {
    auto &v = s.clash.emplace<ClashResultGroup>();
    issue_view(r, s, version, options);
    if (legacy)
      comments(r, s.comments, options, version);
    if (version >= 450) {
      v.test_name = r.string();
      v.priority = r.read<int32_t>();
    }
    return count(r, options.max_objects);
  }
  auto &v = s.clash.emplace<ClashResult>();
  if (!legacy || version >= 68)
    v.test_name = r.string();
  if (version >= 450)
    v.priority = r.read<int32_t>();
  v.distance = r.read<double>();
  std::shared_ptr<LegacyClashResult> paths;
  if (nw3) {
    paths = std::make_shared<LegacyClashResult>();
    for (auto &side : paths->sides) {
      side = early_path(r, legacy->legacy_clash_map.get(), *budget, true);
      if (inline_map)
        index_inline_path(*inline_map, side);
    }
    v.legacy_paths = paths;
  } else {
    for (auto &x : v.path_links)
      x = r.u32();
  }
  if (version >= 423)
    for (auto &x : v.fallback_path_links.emplace())
      x = r.u32();
  for (auto &p : v.points)
    for (auto &x : p)
      x = r.read<double>();
  for (auto &p : v.bounds)
    for (auto &x : p)
      x = r.read<double>();
  auto timestamp = [&]() -> int64_t {
    return nw3 && version < 5 ? r.read<int32_t>() : r.read<int64_t>();
  };
  v.created_time = timestamp();
  v.status = r.u32();
  if (legacy)
    require(v.status <= (version < 113 ? 3u : 4u), "legacy clash result status");
  if (version >= 450 || (legacy ? v.normalized_status(version) : v.status) == 3) {
    v.approved_time = timestamp();
    v.approved_by = assignee(r, version);
    if (version >= 450) {
      v.resolved_time = r.read<int64_t>();
      v.resolved_by = assignee(r, version);
    }
  }
  if (nw3 && version < 3) {
    bool null = false;
    auto text = r.string(&null);
    if (!null)
      paths->comment = std::move(text);
    return 0;
  }
  issue_view(r, s, version, options);
  if (legacy)
    comments(r, s.comments, options, version);
  auto &e = v.simulation;
  if (!legacy || version >= 93)
    e.type = r.u32();
  else if (version >= 87)
    e.type = boolean(r);
  if (e.type) {
    if (e.type > 2)
      throw Unsupported("clash result simulation event");
    for (auto &x : e.times)
      x = r.read<int64_t>();
    e.offset_stored = !legacy || version >= 97;
    if (e.offset_stored)
      e.time = r.read<double>();
    e.name = r.string(&e.name_is_null);
    if (e.type == 1)
      for (size_t i = 0; i < e.task_names.size(); ++i)
        e.task_names[i] = r.string(&e.task_name_nulls[i]);
    else {
      if (version >= 98)
        e.item_paths[0] = string_pair(r, &e.item_path_nulls[0]);
      e.item_paths[1] = string_pair(r, &e.item_path_nulls[1]);
    }
  }
  if (version >= (legacy ? 228u : 303u))
    v.assigned_to = assignee(r, version);
  if (version >= 412)
    v.run_test_type = r.u32();
  return 0;
}
void legacy_clash_items(Cursor &r, SavedItems &out, Id parent, uint32_t n,
                        uint32_t version, ObjectReader &objects,
                        const Options &options, uint64_t &budget,
                        uint64_t &root_bytes, LegacyClashMap *inline_map,
                        unsigned depth = 0) {
  require(depth < 128, "legacy clash nesting limit");
  for (uint32_t i = 0; i < n; ++i) {
    require(out.items.size() < options.max_objects && out.items.size() < none,
            "legacy clash item limit");
    Id id = static_cast<Id>(out.items.size());
    out.items.emplace_back();
    auto &s = out.items.back();
    s.offset = r.pos;
    s.parent = parent;
    if (parent == none)
      s.type = 50;
    else {
      auto type = version >= 106 ? r.u32() : 0;
      if (type > 1)
        throw Unsupported("legacy clash issue type " + std::to_string(type));
      s.type = type == 0 ? 51 : 52;
    }
    s.name = r.string(&s.name_is_null);
    std::shared_ptr<LegacyClashOptions> early;
    if (version < 68 && parent == none)
      early = std::make_shared<LegacyClashOptions>();
    auto children = clash(r, s, version, objects, options, &out, early.get(),
                          &budget, inline_map);
    if (early)
      std::get<ClashTest>(s.clash).legacy_options = early;
    if (children)
      legacy_clash_items(r, out, id, children, version, objects, options,
                         budget, root_bytes, inline_map, depth + 1);
    if (early && version >= 8 && version < 60)
      for (size_t side = 0; side < 2; ++side)
        early->locators[side] =
            early_locator(r, early->locator_roots[side], budget, root_bytes);
    out.items[id].complete = true;
    out.items[id].end_offset = r.pos;
  }
}
void read_zone(Cursor &r, SavedItem &item, uint32_t version) {
  auto zone = std::make_shared<SavedZone>();
  zone->shape = r.u32();
  item.zone = zone;
  if (zone->shape == 1) {
    auto &box = zone->cuboid.emplace();
    auto doubles = [&](auto &values) {
      for (auto &v : values)
        v = r.read<double>();
    };
    doubles(box.affine);
    doubles(box.color);
    box.transparency = r.read<double>();
    box.line_width = r.read<double>();
    if (version >= 444)
      box.flags = r.u32();
    doubles(box.minimum);
    doubles(box.maximum);
  } else if (zone->shape != 0) {
    throw Unsupported("zone shape " + std::to_string(zone->shape));
  }
  if (version >= 444)
    zone->apply_status = r.u32();
  if (version >= 448) {
    zone->zone_type = r.u32();
    zone->custom_type_name = r.string(&zone->custom_type_name_is_null);
  }
}
void items(Cursor &r, SavedItems &out, Id parent, uint32_t n, uint32_t version,
           std::span<const SchemaDefinition> schemas, const Options &options,
           ObjectReader &objects, uint64_t &schema_budget, unsigned depth,
           uint32_t child_list = 0, Id fixed_type = none,
           std::vector<SheetAttachment> *attachments = nullptr) {
  require(depth < 128, "saved item nesting limit");
  for (uint32_t k = 0; k < n; ++k) {
    require(out.items.size() < options.max_objects && out.items.size() < none,
            "saved item resource limit");
    Id id = static_cast<Id>(out.items.size());
    out.items.emplace_back();
    auto &s = out.items.back();
    s.parent = parent;
    s.child_list = child_list;
    s.offset = r.pos;
    s.type = fixed_type == none ? r.u32() : fixed_type;
    if (parent != none && out.items[parent].type == 70)
      require(s.type == 71, "file info contains non-sheet child");
    s.name = r.string(&s.name_is_null);
    if (version <= 2) {
      auto text = r.string();
      if (!text.empty() && text.front() != '\0')
        s.comments.emplace_back().text = std::move(text);
    } else {
      comments(r, s.comments, options, version);
    }
    if (version >= 246)
      guid(r, s.guid);
    if (version >= 410) {
      // Charge all saved items in the block, including nested child lists.
      // An empty instance still occupies one slot in the property vector.
      for (auto c = count(r, schema_budget); c; --c) {
        require(c <= schema_budget, "saved schema property resource limit");
        auto instance = read_schema_instance(r, schemas, &schema_budget);
        if (instance.schema == none)
          --schema_budget;
        s.properties.push_back(std::move(instance));
      }
    }
    uint32_t children = 0;
    switch (s.type) {
    case 48: {
      auto &script = s.script.emplace();
      script.enabled = boolean(r);
      for (auto n = count(r, options.max_objects); n; --n) {
        auto &condition = script.conditions.emplace_back();
        condition.negated = boolean(r);
        condition.open_bracket = boolean(r);
        condition.close_bracket = boolean(r);
        condition.has_operator = boolean(r);
        condition.operator_code = r.byte();
        condition.event = objects.object(r);
        if (condition.event != none) {
          auto type = out.objects.objects.at(condition.event).type;
          require(type == 158 || (type >= 161 && type <= 167),
                  "script condition is not an event");
        }
      }
      for (auto n = count(r, options.max_objects); n; --n) {
        auto action = objects.object(r);
        if (action != none) {
          auto type = out.objects.objects.at(action).type;
          require(type >= 150 && type <= 157, "script action reference type");
        }
        script.actions.push_back(action);
      }
      break;
    }
    case 80:
      s.material_asset = objects.object(r);
      require(s.material_asset == none ||
                  out.objects.objects.at(s.material_asset).type ==
                      protein_asset_wire_type(version),
              "saved material asset type");
      break;
    case 70:
      s.file_info.emplace();
      children = count(r, options.max_objects);
      break;
    case 71: {
      auto &v = s.sheet_info.emplace();
      v.sheet_id = r.string(&v.sheet_id_is_null);
      v.sheet_type = r.u32();
      for (auto n = count(r, options.max_objects); n; --n)
        v.property_categories.push_back(objects.object(r));
      if (version >= 431) {
        v.initial_file = r.string(&v.initial_file_is_null);
        v.initial_sheet = r.string(&v.initial_sheet_is_null);
      } else if (version >= 222) {
        v.legacy_file_and_sheet = r.string(&v.legacy_file_and_sheet_is_null);
        const auto &combined = *v.legacy_file_and_sheet;
        const auto separator = combined.find('?');
        v.initial_file = combined.substr(0, separator);
        if (separator != std::string::npos)
          v.initial_sheet = combined.substr(separator + 1);
      }
      if (version >= 251)
        v.initial_sheet_display_name =
            r.string(&v.initial_sheet_display_name_is_null);
      if (version >= 246)
        guid(r, v.source_guid.emplace());
      if (attachments) {
        for (auto role : {SheetFileRole::thumbnail, SheetFileRole::backing_file}) {
          if (!boolean(r))
            continue;
          auto &entry = attachments->emplace_back();
          entry.item = id;
          entry.role = role;
          entry.offset = r.pos;
          const auto slot = role == SheetFileRole::thumbnail ? 0u : 1u;
          entry.file = read_embedded_asset(r, {}, none, slot,
                                           options.max_decoded_chunk);
          entry.end_offset = r.pos;
        }
      }
      break;
    }
    case 82:
    case 83:
    case 84:
    case 85: {
      auto &v = s.light.emplace();
      v.kind = static_cast<SavedLightKind>(s.type);
      v.object = objects.object(r);
      // Web lights use the same spot object as spot lights.
      const auto expected = s.type == 82 ? 28u : s.type == 83 ? 27u : 29u;
      require(v.object == none ||
                  out.objects.objects.at(v.object).type == expected,
              "saved light reference type");
      for (auto &x : v.position)
        x = r.read<double>();
      for (auto &x : v.target)
        x = r.read<double>();
      break;
    }
    case 0:
      s.view = read_current_view(r, version);
      if (version < 3)
        break;
      // The lists have no per-item length. Stop at an unsupported list body;
      // do not scan for the next plausible camera or child header.
      s.redline_count = count(r, options.max_objects);
      for (uint32_t c = 0; c < s.redline_count; ++c)
        s.redlines.push_back(redline(r, version, options));
      s.element_record_count = count(r, options.max_objects);
      for (uint32_t c = 0; c < s.element_record_count; ++c)
        s.element_records.push_back(objects.element_record(r));
      break;
    case 1:
      s.animation_flags = r.u32();
      s.animation_mode = r.u32();
      children = count(r, options.max_objects);
      break;
    case 2:
      s.cut_duration = r.read<double>();
      break;
    case 4:
    case 34:
    case 53:
      children = count(r, options.max_objects);
      break;
    case 54:
    case 55:
      // Native ClashElement::CreateRootStructure constructs these roots as
      // LcOpFolderItem instances (the same generic group layout as type 53).
      // Their descendants can therefore be traversed through the ordinary
      // SavedItem reader; unknown descendant payloads still fail explicitly.
      children = count(r, options.max_objects);
      break;
    case 58: {
      // Validation item: a concrete selection, without a kind discriminator.
      auto &selection = s.selection.emplace();
      selection.kind = 0;
      for (auto n = fragment_link_count(r, version, options.max_objects); n; --n)
        selection.path_links.push_back(r.u32());
      break;
    }
    case 32:
    case 33:
    case 35:
    case 36:
    case 37:
    case 38:
      children = count(r, options.max_objects);
      break;
    case 39:
    case 40:
    case 41:
      s.keyframe = keyframe(r, s.type, version);
      break;
    case 60:
    case 61:
    case 62:
    case 63:
    case 64:
      children = timeliner(r, s, version, objects, options);
      break;
    case 50:
    case 51:
    case 52:
      children = clash(r, s, version, objects, options);
      break;
    case 5: {
      auto &selection = s.selection.emplace();
      implicit_selection(r, selection, objects, options, version);
      selection.source = r.string();
      selection.timestamp = r.read<int64_t>();
      break;
    }
    case 86:
      if (version >= 448)
        children = count(r, options.max_objects);
      break;
    default:
      throw Unsupported("saved item type " + std::to_string(s.type));
    }
    if (children)
      items(r, out, id, children, version, schemas, options, objects,
            schema_budget, depth + 1, 0, none, attachments);
    // Recursing can reallocate out.items. Reacquire the parent by index.
    auto type = out.items[id].type;
    if (type == 86)
      read_zone(r, out.items[id], version);
    if (type == 70) {
      auto &v = *out.items[id].file_info;
      v.default_sheet_id = r.string(&v.default_sheet_id_is_null);
      for (auto n = count(r, options.max_objects); n; --n)
        v.property_categories.push_back(objects.object(r));
      if (version >= 306) {
        guid(r, v.source_guid.emplace());
        guid(r, v.file_version_guid.emplace());
      }
      for (Id j = id + 1; j < out.items.size(); ++j) {
        const auto &sheet = out.items[j];
        if (sheet.parent == id && sheet.sheet_info &&
            sheet.sheet_info->sheet_id_is_null == v.default_sheet_id_is_null &&
            sheet.sheet_info->sheet_id == v.default_sheet_id)
          v.default_sheet_matches.push_back(j);
      }
    }
    if (type >= 32 && type <= 38 && type != 34) {
      out.items[id].animation_flags = r.u32();
      if (type == 32) {
        out.items[id].end_time = r.read<double>();
        out.items[id].infinite = boolean(r);
      } else if (type == 37)
        find_selection(r, out.items[id].selection.emplace(), options, version);
      else if (type == 33 || type == 35) {
        auto second = count(r, options.max_objects);
        if (second)
          items(r, out, id, second, version, schemas, options, objects,
                schema_budget, depth + 1, 1);
      }
    }
    out.items[id].complete = true;
    out.items[id].end_offset = r.pos;
  }
}
void nw3_selection(Cursor &r, SavedItem &item, SavedSelection &selection,
                   uint32_t version, ObjectReader &objects,
                   const LegacySelectionMap *map, uint64_t &budget,
                   LegacySelectionMap *chains = nullptr) {
  selection.kind = version >= 5 ? r.u32() : 0;
  if (selection.kind > 1)
    throw Unsupported("NW3 selection kind " + std::to_string(selection.kind));
  if (selection.kind == 1) {
    read_selection_conditions(r, selection, objects, budget);
    budget -= selection.conditions.size();
  }
  auto local = std::make_shared<LegacySelection>();
  early_selection(r, *local, map, budget);
  if (chains) {
    auto add = [&](LegacyClashPath &p) {
      if (p.inline_size <= 0)
        return;
      if (chains->paths.empty()) {
        chains->kind = 1;
        chains->paths.emplace_back();
        chains->inline_masks.push_back(0);
      }
      index_inline_path(*chains, p);
    };
    for (auto &p : local->paths)
      add(p);
    for (auto &p : local->node_paths)
      add(p);
  }
  item.legacy_selection = std::move(local);
  if (selection.kind == 1) {
    // The version-5 Boolean maps true to mode 2 and false to mode 3.
    selection.search_mode = version >= 6 ? r.u32() : (boolean(r) ? 2u : 3u);
    selection.prune_below_match = boolean(r);
  }
}
void legacy_tl_source(Cursor &r, TimeLinerDataSource &v,
                      LegacyTimeLinerSource &legacy, int module,
                      uint32_t version, uint64_t &budget) {
  auto time = [&]() -> int64_t {
    return version < 85 ? r.read<int32_t>() : r.read<int64_t>();
  };
  v.provider_name = r.string();
  v.provider_id = r.string();
  // Each legacy pair is stored in the opposite order to a modern field.
  auto field = [&] {
    auto pair = string_pair(r);
    std::swap(pair.first, pair.second);
    return pair;
  };
  v.field_mappings.push_back(field());
  legacy.mapping_present[0] = true;
  v.project = r.string();
  v.sync_time = time();
  if (module < 3)
    return;
  v.provider_version = r.read<double>();
  if (module < 8)
    return;
  legacy.additional_time = time();
  legacy.mapping_present = {true, true, version >= 56, version >= 56, true, true};
  auto sync = field();
  auto actual_start = field();
  auto actual_end = field();
  v.field_mappings.push_back(std::move(sync));
  if (version >= 56) {
    v.field_mappings.push_back(field());
    v.field_mappings.push_back(field());
  } else {
    // Preserve the modern slot numbers without inventing field names.
    v.field_mappings.resize(4);
  }
  v.field_mappings.push_back(std::move(actual_start));
  v.field_mappings.push_back(std::move(actual_end));
  if (version < 61)
    return;
  auto n = count(r, budget);
  budget -= n;
  for (; n; --n)
    v.user_fields.push_back(field());
  if (version >= 111 && v.provider_id == "NwTlCSV")
    csv_settings(r, v.csv.emplace(), version);
}
void legacy_tl_task(Cursor &r, SavedItem &item, LegacyTimeLinerTask &legacy,
                    int module, uint32_t version, ObjectReader &objects,
                    const Options &options, uint64_t &budget,
                    bool omit_planned_fields, LegacySelectionMap *chains) {
  auto &v = item.timeliner.emplace<TimeLinerTask>();
  item.name = r.string(&item.name_is_null);
  v.synchronization_id = r.string(&legacy.synchronization_id_is_null);
  v.synchronization_id_is_null = legacy.synchronization_id_is_null;
  auto dates = [&](auto &values) {
    for (auto &x : values)
      x = version < 85 ? r.read<int32_t>() : r.read<int64_t>();
  };
  dates(v.actual_dates);
  legacy.task_type_index = r.read<int32_t>();
  legacy.data_source_index = r.read<int32_t>();
  if (boolean(r)) {
    auto &s = v.implicit_selection.emplace();
    if (version >= 36) {
      implicit_selection(r, s, objects, options, version);
    } else {
      // The task reader passes no NW3 path dictionary.
      nw3_selection(r, item, s, version, objects, nullptr, budget, chains);
    }
  }
  if (version < 81)
    legacy.selection_set = r.string(&legacy.selection_set_is_null);
  else if (boolean(r))
    find_selection(r, v.find_selection.emplace(), options, version);
  legacy.flag = boolean(r);
  legacy.has_comments = boolean(r);
  if (legacy.has_comments)
    comments(r, v.task_comments, options, version);
  v.enabled = boolean(r);
  legacy.parameter = r.read<int32_t>();
  legacy.time = version < 90 ? r.read<int32_t>() : r.read<int64_t>();
  if (module < 2)
    return;
  v.display_id = r.string(&legacy.display_id_is_null);
  v.display_id_is_null = legacy.display_id_is_null;
  if (module < 5)
    return;
  if (boolean(r))
    v.legacy_view = read_viewpoint(r, version);
  if (version < 56 || omit_planned_fields)
    return;
  dates(v.planned_dates);
  legacy.outline_level = r.read<int32_t>();
  if (version < 58)
    return;
  legacy.planned_flag = boolean(r);
  if (version < 59)
    return;
  auto n = count(r, budget);
  budget -= n;
  for (; n; --n)
    v.user_data.push_back(r.string());
  if (version < 84)
    return;
  legacy.id = r.read<int32_t>();
  legacy.parent_id = r.read<int32_t>();
  if (version < 95)
    return;
  v.animation_path = string_pair(r, &v.animation_path_nulls);
  v.script_path = string_pair(r, &v.script_path_nulls);
  v.animation_behavior = r.u32();
  if (version >= 117)
    legacy.trailing_flag = boolean(r);
}
void read_legacy_tl_rows(Cursor &r, SavedItems &saved, bool tasks,
                         uint32_t version, const Options &options,
                         std::span<const SchemaDefinition> schemas,
                         bool omit_planned_fields = false) {
  auto table = std::make_shared<LegacyTimeLinerTable>();
  saved.legacy_timeliner = table;
  if (version < 241) {
    table->module_version = r.read<int32_t>();
    if (*table->module_version > 8)
      throw Unsupported("legacy TimeLiner table module version");
  }
  const auto module = table->module_version.value_or(8);
  ObjectReader objects(r.data, saved.objects, version, options, nullptr, false,
                       schemas);
  auto n = count(r, options.max_objects);
  require(n <= (r.data.size() - r.pos) / (tasks ? 52u : 28u),
          "truncated legacy TimeLiner table");
  uint64_t budget = options.max_objects - n;
  saved.root_count = n;
  LegacySelectionMap chains;
  for (; n; --n) {
    auto &item = saved.items.emplace_back();
    item.offset = r.pos;
    item.type = tasks ? 61 : 60;
    if (tasks) {
      legacy_tl_task(r, item, table->tasks.emplace_back(), module, version,
                     objects, options, budget, omit_planned_fields, &chains);
    } else {
      item.name = r.string(&item.name_is_null);
      legacy_tl_source(r, item.timeliner.emplace<TimeLinerDataSource>(),
                       table->sources.emplace_back(), module, version, budget);
    }
    item.end_offset = r.pos;
    item.complete = true;
  }
  // Null and zero-length descriptors alone need no model context.
  if (!chains.paths.empty())
    saved.legacy_selection_map =
        std::make_shared<LegacySelectionMap>(std::move(chains));
  if (tasks && version >= 84)
    table->task_table_flag = r.read<int32_t>();
}
void legacy_tl_table(Cursor &r, ProductBlock &block, bool tasks, uint32_t version,
                     const Options &options,
                     std::span<const SchemaDefinition> schemas,
                     bool implicit_node_map) {
  auto &saved = block.value.emplace<SavedItems>();
  // Versions 56/57 straddle different read and write thresholds for
  // planned dates and outline level. Require a unique whole-table layout.
  if (!tasks || (version != 56 && version != 57)) {
    read_legacy_tl_rows(r, saved, tasks, version, options, schemas);
    return;
  }
  auto header = r;
  const auto module = header.read<int32_t>();
  if (module < 5 || module > 8 || !header.u32()) {
    read_legacy_tl_rows(r, saved, tasks, version, options, schemas);
    return;
  }
  auto shorter = r;
  const auto start = r.pos;
  std::exception_ptr longer_error;
  try {
    read_legacy_tl_rows(r, saved, true, version, options, schemas);
    r.exact();
  } catch (const Error &) {
    longer_error = std::current_exception();
  }
  SavedItems alternate;
  try {
    read_legacy_tl_rows(shorter, alternate, true, version, options, schemas, true);
    shorter.exact();
  } catch (const Error &) {
    if (longer_error)
      std::rethrow_exception(longer_error);
    return;
  }
  if (!longer_error) {
    // Keep both object arenas and row boundaries. Leave the primary
    // collection empty so a consumer cannot bind an arbitrary layout.
    auto tables = std::make_shared<LegacyTaskAlternatives>();
    saved.implicit_node_map = alternate.implicit_node_map = implicit_node_map;
    tables->with_planned = std::move(saved);
    tables->without_planned = std::move(alternate);
    block.legacy_task_alternatives = std::move(tables);
    saved = {};
    r.pos = start;
    throw Unsupported("ambiguous legacy TimeLiner task layout");
  }
  saved = std::move(alternate);
  r.pos = shorter.pos;
}
void legacy_selection_sets(Cursor &r, SavedItems &out, uint32_t version,
                           const Options &options) {
  ObjectReader objects(r.data, out.objects, version, options);
  uint64_t budget = options.max_objects;
  if (version < 36) {
    auto map = std::make_shared<LegacySelectionMap>();
    read_implicit_path_map(r, map->kind, map->flags, map->paths, budget);
    out.legacy_selection_map = std::move(map);
  }
  out.root_count = count(r, budget);
  // Even the shortest known record needs more than four aligned words.
  require(out.root_count <= (r.data.size() - r.pos) / 16,
          "truncated legacy selection sets");
  for (uint32_t i = 0; i < out.root_count; ++i) {
    auto &item = out.items.emplace_back();
    item.offset = r.pos;
    item.type = 5;
    auto &selection = item.selection.emplace();
    // NW4 stores the selection first. NW3 puts it after the item name.
    if (version >= 36)
      implicit_selection(r, selection, objects, options, version);
    selection.source = r.string();
    comments(r, item.comments, options, version);
    selection.timestamp = version >= 5 ? r.read<int64_t>() : r.read<int32_t>();
    item.name = r.string(&item.name_is_null);
    if (version < 36)
      nw3_selection(r, item, selection, version, objects,
                    out.legacy_selection_map.get(), budget);
    item.complete = true;
    item.end_offset = r.pos;
  }
}
ProductThumbnail read_product_thumbnail(Cursor &r) {
  static constexpr std::array<uint8_t, 8> signature{
      0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  const auto bytes = r.data;
  const auto found = std::search(bytes.begin(), bytes.end(), signature.begin(),
                                 signature.end());
  require(found != bytes.end(), "thumbnail PNG signature missing");
  const size_t start = static_cast<size_t>(found - bytes.begin());
  auto be32 = [&](size_t at) {
    require(at <= bytes.size() && bytes.size() - at >= 4,
            "truncated thumbnail PNG integer");
    return (uint32_t(bytes[at]) << 24) | (uint32_t(bytes[at + 1]) << 16) |
           (uint32_t(bytes[at + 2]) << 8) | uint32_t(bytes[at + 3]);
  };
  ProductThumbnail out;
  out.png_offset = start;
  size_t pos = start + signature.size();
  bool first = true, have_ihdr = false, have_idat = false, have_iend = false;
  while (pos < bytes.size()) {
    require(bytes.size() - pos >= 12, "truncated thumbnail PNG chunk");
    const uint32_t length = be32(pos);
    require(uint64_t(length) + 12 <= bytes.size() - pos,
            "thumbnail PNG chunk outside payload");
    const size_t type_at = pos + 4;
    const size_t data_at = pos + 8;
    const size_t crc_at = data_at + length;
    const auto type = bytes.subspan(type_at, 4);
    const auto data = bytes.subspan(data_at, length);
    if (first) {
      static constexpr std::array<uint8_t, 4> ihdr{'I', 'H', 'D', 'R'};
      require(length == 13 && std::equal(type.begin(), type.end(), ihdr.begin()),
              "thumbnail PNG must start with IHDR");
      out.width = be32(data_at);
      out.height = be32(data_at + 4);
      out.bit_depth = data[8];
      out.color_type = data[9];
      out.compression_method = data[10];
      out.filter_method = data[11];
      out.interlace_method = data[12];
      require(out.width && out.height && out.compression_method == 0 &&
                  out.filter_method == 0 && out.interlace_method <= 1,
              "invalid thumbnail PNG IHDR");
      have_ihdr = true;
      first = false;
    }
    if (type[0] == 'I' && type[1] == 'D' && type[2] == 'A' && type[3] == 'T')
      have_idat = true;
    uLong crc = crc32(0L, Z_NULL, 0);
    require(uint64_t(length) + 4 <= std::numeric_limits<uInt>::max(),
            "thumbnail PNG chunk exceeds CRC limit");
    crc = crc32(crc, bytes.data() + type_at,
                static_cast<uInt>(uint64_t(length) + 4));
    require(static_cast<uint32_t>(crc) == be32(crc_at),
            "thumbnail PNG CRC mismatch");
    pos = crc_at + 4;
    if (type[0] == 'I' && type[1] == 'E' && type[2] == 'N' && type[3] == 'D') {
      require(length == 0 && have_ihdr && have_idat,
              "invalid thumbnail PNG IEND");
      have_iend = true;
      break;
    }
  }
  require(have_iend, "thumbnail PNG IEND missing");
  out.png_size = pos - start;
  out.raw_payload.assign(bytes.begin(), bytes.end());
  r.pos = bytes.size();
  return out;
}
bool presenter_kind(std::string_view kind) {
  return kind == "LcOwPresenterElement" || kind == "LcOwLightsElement" ||
         kind == "LcOwForegroundElement" || kind == "LcOwEnvironmentElement" ||
         kind == "LcOwRPCElement" || kind == "LcOwRenderStyleElement";
}
bool supported(std::string_view kind) {
  return presenter_kind(kind) ||
         kind == "LcOpNwdSpatialHierarchy" ||
         kind == "LcOpTextureSpaceElement" || kind == "LcOpDBCache" ||
         kind == "LcOpNwdPublish" || kind == "LcOpShadOverridesElement" ||
         kind == "LcOpNwdSerial" || kind == "LcOpNwdGeometryCompress" ||
         kind == "LcReMaterialElement" ||
         kind == "LcOpHyperlinksOverrideElement" ||
         kind == "LcOpPropertyOverrideElement" ||
         kind == "LcOpFileDatabaseElement" ||
         kind == "LcOpFileDatabaseElementNWD" ||
         kind == "LcOpOdyScenePropsChunk" || kind == "LcOpOdyFileInfoChunk" ||
         kind == "LcOpToolElement" || kind == "LcOpGraphicsSystemElement" ||
         kind == "LcOpLightsElement" || kind == "LcOpXRefTable" ||
         kind == "LcOpNwdStats" || kind == "LcOpGuidStore" ||
         kind == "LcOpGridElement" || kind == "LcOdpDBDatabaseLinksElement" ||
         kind == "LcTlAppearanceDefinitionsElement" ||
         kind == "LcTlTaskTypeDefinitionsElement" ||
         kind == "LcTlDefaultStatusElement" ||
         kind == "LcTlSimulateDurationElement" ||
         kind == "LcTlSimulateTimeElement" ||
         kind == "LcTlTasksElement" || kind == "LcTlExternalLinksElement" ||
         kind == "LcOpCurrentAnimationElement" || kind == "LcOpClashElement" ||
         kind == "LcOpCurrentViewElement" || kind == "LcOpHomeViewElement" ||
         kind == "LcOpPlanViewElement" || kind == "LcOpSectionViewElement" ||
         kind == "LcOpBackgroundElement" || kind == "LcOpHeadlightElement" ||
         kind == "LcOpCullingElement" || kind == "LcOpSpeedElement" ||
         kind == "LcOpNextCommentIdElement" ||
         kind == "LcOpSavedViewsElement" ||
         kind == "LcOpSelectionSetsElement" ||
         kind == "LcAnSavedAnimationsElement" || kind == "LcAnScriptElement" ||
         kind == "LcTlTimelinerElement" || kind == "LcTlGUISettingsElement" ||
         kind == "LcOpZoneElement" || kind == "LcOpThumb:png";
}
void decode(ProductBlock &b, Cursor &r, std::string_view kind, uint32_t version,
            std::span<const SchemaDefinition> schemas, const Options &options,
            bool implicit_node_map) {
  if (kind == "LcOpNwdStats") {
    // Independent single-string chunk, including legacy readers.
    b.value.emplace<SceneStatistics>().text = r.string();
    return;
  }
  if (kind == "LcOpThumb:png") {
    b.value = read_product_thumbnail(r);
    return;
  }
  if (kind == "LcOpCurrentViewElement" ||
      kind == "LcOpHomeViewElement" || kind == "LcOpPlanViewElement" ||
      kind == "LcOpSectionViewElement") {
    b.value = read_current_view(r, version);
    return;
  }
  if (kind == "LcOpSelectionSetsElement" && version < 82) {
    legacy_selection_sets(r, b.value.emplace<SavedItems>(), version, options);
    return;
  }
  if (kind == "LcTlTasksElement" || kind == "LcTlExternalLinksElement") {
    legacy_tl_table(r, b, kind == "LcTlTasksElement", version, options,
                    schemas, implicit_node_map);
    return;
  }
  const bool early_timeliner = kind == "LcTlSimulateTimeElement" ||
                               kind == "LcTlSimulateDurationElement" ||
                               kind == "LcTlGUISettingsElement" ||
                               kind == "LcTlAppearanceDefinitionsElement" ||
                               kind == "LcTlTaskTypeDefinitionsElement" ||
                               kind == "LcTlDefaultStatusElement";
  const bool early_view =
      kind == "LcOpSavedViewsElement" ||
      kind == "LcOpCurrentAnimationElement" ||
      kind == "LcOpBackgroundElement" || kind == "LcOpHeadlightElement" ||
      kind == "LcOpCullingElement" || kind == "LcOpSpeedElement" ||
      kind == "LcOpToolElement" || kind == "LcOpGraphicsSystemElement";
  if (version < 82 && version != 72 && !early_view && !early_timeliner &&
      !presenter_kind(kind) && kind != "LcOpNwdPublish" &&
      !(kind == "LcOpDBCache" && version >= 72) &&
      kind != "LcOpNwdGeometryCompress" &&
      kind != "LcOpShadOverridesElement" &&
      kind != "LcOpPropertyOverrideElement" &&
      kind != "LcOpHyperlinksOverrideElement" &&
      kind != "LcOpTextureSpaceElement" && kind != "LcOpClashElement" &&
      kind != "LcOpNextCommentIdElement" &&
      !(kind == "LcOpNwdSpatialHierarchy" && version >= 28))
    throw Unsupported("product version not validated below 82");
  if (kind == "LcOpClashElement" && version > 455)
    throw Unsupported("clash container version not yet validated");
  if (kind == "LcOwPresenterElement") {
    read_presenter(b.value.emplace<PresenterData>(), r, version,
                   implicit_node_map, options);
    return;
  } else if (kind == "LcOwLightsElement") {
    read_presenter_lights(b.value.emplace<PresenterLights>(), r, version, options);
    return;
  } else if (kind == "LcOwForegroundElement") {
    read_foreground(b.value.emplace<PresenterForeground>(), r, version, options);
    return;
  } else if (kind == "LcOwEnvironmentElement") {
    read_environment(b.value.emplace<PresenterEnvironment>(), r, options);
    return;
  } else if (kind == "LcOwRPCElement") {
    read_rpc(b.value.emplace<PresenterRpcData>(), r, options);
    return;
  } else if (kind == "LcOwRenderStyleElement") {
    read_render_style(b.value.emplace<RenderStyleData>(), r, version, options);
    return;
  } else if (kind == "LcOpClashElement" && version < 301) {
    auto &v = b.value.emplace<SavedItems>();
    v.legacy_clash = true;
    if (version >= 200 && version <= 222) {
      if (!r.data.empty())
        throw Unsupported("nonempty clash payload in skipped versions 200..222");
      return;
    }
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    if (version >= 17)
      read_ignore_plugins(r, v, options);
    if (version >= 3)
      read_source_references(r, v.source_references, objects, version, options);
    if (version >= 3 && version < 36) {
      auto map = std::make_shared<LegacyClashMap>();
      read_implicit_path_map(r, map->kind, map->flags, map->paths,
                             options.max_objects);
      v.legacy_clash_map = std::move(map);
    }
    v.root_count = count(r, options.max_objects);
    uint64_t budget = options.max_objects;
    uint64_t root_bytes = std::min<uint64_t>(options.max_decoded_chunk, 1u << 26);
    std::shared_ptr<LegacyClashMap> inline_map;
    if (version < 3 && v.root_count) {
      inline_map = std::make_shared<LegacyClashMap>();
      inline_map->kind = 1;
      inline_map->paths.emplace_back();
      inline_map->inline_masks.push_back(0);
      v.inline_clash_map = inline_map;
    }
    legacy_clash_items(r, v, none, v.root_count, version, objects, options,
                       budget, root_bytes, inline_map.get());
    return;
  }
  if (kind == "LcOpNwdSpatialHierarchy") {
    auto &v = b.value.emplace<SpatialHierarchy>();
    struct Frame {
      Id parent;
      uint32_t remaining;
      Id last_child;
    };
    std::vector<Frame> stack{{none, 1, none}};
    v.nodes.reserve(static_cast<size_t>(
        std::min<uint64_t>(options.max_objects, r.data.size() / 8 + 1)));
    while (!stack.empty()) {
      auto &f = stack.back();
      if (!f.remaining) {
        stack.pop_back();
        continue;
      }
      require(stack.size() < 128 && v.nodes.size() < options.max_objects &&
                  v.nodes.size() < none,
              "spatial tree depth/node limit");
      Id id = static_cast<Id>(v.nodes.size());
      auto &n = v.nodes.emplace_back();
      n.parent = f.parent;
      if (f.last_child != none)
        v.nodes[f.last_child].next_sibling = id;
      else if (f.parent != none)
        v.nodes[f.parent].first_child = id;
      f.last_child = id;
      --f.remaining;
      n.type = r.u32();
      check_spatial_tag(version, n.parent == none ? none : v.nodes[n.parent].type,
                        n.type);
      if (n.type == 1 || n.type == 4)
        n.fragment = r.u32();
      else if (n.type == 2 || n.type == 3 || n.type == 5) {
        auto children = count(r, options.max_objects);
        require(n.type != 5 || children <= 7,
                "dynamic spatial group child limit");
        if (children)
          stack.push_back({id, children, none});
      }
    }
  } else if (kind == "LcOpTextureSpaceElement") {
    auto &v = b.value.emplace<TextureSpaceOverrides>();
    v.implicit_node_map = implicit_node_map;
    v.embedded_map = read_texture_spaces(r, v.records, version,
                                         implicit_node_map, options);
  } else if (kind == "LcOpDBCache") {
    auto &v = b.value.emplace<CacheMetadata>();
    read_cache_metadata(v, r, version, options);
  } else if (kind == "LcOpNwdPublish") {
    auto &v = b.value.emplace<PublishInformation>();
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    std::array<std::string *, 8> strings{
        &v.title,     &v.subject,       &v.author,   &v.publisher,
        &v.copyright, &v.published_for, &v.comments, &v.keywords};
    read_publication(
        r, version, v.attribute_flags, v.flags,
        [&] {
          v.name = objects.string(r);
          v.class_name = objects.object(r);
          if (v.class_name != none) {
            const auto type = v.objects.objects.at(v.class_name).type;
            require(type == 52 || type == 82, "publication class name type");
          }
        },
        [&](unsigned i) { *strings[i] = r.string(&v.null_strings[i]); },
        [&](unsigned i, int64_t time) {
          (i ? v.expires : v.published) = time;
        });
  } else if (kind == "LcOpShadOverridesElement") {
    auto &v = b.value.emplace<NodeOverrides>();
    v.implicit_node_map = implicit_node_map;
    v.mask_value_encoding = version >= 437;
    if (version >= 437) {
      for (auto n = count(r, options.max_objects); n; --n) {
        auto &entry = v.paths.emplace_back();
        entry.path_link = r.u32();
        entry.flags = r.byte();
        entry.flags |= uint32_t(r.byte()) << 8;
      }
      uint64_t budget = options.max_objects - v.paths.size();
      auto nodes = count(r, budget);
      budget -= nodes;
      for (; nodes; --nodes) {
        auto &entry = v.nodes.emplace_back();
        entry.paths = read_path_selector(r, implicit_node_map, true, budget);
        entry.flags = r.byte();
        entry.flags |= uint32_t(r.byte()) << 8;
      }
    } else {
      std::shared_ptr<OverridePathMap> map;
      if (version < 34) {
        map = std::make_shared<OverridePathMap>();
        v.embedded_map = map;
        read_implicit_path_map(r, map->kind, map->flags, map->paths,
                               options.max_objects);
      }
      for (;;) {
        auto flags = r.u32();
        if (!flags)
          break;
        require(v.paths.size() < options.max_objects,
                "node override resource limit");
        const auto link = r.u32();
        if (map)
          map->links.push_back(link);
        v.paths.push_back({map ? none : link, flags});
      }
    }
  } else if (kind == "LcOpNwdSerial") {
    b.value.emplace<FileSerial>().value = r.string();
  } else if (kind == "LcOpNwdGeometryCompress") {
    b.value.emplace<GeometryCompression>(read_geometry_compression(r, version));
  } else if (kind == "LcOpFileDatabaseElement" ||
             kind == "LcOpFileDatabaseElementNWD") {
    auto &database = b.value.emplace<FileDatabase>();
    read_file_database(database, r, kind == "LcOpFileDatabaseElement",
                       options);
    if (!database.unread_virtual_tables.empty()) {
      std::string message = "database virtual tables not evaluated:";
      for (const auto &name : database.unread_virtual_tables)
        message += " " + name;
      throw Unsupported(std::move(message));
    }
  } else if (kind == "LcOpPropertyOverrideElement") {
    auto &v = b.value.emplace<PropertyOverrides>();
    v.implicit_node_map = implicit_node_map;
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    uint64_t budget = options.max_objects;
    auto bounded_count = [&] {
      const auto n = count(r, budget);
      budget -= n;
      return n;
    };
    v.embedded_map = read_path_dictionary(r, version, implicit_node_map, budget,
        [&](bool node, std::vector<Id> ids) {
          const auto record = static_cast<Id>(v.records.size());
          auto &entry = v.records.emplace_back();
          entry.node_scope = node;
          entry.paths = std::move(ids);
          for (auto n = bounded_count(); n; --n) {
            auto &cat = entry.categories.emplace_back();
            cat.name = r.string(&cat.name_is_null);
            for (auto j = bounded_count(); j; --j) {
              auto &p = cat.properties.emplace_back();
              p.name = objects.object(r);
              require(p.name == none || v.objects.objects.at(p.name).type == 52,
                      "property override name type");
              p.value = read_data_value(
                  r, [&] { return objects.string(r); },
                  [&] { return Reference{0, objects.object(r)}; });
            }
          }
          return record;
        });
  } else if (kind == "LcOpHyperlinksOverrideElement") {
    auto &v = b.value.emplace<HyperlinkOverrides>();
    v.implicit_node_map = implicit_node_map;
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    uint64_t budget = options.max_objects;
    auto links = [&](auto &entry) {
      read_url_list(r, version, budget, [&] {
        auto &link = entry.links.emplace_back();
        link.label = r.string(&link.label_is_null);
        link.url = r.string(&link.url_is_null);
      }, [&](bool saved) {
        if (!saved)
          return;
        auto &link = entry.links.back();
        link.category = objects.object(r);
        require(link.category == none ||
                    v.objects.objects.at(link.category).type == 52,
                "hyperlink category type");
      }, [&](uint32_t n) {
        auto &points = entry.links.back().positions;
        points.resize(n);
        for (auto &xyz : points)
          for (auto &x : xyz)
            x = r.read<double>();
      });
    };
    v.embedded_map = read_path_dictionary(r, version, implicit_node_map, budget,
        [&](bool node, std::vector<Id> ids) {
          if (node) {
            auto &entry = v.nodes.emplace_back();
            entry.paths = std::move(ids);
            links(entry);
            return static_cast<Id>(v.nodes.size() - 1);
          }
          auto &entry = v.paths.emplace_back();
          entry.path_link = ids.front();
          links(entry);
          return static_cast<Id>(v.paths.size() - 1);
        });
  } else if (kind == "LcOpOdyScenePropsChunk") {
    auto &v = b.value.emplace<SceneProperties>();
    v.saved_filename = r.string();
    if (version >= 402)
      guid(r, v.guid.emplace());
    v.legacy_value = r.u64();
  } else if (kind == "LcOpToolElement") {
    auto &v = b.value.emplace<ToolState>();
    v.saved_tool = r.u32();
    v.effective_tool = version < 119 && !v.saved_tool ? none : v.saved_tool;
    if (version >= 408 && v.saved_tool == 700)
      v.plugin_name = r.string();
  } else if (kind == "LcOpGraphicsSystemElement") {
    b.value.emplace<GraphicsSystemState>().saved_value = r.u32();
  } else if (kind == "LcOpXRefTable") {
    b.value = read_xref_table(r, options);
  } else if (kind == "LcOpBackgroundElement") {
    auto &v = b.value.emplace<Background>();
    if (version >= 110)
      v.mode = r.read<int32_t>();
    v.colors.resize(version < 110 ? 1 : version < 112 ? 4 : 7);
    for (auto &c : v.colors)
      for (auto &x : c)
        x = r.read<double>();
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    if (version >= 214)
      v.paper_style = objects.object(r);
    if (version >= 252)
      v.asset = objects.object(r);
  } else if (kind == "LcTlSimulateTimeElement" ||
             kind == "LcTlSimulateDurationElement") {
    std::optional<int32_t> module;
    if (version < 241) {
      module = r.read<int32_t>();
      if (*module > 8)
        throw Unsupported("TimeLiner simulation module version");
    }
    if (kind == "LcTlSimulateTimeElement") {
      auto &v = b.value.emplace<TimeLinerClock>();
      v.module_version = module;
      v.time = version < 90 ? r.read<int32_t>() : r.read<int64_t>();
    } else {
      auto &v = b.value.emplace<TimeLinerSimulation>();
      v.wire_version = version;
      v.module_version = module;
      int m = module.value_or(8);
      auto time = [&](uint32_t boundary) {
        const auto index = static_cast<uint32_t>(v.times.size());
        v.times.push_back(version < boundary ? r.read<int32_t>()
                                             : r.read<int64_t>());
        v.ordered_fields.push_back({TimeLinerFieldKind::time, index});
      };
      auto integer = [&] {
        const auto index = static_cast<uint32_t>(v.integers.size());
        v.integers.push_back(r.read<int32_t>());
        v.ordered_fields.push_back({TimeLinerFieldKind::integer, index});
      };
      auto flag = [&] {
        const auto index = static_cast<uint32_t>(v.booleans.size());
        v.booleans.push_back(boolean(r));
        v.ordered_fields.push_back({TimeLinerFieldKind::boolean, index});
      };
      auto string = [&] {
        const auto index = static_cast<uint32_t>(v.strings.size());
        v.strings.push_back(r.string(&v.string_nulls.at(index)));
        v.ordered_fields.push_back({TimeLinerFieldKind::string, index});
      };
      time(233);
      integer();
      time(233);
      integer();
      if (m >= 4) {
        flag();
        string();
      }
      if (m >= 6)
        integer();
      if (m >= 7) {
        flag();
        if (version >= 56)
          integer();
        if (version >= 85) {
          string();
          integer();
          integer();
          time(0);
          time(0);
          flag();
          flag();
        }
        if (version >= 89)
          flag();
        if (version >= 95) {
          integer();
          v.animation_path = string_pair(r, &v.animation_path_nulls);
          v.ordered_fields.push_back(
              {TimeLinerFieldKind::animation_path, 0});
        }
      }
    }
  } else if (kind == "LcTlAppearanceDefinitionsElement" ||
             kind == "LcTlTaskTypeDefinitionsElement" ||
             kind == "LcTlDefaultStatusElement") {
    auto &v = b.value.emplace<LegacyTimeLinerDefinitions>();
    if (version < 241) {
      v.module_version = r.read<int32_t>();
      if (*v.module_version > 8)
        throw Unsupported("legacy TimeLiner definitions module version");
    }
    auto state = [&] {
      LegacyTimeLinerState s;
      s.flag = boolean(r);
      for (auto &x : s.parameters)
        x = r.read<int32_t>();
      return s;
    };
    if (kind == "LcTlDefaultStatusElement")
      v.default_status = state();
    else if (kind == "LcTlAppearanceDefinitionsElement") {
      for (auto n = count(r, options.max_objects); n; --n) {
        auto &a = v.appearances.emplace_back();
        a.name = r.string();
        for (auto &x : a.color)
          x = r.read<int32_t>();
        a.opacity = r.read<double>();
      }
    } else {
      for (auto n = count(r, options.max_objects); n; --n) {
        auto &t = v.task_types.emplace_back();
        t.name = r.string();
        t.legacy_name = r.string();
        t.states.push_back(state());
        t.states.push_back(state());
        t.flag = boolean(r);
        if (version >= 56) {
          t.states.push_back(state());
          t.states.push_back(state());
        }
        if (version >= 85)
          t.states.push_back(state());
      }
    }
  } else if (kind == "LcOdpDBDatabaseLinksElement") {
    auto &v = b.value.emplace<DatabaseLinks>();
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    for (auto n = count(r, options.max_objects); n; --n) {
      auto &link = v.links.emplace_back();
      link.name = objects.object(r);
      require(link.name == none || v.objects.objects.at(link.name).type == 52,
              "database link name is not a name object");
      link.tagged_sql = r.string();
      auto size = r.u32();
      auto bytes = r.raw(size);
      link.encoded_connection.assign(bytes.begin(), bytes.end());
      link.hold_open = boolean(r);
      link.active = boolean(r);
      for (auto c = count(r, options.max_objects); c; --c) {
        auto &f = link.fields.emplace_back();
        f.field = r.string();
        f.display = r.string();
      }
    }
    // Preserve every record before attempting configuration decoding.
    for (auto &link : v.links)
      link.tagged_connection =
          decode_database_connection(link.encoded_connection);
  } else if (kind == "LcOpGuidStore") {
    read_guid_store(b.value.emplace<GuidStore>(), r, options);
  } else if (kind == "LcOpGridElement") {
    auto &v = b.value.emplace<Grids>();
    uint64_t remaining = options.max_objects;
    auto grid_count = [&] {
      auto n = count(r, remaining);
      remaining -= n;
      return n;
    };
    struct Checkpoint {
      size_t pos, systems, lines, segments;
      uint32_t type;
    } first{};
    uint64_t slots = 0;
    try {
      for (auto n = grid_count(); n; --n) {
        auto &s = v.systems.emplace_back();
        s.label = r.string(&s.label_is_null);
        for (auto &x : s.frame)
          x = r.read<double>();
        for (auto c = grid_count(); c; --c) {
          auto &l = s.lines.emplace_back();
          l.label = r.string(&l.label_is_null);
          for (auto &x : l.parameters)
            x = r.read<double>();
          for (auto &x : l.flags)
            x = r.byte();
          for (auto k = grid_count(); k; --k) {
            auto &segment = l.segments.emplace_back();
            segment.type = r.u32();
            if (segment.type != 5 && segment.type != 2) {
              // Known writers emit only the enum. Both readers keep a null
              // curve at this index. Never assume that layout for future types.
              if (version > 455)
                throw Unsupported("grid segment type " +
                                  std::to_string(segment.type));
              if (!slots)
                first = {r.pos, v.systems.size(), s.lines.size(),
                         l.segments.size(), segment.type};
              ++slots;
              continue;
            }
            for (unsigned i = 0; i < (segment.type == 5 ? 2u : 3u); ++i) {
              auto &point = segment.points.emplace_back();
              for (auto &x : point)
                x = r.read<double>();
            }
          }
        }
        for (auto c = grid_count(); c; --c) {
          auto &level = s.levels.emplace_back();
          level.label = r.string(&level.label_is_null);
          level.elevation = r.read<double>();
        }
        if (version >= 401)
          s.locked_level = r.read<int32_t>();
      }
      if (version >= 401) {
        v.active_system = r.read<int32_t>();
        v.render_mode = r.read<int32_t>();
      }
      if (slots) {
        r.exact();
        b.diagnostic = "grid segments without curve data: " +
                       std::to_string(slots) + ", first type " +
                       std::to_string(first.type);
      }
    } catch (const Error &e) {
      if (!slots)
        throw;
      // An extension or malformed suffix cannot establish the boundary.
      // Expose only the prefix and keep the original bytes after its tag.
      r.pos = first.pos;
      v.systems.resize(first.systems);
      auto &s = v.systems.back();
      s.lines.resize(first.lines);
      auto &segments = s.lines.back().segments;
      segments.resize(first.segments);
      s.levels.clear();
      s.locked_level.reset();
      v.active_system.reset();
      v.render_mode.reset();
      throw Unsupported("grid segment type " +
                        std::to_string(segments.back().type) +
                        ", invalid suffix: " + e.what());
    }
  } else if (kind == "LcTlGUISettingsElement") {
    auto &v = b.value.emplace<TimeLinerGui>();
    if (version < 241) {
      v.module_version = r.read<int32_t>();
      if (*v.module_version > 8)
        throw Unsupported("TimeLiner GUI module version");
    }
    if (version < 59)
      return;
    for (auto n = count(r, options.max_objects); n; --n) {
      auto name = r.string();
      auto value = r.read<int32_t>();
      v.columns.emplace_back(std::move(name), value);
    }
    if (version >= 61 && version <= 234) {
      v.legacy_value = r.read<int32_t>();
      for (auto n = count(r, options.max_objects); n; --n) {
        std::array<int32_t, 2> pair;
        for (auto &x : pair)
          x = r.read<int32_t>();
        v.legacy_pairs.push_back(pair);
      }
    }
  } else if (kind == "LcOpHeadlightElement") {
    auto &v = b.value.emplace<Headlight>();
    v.ambient = r.read<double>();
    v.secondary_value = r.read<double>();
  } else if (kind == "LcOpCullingElement") {
    auto &v = b.value.emplace<Culling>();
    v.area_cull_threshold = r.read<double>();
    if (version >= 105)
      v.near_mode = r.u32();
    v.near_distance = r.read<double>();
    if (version >= 105)
      v.far_mode = r.u32();
    v.far_distance = r.read<double>();
    if (version >= 65)
      v.backface_mode = r.u32();
  } else if (kind == "LcOpSpeedElement") {
    b.value = NavigationSpeed{r.read<double>()};
  } else if (kind == "LcOpNextCommentIdElement") {
    auto &v = b.value.emplace<CommentIds>();
    v.next = r.u64();
    if (version >= 86)
      v.second_counter = r.u64();
  } else {
    auto &v = b.value.emplace<SavedItems>();
    v.root_count =
        kind == "LcOpCurrentAnimationElement" || kind == "LcOpOdyFileInfoChunk"
            ? 1
            : count(r, options.max_objects);
    ObjectReader objects(r.data, v.objects, version, options, nullptr, false,
                         schemas);
    uint64_t schema_budget = options.max_objects;
    items(r, v, none, v.root_count, version, schemas, options, objects,
          schema_budget, 0, 0,
          kind == "LcOpCurrentAnimationElement" ? 1
          : kind == "LcOpOdyFileInfoChunk"      ? 70
                                                : none);
    if (kind == "LcOpClashElement") {
      read_ignore_plugins(r, v, options);
      read_source_references(r, v.source_references, objects, version, options);
    }
  }
}
} // namespace
std::optional<std::array<double, 3>> SavedLight::direction() const noexcept {
  if (kind == SavedLightKind::point)
    return std::nullopt;
  std::array<double, 3> d{};
  for (size_t i = 0; i < d.size(); ++i)
    d[i] = target[i] - position[i];
  const double length = std::hypot(d[0], d[1], d[2]);
  if (!std::isfinite(length) || length == 0)
    return std::nullopt;
  for (double &x : d)
    x /= length;
  return d;
}

SavedLightIndex::SavedLightIndex(const Scene &scene, Id block) {
  using detail::require;
  require(bool(scene.products), "saved light block missing");
  const auto source = detail::light_block(*scene.products, block, &scene);
  const auto *saved = &source.saved;
  entries_.resize(saved->items.size());
  model_ = source.model;
  if (model_ == none)
    return;
  using Guid = std::array<uint8_t, 16>;
  // monostate is an explicitly null (or pre-252 absent) asset. It is
  // eligible only for the full state comparison.
  using Identity = std::variant<std::monostate, Guid, std::string_view>;
  using Key = std::pair<uint32_t, Identity>;
  auto key = [&](const ObjectGraph &graph, Id gid,
                 const Object &o) -> std::optional<Key> {
    if (o.type < 27 || o.type > 29)
      return {};
    if (scene.version < 252) {
      if (!o.references.empty())
        return {};
      return Key{o.type, {}};
    }
    if (o.references.size() != 1)
      return {};
    auto asset = o.references.front();
    if (asset.object == none)
      return Key{o.type, {}};
    if (asset.graph != gid || asset.object >= graph.objects.size())
      return {};
    const auto &a = graph.objects[asset.object];
    if (a.type != detail::protein_asset_wire_type(scene.version))
      return {};
    if (a.type == 185) {
      if (a.strings.empty())
        return {};
      auto text = resolve_string(graph, a.strings[0]);
      if (text.empty())
        return {};
      return Key{o.type, text};
    }
    if (scene.version < 411)
      return {};
    auto fields = protein_asset_fields(graph, asset.object, scene.version, gid);
    if (!fields.guid || *fields.guid == Guid{})
      return {};
    return Key{o.type, *fields.guid};
  };
  struct Group {
    std::vector<Reference> refs;
    Id first = none;
  };
  // Floating point bits preserve signed zero and avoid ordering NaNs.
  struct State {
    Id group, flags;
    std::array<uint32_t, 2> words{};
    std::array<uint64_t, 21> values{};
    auto operator<=>(const State &) const = default;
  };
  auto state = [&](Id group, const Object &o) -> std::optional<State> {
    const auto count =
        o.type == 27 ? 12u : (o.type == 28 ? 15u : 20u) + (scene.version >= 5);
    if (o.integers.size() != (scene.version < 5 ? 2u : 1u) ||
        o.numbers.size() != count)
      return {};
    State x{group, o.flags};
    std::copy(o.integers.begin(), o.integers.end(), x.words.begin());
    for (size_t i = 0; i < count; ++i)
      x.values[i] = std::bit_cast<uint64_t>(o.numbers[i]);
    return x;
  };
  struct AssetGroup {
    Id id;
    Group matches;
  };
  std::map<Key, AssetGroup> groups;
  std::map<State, Group> states;
  struct Pending {
    Id item;
    Group *asset, *state;
  };
  std::vector<Pending> pending;
  for (Id i = 0; i < saved->items.size(); ++i) {
    const auto &light = saved->items[i].light;
    if (!light || light->object == none)
      continue;
    require(light->object < saved->objects.objects.size(),
            "invalid saved light ID");
    const auto &o = saved->objects.objects[light->object];
    auto k = key(saved->objects, 0, o);
    if (!k)
      continue;
    auto &g =
        groups.try_emplace(*k, AssetGroup{static_cast<Id>(groups.size()), {}})
            .first->second;
    Group *full = nullptr;
    if (auto x = state(g.id, o))
      full = &states[*x];
    auto &entry = entries_[i];
    entry.basis = k->second.index() == 1   ? Basis::protein_guid
                  : k->second.index() == 2 ? Basis::json_content
                                           : Basis::no_asset;
    pending.push_back({i, k->second.index() ? &g.matches : nullptr, full});
  }
  if (groups.empty())
    return;
  const auto &graphs = scene.models[model_].graphs;
  require(graphs.size() < none, "light index graph limit");
  for (Id g = 0; g < graphs.size(); ++g) {
    const auto &graph = graphs[g];
    require(graph.objects.size() < none, "light index object limit");
    for (Id i = 0; i < graph.objects.size(); ++i) {
      const auto &o = graph.objects[i];
      if (o.type < 27 || o.type > 29)
        continue;
      auto k = key(graph, g, o);
      if (!k)
        continue;
      auto it = groups.find(*k);
      if (it == groups.end())
        continue;
      if (k->second.index())
        it->second.matches.refs.push_back({g, i});
      if (auto x = state(it->second.id, o)) {
        auto at = states.find(*x);
        if (at != states.end())
          at->second.refs.push_back({g, i});
      }
    }
  }
  auto store = [&](Group *g, Range &range) {
    if (!g)
      return;
    if (g->first == none) {
      require(g->refs.size() < none - matches_.size(), "light candidate limit");
      g->first = static_cast<Id>(matches_.size());
      matches_.insert(matches_.end(), g->refs.begin(), g->refs.end());
    }
    range = {g->first, static_cast<Id>(g->refs.size())};
  };
  for (const auto &q : pending) {
    auto &e = entries_[q.item];
    store(q.asset, e.asset);
    store(q.state, e.state);
  }
}
std::span<const Reference> SavedLightIndex::candidates(Id item) const {
  const auto &r = entry(item).asset;
  return std::span<const Reference>(matches_).subspan(r.first, r.count);
}
std::span<const Reference> SavedLightIndex::state_candidates(Id item) const {
  const auto &r = entry(item).state;
  return std::span<const Reference>(matches_).subspan(r.first, r.count);
}
const SavedLightIndex::Entry &SavedLightIndex::entry(Id item) const {
  detail::require(item < entries_.size(), "saved light item outside block");
  return entries_[item];
}

void detail::read_guid_store(GuidStore &v, Cursor &r, const Options &options) {
  v.present = boolean(r);
  if (v.present) {
    auto n = count(r, options.max_objects);
    // GUIDs have a fixed 16-byte layout with no inter-entry padding.
    // Validate before allocating and copy the complete array once.
    require(n <= (r.data.size() - r.pos) / 16, "truncated GUID store");
    auto bytes = r.raw(size_t(n) * 16);
    v.guids.resize(n);
    if (n)
      std::memcpy(v.guids.data(), bytes.data(), bytes.size());
  }
}
namespace {
Id select_local(const Model &m, const LegacyPathDictionary &map,
                std::span<const Id> targets, std::span<const Id> ids,
                bool node_scope, bool signed_nulls, bool &complete) {
  using namespace detail;
  // ReadPathsBetween votes on object identity, not on path numbers.
  std::map<std::pair<Id, Id>, std::pair<Id, size_t>> votes;
  Id selected = none;
  size_t best = 0, first = ids.size();
  for (size_t i = 0; i < ids.size(); ++i) {
    const auto id = ids[i];
    if (id == none || (signed_nulls && id > uint32_t(INT32_MAX)) || (!id && !map.kind))
      continue;
    if (id >= targets.size() || targets[id] == none) {
      complete = false;
      continue;
    }
    const auto path = targets[id];
    if (!node_scope) {
      selected = path;
      break;
    }
    const auto ref = path_reference(m, path);
    auto &vote = votes.try_emplace({ref.graph, ref.object}, Id(i), 0).first->second;
    if (++vote.second > best || (vote.second == best && vote.first < first)) {
      first = vote.first;
      best = vote.second;
      selected = targets[ids[first]];
    }
  }
  return selected;
}
bool bind_presenter(PresenterData &v, const Model &m) {
  if (m.paths.empty() || !v.material_map)
    return false;
  bool complete = true;
  auto bind = [&](const auto &records, const LegacyPathDictionary &map,
                  const std::vector<Id> &targets, std::vector<Id> &result,
                  bool signed_nulls) {
    result.reserve(records.size());
    for (const auto &b : records)
      result.push_back(select_local(m, map, targets, b.paths, b.node_scope,
                                    signed_nulls, complete));
  };
  auto resolve = [&](const auto &map) {
    return detail::embedded_targets(m, map.kind, map.paths);
  };
  const auto materials = resolve(*v.material_map);
  bind(v.material_bindings, *v.material_map, materials, v.material_targets,
       v.material_version == 1);
  if (v.texture_map == v.material_map)
    bind(v.texture_bindings, *v.texture_map, materials, v.texture_targets, false);
  else if (v.texture_map)
    bind(v.texture_bindings, *v.texture_map, resolve(*v.texture_map),
         v.texture_targets, false);
  return complete;
}
template <class T> bool bind_dictionary(T &v, const Model &m) {
  using namespace detail;
  const auto &map = *v.embedded_map;
  if (m.paths.empty() || map.paths.empty())
    return false;
  const auto targets = embedded_targets(m, map.kind, map.paths);
  bool complete = true;
  v.embedded_targets.reserve(map.entries.size());
  for (const auto &key : map.entries) {
    std::span<const Id> ids;
    if constexpr (std::is_same_v<T, HyperlinkOverrides>) {
      if (key.node_scope)
        ids = v.nodes.at(key.record).paths;
      else
        ids = {&v.paths.at(key.record).path_link, 1};
    } else {
      ids = v.records.at(key.record).paths;
    }
    v.embedded_targets.push_back(select_local(m, map, targets, ids, key.node_scope,
                                               false, complete));
  }
  return complete;
}
} // namespace
void detail::bind_product_paths(ProductBlock &block, std::string_view chunk,
                                const std::vector<Model> &models) {
  if (block.status != ProductStatus::decoded) {
    const auto *p = std::get_if<PresenterData>(&block.value);
    if (block.status != ProductStatus::partial || !p || !p->selectors_decoded)
      return;
  }
  std::visit(
      [&](auto &v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, PresenterData> ||
                      std::is_same_v<T, TextureSpaceOverrides> ||
                      std::is_same_v<T, NodeOverrides> ||
                      std::is_same_v<T, HyperlinkOverrides> ||
                      std::is_same_v<T, PropertyOverrides> ||
                      std::is_same_v<T, SavedItems>) {
          v.model = none;
          v.associations_verified = false;
          if constexpr (std::is_same_v<T, PresenterData>) {
            v.material_targets.clear();
            v.texture_targets.clear();
          }
          if constexpr (std::is_same_v<T, SavedItems>) {
            v.legacy_clash_targets.clear();
            v.legacy_selection_targets.clear();
            bool have_paths = v.embedded_path_map() && !v.inline_clash_map &&
                              !v.items.empty();
            auto valid = saved_path_links(v, [&](Id id) {
              have_paths |= id != none;
              return true;
            });
            // File/sheet metadata and other path-free collections do not
            // require a scene model; their non-path identities remain raw.
            if (valid && !have_paths)
              return;
          }
          auto split = chunk.rfind('\\');
          auto source =
              split == chunk.npos ? std::string_view{} : chunk.substr(0, split);
          for (size_t i = 0; i < models.size(); ++i) {
            if (models[i].name != source)
              continue;
            if (v.model != none) {
              v.model = none;
              block.status = ProductStatus::partial;
              block.diagnostic = "ambiguous product model namespace";
              return;
            }
            v.model = static_cast<Id>(i);
          }
          if constexpr (std::is_same_v<T, SavedItems>) {
            if (v.embedded_path_map()) {
              if (v.model != none && !v.implicit_node_map)
                v.associations_verified = bind_saved_map(v, models[v.model]);
              if (!v.associations_verified) {
                block.status = ProductStatus::partial;
                block.diagnostic = v.legacy_selection_map
                    ? "unresolved embedded selection path"
                    : "unresolved embedded clash path";
              }
              return;
            }
          }
          if constexpr (std::is_same_v<T, PresenterData>) {
            if (v.legacy_version) {
              if (v.model != none && !v.implicit_node_map)
                v.associations_verified = bind_presenter(v, models[v.model]);
              if (!v.associations_verified) {
                block.status = ProductStatus::partial;
                if (block.diagnostic.empty())
                  block.diagnostic = "unresolved embedded Presenter path";
              }
              return;
            }
          }
          if constexpr (std::is_same_v<T, HyperlinkOverrides> ||
                        std::is_same_v<T, PropertyOverrides> ||
                        std::is_same_v<T, TextureSpaceOverrides>) {
            v.embedded_targets.clear();
            if (v.embedded_map) {
              if (v.model != none && !v.implicit_node_map)
                v.associations_verified = bind_dictionary(v, models[v.model]);
              if (!v.associations_verified) {
                block.status = ProductStatus::partial;
                block.diagnostic = "unresolved local dictionary selector";
              }
              return;
            }
          }
          if constexpr (std::is_same_v<T, NodeOverrides>) {
            if (v.embedded_map) {
              if (v.model != none && !v.implicit_node_map)
                v.associations_verified = bind_override_map(v, models[v.model]);
              if (!v.associations_verified) {
                block.status = ProductStatus::partial;
                block.diagnostic = "unresolved embedded node override path";
              }
              return;
            }
          }
          if (v.model != none && !v.implicit_node_map) {
            auto valid_id = [&](Id id) {
              return id == none || id < models[v.model].paths.size();
            };
            auto valid_selectors = [&](const auto &entries) {
              return std::all_of(entries.begin(), entries.end(),
                                 [&](const auto &entry) {
                                   return entry.paths.size() == 1 &&
                                          valid_id(entry.paths.front());
                                 });
            };
            if constexpr (std::is_same_v<T, SavedItems>)
              v.associations_verified = saved_path_links(v, valid_id);
            else if constexpr (std::is_same_v<T, PresenterData>)
              v.associations_verified = valid_selectors(v.material_bindings) &&
                                        valid_selectors(v.texture_bindings);
            else if constexpr (std::is_same_v<T, TextureSpaceOverrides> ||
                               std::is_same_v<T, PropertyOverrides>)
              v.associations_verified = valid_selectors(v.records);
            else
              v.associations_verified =
                  valid_selectors(v.nodes) &&
                  std::all_of(v.paths.begin(), v.paths.end(),
                              [&](const auto &entry) {
                                return valid_id(entry.path_link);
                              });
          }
          if (!v.associations_verified) {
            block.status = ProductStatus::partial;
            block.diagnostic =
                "product path association missing/outside model or implicit";
          }
        }
      },
      block.value);
}
#include "sheet_catalog.inc"
SheetFileInfoData decode_sheet_file_info(
    std::span<const uint8_t> bytes, uint32_t version, SheetStreamProfile profile,
    uint32_t context, Options options,
    std::span<const SchemaDefinition> schemas) {
  using namespace detail;
  require(profile == SheetStreamProfile::freedom_2013 ||
              profile == SheetStreamProfile::manage_2026,
          "unknown sheet stream profile");
  require(version <= 455 && (profile != SheetStreamProfile::freedom_2013 ||
                             version < 431),
          "unsupported sheet stream version");
  require(context <= 3 || (context == 6 &&
                            profile == SheetStreamProfile::manage_2026),
          "unsupported sheet stream context");
  require(bytes.size() <= options.max_decoded_chunk,
          "sheet file information size limit");
  SheetFileInfoData result;
  result.serialized_file_slots = context != 0;
  auto &saved = result.saved;
  saved.root_count = 1;
  Cursor r(bytes, "sheet file information");
  ObjectReader objects(bytes, saved.objects, version, options, nullptr, false,
                       schemas);
  uint64_t schema_budget = options.max_objects;
  items(r, saved, none, 1, version, schemas, options, objects, schema_budget, 0,
        0, 70, result.serialized_file_slots ? &result.attachments : nullptr);
  r.exact();
  return result;
}

static char16_t sheet_separator(SheetStreamProfile profile) {
  if (profile == SheetStreamProfile::freedom_2013)
    return u'?';
  detail::require(profile == SheetStreamProfile::manage_2026,
                  "unknown sheet stream profile");
  return u'\n';
}
SheetFileKey split_sheet_file_key(std::u16string_view key,
                                  SheetStreamProfile profile) {
  key = key.substr(0, key.find(u'\0'));
  const auto i = key.find(sheet_separator(profile));
  if (i == key.npos)
    return {key, std::nullopt};
  return {key.substr(0, i), key.substr(i + 1)};
}
std::u16string combine_sheet_file_key(std::u16string_view file,
                                      std::u16string_view sheet,
                                      SheetStreamProfile profile) {
  const auto separator = sheet_separator(profile);
  std::u16string result(file.substr(0, file.find(u'\0')));
  sheet = sheet.substr(0, sheet.find(u'\0'));
  if (!sheet.empty()) {
    result.push_back(separator);
    result.append(sheet);
  }
  return result;
}
SheetCacheSelection sheet_cache_selection(const SavedItems &file_info,
                                          std::u16string_view requested) {
  using Status = SheetCacheStatus;
  SheetCacheSelection result;
  const auto &items = file_info.items;
  if (file_info.root_count != 1 || items.empty() || !items[0].file_info ||
      !items[0].complete || items.size() > size_t(INT32_MAX))
    return result;
  const auto &file = *items[0].file_info;
  // FindSheet and IndexOfSheetId distinguish null from an allocated empty
  // string and compare the UTF-16 units through the first zero.
  auto lookup = [&](const std::optional<std::u16string> &key, Id &first,
                    uint32_t &matches) {
    for (Id i = 1; i < items.size(); ++i) {
      const auto &item = items[i];
      if (item.parent != 0 || !item.complete || !item.sheet_info)
        return false;
      const auto &info = *item.sheet_info;
      if (key.has_value() == info.sheet_id_is_null)
        continue;
      if (key) {
        const auto id = detail::xref_string(info.sheet_id, true);
        if (!id.valid) {
          result.status = Status::invalid_encoding;
          return false;
        }
        if (*key != id.value)
          continue;
      }
      if (!matches++)
        first = i;
    }
    return true;
  };
  requested = requested.substr(0, requested.find(u'\0'));
  if (!requested.empty()) {
    result.sheet.emplace(requested);
  } else {
    std::optional<std::u16string> current;
    if (!file.default_sheet_id_is_null) {
      auto id = detail::xref_string(file.default_sheet_id, true);
      if (!id.valid) {
        result.status = Status::invalid_encoding;
        return result;
      }
      current = std::move(id.value);
    }
    if (!lookup(current, result.current, result.current_matches))
      return result;
    if (result.current == none) {
      result.status = Status::current_not_found;
      return result;
    }
    const auto &info = *items[result.current].sheet_info;
    if (info.initial_sheet && !info.initial_sheet_is_null) {
      auto id = detail::xref_string(*info.initial_sheet, true);
      if (!id.valid) {
        result.status = Status::invalid_encoding;
        return result;
      }
      result.sheet = std::move(id.value);
    }
  }
  if (!lookup(result.sheet, result.selected, result.selected_matches))
    return result;
  if (result.selected == none) {
    result.status = Status::unindexed;
  } else {
    result.status = Status::indexed;
    // FileInfo has only direct, leaf SheetInfo children, checked above.
    result.sheet_index = static_cast<int32_t>(result.selected - 1);
  }
  return result;
}
std::optional<std::u16string> sheet_cache_filename(std::u16string_view file,
                                                   int32_t sheet_index,
                                                   SheetStreamProfile profile) {
  detail::require(profile == SheetStreamProfile::freedom_2013 ||
                      profile == SheetStreamProfile::manage_2026,
                  "unknown sheet stream profile");
  file = file.substr(0, file.find(u'\0'));
  if (file.empty() || sheet_index < -1)
    return std::nullopt;
  const bool legacy = profile == SheetStreamProfile::freedom_2013;
  const auto end = file.find_last_of(legacy ? u"\\." : u"\\/.");
  auto stem = end != file.npos && file[end] == u'.' ? file.substr(0, end) : file;
  const size_t limit = legacy ? 260 : 255;
  if (stem.size() + 4 >= limit)
    return std::nullopt;
  std::u16string name(stem);
  if (sheet_index != -1) {
    name.push_back(u'-');
    for (char c : std::to_string(sheet_index))
      name.push_back(static_cast<char16_t>(c));
  }
  name += u".nwc";
  if (name == file || name.size() >= limit)
    return std::nullopt;
  return name;
}

SheetCatalog Document::read_sheet_catalog() const {
  return sheet_catalog(read_products_impl(ProductFilter::catalog, {}));
}
ProductData Document::read_sheet_products() const {
  return read_products_impl(ProductFilter::sheet, {});
}
ProductData Document::read_products() const {
  return read_products_impl(ProductFilter::all, {});
}
ProductData Document::read_products_impl(
    ProductFilter filter, std::optional<std::string_view> selected) const {
  ProductData out;
  out.version = version();
  out.chunks = chunks();
  out.blocks.resize(chunks().size());
  auto schema_count =
      std::count_if(chunks().begin(), chunks().end(), [](const Chunk &c) {
        return c.name == "LcOpCommonSchemas";
      });
  for (size_t i = 0; i < chunks().size(); ++i)
    if (chunks()[i].name == "LcOpCommonSchemas") {
      auto &b = out.blocks[i];
      if (schema_count > 1) {
        b.status = ProductStatus::failed;
        b.diagnostic = "duplicate common schema table";
        continue;
      }
      std::vector<uint8_t> bytes;
      try {
        bytes = read_chunk(i);
        b.decoded_bytes = bytes.size();
        out.schemas = decode_schemas(bytes, version());
        b.consumed_bytes = bytes.size();
        b.status = ProductStatus::decoded;
      } catch (const Error &e) {
        b.status = ProductStatus::failed;
        b.diagnostic = e.what();
        b.unparsed_tail = std::move(bytes);
      }
    }
  const bool implicit_node_map = std::any_of(
      chunks().begin(), chunks().end(), [](const Chunk &chunk) {
        return sheet_parts(chunk.name).second == "LcOpNwfSceneSet";
      });
  detail::parallel_for(chunks().size(), options().threads, [&](size_t i) {
    const auto &c = chunks()[i];
    auto kind = std::string_view(c.name);
    if (auto pos = kind.rfind('\\'); pos != kind.npos)
      kind.remove_prefix(pos + 1);
    if ((filter == ProductFilter::catalog &&
         c.name != "LcOpOdyFileInfoChunk") ||
        (filter == ProductFilter::sheet && !sheet_product(kind) &&
         c.name != "LcOpXRefTable") ||
        (selected && detail::outside_sheet(c.name, *selected)))
      return;
    auto &b = out.blocks[i];
    if (!supported(kind))
      return;
    const bool fixed_cipher =
        c.flags == 3 &&
        (kind == "LcOpNwdSerial" || kind == "LcOpNwdGeometryCompress");
    if ((c.flags > 1 && !fixed_cipher) ||
        ((c.prefix_bytes || c.index_bytes) &&
         kind != "LcOpFileDatabaseElementNWD")) {
      b.diagnostic = "unsupported product chunk envelope";
      return;
    }
    std::vector<uint8_t> bytes;
    try {
      bytes = read_product_payload(i);
    } catch (const Error &e) {
      b.status = ProductStatus::failed;
      b.diagnostic = e.what();
      return;
    }
    b.decoded_bytes = bytes.size();
    if (kind == "LcOpDBCache" && cache_document_name(bytes)) {
      b.value = CacheDocumentName{
          std::string(reinterpret_cast<const char *>(bytes.data()),
                      bytes.size())};
      b.consumed_bytes = bytes.size();
      b.status = ProductStatus::decoded;
      return;
    }
    detail::Cursor r(bytes, c.name);
    try {
      decode(b, r, kind, version(), out.schemas, options(), implicit_node_map);
      if (auto *saved = std::get_if<SavedItems>(&b.value))
        saved->implicit_node_map = implicit_node_map;
      r.exact();
      b.status = ProductStatus::decoded;
      if (auto *presenter = std::get_if<PresenterData>(&b.value))
        presenter->selectors_decoded = true;
      if (presenter_kind(kind)) {
        auto check = [&](const LightWorksArchive &a) {
          if (!a.complete && b.status == ProductStatus::decoded) {
            b.status = ProductStatus::partial;
            b.diagnostic = a.diagnostic;
          }
        };
        std::visit([&](const auto &value) {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, PresenterEnvironment>)
            check(value.archive);
          else if constexpr (std::is_same_v<T, RenderStyleData>) {
            if (value.entity)
              check(*value.entity);
          } else if constexpr (std::is_same_v<T, PresenterData> ||
                               std::is_same_v<T, PresenterLights> ||
                               std::is_same_v<T, PresenterForeground> ||
                               std::is_same_v<T, PresenterRpcData>)
            for (const auto &a : value.archives)
              check(a);
        }, b.value);
      }
      if (auto *v = std::get_if<CurrentView>(&b.value))
        v->chunk_name = c.name;
    } catch (const Unsupported &e) {
      b.status = ProductStatus::partial;
      b.diagnostic = e.what();
    } catch (const Error &e) {
      b.status = ProductStatus::failed;
      b.diagnostic = e.what();
    }
    b.consumed_bytes = r.pos;
    if (b.status != ProductStatus::decoded)
      b.unparsed_tail.assign(bytes.begin() + r.pos, bytes.end());
  });
  return out;
}
void detail::read_cache_metadata(CacheMetadata &v, Cursor &r, uint32_t version,
                                 const Options &options) {
  v.version = r.read<int32_t>();
  if (v.version == 5 && version >= 72 && version < 92) {
    auto &legacy = v.legacy.emplace();
    legacy.plugin = r.string(&legacy.plugin_is_null);
    legacy.plugin_version = r.read<int32_t>();
    legacy.collapse_type = r.read<int32_t>();
    legacy.prefix_word = r.u32();
    if (legacy.prefix_word != 0)
      throw UnsupportedLayout("legacy cache prefix word");
    v.source_filename = r.string(&v.source_filename_is_null);
    v.source_timestamp = r.read<int64_t>();
    v.source_size = r.u64();
    ObjectReader objects(r.data, v.objects, version, options);
    uint64_t budget = std::min<uint64_t>(1000000, options.max_objects);
    read_nw5_cache_tail(r, v.references, legacy.option_count,
                        legacy.option_values, objects, version, options, budget);
    for (auto &word : legacy.trailing_words)
      word = r.u32();
    if (legacy.trailing_words[0] || legacy.trailing_words[1])
      throw UnsupportedLayout("legacy cache trailing words");
    return;
  }
  if (v.version != 7)
    throw UnsupportedLayout("cache metadata module version");
  v.flags = r.u32();
  v.source_filename = r.string(&v.source_filename_is_null);
  v.source_sheet = r.string(&v.source_sheet_is_null);
  v.source_timestamp = r.read<int64_t>();
  v.source_size = r.u64();
  ObjectReader objects(r.data, v.objects, version, options);
  uint64_t budget = std::min<uint64_t>(1000000, options.max_objects);
  read_cache_data(r, v.plugins, v.references, v.options, objects, options,
                  budget);
  v.saved_state = boolean(r);
}
} // namespace nwd
