#pragma once
#include "nwd/reader.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
namespace nwd::detail {
std::optional<std::u16string> search_utf16(std::string_view,
                                           uint64_t max_units);
// Value phase for a generated tag-4 string, without allocating an ObjectGraph.
SearchValueStatus
search_string_value_match(SearchOperator,
                          std::optional<std::string_view> candidate,
                          SearchValueView target, const SearchValueOptions &);
static_assert(std::endian::native == std::endian::little && sizeof(size_t) >= 8,
              "nwd_reader requires a 64-bit little-endian target");
using Bytes = std::vector<uint8_t>;
struct UnsupportedLayout : Error {
  using Error::Error;
};
inline void require(bool condition, std::string_view why) {
  if (!condition)
    throw Error(std::string(why));
}
// The bare namespace may itself be a sibling. Keep the file-level
// directory and resources available independently of the selected model.
inline bool file_level_chunk(std::string_view name) {
  return name == "LcOpCommonSchemas" || name == "LcOpOdyFileInfoChunk" ||
         name == "LcOpXRefTable" || name == "LcOpDBCache" ||
         name == "LcOpFileDatabaseElement" ||
         name == "LcOpFileDatabaseElementNWD" || name == "LcOpNwdSerial" ||
         name == "LcOpNwdPublish" || name.starts_with("nwd:");
}
inline bool outside_sheet(std::string_view name, std::string_view selected) {
  if (file_level_chunk(name))
    return false;
  const auto pos = name.rfind('\\');
  if (pos == name.npos)
    return !selected.empty();
  return name.substr(0, pos) != selected;
}
class Cursor {
public:
  std::span<const uint8_t> data;
  size_t pos = 0;
  std::string label;
  Cursor(std::span<const uint8_t> d, std::string l = "stream")
      : data(d), label(std::move(l)) {}
  [[noreturn]] void fail(const std::string &msg) const {
    throw Error(label + " @ " + std::to_string(pos) + ": " + msg);
  }
  void align(size_t n) {
    size_t p = (pos + n - 1) & ~(n - 1);
    if (p > data.size())
      fail("alignment outside stream");
    pos = p;
  }
  std::span<const uint8_t> raw(size_t n) {
    if (n > data.size() - pos)
      fail("truncated field");
    auto s = data.subspan(pos, n);
    pos += n;
    return s;
  }
  template <class T> T read() {
    align(sizeof(T) >= 8 ? 8 : 4);
    auto b = raw(sizeof(T));
    T v;
    std::memcpy(&v, b.data(), sizeof(T));
    return v;
  }
  uint32_t u32() { return read<uint32_t>(); }
  uint64_t u64() { return read<uint64_t>(); }
  double f64() {
    double v = read<double>();
    if (!std::isfinite(v))
      fail("non-finite number");
    return v;
  }
  float f32() {
    float v = read<float>();
    if (!std::isfinite(v))
      fail("non-finite coordinate");
    return v;
  }
  uint8_t byte() { return raw(1)[0]; }
  std::string string(bool *is_null = nullptr) {
    uint32_t n = u32();
    if (is_null)
      *is_null = n == UINT32_MAX;
    if (n == UINT32_MAX)
      return {};
    auto s = raw(n);
    while (!s.empty() && s.back() == 0)
      s = s.first(s.size() - 1);
    return {reinterpret_cast<const char *>(s.data()), s.size()};
  }
  void exact() {
    if (data.size() - pos >= 8)
      fail("unconsumed bytes");
    for (auto x : data.subspan(pos))
      if (x)
        fail("nonzero record tail");
  }
};
// URLDef is shared by metadata attributes and path dictionaries. The
// strings are label then URL. Callers keep their own string/object arenas.
template <class Strings, class Category, class Positions>
void read_url_list(Cursor &r, uint32_t version, uint64_t &budget,
                   Strings strings, Category category, Positions positions) {
  auto count = [&](size_t width) {
    const auto n = r.u32();
    require(n <= budget && n <= (r.data.size() - r.pos) / width,
            "URL list outside stream/resource limit");
    budget -= n;
    return n;
  };
  for (auto n = count(8); n; --n) {
    strings();
    category(version >= 5);
    positions(version >= 7 ? count(3 * sizeof(double)) : 0u);
  }
}
// ReadNode uses one explicit PathLink, or an implicit candidate list ending
// in none. The candidates are evidence for matching, not interchangeable IDs.
inline std::vector<Id> read_path_selector(Cursor &r, bool implicit, bool node,
                                          uint64_t &budget) {
  std::vector<Id> out;
  if (!implicit || !node) {
    out.push_back(r.u32());
    return out;
  }
  for (;;) {
    auto id = r.u32();
    if (id == none)
      return out;
    require(budget > 0, "node selector resource limit");
    --budget;
    out.push_back(id);
  }
}
template <class StringReader, class ReferenceReader>
Value read_data_value(Cursor &r, StringReader string_reader,
                      ReferenceReader reference_reader) {
  Value v;
  v.tag = r.u32();
  switch (v.tag) {
  case 0:
    break;
  case 1:
  case 6:
  case 7:
  case 10:
  case 11:
    v.number[0] = r.read<double>();
    break;
  case 2:
  case 3:
    v.integer = r.read<int32_t>();
    break;
  case 4:
  case 9:
    v.string = string_reader();
    break;
  case 5:
  case 15:
  case 16:
    v.integer = r.read<int64_t>();
    break;
  case 14:
    v.integer = r.u32();
    break;
  case 8:
    v.reference = reference_reader();
    break;
  case 12:
    for (auto &x : v.number)
      x = r.read<double>();
    break;
  case 13:
    v.number[0] = r.read<double>();
    v.number[1] = r.read<double>();
    break;
  default:
    r.fail("unsupported property variant " + std::to_string(v.tag));
  }
  return v;
}
// Publication contents have the same layout in graph objects and the standalone
// product block. String readers retain each caller's arena/null representation.
inline void validate_publish_attribute_flags(uint32_t flags, uint32_t version) {
  // The native publish constructor does not enable property-vector storage.
  // Since version41, wire bit16 on this object is a stream error, not a
  // payload.
  require(version < 41 || !(flags & 0x10000),
          "invalid publish attribute property-vector flag");
}
// Only fragment arrays and arrays written by PathLinkMap use this width
// switch. Individual links, selection groups and object IDs remain 32-bit.
inline uint32_t fragment_link_count(Cursor &r, uint32_t version,
                                    uint64_t limit) {
  const uint64_t n = version >= 453 ? r.u64() : r.u32();
  require(n < none && n <= limit && n <= (r.data.size() - r.pos) / 4,
          "fragment or path count outside stream/resource limit");
  return static_cast<uint32_t>(n);
}
inline void read_find_selection(Cursor &r, SavedSelection &out,
                                uint64_t limit, uint32_t version,
                                bool has_locator = true) {
  if (has_locator)
    out.locator = r.string();
  else
    out.locator.clear();
  if (out.locator.empty()) {
    auto n = fragment_link_count(r, version, limit);
    for (uint32_t i = 0; i < n; ++i)
      out.path_links.push_back(r.u32());
  }
}
template <class NameReader, class StringReader, class TimeWriter>
void read_publication(Cursor &r, uint32_t version, uint32_t &attribute_flags,
                      uint32_t &flags, NameReader names,
                      StringReader string_reader, TimeWriter time_writer) {
  // Before version 22 the subclass appends the explicit name pair.
  // Later versions store it at the start of the SceneBase header.
  if (version >= 22)
    names();
  attribute_flags = r.u32();
  validate_publish_attribute_flags(attribute_flags, version);
  flags = r.u32();
  for (unsigned i = 0; i < 4; ++i)
    string_reader(i);
  for (unsigned i = 0; i < 2; ++i)
    time_writer(i, r.read<int64_t>());
  for (unsigned i = 4; i < 8; ++i)
    string_reader(i);
  if (version < 22)
    names();
}
// LcOglJsonProteinAsset::Read selects a legacy graph before wire443.
constexpr uint32_t protein_asset_wire_type(uint32_t version) {
  return version < 443 ? 182u : 185u;
}
template <class ReferenceReader>
Appearance read_appearance(Cursor &r, uint32_t version,
                           ReferenceReader reference) {
  Appearance a;
  a.flags = r.u32();
  if (a.flags & 1)
    a.material = reference(54);
  if (a.flags & 32)
    a.asset = reference(protein_asset_wire_type(version));
  constexpr std::array<uint32_t, 3> bits{64, 2, 4};
  for (unsigned i = 0; i < bits.size(); ++i)
    if (a.flags & bits[i])
      a.overrides[i] = r.u32();
  if (version >= 405) {
    if (a.flags & 8)
      a.overrides[3] = r.u32();
  } else if (a.flags & 2) {
    auto saved = r.u32();
    if (a.flags & 8)
      a.overrides[3] = saved;
    else
      a.legacy_discarded_enum = saved;
  } else if (a.flags & 8) {
    a.legacy_face_mode_default = true;
  }
  return a;
}
inline EmbeddedAssetFile read_embedded_asset(Cursor &r, std::string name,
                                             Id owner, uint32_t ordinal,
                                             uint64_t limit = UINT64_MAX) {
  EmbeddedAssetFile file;
  file.name = std::move(name);
  file.owner = owner;
  file.ordinal = ordinal;
  file.prefix = r.string();
  file.suffix = r.string();
  auto size = r.u64();
  require(size <= limit, "embedded asset size limit");
  auto bytes =
      r.raw(size); // validate against remaining chunk before allocation
  file.bytes.assign(bytes.begin(), bytes.end());
  return file;
}
template <class F> void parallel_for(size_t count, unsigned threads, F fn) {
  if (!count)
    return;
  unsigned n = threads ? threads : std::thread::hardware_concurrency();
  n = std::max(1u, std::min<unsigned>(
                       n, static_cast<unsigned>(std::min<size_t>(count, 64))));
  if (n == 1) {
    for (size_t i = 0; i < count; ++i)
      fn(i);
    return;
  }
  std::atomic<size_t> next{0};
  std::atomic<bool> stop{false};
  std::exception_ptr error;
  std::mutex lock;
  std::vector<std::jthread> workers;
  const size_t grain = count < 1024 ? 1 : 16;
  for (unsigned t = 0; t < n; ++t)
    workers.emplace_back([&] {
      try {
        for (;;) {
          size_t start = next.fetch_add(grain);
          if (start >= count || stop.load())
            break;
          for (size_t i = start; i < std::min(count, start + grain); ++i)
            fn(i);
        }
      } catch (...) {
        stop = true;
        std::lock_guard guard(lock);
        if (!error)
          error = std::current_exception();
      }
    });
  for (auto &t : workers)
    t.join();
  if (error)
    std::rethrow_exception(error);
}
struct Inflated {
  Bytes bytes;
  size_t consumed = 0;
};
void read_presenter(PresenterData &, Cursor &, uint32_t, bool, const Options &);
void read_presenter_lights(PresenterLights &, Cursor &, uint32_t,
                           const Options &);
void read_render_style(RenderStyleData &, Cursor &, uint32_t, const Options &);
void read_foreground(PresenterForeground &, Cursor &, uint32_t, const Options &);
void read_environment(PresenterEnvironment &, Cursor &, const Options &);
void read_rpc(PresenterRpcData &, Cursor &, const Options &);
void read_path_identity(Cursor &, NwfPath &, uint32_t flags, uint64_t &budget);
void read_path_bounds(Cursor &, NwfPath &, uint32_t flags);
void read_inline_path(Cursor &, LegacyClashPath &, uint64_t &budget);
void read_implicit_path_set(Cursor &, ImplicitPathSet &, std::vector<Id> &,
                            uint64_t &remaining);
void read_implicit_path_map(Cursor &, uint32_t &kind, uint32_t &flags,
                            std::vector<NwfPath> &, uint64_t limit);
std::span<const Id> path_children(const Model &, const ModelIndex &, Id parent,
                                  const NwfPath &);
bool match_path_fields(const NwfPath &, const Model &, Id path,
                       const ModelIndex &, bool legacy_fragments,
                       uint32_t ignore_fields = 0, uint32_t exact_attributes = 0);
std::vector<Id> first_source_paths(const Model &);
bool bind_override_map(NodeOverrides &, const Model &);
bool bind_saved_map(SavedItems &, const Model &);
void clash_annotations(const SavedItems &, uint32_t version,
                       ClashAnalysis &, uint64_t budget);
void bind_product_paths(ProductBlock &, std::string_view,
                        const std::vector<Model> &);
Inflated inflate_one(std::span<const uint8_t> input, uint64_t limit,
                     size_t hint = 65536);
std::vector<Bytes> chunk_blocks(std::span<const uint8_t> file,
                                const Chunk &chunk, const Options &options);
struct GeometryStreamContext;
void read_geometry(Model &, std::span<const uint8_t>, const Chunk &,
                   const Options &, const GeometryStreamContext * = nullptr,
                   uint32_t wire_version = UINT32_MAX,
                   bool use_shared_nodes = true);
std::shared_ptr<LegacyFragmentTable>
read_instances(Model &, std::span<const uint8_t>, uint32_t, const Options &);
std::array<double, 16> run_matrix(const Transform &);
void read_nwf_appearances(NwfData &, std::span<const uint8_t>, uint32_t,
                          const Options &, uint64_t *remaining = nullptr);
void decode_external_payload(ExternalGeometry &,
                             std::span<const SchemaDefinition>, uint32_t);
class ObjectReader {
  struct Impl;
  std::unique_ptr<Impl> impl;

public:
  ObjectReader(std::span<const uint8_t>, ObjectGraph &, uint32_t, Options = {},
               const GeometryStreamContext * = nullptr,
               bool track_wire_objects = false,
               std::optional<std::span<const SchemaDefinition>> = {});
  ~ObjectReader();
  Id object(Cursor &);
  Id element_record(Cursor &);
  Id string(Cursor &);
  std::span<const std::pair<uint32_t, Id>> wire_objects() const;
};
void read_source_references(Cursor &, std::vector<NwfReference> &,
                            ObjectReader &, uint32_t version,
                            const Options &options = {});
CurrentView read_current_view(Cursor &, uint32_t version);
ExternalReferenceTable read_xref_table(Cursor &, const Options &);
std::shared_ptr<const LegacyPathDictionary>
read_texture_spaces(Cursor &, std::vector<NwfTextureSpace> &, uint32_t,
                    bool implicit_node_map, const Options &);
void read_dictionary_map(Cursor &, LegacyPathDictionary &, uint64_t &budget);
std::vector<Id> embedded_targets(const Model &, uint32_t kind,
                                 std::span<const NwfPath> paths);
inline std::vector<Id> read_legacy_node_list(Cursor &r, Id &terminator,
                                             uint64_t &budget) {
  std::vector<Id> ids;
  for (;;) {
    const auto id = r.u32();
    if (id > uint32_t(INT32_MAX)) {
      terminator = id;
      break;
    }
    require(budget > 0, "legacy dictionary selector limit");
    --budget;
    ids.push_back(id);
  }
  return ids;
}
// Protocol values follow each selector, including null or missing ones.
template <class Read>
std::shared_ptr<const LegacyPathDictionary>
read_path_dictionary(Cursor &r, uint32_t version, bool implicit, uint64_t &budget,
                     Read read) {
  auto count = [&]() {
    const auto n = r.u32();
    require(n <= budget && n <= (r.data.size() - r.pos) / 4,
            "path dictionary count outside stream/resource limit");
    budget -= n;
    return n;
  };
  if (version >= 34) {
    for (bool node : {false, true})
      for (auto n = count(); n; --n)
        read(node, read_path_selector(r, implicit, node, budget));
    return {};
  }
  auto map = std::make_shared<LegacyPathDictionary>();
  read_dictionary_map(r, *map, budget);
  for (auto n = count(); n; --n) {
    auto scope = r.u32();
    require(scope <= 1, "invalid legacy dictionary scope");
    auto &key = map->entries.emplace_back();
    key.node_scope = scope != 0;
    std::vector<Id> ids;
    if (key.node_scope) {
      ids = read_legacy_node_list(r, key.terminator, budget);
    } else
      ids.push_back(r.u32());
    key.record = read(key.node_scope, std::move(ids));
  }
  return map;
}
void read_nw5_cache_tail(Cursor &, std::vector<CachedReference> &, int32_t &,
                         std::vector<Value> &, ObjectReader &, uint32_t version,
                         const Options &, uint64_t &budget);
void read_cache_data(Cursor &, std::vector<CachePlugin> &,
                     std::vector<CachedReference> &, std::vector<CacheOption> &,
                     ObjectReader &, const Options &, uint64_t &budget);
void read_file_database(FileDatabase &, Cursor &, bool wrapped,
                        const Options &);
CurrentView read_viewpoint(Cursor &, uint32_t version);
Camera read_camera(Cursor &, uint32_t version);
std::optional<uint32_t> read_clip_planes(Cursor &, std::vector<ViewFields> &,
                                         ViewFields &, uint32_t version);
SchemaInstance read_schema_instance(Cursor &,
                                    std::span<const SchemaDefinition>,
                                    uint64_t *remaining = nullptr);
void read_partition(Model &, std::span<const uint8_t>, uint32_t,
                    const Options &, const GeometryStreamContext * = nullptr,
                    std::optional<std::span<const SchemaDefinition>> = {});
void bind_inline_partition(Model &, const Options &, uint32_t version);
void bind_fragment_ordinals(Model &, LegacyFragmentTable &, uint32_t version);
void project_inline_model(Model &, uint32_t, const Options &);
void read_shared_nodes(Model &, std::span<const uint8_t>, uint32_t,
                       const Options &,
                       const GeometryStreamContext * = nullptr);
void read_metadata(Model &, std::span<const uint8_t>,
                   const std::vector<Chunk> &, uint32_t, const Options &,
                   std::vector<bool> &, const GeometryStreamContext * = nullptr,
                   std::span<const SchemaDefinition> = {},
                   LegacyFragmentTable * = nullptr,
                   bool missing_partition = false);
template <class F> bool material_groups(const Object &o, F accept) {
  if (o.integers.empty())
    return false;
  size_t at = 1;
  for (Id i = 0; i < o.integers[0]; ++i) {
    if (at == o.integers.size())
      return false;
    const auto n = o.integers[at++];
    if (n > o.integers.size() - at ||
        !accept(i, std::span(o.integers).subspan(at, n)))
      return false;
    at += n;
  }
  return at == o.integers.size();
}
inline Appearance graph_appearance(const Object &o, uint32_t version) {
  const bool ignored = version < 405 && (o.flags & 2) && !(o.flags & 8);
  require(o.type == 55 && o.references.size() == 2 &&
              o.integers.size() == (ignored ? 5u : 4u),
          "appearance fields");
  for (const auto ref : o.references)
    require(ref.graph == 0, "appearance graph");
  Appearance a;
  a.flags = o.flags;
  a.material = o.references[0].object;
  a.asset = o.references[1].object;
  std::copy_n(o.integers.begin(), 4, a.overrides.begin());
  if (ignored)
    a.legacy_discarded_enum = o.integers[4];
  a.legacy_face_mode_default = version < 405 && (o.flags & 8) && !(o.flags & 2);
  return a;
}
// Visit stored path identities without flattening or copying source records.
// Return false for a malformed public record or a rejected identity.
template <class F> bool saved_path_links(const SavedItems &saved, F accept) {
  if (saved.embedded_path_map()) {
    auto visit = [&](const LegacySelection &s) {
      for (const auto &p : s.paths)
        if (!accept(p.binding_id())) return false;
      for (const auto &p : s.node_paths)
        if (!accept(p.binding_id())) return false;
      return true;
    };
    for (const auto &item : saved.items) {
      if (item.legacy_selection && !visit(*item.legacy_selection))
        return false;
      if (auto test = std::get_if<ClashTest>(&item.clash)) {
        if (!test->legacy_options)
          return false;
        for (const auto &s : test->legacy_options->selections)
          if (!visit(s)) return false;
      } else if (auto result = std::get_if<ClashResult>(&item.clash)) {
        if (!result->legacy_paths)
          return false;
        for (const auto &p : result->legacy_paths->sides)
          if (!accept(p.binding_id())) return false;
      }
    }
    return true;
  }
  auto links = [&](std::span<const uint32_t> ids) {
    return std::all_of(ids.begin(), ids.end(), accept);
  };
  for (const auto &item : saved.items) {
    if (item.selection && !links(item.selection->path_links))
      return false;
    if (auto test = std::get_if<ClashTest>(&item.clash))
      for (const auto &selection : test->selections)
        if (!links(selection.path_links))
          return false;
    if (auto result = std::get_if<ClashResult>(&item.clash)) {
      if (!links(result->path_links) ||
          (result->fallback_path_links && !links(*result->fallback_path_links)))
        return false;
    }
    if (auto task = std::get_if<TimeLinerTask>(&item.timeliner)) {
      if ((task->implicit_selection &&
           !links(task->implicit_selection->path_links)) ||
          (task->find_selection && !links(task->find_selection->path_links)))
        return false;
    }
  }
  for (const auto &object : saved.objects.animation_objects) {
    const SavedSelection *selection = nullptr;
    if (const auto *v = std::get_if<AnimationPropertyRecord>(&object.value))
      selection = &v->selection;
    else if (const auto *v =
                 std::get_if<AnimationSelectionSphereRecord>(&object.value))
      selection = &v->selection;
    else if (const auto *v =
                 std::get_if<AnimationCollisionRecord>(&object.value))
      selection = &v->selection;
    if (selection && !links(selection->path_links))
      return false;
  }
  for (const auto &o : saved.objects.objects) {
    if (o.type != 89)
      continue;
    if (o.strings.empty())
      return false;
    if (o.strings[0] == none)
      continue;
    if (o.strings[0] >= saved.objects.strings.size())
      return false;
    // Private PathMap and PathSet IDs must never enter a PathLink namespace.
    if (!saved.objects.legacy_element_copies.empty() &&
        legacy_element_copy(saved.objects,
                            Id(&o - saved.objects.objects.data())))
      continue;
    const auto &name = saved.objects.strings[o.strings[0]];
    if (name == "LcOpShadOverridesElement") {
      if (o.integers.size() % 2)
        return false;
      for (size_t i = 1; i < o.integers.size(); i += 2)
        if (!accept(o.integers[i]))
          return false;
    } else if (name == "LcOpShadFragMaterialElement") {
      if (!material_groups(o, [&](Id, auto ids) { return links(ids); }))
        return false;
    } else
      return false;
  }
  return true;
}
inline double elapsed(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - start)
      .count();
}
// NWF loading-stage base transform. Column-major; maps coordinates in the
// effective input unit to SceneSet output units. This is not a metric-world
// correction of already transformed geometry or an aggregate relative
// transform.
struct ReferenceUnitTransform {
  std::array<double, 16> matrix;
  uint32_t input_units = 0, output_units = 0;
  bool orientation_hint = false;
};
ReferenceUnitTransform reference_unit_transform(const Model &,
                                                const NwfReference &,
                                                uint32_t parent_units);
ReferenceUnitTransform reference_unit_transform(
    uint32_t source_units, const std::array<double, 16> &source_base,
    const NwfReference &, uint32_t parent_units);
std::array<double, 16> reference_placement_matrix(
    uint32_t source_units, const std::array<double, 16> &source_base,
    const NwfReference &, uint32_t parent_units);
// Model orientation after reference loading, before SceneSet root replacement.
// source contains the source partition's current vectors, not source-local
// axes.
using ::nwd::ReferenceOrientation;
using ::nwd::ReferenceOrientationProfile;
struct PreparedModelBaseAction;
using ::nwd::ModelPartitionOrientation;
ReferenceOrientation
model_orientation_from_partition(const ReferenceOrientation &,
                                 ReferenceOrientationProfile);
ModelPartitionOrientation
orientation_after_base_action(const ModelPartitionOrientation &,
                              const PreparedModelBaseAction &,
                              ReferenceOrientationProfile);
ReferenceOrientation
orientation_after_reference_override(const ReferenceOrientation &model,
                                     const NwfReference &,
                                     ReferenceOrientationProfile);
using ::nwd::InitialUpSource;
using ::nwd::InitialNorthPath;
using ::nwd::InitialPartitionOrientation;
// Direction phase of AddSceneInitialView only. world_up belongs to the already
// selected/default-initialized current view; nullopt means its parts4 is
// absent. SceneSet directions are filled independently only when exactly zero.
// This is distinct from later GeneratePartitionForSceneSet root replacement.
InitialPartitionOrientation initialize_partition_orientation(
    const ReferenceOrientation &partition,
    const std::optional<std::array<double, 3>> &world_up,
    const ReferenceOrientation &scene_set, ReferenceOrientationProfile,
    double vector_resolution = 1e-10, double rotation_tolerance = 1e-10);
using ::nwd::SceneSetRootOrientation;
// Root vectors are copied from the SceneSet after model orientation loading.
// The tolerance is the native rotation-between-vectors default, not a vector
// zero threshold. A supplied nonzero front is retained verbatim.
SceneSetRootOrientation
scene_set_root_orientation(const NwfData &, double rotation_tolerance = 1e-10);
ReferenceOrientation reference_orientation(const Model &, const NwfReference &,
                                           uint32_t parent_units,
                                           const ReferenceOrientation &source,
                                           ReferenceOrientationProfile);
} // namespace nwd::detail
