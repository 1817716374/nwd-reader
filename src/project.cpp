#include "geometry_stream.hpp"
#include "fragment_order.hpp"
#include "asset_textures.hpp"
#include "light_asset.hpp"
#include "nwd/light_resources.hpp"
#include "nwd/partition.hpp"
#include "nwd/studio.hpp"
#include "nwd/fbx.hpp"
#include "nwd/rfa.hpp"
#include "studio_points.hpp"
#include "studio_archive.hpp"
#include "dwfx_cache.hpp"
#include "matrix4.hpp"
#include <nwd/fragment_sources.hpp>
#include <nwd/fragment_updates.hpp>
#include <nwd/attributes.hpp>
#include "transform_evaluation.hpp"
#include "nwd/rcs_spatial.hpp"
#include "cloud_paths.hpp"
#include "rfa_paths.hpp"
#include "logical_box.hpp"
#include "guid_store.hpp"
#include "nwc_companion.hpp"
#include "model_base_action.hpp"
#include "grid_project.hpp"
#include "xref_string.hpp"
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
namespace nwd {
NwcCacheComparison compare_nwc_cache(const NwfReference &reference,
                                     const ObjectGraph &values,
                                     const CacheMetadata &cache) {
  return detail::CacheComparison(values, cache.objects).compare(reference, cache);
}
namespace {
using namespace detail;
using Matrix = std::array<double, 16>;
std::array<double, 3> finite_direction(std::array<double, 3> v) {
  for (double x : v)
    require(std::isfinite(x), "nonfinite orientation");
  return v;
}
std::array<double, 3> normalize_direction(std::array<double, 3> v) {
  finite_direction(v);
  // Native UnitVec uses a sum of squares and an exact zero-length branch.
  const double length = std::sqrt((v[0] * v[0] + v[1] * v[1]) + v[2] * v[2]);
  require(std::isfinite(length), "orientation length overflow");
  if (length == 0)
    return {};
  for (auto &x : v)
    x /= length;
  return v;
}

std::optional<uint8_t> partition_original_overrides(const Object &o,
                                                    uint32_t version) {
  if (o.type != 32)
    return {};
  auto flags = uint8_t(o.flags >> 24);
  if (version < 78)
    flags &= uint8_t(~4u);
  if (version == 0)
    flags |= uint8_t((o.flags >> 16) & 3);
  return flags;
}
using detail::matrix4::identity;
using detail::matrix4::inverse;
using detail::matrix4::multiply;
Matrix affine(std::span<const double> a) {
  require(a.size() == 12, "invalid base affine size");
  auto out = identity();
  // Native affine storage uses row vectors; public matrices use column vectors.
  for (unsigned col = 0; col < 3; ++col)
    for (unsigned row = 0; row < 3; ++row)
      out[col * 4 + row] = a[col * 3 + row];
  for (unsigned i = 0; i < 3; ++i)
    out[12 + i] = a[9 + i];
  for (double v : out)
    require(std::isfinite(v), "nonfinite base affine");
  return out;
}
void require_attribute_page(const Model &m, Reference ref) {
  detail::require(!m.paged_metadata || ref.graph < 2 ||
                      (ref.graph - 2 < m.paged_metadata->pages.size() &&
                       m.paged_metadata->pages[ref.graph - 2].status ==
                           PropertyPage::Status::decoded),
                  "base transform needs an unavailable property page");
}
const Object *base_attribute(const Model &m, Id path = 0,
                             Reference *source = nullptr) {
  for (auto ref : path_object(m, path).attributes) {
    if (ref.object == none) {
      require_attribute_page(m, ref);
      continue;
    }
    const auto &o = resolve_object(m, ref);
    if (o.type >= 38 && o.type <= 41) {
      if (source)
        *source = ref;
      return &o;
    }
  }
  return nullptr;
}
Matrix attribute_matrix(const Object *o) {
  if (!o || o->type == 38)
    return identity();
  if (o->type == 39)
    return affine(o->numbers);
  detail::require(o->numbers.size() == (o->type == 40 ? 3u : 7u),
                  "invalid source base transform");
  Transform t;
  t.type = o->type == 40 ? 14 : 15;
  std::copy(o->numbers.begin(), o->numbers.end(), t.values.begin());
  for (double v : o->numbers)
    detail::require(std::isfinite(v), "nonfinite source base transform");
  return run_matrix(t);
}
// Cache ancestry visited by snapshot targets and revision checks. ModelIndex has
// validated the parent order. The key includes the occurrence, not an object ID.
using PathFrames = std::map<std::pair<Id, Id>, Matrix>;
Matrix cached_path_frame(const Model &m, Id leaf, Id path, PathFrames &frames,
                         uint64_t limit) {
  std::vector<Id> pending;
  auto frame = identity();
  for (Id id = path; id != none; id = m.paths[id].parent) {
    if (auto it = frames.find({leaf, id}); it != frames.end()) {
      frame = it->second;
      break;
    }
    require(pending.size() < limit && frames.size() < limit - pending.size(),
            "NWF path frame limit");
    pending.push_back(id);
  }
  for (auto it = pending.rbegin(); it != pending.rend(); ++it) {
    if (auto o = base_attribute(m, *it))
      frame = multiply(frame, attribute_matrix(o));
    frames.emplace(std::pair{leaf, *it}, frame);
  }
  return frame;
}
void validate_auxiliary(const Model &m, const Instance &first) {
  // With both internal flags, the auxiliary fragment transform factors
  // out of the item transform and back into the combined 1->3 matrix.
  // Do not apply it a second time. A singular factor cannot be removed.
  if (first.auxiliary_transform != none) {
    require(first.auxiliary_transform < m.auxiliary_transforms.size(),
            "missing legacy auxiliary frame");
    const auto &aux = m.auxiliary_transforms[first.auxiliary_transform];
    if (aux.type == 0)
      (void)inverse(affine(aux.values));
    else {
      const unsigned count = aux.type == 1 ? 3 : 7;
      require(aux.type == 1 || aux.type == 2, "unknown auxiliary frame");
      for (unsigned j = 0; j < count; ++j)
        require(std::isfinite(aux.values[j]), "nonfinite auxiliary frame");
      if (aux.type == 2) {
        double norm = 0;
        for (unsigned j = 3; j < 7; ++j)
          norm += aux.values[j] * aux.values[j];
        require(std::abs(norm - 1) < 1e-5, "invalid auxiliary rotation");
      }
    }
  }
}
Matrix legacy_snapshot_correction(const Model &m, Id leaf, Id path,
                                  const Instance &first, PathFrames &frames,
                                  uint64_t limit) {
  const auto run = world_matrix(m, first);
  require(run[3] == 0 && run[7] == 0 && run[11] == 0 && run[15] == 1,
          "projective legacy fragment frame");
  require(first.geometry_reference < m.geometry_references.size(),
          "missing legacy geometry origin");
  const auto &origin = m.geometry_references[first.geometry_reference].origin;
  validate_auxiliary(m, first);
  auto frame = cached_path_frame(m, leaf, path, frames, limit);
  (void)inverse(frame); // the native 3->4 path must be invertible too
  // In column notation, T = P * internal * origin. The pre-240 correction
  // O * P * inverse(internal) * inverse(P) reduces to O * P * origin * inv(T).
  for (unsigned row = 0; row < 3; ++row)
    for (unsigned col = 0; col < 3; ++col)
      frame[12 + row] += frame[col * 4 + row] * origin[col];
  auto result = multiply(frame, inverse(run));
  for (double x : result)
    require(std::isfinite(x), "nonfinite legacy snapshot correction");
  return result;
}
std::string utf8(const std::filesystem::path &p) {
  auto u = p.u8string();
  return {reinterpret_cast<const char *>(u.data()), u.size()};
}
std::filesystem::path path(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  return std::filesystem::path(
      std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}
std::filesystem::path path(std::u16string s) {
  std::replace(s.begin(), s.end(), u'\\', u'/');
  return std::filesystem::path(s);
}
std::string key(const std::filesystem::path &p) {
  auto s = utf8(p.lexically_normal());
#ifdef _WIN32
  for (char &c : s)
    if (c >= 'A' && c <= 'Z')
      c += 32;
#endif
  return s;
}
double unit(uint32_t u) {
  switch (u) {
  case 0:
    return 1;
  case 1:
    return .01;
  case 2:
    return .001;
  case 3:
    return .3048;
  case 4:
    return .0254;
  case 5:
    return .9144;
  case 6:
    return 1000;
  case 7:
    return 1609.344;
  case 8:
    return .000001;
  case 9:
    return .0000254;
  case 10:
    return .0000000254;
  default:
    throw Error("unsupported project linear unit");
  }
}
struct Resolution {
  std::filesystem::path file;
  std::string status = "missing";
  std::vector<Id> blocks = {};
};
// Only the physical path is normalized. Directory IDs are scoped to the
// preceding container, including when two wrappers carry the same name.
std::string container_key(const std::filesystem::path &file,
                          std::span<const Id> blocks) {
  auto k = key(file);
  for (Id block : blocks) {
    k.push_back('\0');
    k += std::to_string(block);
  }
  return k;
}
std::string_view product_namespace(std::string_view name) {
  auto split = name.rfind('\\');
  return split == name.npos ? std::string_view{} : name.substr(0, split);
}
// An undecoded object inside a bounded LightWorks archive need not
// invalidate the outer Presenter dictionaries. Keep the block partial.
bool readable_selectors(const ProductBlock &b) {
  if (b.status == ProductStatus::decoded)
    return true;
  const auto *p = std::get_if<PresenterData>(&b.value);
  return b.status == ProductStatus::partial && p && p->selectors_decoded;
}
template <class F>
void product_selectors(const ProductData &products,
                       const std::vector<bool> &inactive, F callback) {
  for (Id block = 0; block < products.blocks.size(); ++block) {
    const auto &b = products.blocks[block];
    if ((!inactive.empty() && inactive[block]) || !readable_selectors(b))
      continue;
    std::visit(
        [&](const auto &v) {
          using T = std::decay_t<decltype(v)>;
          auto lists = [&](const auto &records, ProductBindingKind kind) {
            for (Id record = 0; record < records.size(); ++record)
              callback(block, record, kind, records[record].node_scope,
                       std::span<const Id>(records[record].paths));
          };
          if constexpr (std::is_same_v<T, PresenterData>) {
            lists(v.material_bindings, ProductBindingKind::presenter_material);
            lists(v.texture_bindings, ProductBindingKind::presenter_texture);
          } else if constexpr (std::is_same_v<T, TextureSpaceOverrides>)
            lists(v.records, ProductBindingKind::texture_space);
          else if constexpr (std::is_same_v<T, PropertyOverrides>)
            lists(v.records, ProductBindingKind::property_override);
          else if constexpr (std::is_same_v<T, HyperlinkOverrides> ||
                             std::is_same_v<T, NodeOverrides>) {
            constexpr auto kind = std::is_same_v<T, HyperlinkOverrides>
                                      ? ProductBindingKind::hyperlink
                                      : ProductBindingKind::node_override;
            for (Id record = 0; record < v.paths.size(); ++record) {
              const Id *link = &v.paths[record].path_link;
              if constexpr (std::is_same_v<T, NodeOverrides>)
                if (v.embedded_map)
                  link = &v.embedded_map->links.at(record);
              callback(block, record, kind, false, std::span<const Id>(link, 1));
            }
            for (Id record = 0; record < v.nodes.size(); ++record)
              callback(block, record, kind, true,
                       std::span<const Id>(v.nodes[record].paths));
          }
        },
        b.value);
  }
}
// Each group applies to all fragments on a path. A reset obtains the
// backup of fragment zero once and applies it to the entire path. The
// backup is the first non-null value: when the initial appearance is null,
// a first assignment has no backup and a subsequent reset leaves it alone.
ProjectAppearance resolve_appearance(const Project &p, Id node, Id instance,
                                     ProjectAppearanceStack stack) {
  const auto &leaf = p.nodes.at(node);
  if (leaf.appearance_owner == none)
    return stack.base;
  const auto owner = leaf.appearance_owner;
  const auto source = p.nodes.at(owner).source;
  const auto &context = p.sources.at(source).nwf;
  require(context && !context->appearance_snapshots.empty(),
          "NWF appearance owner");
  const auto &snapshot = context->appearance_snapshots.back();
  const auto groups = stack.overrides;
  if (!groups.empty() && groups.back().owner == owner &&
      groups.back().selection >= snapshot.first_selection)
    return groups.back().appearance;
  if (snapshot.default_appearance != none)
    return {source, none, snapshot.default_appearance};
  const auto first_owner = leaf.first_default_owner;
  if (first_owner == none && groups.empty())
    return stack.base;
  const auto &model = p.sources.at(leaf.source).scene->models.at(leaf.model);
  require(bool(leaf.appearance_reset_index), "NWF appearance reset index");
  const auto ids = leaf.appearance_reset_index->instances(
      model.instances.at(instance).path);
  require(!ids.empty(), "NWF appearance reset path");
  const auto first = first_fragment(model, ids);
  // If the first fragment is ambiguous, retain each source appearance.
  // Reset preparation reports a conflict when these appearances differ.
  const auto original = first == none ? stack.base.appearance
                                      : model.instances[first].appearance;
  if (original != none)
    return {leaf.source, leaf.model, original};
  // Descendant occurrences have larger IDs. Within a block the default
  // precedes all its groups, even when the wire tail references a group.
  if (first_owner == none || (!groups.empty() && groups.front().owner > first_owner))
    return groups.front().appearance;
  const auto sid = p.nodes.at(first_owner).source;
  const auto &initial_context = p.sources.at(sid).nwf;
  require(bool(initial_context), "NWF initial appearance owner");
  const auto &initial = initial_context->appearance_snapshots.at(
      leaf.first_default_snapshot);
  if (!groups.empty() && groups.front().owner == first_owner &&
      groups.front().selection < initial.first_selection)
    return groups.front().appearance;
  return {sid, none, initial.default_appearance};
}
#include "studio.inc"
LogicalBox geometry_box(const Model &m, const ModelIndex &index, Id path,
                        const Matrix &frame) {
  LogicalBox box;
  std::optional<Matrix> undo;
  for (Id id : index.instances(path)) {
    const auto &item = m.instances.at(id);
    const auto part = reference_box(m, item);
    if (part.status == BoxStatus::unavailable)
      return part;
    if (part.status == BoxStatus::empty)
      continue;
    const auto &ref = m.geometry_references[item.geometry_reference];
    // Geometry space to item space (0 -> 3). Without internal parts this
    // is just the origin. Otherwise T = P * I * G and I * G = inv(P) * T.
    const auto flags = fragment_flags(m, item);
    Matrix local = identity();
    if (flags.has_internal_frame()) {
      if (flags.has_auxiliary_transform() != (item.auxiliary_transform != none))
        return unavailable_box();
      validate_auxiliary(m, item);
      if (!undo)
        undo = inverse(frame);
      local = multiply(*undo, world_matrix(m, item));
    } else {
      for (unsigned j = 0; j < 3; ++j)
        local[12 + j] = ref.origin[j];
    }
    extend_box(box, transform_box(part, local));
    if (box.status == BoxStatus::unavailable)
      break;
  }
  return box;
}

// The stack holds only the active ancestry. Postorder is needed because a
// group's own transform applies to the union, not to each fragment in turn.
std::vector<LogicalPathBounds> build_logical_bounds(
    const Model &m, const ModelIndex &index, const Matrix &placement) {
  require(!m.paths.empty() && m.paths.size() < none, "logical bounds hierarchy");
  std::vector<LogicalPathBounds> result(m.paths.size());
  struct Frame {
    Id path;
    size_t next;
    Matrix own, full;
    bool valid;
  };
  std::vector<Frame> stack;
  auto enter = [&](Id path) {
    Frame f{path, 0, identity(), identity(), false};
    try {
      const auto &o = path_object(m, path);
      f.own = attribute_matrix(base_attribute(m, path));
      f.valid = stack.empty() || stack.back().valid;
      f.full = stack.empty() ? f.own : multiply(stack.back().full, f.own);
      auto &box = result[path].node;
      if (geometry_node_type(o.type)) {
        // A modified provider can supply a different live geometry.
        if ((o.flags & 64) || !index.children(path).empty() || !f.valid)
          box = unavailable_box();
        else
          box = geometry_box(m, index, path, f.full);
      } else if ((o.type != 25 && o.type != 32 && o.type != 53) ||
                 !index.instances(path).empty())
        box = unavailable_box();
    } catch (const Error &) {
      result[path].node = unavailable_box();
      f.valid = false;
    }
    stack.push_back(f);
  };
  enter(0);
  while (!stack.empty()) {
    auto &f = stack.back();
    const auto children = index.children(f.path);
    if (f.next < children.size()) {
      const auto child = children[f.next++];
      require(child < m.paths.size() && m.paths[child].parent == f.path,
              "logical bounds index mismatch");
      enter(child);
      continue;
    }
    auto &b = result[f.path];
    if (!f.valid)
      b.node = unavailable_box();
    b.path = transform_box(b.node, multiply(placement, f.full));
    b.node = transform_box(b.node, f.own);
    stack.pop_back();
    if (!stack.empty())
      extend_box(result[stack.back().path].node, b.node);
  }
  return result;
}
// A saved group learns pairs of (saved slot, source slot) in insertion
// order. This state belongs to the current path stack, never to a shared
// model. History changes traversal priority, not candidate eligibility.
struct SiblingHistory {
  using Order = NwfSiblingOrder;
  struct Pair {
    Id saved, source;
  };
  std::vector<Pair> pairs;
  void record(Id ordinal, Id source, bool replace) {
    for (auto &pair : pairs)
      if (pair.saved == ordinal) {
        if (replace)
          pair.source = source;
        return;
      }
    pairs.push_back({ordinal, source});
  }

  // Reuse scratch space across groups. Never index a source vector with
  // a saved number or a prediction until it has passed the range check.
  template <class Visit>
  void visit(int32_t ordinal, size_t count, std::vector<Order> &marks,
             std::vector<Id> &deferred, Visit emit) const {
    if (ordinal < 0 || pairs.empty()) {
      if (ordinal >= 0 && Id(ordinal) < count)
        emit(Id(ordinal), Order::saved);
      for (Id j = 0; j < count; ++j)
        if (j != Id(ordinal))
          emit(j, Order::remaining);
      return;
    }
    marks.assign(count, Order::unavailable);
    deferred.clear();
    auto take = [&](int64_t j, Order order) {
      if (j < 0 || uint64_t(j) >= count)
        return;
      const auto slot = static_cast<Id>(j);
      if (marks[slot] != Order::unavailable)
        return;
      marks[slot] = order;
      if (order == Order::deferred)
        deferred.push_back(slot);
      else
        emit(slot, order);
    };
    auto predict = [&](Pair pair, Order order) {
      take(int64_t(ordinal) - pair.saved + pair.source, order);
    };
    predict(pairs.back(), Order::predicted);
    take(ordinal, Order::saved);
    const Pair *lower = nullptr, *upper = nullptr;
    for (const auto &pair : pairs) {
      if (pair.saved <= Id(ordinal)) {
        if (!lower || pair.saved > lower->saved)
          lower = &pair;
      } else if (!upper || pair.saved < upper->saved) {
        upper = &pair;
      }
      if (pair.saved != Id(ordinal))
        take(pair.source, Order::deferred);
    }
    if (lower && lower->saved == Id(ordinal)) {
      take(lower->source, Order::previous);
    } else {
      if (lower)
        predict(*lower, Order::lower);
      if (upper)
        predict(*upper, Order::upper);
      // With no lower neighbour the native scan starts at slot one.
      const size_t begin = lower ? size_t(lower->source) + 1 : 1;
      const size_t end =
          upper ? std::min<size_t>(count, upper->source) : count;
      for (size_t j = begin; j < end; ++j)
        take(j, Order::interval);
    }
    for (Id j = 0; j < count; ++j)
      take(j, Order::remaining);
    for (auto it = deferred.rbegin(); it != deferred.rend(); ++it)
      emit(*it, Order::deferred);
  }
};

class Loader {
  ProjectOptions options;
  Project out;
  detail::DwfxCache dwfx_cache;
  detail::studio_archive::Cache studio_cache;
  struct CachedFile {
    Id first = none;
    std::string default_context;
    std::map<std::string, Id, std::less<>> contexts;
    // Retain the mapped directory only when other sheets may be requested.
    std::optional<Document> multisheet;
  };
  std::map<std::pair<std::string, bool>, CachedFile> cache;
  // Indexed by source, then directory block. An unknown prefix is not a
  // sibling sheet: keep its selectors visible as unresolved.
  std::vector<std::vector<bool>> inactive_products;
  std::map<Id, std::unique_ptr<NodeGuidIndex>> node_guid_indices;
  // NWF core transforms and materials can reference GUIDs even when
  // optional product decoding is disabled. Decode each needed scope once.
  struct CoreGuids {
    std::vector<GuidScope> scopes;
    std::map<Id, GuidStore> stores;
  };
  std::map<Id, CoreGuids> core_guids;
  std::set<Id> active;
  std::map<std::pair<Id, Id>, std::shared_ptr<const ModelIndex>> model_indices;
  std::unordered_multimap<size_t, size_t> warning_indices;
  size_t indexed_warnings = 0;
  std::map<std::pair<Id, Id>, std::vector<AppliedAppearance>> overrides;
  uint64_t appearance_visits = 0, appearance_layers = 0, root_visits = 0;
  std::shared_ptr<const ModelIndex> model_index(Id node) {
    const auto &leaf = out.nodes[node];
    auto &index = model_indices[{leaf.source, leaf.model}];
    if (!index)
      index = std::make_shared<ModelIndex>(model(node));
    return index;
  }
  void prepare_appearance_resets() {
    for (Id node = 0; node < out.nodes.size(); ++node) {
      auto &leaf = out.nodes[node];
      if (leaf.appearance_owner == none)
        continue;
      auto source = out.nodes[leaf.appearance_owner].source;
      const auto &last = out.sources[source].nwf->appearance_snapshots.back();
      if (last.default_appearance != none)
        continue;
      bool prior = leaf.first_default_owner != none;
      if (!prior) {
        for (auto it = overrides.lower_bound({node, 0});
             it != overrides.end() && it->first.first == node; ++it) {
          const auto &first = it->second.front();
          if (first.owner != leaf.appearance_owner ||
              first.selection < last.first_selection) {
            prior = true;
            break;
          }
        }
      }
      if (!prior)
        continue;
      leaf.appearance_reset_index = model_index(node);
      const auto &m = model(node);
      if (m.fragment_version < 5 && m.inline_projection) {
        for (Id i = 0; i < m.instances.size(); ++i) {
          const auto &frag = m.instances[i];
          const auto ids = leaf.appearance_reset_index->instances(frag.path);
          if (ids.size() > 1 && ids.front() == i && first_fragment(m, ids) == none &&
              std::any_of(ids.begin(), ids.end(), [&](Id id) {
                return m.instances[id].appearance != frag.appearance;
              })) {
            missing("unknown pre-5 inline fragment ordering for NWF appearance reset");
            break;
          }
        }
      }
    }
  }
  std::map<std::tuple<Id, Id, Id>, Matrix> transform_overrides;
  std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>>
      texture_cache;
  struct FileContext {
    Document document;
    EmbeddedResourceIndex resources;
    ExternalReferenceTable table;
    std::optional<ExternalReferenceIndex> xrefs;
    ExternalReferenceScopeStatus scope = ExternalReferenceScopeStatus::absent;
    Id block = none;
    std::string diagnostic;
    FileContext(Document doc, const Options &options)
        : document(std::move(doc)), resources(document.chunks()) {
      const auto &chunks = document.chunks();
      const auto root =
          external_reference_scope(std::span<const Chunk>(chunks));
      scope = root.status;
      block = root.block;
      if (scope == ExternalReferenceScopeStatus::ambiguous)
        return;
      if (block != none) {
        scope = ExternalReferenceScopeStatus::unavailable;
        try {
          const auto &chunk = chunks[block];
          require(chunk.flags <= 1 && !chunk.prefix_bytes && !chunk.index_bytes,
                  "unsupported root XRef envelope");
          auto bytes = document.read_chunk(block);
          Cursor cursor(bytes, "project root XRef");
          table = read_xref_table(cursor, options);
          cursor.exact();
          scope = ExternalReferenceScopeStatus::available;
        } catch (const Error &e) {
          diagnostic = e.what();
          return;
        }
      }
      xrefs.emplace(table);
    }
  };
  std::map<std::string, std::unique_ptr<FileContext>> file_contexts;
  std::map<std::tuple<Id, std::string, unsigned, bool>,
           std::shared_ptr<const ProjectFileReference>>
      file_references;
  std::map<std::pair<std::string, Id>,
           std::shared_ptr<const std::vector<uint8_t>>>
      resource_cache;
  struct RcsCacheEntry {
    std::shared_ptr<const RcsReader> reader;
    std::string diagnostic;
  };
  std::map<std::string, RcsCacheEntry> external_rcs_cache;
  struct RcpCacheEntry {
    std::shared_ptr<const RcpProjectReader> reader;
    std::string diagnostic;
  };
  std::map<std::string, RcpCacheEntry> external_rcp_cache;
  // Retain failures too. Repeated references to corrupt streams must not
  // repeatedly decompress them or spend the scene budget a second time.
  std::map<std::string, std::string> failed_scenes;
  uint64_t embedded_scene_bytes = 0, scene_candidates = 0;
  FileContext &file_context(const std::filesystem::path &file,
                            std::span<const Id> blocks = {}) {
    auto k = container_key(file, blocks);
    auto found = file_contexts.find(k);
    if (found != file_contexts.end())
      return *found->second;
    if (auto failed = failed_scenes.find(k); failed != failed_scenes.end())
      throw Error(failed->second);
    require(file_contexts.size() + failed_scenes.size() <
                options.reader.max_objects,
            "project resource file limit");
    auto open = [&] {
      if (blocks.empty())
        return Document(file, options.reader);
      // The immediate parent was indexed when resolving this URI. Open
      // only after visit() has checked the reference depth.
      const auto parent = blocks.first(blocks.size() - 1);
      const auto &context = *file_contexts.at(container_key(file, parent));
      const auto block = blocks.back();
      const auto &chunk = context.document.chunks().at(block);
      require(chunk.flags <= 1 && !chunk.prefix_bytes && !chunk.index_bytes,
              "unsupported embedded scene envelope");
      const auto remaining =
          options.max_embedded_scene_bytes - embedded_scene_bytes;
      auto bytes = resource_bytes(file, parent, block, remaining);
      embedded_scene_bytes += bytes->size();
      return Document::from_bytes(std::move(bytes), options.reader);
    };
    std::unique_ptr<FileContext> context;
    try {
      context = std::make_unique<FileContext>(open(), options.reader);
    } catch (const std::exception &e) {
      if (!blocks.empty())
        failed_scenes.emplace(std::move(k), e.what());
      throw;
    }
    return *file_contexts.emplace(std::move(k), std::move(context)).first->second;
  }
  std::shared_ptr<const std::vector<uint8_t>>
  resource_bytes(const std::filesystem::path &file, std::span<const Id> blocks,
                 Id block, uint64_t limit = UINT64_MAX) {
    auto k = std::pair{container_key(file, blocks), block};
    auto found = resource_cache.find(k);
    if (found != resource_cache.end()) {
      require(found->second->size() <= limit, "embedded resource size limit");
      return found->second;
    }
    auto data = file_context(file, blocks).document.read_resource_limited(
        block, limit);
    auto bytes = std::make_shared<const std::vector<uint8_t>>(
        std::move(data.bytes));
    resource_cache.emplace(std::move(k), bytes);
    return bytes;
  }
  void missing(std::string s) {
    out.complete = false;
    // Keep insertion order and exact equality without rescanning every
    // previous diagnostic for each path of a missing reference.
    if (out.warnings.size() < 32) {
      if (std::find(out.warnings.begin(), out.warnings.end(), s) ==
          out.warnings.end())
        out.warnings.push_back(std::move(s));
      return;
    }
    std::hash<std::string> hash;
    for (; indexed_warnings < out.warnings.size(); ++indexed_warnings)
      warning_indices.emplace(hash(out.warnings[indexed_warnings]),
                              indexed_warnings);
    auto [it, end] = warning_indices.equal_range(hash(s));
    for (; it != end; ++it)
      if (out.warnings[it->second] == s)
        return;
    out.warnings.push_back(std::move(s));
  }
  Resolution choose(const std::vector<std::filesystem::path> &candidates) {
    std::map<std::string, std::filesystem::path> found;
    for (const auto &p : candidates) {
      std::error_code ec;
      if (std::filesystem::is_regular_file(p, ec)) {
        auto c = std::filesystem::canonical(p, ec);
        if (!ec)
          found.emplace(key(c), c);
      }
    }
    if (found.size() > 1)
      return {{}, "ambiguous"};
    if (found.empty())
      return {};
    return {found.begin()->second, "resolved"};
  }
  std::optional<Resolution>
  caller_remap(const std::filesystem::path &p) {
    if (options.remaps.empty())
      return std::nullopt;
    const auto k = key(p);
    std::vector<std::filesystem::path> candidates;
    for (const auto &[from, to] : options.remaps)
      if (key(path(from)) == k)
        candidates.push_back(to);
    if (candidates.empty())
      return std::nullopt;
    return choose(candidates);
  }
  Resolution locate(const std::filesystem::path &owner,
                    const std::filesystem::path &p) {
    std::vector<std::filesystem::path> candidates;
    if (p.is_relative())
      candidates.push_back(owner.parent_path() / p);
    auto r = choose(candidates);
    if (r.status != "missing")
      return r;
    if (p.is_absolute()) {
      r = choose({p});
      if (r.status != "missing")
        return r;
    }
    candidates = {owner.parent_path() / p.filename()};
    for (const auto &dir : options.search_paths) {
      candidates.push_back(dir / p.filename());
      if (p.is_relative())
        candidates.push_back(dir / p);
    }
    return choose(candidates);
  }
  Resolution resolve_path(const std::filesystem::path &owner,
                          const std::filesystem::path &p) {
    if (auto result = caller_remap(p))
      return *result;
    return locate(owner, p);
  }
  // Keep the directory identity used for validation through the scene read.
  struct Companion {
    std::optional<Document> document;
    std::unique_ptr<CacheMetadata> metadata;
  };
  std::map<std::string, Companion> companions;

  const CacheMetadata *companion_metadata(const std::filesystem::path &file) {
    const auto k = key(file);
    if (auto it = companions.find(k); it != companions.end())
      return it->second.metadata.get();
    require(companions.size() < options.reader.max_objects,
            "NWC companion file limit");
    auto &entry = companions[k];
    try {
      Document doc(file, options.reader);
      size_t index = doc.chunks().size();
      bool geometry = false;
      for (size_t i = 0; i < doc.chunks().size(); ++i) {
        const auto &c = doc.chunks()[i];
        if (c.name == "LcOpNwfSceneSet" ||
            c.name.ends_with("\\LcOpNwfSceneSet"))
          return nullptr;
        if (c.name == "LcOpNwdGeometry" ||
            c.name.ends_with("\\LcOpNwdGeometry"))
          geometry = true;
        if (c.name != "LcOpDBCache")
          continue;
        if (index != doc.chunks().size() || c.flags > 1 || c.prefix_bytes ||
            c.index_bytes)
          return nullptr;
        index = i;
      }
      if (!geometry || index == doc.chunks().size() || doc.version() < 72)
        return nullptr;
      auto raw = doc.read_chunk(index);
      Cursor cursor(raw, "NWC cache metadata");
      auto metadata = std::make_unique<CacheMetadata>();
      read_cache_metadata(*metadata, cursor, doc.version(), options.reader);
      cursor.exact();
      if (metadata->version != (doc.version() < 92 ? 5 : 7))
        return nullptr;
      entry.metadata = std::move(metadata);
      entry.document = std::move(doc);
    } catch (const Error &) {
      return nullptr;
    }
    return entry.metadata.get();
  }

  // One immutable index per shared NWF source. The backing NwfData lives
  // on the heap even when the project source vector grows during recursion.
  std::map<Id, ExternalReferenceIndex> scene_xrefs;

  Resolution resolve_scene(const std::filesystem::path &owner, Id sid,
                           const NwfData &data, const NwfReference &r,
                           ProjectNode &node) {
    if (r.original_path_is_null)
      return {{}, "null_path"};
    auto &index = scene_xrefs.try_emplace(sid, data).first->second;
    auto read = index.scene_path(r);
    node.scene_xref_entry = read.entry;
    if (read.status == ExternalReadPathStatus::invalid_encoding)
      return {{}, "invalid_encoding"};
    if (r.original_path.empty() || r.original_path.front() == '\0')
      return {{}, "empty_path"};
    // An explicit original-path override also wins over a stale XRef.
    if (!options.remaps.empty()) {
      const auto raw = r.original_path.substr(0, r.original_path.find('\0'));
      if (auto mapped = caller_remap(path(raw))) {
        node.scene_caller_remapped = true;
        return *mapped;
      }
    }
    if (read.path.empty())
      return {{}, "empty_path"};
    if (read.table_encoding_replaced)
      return {{}, "invalid_encoding"};
    if (read.entry != none && !options.remaps.empty()) {
      if (auto mapped = caller_remap(path(read.path))) {
        node.scene_caller_remapped = true;
        return *mapped;
      }
    }
    if (read.path.starts_with(u"nwd:")) {
      const auto ref = parse_embedded_reference(read.path);
      if (!ref || ref->filename.empty())
        return {{}, "invalid_embedded_reference"};
      if (!options.max_embedded_scene_bytes)
        return {{}, "disabled"};
      try {
        auto target = ref->local
                          ? Resolution{owner, "resolved",
                                       out.sources[sid].embedded_blocks}
                          : resolve_path(owner, path(ref->filename));
        if (target.status != "resolved")
          return target;
        auto &context = file_context(target.file, target.blocks);
        const auto found = context.resources.find(ref->chunk_name);
        if (found.blocks.empty())
          return {{}, "missing_resource"};
        require(found.blocks.size() <=
                    options.reader.max_objects - scene_candidates,
                "embedded scene candidate limit");
        scene_candidates += found.blocks.size();
        node.scene_resource_blocks.assign(found.blocks.begin(),
                                          found.blocks.end());
        if (found.blocks.size() != 1)
          return {{}, "ambiguous_resource"};
        target.blocks.push_back(found.block);
        return target;
      } catch (const std::exception &e) {
        missing(utf8(owner) + ": " + e.what());
        return {{}, "reference_error"};
      }
    }
    // ReadXRef selects a single effective path before local file lookup.
    auto original = path(std::move(read.path));
    auto direct = locate(owner, original);
    if (!options.use_nwc_companions || direct.status == "ambiguous")
      return direct;
    if (r.cache_format == NwfCacheFormat::nw5_validation) {
      // Old projects may reference a directly readable source (e.g. 3DS).
      if (direct.status != "missing" || r.plugin.empty() ||
          r.cache_validation_plugin != r.plugin || r.cached_files.empty())
        return direct;
    } else if (!r.plugin.starts_with("LcNwcLoaderPlugin:") ||
               r.cache_format != NwfCacheFormat::plugin_options ||
               r.cache_plugins.empty())
      return direct;
    const auto ext = key(original.extension());
    if (ext.empty() || ext == ".nwc" || ext == ".nwd" || ext == ".nwf")
      return direct;
    if (direct.status == "resolved" &&
        key(direct.file.extension()) != ext)
      return direct;

    std::vector<std::filesystem::path> candidates;
    auto add = [&](std::filesystem::path file) {
      candidates.push_back(file.replace_extension(".nwc"));
    };
    if (!direct.file.empty())
      add(direct.file);
    add(owner.parent_path() / original);
    add(owner.parent_path() / original.filename());
    for (const auto &dir : options.search_paths) {
      add(dir / original.filename());
      if (original.is_relative())
        add(dir / original);
    }
    Resolution match;
    bool found = false;
    for (const auto &file : candidates) {
      auto candidate = choose({file});
      if (candidate.file.empty() || candidate.file == direct.file ||
          candidate.file == match.file)
        continue;
      found = true;
      const auto *metadata = companion_metadata(candidate.file);
      if (!metadata ||
          !compare_nwc_cache(r, data.option_values, *metadata).matched())
        continue;
      if (!direct.file.empty()) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(direct.file, ec);
        if (ec || size != metadata->source_size)
          continue;
      }
      if (!match.file.empty())
        return {{}, "ambiguous_nwc_cache"};
      match = std::move(candidate);
    }
    if (!match.file.empty()) {
      node.used_nwc_companion = true;
      return match;
    }
    if (found)
      return {{}, "unverified_nwc_cache"};
    return direct;
  }
  // mode 0: binary ReadXRef; 1: JSON asset's converted QueryXRef;
  // mode 2: JSON-only URI; mode 3: preclassified Protein URI read.
  // mode 4: inline Presenter string, explicit remap or local sidecar.
  std::shared_ptr<const ProjectFileReference>
  file_reference(Id sid, const std::string &requested, unsigned mode,
                 bool null = false,
                 const ProteinUriReadResolution *protein = nullptr) {
    const auto cache_key = std::tuple{sid, requested, mode, null};
    if (auto found = file_references.find(cache_key);
        found != file_references.end())
      return found->second;
    auto result = std::make_shared<ProjectFileReference>();
    auto &r = *result;
    r.requested_path = requested;
    r.uses_xref = protein ? protein->uses_xref : mode != 2 && mode != 4;
    if (protein)
      r.protein_classification = protein->classification;
    const auto &owner = out.sources.at(sid).path;
    if (out.sources[sid].studio) {
      // External 3DS texture names are relative to the mesh file and
      // have no container directory or Navisworks XRef table.
      r.uses_xref = false;
      try {
        auto target = resolve_path(owner, path(requested));
        r.status = target.status;
        r.file = target.file;
      } catch (const std::exception &e) {
        r.status = "reference_error";
        r.diagnostic = e.what();
      }
      file_references.emplace(cache_key, result);
      return result;
    }
    try {
      auto &context = file_context(owner, out.sources[sid].embedded_blocks);
      r.scope_status = context.scope;
      r.xref_block = context.block;
      ExternalReadPathResolution read;
      const bool binary = mode == 0 || mode == 3;
      auto wide = xref_string(requested, binary);
      std::optional<Resolution> caller_override;
      const bool invalid_inline = mode == 4 &&
          (!wide.valid || requested.find('\0') != std::string::npos);
      if (!null && !invalid_inline && (wide.valid || !binary) && !wide.value.empty() &&
          !options.remaps.empty()) {
        caller_override = caller_remap(path(wide.value));
      }
      r.source_encoding_replaced = !null && !wide.valid;
      if (null) {
        read.status = ExternalReadPathStatus::null_path;
      } else if ((binary && !wide.valid) || invalid_inline) {
        read.status = ExternalReadPathStatus::invalid_encoding;
        read.path = std::move(wide.value);
      } else if (r.uses_xref && !context.xrefs) {
        r.status = context.scope == ExternalReferenceScopeStatus::ambiguous
                       ? "xref_ambiguous"
                       : "xref_unavailable";
        r.diagnostic = context.diagnostic;
        r.read_path = std::move(wide.value);
      } else if (protein) {
        read = protein->reference;
      } else if (mode != 2 && mode != 4) {
        read = context.xrefs->query_path(wide.value);
      } else {
        read.path = std::move(wide.value);
      }
      if (r.status.empty()) {
        r.read_status = read.status;
        r.read_path = std::move(read.path);
        r.xref_entry = read.entry;
        r.xref_entries.assign(read.entries.begin(), read.entries.end());
        r.table_encoding_replaced = read.table_encoding_replaced;
        if (r.read_status == ExternalReadPathStatus::null_path)
          r.status = "null_path";
        else if (r.read_status == ExternalReadPathStatus::invalid_encoding)
          r.status = "invalid_encoding";
        else if (caller_override) {
          r.caller_remapped = true;
          r.status = caller_override->status;
          r.file = caller_override->file;
        } else if (protein && protein->classification &&
                   (protein->classification->status !=
                        FileUrlStatus::classified ||
                    protein->classification->type ==
                        FileUrlType::unsupported)) {
          r.status = "protocol_unresolved";
        } else if (r.read_path.empty())
          r.status = "empty_path";
        else if (r.read_path.starts_with(u"nwd:")) {
          if (r.read_path.starts_with(u"nwd:///"))
            r.embedded = parse_embedded_reference(r.read_path);
          else // Existing explicit local block-name form used by assets.
            r.embedded = EmbeddedReference{u".", xref_utf8(r.read_path), true};
          if (!r.embedded) {
            r.status = "invalid_embedded_reference";
          } else {
            Resolution container;
            if (r.embedded->local)
              container = {owner, "resolved"};
            else if (mode == 4)
              container = inline_image(owner, xref_utf8(r.embedded->filename));
            else
              container = resolve_path(owner, path(r.embedded->filename));
            r.status = container.status;
            r.file = container.file;
            if (container.status == "resolved") {
              if (r.embedded->local)
                r.embedded_blocks = out.sources[sid].embedded_blocks;
              auto &target = file_context(container.file, r.embedded_blocks);
              const auto found = target.resources.find(r.embedded->chunk_name);
              r.resource_block = found.block;
              r.resource_blocks.assign(found.blocks.begin(),
                                       found.blocks.end());
              r.status = found.block == none ? "missing_resource"
                                             : "embedded_resource";
            }
          }
        } else {
          // Project search paths/remaps are caller policy, not a reproduction
          // of the application's interactive resolver, callbacks or downloads.
          auto found = mode == 4 ? inline_image(owner, requested)
                                 : resolve_path(owner, path(r.read_path));
          r.status = found.status;
          r.file = found.file;
        }
      }
    } catch (const std::exception &e) {
      r.status = "reference_error";
      r.diagnostic = e.what();
    }
    file_references.emplace(cache_key, result);
    return result;
  }
  std::shared_ptr<const std::vector<uint8_t>>
  reference_bytes(const ProjectFileReference &r,
                  bool fbx_image_request = false) {
    if (r.status == "embedded_resource")
      return resource_bytes(r.file, r.embedded_blocks, r.resource_block);
    if (r.status != "resolved")
      return {};
    auto k = key(r.file);
    auto found = texture_cache.find(k);
    if (found == texture_cache.end()) {
      auto size = std::filesystem::file_size(r.file);
      require(size <= options.reader.max_decoded_chunk &&
                  size <= std::numeric_limits<size_t>::max() &&
                  size <= uint64_t(std::numeric_limits<std::streamsize>::max()),
              "texture file resource limit");
      if (fbx_image_request)
        require(size <= options.reader.max_decoded_chunk - fbx_image_bytes,
                "FBX texture byte limit");
      auto bytes =
          std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(size));
      std::ifstream f(r.file, std::ios::binary);
      require(bool(f.read(reinterpret_cast<char *>(bytes->data()),
                          static_cast<std::streamsize>(size))),
              "texture read error");
      found = texture_cache.emplace(k, bytes).first;
      if (fbx_image_request)
        fbx_image_bytes += size;
    }
    return found->second;
  }
  Resolution inline_image(const std::filesystem::path &owner,
                          std::string_view name) {
    return local_image(owner, {&name, 1});
  }
  // Resolve only local sidecars under a supplied root. Absolute source
  // names are lookup keys for remaps and basename fallbacks, not authority
  // to access arbitrary drives, network shares or URLs.
  Resolution local_image(const std::filesystem::path &owner,
                       std::span<const std::string_view> names) {
    std::vector<std::filesystem::path> candidates;
    std::vector<std::filesystem::path> requests;
    for (auto text : names) {
      if (text.empty() || text.find('\0') != text.npos)
        continue;
      auto request = path(std::string(text));
      if (request.filename().empty() ||
          std::find(requests.begin(), requests.end(), request) !=
              requests.end())
        continue;
      for (const auto &[from, to] : options.remaps)
        if (key(path(from)) == key(request))
          candidates.push_back(to);
      requests.push_back(std::move(request));
    }
    if (!candidates.empty())
      return choose(candidates);
    auto add = [&](const auto &root, const std::filesystem::path &relative) {
      if (relative.has_root_path())
        return;
      auto clean = relative.lexically_normal();
      if (clean.empty() || *clean.begin() == ".." ||
          utf8(clean).find(':') != std::string::npos)
        return;
      std::error_code ec;
      auto resolved = std::filesystem::canonical(root / clean, ec);
      if (ec)
        return;
      auto base = std::filesystem::canonical(root, ec);
      if (ec)
        return;
      auto local = resolved.lexically_relative(base);
      if (!local.empty() && *local.begin() != "..")
        candidates.push_back(resolved);
    };
    auto search = [&](const auto &root, bool leaf) {
      for (auto &p : requests) {
        auto rel = leaf ? p.filename() : p;
        if (!rel.has_root_path() && (!leaf || p != rel))
          add(root, rel);
      }
    };
    const auto folder = owner.parent_path();
    search(folder, false);
    auto result = choose(candidates);
    if (result.status != "missing")
      return result;
    search(folder, true);
    for (auto &dir : options.search_paths) {
      search(dir, false);
      search(dir, true);
    }
    return choose(candidates);
  }
  void fbx_images(FbxData &data, const std::filesystem::path &owner) {
    using Image = FbxTexture::Image;
    std::vector<bool> used(data.textures.size());
    for (auto &mat : data.materials)
      for (auto &slot : mat.textures)
        if (slot.texture != none)
          used.at(slot.texture) = true;
    for (Id j = 0; j < data.textures.size(); ++j)
      if (used[j])
        for (auto id : data.textures[j].file_textures)
          if (id != none)
            used.at(id) = true;
    for (Id i = 0; i < data.textures.size(); ++i) {
      auto &t = data.textures[i];
      if (t.image == Image::disabled) {
        try {
          std::array<std::string_view, 4> names{t.absolute_path,
                                                t.relative_path};
          if (t.video != none) {
            auto &v = data.videos.at(t.video);
            names[2] = v.absolute_path;
            names[3] = v.relative_path;
          }
          auto resolved = local_image(owner, names);
          if (resolved.status == "resolved") {
            t.resolved_path = resolved.file;
            ProjectFileReference ref;
            ref.file = resolved.file;
            ref.status = "resolved";
            t.external = reference_bytes(ref, true);
            t.image = Image::external;
          } else
            t.image = resolved.status == "ambiguous" ? Image::ambiguous
                                                     : Image::missing;
        } catch (const std::exception &) {
          t.image = Image::read_error;
        }
      }
      if (used[i] &&
          (t.image == Image::missing || t.image == Image::ambiguous ||
           t.image == Image::read_error)) {
        const char *status = t.image == Image::missing     ? "missing"
                             : t.image == Image::ambiguous ? "ambiguous"
                                                           : "read error";
        missing(utf8(owner) + ": FBX texture " + std::to_string(i) + " " +
                status);
      }
    }
  }
  uint64_t fbx_image_bytes = 0;
  void drawing_resource(Id sid, Id mid, ModelRecord where,
                        const ObjectGraph &graph, const PlotRecord &record) {
    const auto &scene = out.sources[sid].scene;
    auto check = [&](PlotLinkField field, const PlotLink &link) {
      const auto hit = resolve_plot_link(scene->models[mid], graph, link);
      if (hit.status == PlotLinkStatus::resolved ||
          hit.status == PlotLinkStatus::null_value)
        return;
      require(out.plot_link_issues.size() < options.reader.max_objects,
              "drawing link issue limit");
      out.plot_link_issues.push_back({sid, mid, where, field, link, hit.status});
      missing(hit.status == PlotLinkStatus::wrong_type
                  ? "drawing style reference has the wrong class"
                  : "drawing style reference is unavailable");
    };
    const auto &fields = record.fields;
    if (auto *figure = std::get_if<PlotFigure>(&fields)) {
      check(PlotLinkField::figure_style, figure->style);
      return;
    }
    if (auto *path = std::get_if<PlotPathStyle>(&fields)) {
      check(PlotLinkField::fill, path->fill);
      check(PlotLinkField::stroke, path->stroke);
      return;
    }
    if (auto *text = std::get_if<PlotTextStyle>(&fields)) {
      check(PlotLinkField::text_brush, text->brush);
      return;
    }
    if (auto *style = std::get_if<PlotFont>(&fields)) {
      if (style->embedded)
        check(PlotLinkField::font, *style->embedded);
      return;
    }
    const auto *image = std::get_if<PlotImageBrush>(&fields);
    const auto *font = std::get_if<PlotEmbeddedFont>(&fields);
    if (!image && !font)
      return;
    require(out.plot_resources.size() < options.reader.max_objects,
            "drawing resource limit");
    PlotResourceFile result;
    result.source = sid;
    result.model = mid;
    result.record = where;
    if (font) {
      result.kind = PlotResourceFile::Kind::font;
      result.bytes = {scene, &font->bytes};
      result.status = "embedded_font";
    } else {
      if (!image->pixels.empty())
        result.pixels = {scene, &image->pixels};
      if (image->embedded_file != none) {
        const auto &file = graph.embedded_files.at(image->embedded_file);
        require(file.owner == where.object, "drawing image owner mismatch");
        result.bytes = {scene, &file.bytes};
        result.status = "embedded_file";
      } else if (image->legacy_filename != none) {
        // The legacy stream saves a plain wide filename, without ReadXRef.
        const auto &name = graph.strings.at(image->legacy_filename);
        if (!options.load_textures) {
          result.status = "disabled";
        } else {
          result.reference = file_reference(sid, name, 2);
          result.status = result.reference->status;
          try {
            result.bytes = reference_bytes(*result.reference);
          } catch (const std::exception &e) {
            result.status = "resource_read_error";
            result.diagnostic = e.what();
          }
          if (!result.bytes && !result.pixels)
            missing("drawing image " + result.status + ": " + name);
        }
      } else {
        result.status = result.pixels ? "pixels" : "no_data";
      }
    }
    out.plot_resources.push_back(std::move(result));
  }
  void model_resources() {
    for (Id sid = 0; sid < out.sources.size(); ++sid) {
      const auto &source = out.sources[sid];
      if (!source.scene)
        continue;
      for (Id mid = 0; mid < source.scene->models.size(); ++mid) {
        const auto &model = source.scene->models[mid];
        visit_model_resources(
            model,
            [&](ModelRecord where, Id gid, const ExternalGeometry &descriptor) {
              if (!options.resolve_external_geometry) {
                missing("external geometry resolution disabled: " +
                        descriptor.source_path);
                return;
              }
              require(out.external_geometry_files.size() <
                          options.reader.max_objects,
                      "external geometry record limit");
              external_file(sid, mid, gid, where, &descriptor);
            },
            [&](ModelRecord where, const ObjectGraph &g, const PlotRecord &p) {
              drawing_resource(sid, mid, where, g, p);
            },
            [&](ModelRecord where, const ObjectGraph &g) {
              if (options.reader.products)
                attribute_files(sid, mid, where, g);
            });
      }
    }
  }
  const RcpCacheEntry &open_rcp(const std::filesystem::path &file) {
    auto [it, inserted] = external_rcp_cache.try_emplace(key(file));
    if (inserted) {
      try {
        RcpProjectOptions nested;
        nested.search_paths = options.search_paths;
        for (const auto &[saved, local] : options.remaps)
          nested.remaps.push_back({saved, local});
        nested.max_rcs_voxels = options.max_external_rcs_voxels;
        nested.max_runtime_records = options.max_external_rcp_runtime_records;
        it->second.reader = std::make_shared<const RcpProjectReader>(
            file, std::move(nested));
      } catch (const std::exception &e) {
        it->second.diagnostic = e.what();
      }
    }
    return it->second;
  }
  const RcsCacheEntry &open_rcs(const std::filesystem::path &file) {
    auto [it, inserted] = external_rcs_cache.try_emplace(key(file));
    if (inserted) {
      try {
        it->second.reader = std::make_shared<const RcsReader>(
            file, options.max_external_rcs_voxels);
      } catch (const std::exception &e) {
        it->second.diagnostic = e.what();
      }
    }
    return it->second;
  }
  void external_file(Id sid, Id mid, Id gid, ModelRecord where,
                     const ExternalGeometry *external) {
    const auto &source = out.sources[sid];
    auto reference = file_reference(sid, external->source_path, 0,
                                    external->null_strings[2]);
    ExternalGeometryFile entry;
    entry.source = sid;
    entry.model = mid;
    entry.geometry = gid;
    entry.record = where;
    entry.reference = reference;
    if (!options.load_external_rcs) {
      entry.content_status =
          ExternalGeometryFile::ContentStatus::disabled;
      entry.diagnostic = "external geometry loading is disabled";
      missing("external geometry loading disabled: " +
              external->source_path);
    } else if (reference->status != "resolved") {
      entry.content_status =
          ExternalGeometryFile::ContentStatus::unresolved;
      entry.diagnostic = reference->diagnostic;
      missing("external geometry reference " + reference->status +
              ": " + external->source_path);
    } else {
      std::string extension = reference->file.extension().string();
      std::transform(extension.begin(), extension.end(),
                     extension.begin(), [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                     });
      std::string saved_extension;
      const auto separator = external->source_path.find_last_of("/\\");
      const auto dot = external->source_path.find_last_of('.');
      if (dot != std::string::npos &&
          (separator == std::string::npos || dot > separator))
        saved_extension = external->source_path.substr(dot);
      std::transform(saved_extension.begin(), saved_extension.end(),
                     saved_extension.begin(), [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                     });
      const bool is_rcp = extension == ".rcp" ||
                          (extension != ".rcs" && saved_extension == ".rcp");
      using Status = ExternalGeometryFile::ContentStatus;
      if (is_rcp && !options.max_external_rcp_runtime_records) {
        entry.content_status = Status::disabled;
        entry.diagnostic = "external RCP loading disabled";
        missing(entry.diagnostic + ": " + external->source_path);
      } else if (is_rcp && external->loader == "lcldrc" &&
                 external->format == "VXL") {
        const auto &cached = open_rcp(reference->file);
        entry.rcp = cached.reader;
        if (!entry.rcp) {
          entry.content_status = Status::failed;
          entry.diagnostic = cached.diagnostic;
          missing("external RCP could not be indexed: " +
                  external->source_path + ": " + entry.diagnostic);
        } else {
          entry.vxl = entry.rcp->resolve_vxl(*external, source.scene->schemas);
          if (entry.vxl.scan != none)
            entry.rcs = entry.rcp->external_rcs_files()[entry.vxl.scan].rcs;
        }
      } else if (is_rcp || (extension != ".rcs" && saved_extension != ".rcs")) {
        entry.content_status =
            ExternalGeometryFile::ContentStatus::unsupported;
        entry.diagnostic = "unsupported external geometry resource";
        missing("unsupported external geometry resource: " +
                external->loader + "/" + external->format + ": " +
                external->source_path);
      } else {
        const auto &cached = open_rcs(reference->file);
        entry.rcs = cached.reader;
        if (!entry.rcs) {
          entry.content_status =
              ExternalGeometryFile::ContentStatus::failed;
          entry.diagnostic = cached.diagnostic;
          missing("external RCS could not be indexed: " +
                  external->source_path + ": " + entry.diagnostic);
        } else {
          const auto &index = entry.rcs->index();
          const RcsScanView scan{index.scan_guid, index.voxels.size()};
          entry.vxl = resolve_vxl(*external, source.scene->schemas,
                                  std::span(&scan, 1));
        }
      }
      if (entry.rcs || entry.rcp) {
        switch (entry.vxl.status) {
        case VxlStatus::resolved:
          entry.rcs_voxel = entry.vxl.voxel;
          entry.content_status = Status::loaded;
          break;
        case VxlStatus::invalid_schema:
          entry.content_status = Status::descriptor_schema_invalid;
          entry.diagnostic = "unrecognized VXL scan schema";
          break;
        case VxlStatus::negative_scan:
          entry.content_status = Status::descriptor_scan_invalid;
          entry.diagnostic = "negative VXL scan index";
          break;
        case VxlStatus::ambiguous_scan:
          entry.content_status = Status::descriptor_scan_ambiguous;
          entry.diagnostic = "multiple RCP runtime records share the VXL GUID";
          break;
        case VxlStatus::scan_unavailable:
          entry.content_status = Status::descriptor_scan_unavailable;
          entry.diagnostic = entry.rcp ? "no verifiable RCP scan for VXL GUID"
                                       : "RCS scan GUID unavailable";
          break;
        case VxlStatus::guid_mismatch:
          entry.content_status = Status::descriptor_guid_mismatch;
          entry.diagnostic = "VXL scan GUID does not match RCS";
          break;
        case VxlStatus::invalid_voxel:
          entry.content_status = Status::descriptor_index_invalid;
          entry.diagnostic = "VXL index is outside the voxel table";
          break;
        case VxlStatus::not_applicable: {
          if (entry.rcp) {
            entry.content_status = Status::unsupported;
            entry.diagnostic = "RCP scan requires a VXL descriptor";
            break;
          }
          std::optional<int32_t> descriptor_index;
          bool ambiguous_index = false;
          unsigned index_fields = 0;
          if (external->schema < source.scene->schemas.size()) {
            const auto &fields =
                source.scene->schemas[external->schema].root.children;
            const auto count =
                std::min(fields.size(), external->properties.children.size());
            for (size_t i = 0; i < count; ++i) {
              if (fields[i].name != "index")
                continue;
              if (++index_fields > 1) {
                ambiguous_index = true;
                break;
              }
              if (fields[i].type == 2 &&
                  external->properties.children[i].type == 2)
                descriptor_index =
                    external->properties.children[i].integer;
            }
          }
          const auto &voxels = entry.rcs->index().voxels;
          if (ambiguous_index) {
            entry.content_status = ExternalGeometryFile::ContentStatus::
                descriptor_index_ambiguous;
            entry.diagnostic = "schema contains multiple index fields";
          } else if (!descriptor_index) {
            entry.content_status = ExternalGeometryFile::ContentStatus::
                descriptor_index_missing;
            entry.diagnostic =
                "RCS descriptor index is absent or not an int32 field";
          } else if (*descriptor_index < 0 ||
                     static_cast<uint64_t>(*descriptor_index) >=
                         voxels.size()) {
            entry.content_status = ExternalGeometryFile::ContentStatus::
                descriptor_index_invalid;
            entry.diagnostic =
                "RCS descriptor index is outside the voxel table";
          } else {
            entry.rcs_voxel =
                static_cast<Id>(*descriptor_index);
            entry.content_status =
                ExternalGeometryFile::ContentStatus::loaded;
          }
          break;
        }
        }
        if (entry.content_status !=
            ExternalGeometryFile::ContentStatus::loaded)
          missing("external point cloud descriptor association failed: " +
                  external->source_path + ": " + entry.diagnostic);
      }
    }
    out.external_geometry_files.push_back(std::move(entry));
  }
  Id source(const std::filesystem::path &file, std::string_view selector,
            bool studio_reference, bool root, std::string_view native_ext,
            const std::vector<Id> &blocks) {
    const auto k = container_key(file, blocks);
    auto &entry = cache[{k, studio_reference}];
    if (entry.first != none) {
      // Only an NWF can have separately selected contexts.
      if (!out.sources[entry.first].nwf)
        return entry.first;
      auto context = selector.empty() ? std::string_view(entry.default_context)
                                      : selector;
      if (auto it = entry.contexts.find(context); it != entry.contexts.end())
        return it->second;
      require(entry.multisheet.has_value(),
              "NWF context namespace not found: " + std::string(context));
    }
    require(out.sources.size() <
                std::min<uint64_t>(none, options.reader.max_objects),
            "project source limit");
    if (studio_reference || !native_ext.empty()) {
      ProjectSource src;
      src.path = file;
      if (studio_reference) {
        studio::load(src, options.reader);
      } else {
        require(!root || (selector.empty() && !options.root_sheet_id &&
                          !options.use_saved_default_sheet),
                "external source has no NWF context or sheet");
        if (native_ext == ".rfa") {
          src.rfa = std::make_shared<const RfaData>(file, options.reader);
          for (const auto &diagnostic : src.rfa->diagnostics)
            missing(utf8(file) + ": " + diagnostic);
          missing(utf8(file) + ": partial RFA geometry and element bodies");
        } else if (native_ext == ".fbx") {
          auto fbx = std::make_shared<FbxData>(file, options.reader);
          if (options.load_textures)
            fbx_images(*fbx, file);
          src.fbx = std::move(fbx);
          for (const auto &warning : src.fbx->warnings)
            missing(utf8(file) + ": FBX: " + std::string(warning.description));
        } else if (native_ext == ".rcs") {
          const auto &cached = open_rcs(file);
          require(bool(cached.reader), cached.diagnostic);
          src.rcs = cached.reader;
        } else {
          const auto &cached = open_rcp(file);
          require(bool(cached.reader), cached.diagnostic);
          src.rcp = cached.reader;
          for (const auto &scan : src.rcp->external_rcs_files()) {
            if (scan.status != RcpExternalRcsStatus::loaded ||
                scan.scan_guid_matches == false)
              missing(utf8(file) + ": RCP runtime " +
                      std::to_string(scan.runtime_index) +
                      (scan.status != RcpExternalRcsStatus::loaded
                           ? " unavailable" : " scan GUID mismatch"));
          }
        }
      }
      const auto id = static_cast<Id>(out.sources.size());
      out.sources.push_back(std::move(src));
      inactive_products.emplace_back();
      entry.first = id;
      return id;
    }
    Document d = [&] {
      if (entry.multisheet)
        return *entry.multisheet;
      if (!blocks.empty())
        return file_context(file, blocks).document;
      if (auto it = companions.find(k); it != companions.end() &&
          it->second.document)
        return *it->second.document;
      return Document(file, options.reader);
    }();
    ProjectSource s;
    s.path = file;
    s.embedded_blocks = blocks;
    s.version = d.version();
    std::set<std::string_view> nwf_context_namespaces;
    for (const auto &chunk : d.chunks())
      if (chunk.name == "LcOpNwfSceneSet" ||
          chunk.name.ends_with("\\LcOpNwfSceneSet")) {
        const auto name = product_namespace(chunk.name);
        if (nwf_context_namespaces.empty() || name == "cache")
          entry.default_context = name;
        nwf_context_namespaces.insert(name);
      }
    const bool nwf = !nwf_context_namespaces.empty();
    std::optional<std::string> selected;
    if (root && (options.root_sheet_id || options.use_saved_default_sheet)) {
      require(selector.empty(), "conflicting root sheet and NWF namespace");
      require(!options.root_sheet_id || !options.use_saved_default_sheet,
              "conflicting root sheet selections");
      if (options.root_sheet_id)
        selected = *options.root_sheet_id;
      else {
        const auto catalog = d.read_sheet_catalog();
        const auto *sheet = catalog.saved_default();
        require(sheet, "missing, incomplete or ambiguous saved default sheet");
        selected = sheet->id;
      }
    }
    if (nwf) {
      if (nwf_context_namespaces.size() > 1 && !entry.multisheet)
        entry.multisheet = d;
      s.nwf = std::make_shared<NwfData>(
          selected ? d.read_nwf_sheet(*selected) : d.read_nwf_context(selector));
    } else {
      s.scene = std::make_shared<Scene>(
          selected ? d.read_scene_sheet(*selected) : d.read_scene());
    }
    if (s.scene)
      for (const auto &model : s.scene->models)
        if (model.missing_partition() ||
            (model.paged_metadata && !model.paged_metadata->properties_complete()))
          out.complete = false;
    if (options.reader.products) {
      if (entry.first != none)
        s.products = out.sources[entry.first].products;
      else
        s.products = s.scene ? s.scene->products
                             : std::make_shared<ProductData>(d.read_products());
    }
    std::vector<bool> inactive;
    if (s.products) {
      if (s.nwf) {
        nwf_context_namespaces.erase(s.nwf->path_map_namespace);
        if (!nwf_context_namespaces.empty())
          inactive.resize(d.chunks().size());
      }
      if (selected && s.scene)
        inactive.resize(d.chunks().size());
      size_t remaining = 0;
      const auto &parsed =
          s.scene ? s.scene->parsed_chunks : s.nwf->parsed_chunks;
      for (size_t i = 0; i < d.chunks().size(); ++i) {
        const auto &name = d.chunks()[i].name;
        if ((!inactive.empty() && !file_level_chunk(name) &&
             nwf_context_namespaces.contains(product_namespace(name))) ||
            (selected && s.scene && outside_sheet(name, *selected))) {
          inactive[i] = true;
          continue;
        }
        if (s.products->blocks[i].status == ProductStatus::failed ||
            s.products->blocks[i].status == ProductStatus::partial ||
            (!parsed[i] &&
             s.products->blocks[i].status != ProductStatus::decoded))
          ++remaining;
      }
      if (remaining)
        missing(utf8(file) + ": " + std::to_string(remaining) +
                " document blocks remain unparsed; inspect products.blocks");
    }
    auto id = static_cast<Id>(out.sources.size());
    out.sources.push_back(std::move(s));
    inactive_products.push_back(std::move(inactive));
    if (entry.first == none)
      entry.first = id;
    if (nwf)
      entry.contexts.emplace(out.sources[id].nwf->path_map_namespace, id);
    // Reuse eager Scene resource buffers, retaining file directory identity.
    if (auto scene = out.sources[id].scene; scene && options.reader.resources) {
      size_t resource = 0;
      for (Id block = 0; block < scene->chunks.size(); ++block)
        if (scene->chunks[block].name.starts_with("nwd:")) {
          const auto &data = scene->resources.at(resource++);
          resource_cache.emplace(
              std::pair{k, block},
              std::shared_ptr<const std::vector<uint8_t>>(scene, &data.bytes));
        }
    }
    return id;
  }
  const Model &model(Id node) const {
    const auto &n = out.nodes.at(node);
    return out.sources.at(n.source).scene->models.at(n.model);
  }
  using Guid = std::array<uint8_t, 16>;
  const Guid *core_guid(const ProjectNode &node, uint32_t index) {
    const auto &source = out.sources.at(node.source);
    const auto &scene = *source.scene;
    auto [it, fresh] = core_guids.try_emplace(node.source);
    auto &cache = it->second;
    if (fresh)
      cache.scopes = guid_scopes(scene, scene.chunks);
    auto &scope = cache.scopes.at(node.model);
    if (scope.block == none)
      return nullptr;
    if (!scope.store && scope.status != NodeGuidStatus::unavailable_store) {
      const auto &chunk = scene.chunks.at(scope.block);
      try {
        require(scene.version >= 215 && chunk.flags <= 1 &&
                    !chunk.prefix_bytes && !chunk.index_bytes,
                "unsupported GUID store envelope");
        require(chunk.flags || chunk.size <= options.reader.max_decoded_chunk,
                "GUID store size limit");
        const auto &doc =
            file_context(source.path, source.embedded_blocks).document;
        require(doc.version() == scene.version &&
                    scope.block < doc.chunks().size(),
                "changed GUID source directory");
        const auto &current = doc.chunks()[scope.block];
        require(current.name == chunk.name && current.flags == chunk.flags &&
                    current.offset == chunk.offset && current.size == chunk.size &&
                    !current.prefix_bytes && !current.index_bytes,
                "changed GUID store entry");
        const auto bytes = doc.read_chunk(scope.block);
        Cursor cursor(bytes, chunk.name);
        GuidStore store;
        read_guid_store(store, cursor, options.reader);
        cursor.exact();
        const auto stored = cache.stores.emplace(scope.block, std::move(store));
        scope.store = &stored.first->second;
        scope.status = scope.store->present ? NodeGuidStatus::resolved
                                            : NodeGuidStatus::missing_store;
      } catch (const Error &e) {
        scope.status = NodeGuidStatus::unavailable_store;
        out.warnings.push_back(utf8(source.path) + ": " + chunk.name + ": " +
                               e.what());
      }
    }
    if (scope.status != NodeGuidStatus::resolved ||
        !index || index > scope.store->guids.size())
      return nullptr;
    return &scope.store->guids[index - 1];
  }
  const Guid *path_guid(Id project_node, Id path_id) {
    const auto &node = out.nodes.at(project_node);
    const auto &source = out.sources.at(node.source);
    if (!source.scene)
      return nullptr;
    const auto &candidate_model = source.scene->models.at(node.model);
    if (!path_id && candidate_model.missing_partition())
      return nullptr;
    const auto slot = node_guid_index(path_object(candidate_model, path_id));
    if (!slot || !*slot)
      return nullptr;
    if (!source.scene->products)
      return core_guid(node, *slot);
    auto &index = node_guid_indices[node.source];
    if (!index)
      index = std::make_unique<NodeGuidIndex>(*source.scene);
    const auto result = index->resolve(node.model, path_id);
    return result.status == NodeGuidStatus::resolved ? result.guid : nullptr;
  }
  bool matches_node_guid(const NwfPath &p, Id project_node, Id path_id) {
    if (!(p.flags & 512))
      return true;
    auto guid = path_guid(project_node, path_id);
    return guid && *guid == p.guid;
  }
  bool match(const NwfPath &p, const Model &m, Id id, Id project_node,
             const ModelIndex &model_index, bool legacy_fragments) {
    if ((p.flags & 256) && out.sources[out.nodes[project_node].source].studio)
      return false; // A converted mesh has no serialized NWC checksum.
    return match_path_fields(p, m, id, model_index, legacy_fragments) &&
           matches_node_guid(p, project_node, id);
  }
  struct PathBoundsCacheEntry {
    bool computed = false;
    bool valid = false;
    bool descendants = false, local_union = false;
    std::array<double, 6> bounds{};
  };
  bool matches_path_bounds(
      const NwfPath &path, Id project_node, Id path_id,
      const ModelIndex &model_index, double path_unit_scale,
      bool include_descendants, bool legacy_fragments,
      std::map<Id, std::vector<PathBoundsCacheEntry>> &cache,
      bool diagnostic = false) {
    // The first six values (global PathMap bit 16) have been verified as
    // bounds in the owning NWF's linear units. Bit 32 instead targets a
    // node's logical box. Only the diagnostic pass handles a dual-box entry.
    if (path.bounds.size() != 6 && !(diagnostic && path.bounds_bit16))
      return true;
    if (!(path_unit_scale > 0) || !std::isfinite(path_unit_scale))
      return false;
    auto [it, inserted] = cache.try_emplace(project_node);
    if (inserted)
      it->second.resize(model(project_node).paths.size());
    if (path_id >= it->second.size())
      return false;
    auto &entry = it->second[path_id];
    if (!entry.computed || entry.descendants != include_descendants ||
        entry.local_union != legacy_fragments) {
      entry = {};
      entry.computed = true;
      entry.descendants = include_descendants;
      entry.local_union = legacy_fragments;
      const auto &m = model(project_node);
      std::array<double, 6> bounds{
          std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity()};
      bool any = false;
      std::vector<Id> pending{path_id};
      while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        const auto instances = model_index.instances(current);
        if (diagnostic)
          path_budget(1 + instances.size());
        Matrix common{};
        std::array<float, 6> local{};
        for (const auto instance : instances) {
          if (instance >= m.instances.size())
            return false;
          const auto reference = m.instances[instance].geometry_reference;
          if (reference >= m.geometry_references.size())
            return false;
          const auto &geometry = m.geometry_references[reference];
          Matrix matrix;
          try {
            matrix = project_world_matrix(out, project_node, instance);
          } catch (const Error &) {
            return false;
          }
          const auto *box = &geometry.bounds;
          if (legacy_fragments && instances.size() > 1) {
            // One local AABB is transformed once. Never combine boxes in
            // different frames or lose a NaN to min/max.
            if (instance == instances.front()) {
              local = geometry.bounds;
              common = matrix;
            } else if (matrix != common)
              return false;
            for (unsigned a = 0; a < 3; ++a) {
              const auto lo = geometry.bounds[a], hi = geometry.bounds[a + 3];
              if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi)
                return false;
              local[a] = std::min(local[a], lo);
              local[a + 3] = std::max(local[a + 3], hi);
            }
            if (instance != instances.back())
              continue;
            box = &local;
          }
          for (unsigned corner = 0; corner < 8; ++corner) {
            double point[3];
            for (unsigned axis = 0; axis < 3; ++axis) {
              point[axis] = (*box)[axis + (((corner >> axis) & 1) * 3)];
              if (!std::isfinite(point[axis]))
                return false;
            }
            const double transformed[3] = {
                matrix[0] * point[0] + matrix[4] * point[1] +
                    matrix[8] * point[2] + matrix[12],
                matrix[1] * point[0] + matrix[5] * point[1] +
                    matrix[9] * point[2] + matrix[13],
                matrix[2] * point[0] + matrix[6] * point[1] +
                    matrix[10] * point[2] + matrix[14]};
            for (unsigned axis = 0; axis < 3; ++axis) {
              if (!std::isfinite(transformed[axis]))
                return false;
              bounds[axis] = std::min(bounds[axis], transformed[axis]);
              bounds[axis + 3] =
                  std::max(bounds[axis + 3], transformed[axis]);
            }
            any = true;
          }
        }
        if (include_descendants) {
          const auto children = model_index.children(current);
          pending.insert(pending.end(), children.begin(), children.end());
        }
      }
      if (!any)
        return false;
      entry.bounds = bounds;
      entry.valid = true;
    }
    return entry.valid &&
           within_bounds(path, entry.bounds, path_unit_scale,
                         bool(out.sources[out.nodes[project_node].source].studio));
  }
  static bool within_bounds(const NwfPath &path,
                            const std::array<double, 6> &bounds,
                            double path_unit_scale, bool studio) {
    for (unsigned axis = 0; axis < 6; ++axis) {
      const double expected = path.bounds[axis] * path_unit_scale;
      if (!std::isfinite(expected))
        return false;
      // The 3DS source frame and vertices are binary32. Only this
      // conversion uses a separate tolerance in the NWF coordinate unit.
      const double tolerance = studio ? 0.005 * path_unit_scale
                                      : 1e-4 + std::abs(expected) * 1e-10;
      if (std::abs(bounds[axis] - expected) > tolerance)
        return false;
    }
    return true;
  }
  // Candidate boxes and the normal PathMap checks use the same metric frame.
  // Compare sums of edge lengths, with a separate zero-size point case.
  static std::optional<double> box_similarity(
      const std::array<double, 6> &saved, const std::array<double, 6> &actual,
      double scale, std::optional<double> *max_error) {
    double a = 0, b = 0, joined = 0, error = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
      const double lo = saved[axis] * scale, hi = saved[axis + 3] * scale;
      const double x = actual[axis], y = actual[axis + 3];
      if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi || x > y)
        return {};
      a += hi - lo;
      b += y - x;
      joined += std::max(hi, y) - std::min(lo, x);
      error = std::max({error, std::abs(lo - x), std::abs(hi - y)});
    }
    if (!std::isfinite(joined) || !std::isfinite(error))
      return {};
    if (max_error)
      *max_error = error;
    return joined ? std::min(a, b) / joined : 1.;
  }
  static void compare_boxes(NwfAppearanceCandidate &c,
                            const std::array<double, 6> &saved,
                            const std::array<double, 6> &actual, double scale) {
    c.bounds_similarity =
        box_similarity(saved, actual, scale, &c.max_error_meters);
  }

  using Location = std::pair<Id, Id>;
  using Mapping = std::vector<std::vector<Location>>;
  uint64_t recovery_work = 0;
  void recovery_budget(size_t n) {
    require(n <= options.reader.max_objects - recovery_work,
            "NWF appearance recovery traversal limit");
    recovery_work += n;
  }
  // The exported Solid name can survive on LcOaExMaterial even when
  // the object itself inherits the old group's name.
  bool revision_material(const Model &m, const ModelIndex &index, Id path,
                         std::string_view name, Id entity_path, uint64_t entity,
                         NwfAppearanceCandidate &candidate) {
    const auto instances = index.instances(path);
    if (instances.empty() || !index.children(path).empty() || name.empty())
      return false;
    Reference mat, id;
    const auto &attrs = path_object(m, path).attributes;
    recovery_budget(attrs.size());
    for (auto ref : attrs) {
      if (ref.object == none)
        continue;
      const auto &a = resolve_object(m, ref);
      if (a.type != 31)
        continue;
      const auto &g = m.graphs.at(ref.graph);
      if (mat.object != none || a.name >= g.strings.size() ||
          resolve_string(g, a.name) != name || a.numbers.size() != 14)
        return false;
      mat = ref;
    }
    const auto &ids = path_object(m, entity_path).attributes;
    recovery_budget(ids.size());
    for (auto ref : ids) {
      if (ref.object == none)
        continue;
      const auto &a = resolve_object(m, ref);
      if (a.type != 66 && a.type != 64 && a.type != 67)
        continue;
      if (id.object != none || a.type != 66 || a.wide.empty() ||
          a.wide.front() != entity)
        return false;
      id = ref;
    }
    if (mat.object == none || id.object == none)
      return false;
    const auto &values = resolve_object(m, mat).numbers;
    std::array<float, 14> expected;
    for (size_t j = 0; j < values.size(); ++j) {
      const double x = values[j];
      if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
        return false;
      expected[j] = static_cast<float>(x);
    }
    recovery_budget(instances.size());
    for (Id i : instances) {
      const auto appearance = m.instances.at(i).appearance;
      if (appearance >= m.appearances.size())
        return false;
      const auto material = m.appearances[appearance].material;
      if (material >= m.materials.size() || m.materials[material].values != expected)
        return false;
    }
    candidate.material_attribute = mat;
    candidate.entity_attribute = id;
    return true;
  }

  std::optional<Matrix> path_placement(const Model &m, Id node, Id owner) {
    if (!(m.meters_per_unit > 0) || !std::isfinite(m.meters_per_unit))
      return {};
    Matrix placement = identity();
    placement[0] = placement[5] = placement[10] = m.meters_per_unit;
    // Stop at the owning NWF. Enclosing documents and transform overlays
    // that consume this same map are outside its saved coordinate frame.
    for (Id id = node; id != owner; id = out.nodes[id].parent) {
      const auto &part = out.nodes.at(id);
      require(part.parent < id, "invalid NWF placement ancestry");
      if (!part.placement_supported)
        return {};
      placement = multiply(part.to_parent, placement);
    }
    return placement;
  }

  // A wrapper may lose its stable ID but must not introduce a different one.
  bool consistent_entity(const Model &m, Id path, uint64_t entity) {
    const auto &attrs = path_object(m, path).attributes;
    recovery_budget(attrs.size());
    for (auto ref : attrs) {
      if (ref.object == none)
        continue;
      const auto &a = resolve_object(m, ref);
      if ((a.type == 64 || a.type == 66 || a.type == 67) &&
          ((a.flags >> 24) & 1) &&
          (a.wide.empty() || a.wide.front() != entity))
        return false;
    }
    return true;
  }

  // A new exporter can regroup fragments. Use the logical box in the
  // saved PathMap frame, while retaining the original runtime discrepancy.
  void check_logical_shape(const NwfData &data, const Model &m,
                           const ModelIndex &index, PathFrames &frames,
                           double scale, NwfAppearanceCandidate &c) {
    const auto &p = data.paths[c.link];
    const auto &parent = data.paths[p.parent];
    const auto &anchor = data.paths[c.anchor_link];
    const auto path = c.path;
    const auto group = m.paths[path].parent;
    constexpr unsigned fields = 1 | 2 | 4 | 8;
    if (out.sources[out.nodes[c.owner].source].version < 69 ||
        !p.terminal || p.class_name != "Solid" || !(p.flags & 4) ||
        p.name.empty() || group == none || parent.parent != c.anchor_link ||
        (parent.flags & fields) != fields || (parent.flags & (128 | 256 | 512)) ||
        parent.type != 53 || !parent.entity || parent.terminal ||
        (anchor.flags & fields) != fields || !anchor.entity ||
        anchor.type != 53 || anchor.terminal ||
        index.instances(path).size() < 2 || !index.children(path).empty() ||
        (path_object(m, path).flags & 64))
      return;
    const Id outer = m.paths[group].parent;
    if (outer == none || m.paths[outer].parent != c.anchor_path ||
        index.children(c.anchor_path).size() != 1 ||
        index.children(outer).size() != 1 || !index.instances(outer).empty() ||
        !index.instances(group).empty() ||
        !consistent_entity(m, outer, parent.entity) ||
        !match_path_fields(parent, m, outer, index, false, 8) ||
        !match_path_fields(parent, m, group, index, false, 8))
      return;
    const auto placement = path_placement(m, c.node, c.owner);
    if (!placement)
      return;
    recovery_budget(index.instances(path).size());
    LogicalBox box;
    try {
      const auto frame = cached_path_frame(m, c.node, path, frames,
                                           options.reader.max_objects);
      box = transform_box(geometry_box(m, index, path, frame),
                          multiply(*placement, frame));
    } catch (const Error &) {
      return;
    }
    if (box.status == BoxStatus::available &&
        box_similarity(*p.bounds_bit16, box.bounds, scale, &c.logical_error_meters) &&
        within_bounds(p, box.bounds, scale, false) &&
        revision_material(m, index, path, p.name, group, parent.entity, c))
      c.revision = NwfRevisionEvidence::logical_shape;
  }

  // Require a complete partition under one GUID. In particular a failed
  // sibling must never make its unclaimed geometry look like a split part.
  void check_revision(const NwfData &data, const Model &m, const ModelIndex &index,
                      const std::vector<Id> &child_count,
                      const std::vector<Id> &requests, Id id,
                      const std::vector<PathBoundsCacheEntry> &boxes,
                      double scale) {
    using E = NwfAppearanceEvidence;
    using R = NwfRevisionEvidence;
    auto &c = out.appearance_candidates[id];
    const auto &p = data.paths[c.link];
    const auto &parent = data.paths[p.parent];
    const auto &anchor = data.paths[c.anchor_link];
    const Id root = c.anchor_path;
    const Id first = c.related_paths.front();
    const Id group = m.paths[first].parent;
    constexpr unsigned identity = 1 | 2 | 8;
    if ((anchor.flags & identity) != identity || !anchor.entity ||
        anchor.terminal || anchor.type != 53 || !p.terminal ||
        child_count[c.link] || parent.terminal || !parent.entity ||
        (parent.flags & identity) != identity || parent.type != 53)
      return;
    if (c.evidence == E::collapsed_group) {
      if (p.parent != c.anchor_link || child_count[c.anchor_link] != 1 ||
          first != root || requests.size() != 1)
        return;
    } else {
      const bool split = c.evidence == E::split_shape;
      if (group == none || !index.instances(root).empty() ||
          !index.instances(group).empty() || (parent.flags & (128 | 256 | 512)))
        return;
      Id saved_group, current_group;
      if (split) {
        // One saved wrapper becomes two identically named groups. The old
        // entity is no longer stable. Do not discard a conflicting stable ID.
        const auto outer = m.paths[group].parent;
        if (c.related_paths.size() != 2 || requests.size() < 3 ||
            parent.parent != c.anchor_link || child_count[c.anchor_link] != 1 ||
            outer == none || m.paths[outer].parent != root ||
            index.children(root).size() != 1 || index.children(outer).size() != 1 ||
            !index.instances(outer).empty() || !(parent.flags & 4) ||
            parent.name.empty())
          return;
        for (Id path : {outer, group}) {
          if (!match_path_fields(parent, m, path, index, false, 8))
            return;
          const auto &attrs = path_object(m, path).attributes;
          recovery_budget(attrs.size());
          for (auto ref : attrs) {
            if (ref.object == none)
              continue;
            const auto &a = resolve_object(m, ref);
            if ((a.type == 64 || a.type == 66 || a.type == 67) &&
                ((a.flags >> 24) & 1))
              return;
          }
        }
        NwfPath solid;
        solid.flags = 1 | 2;
        solid.type = 22;
        solid.class_name = "Solid";
        for (Id path : c.related_paths) {
          if (!match_path_fields(solid, m, path, index, false) ||
              !index.children(path).empty() || index.instances(path).size() != 1 ||
              within_bounds(p, boxes.at(path).bounds, scale, false))
            return;
        }
        saved_group = p.parent;
        current_group = group;
      } else {
        // Two saved groups carrying the same entity became a group and
        // a shape. The latter also carries the saved Solid material.
        const auto &outer = data.paths[parent.parent];
        if (outer.parent != c.anchor_link || outer.terminal ||
            (outer.flags & identity) != identity || outer.type != 53 ||
            (outer.flags & (128 | 256 | 512)) || outer.entity != parent.entity ||
            outer.class_name != parent.class_name || outer.name != parent.name ||
            child_count[parent.parent] != 1 || child_count[p.parent] != 1 ||
            m.paths[group].parent != root || index.children(group).size() != 1 ||
            !consistent_entity(m, group, outer.entity) ||
            !match_path_fields(outer, m, group, index, false, 8) ||
            !match_path_fields(parent, m, first, index, false, 1 | 8))
          return;
        saved_group = c.anchor_link;
        current_group = root;
      }
      if (child_count[saved_group] != requests.size() ||
          index.children(current_group).size() != requests.size() + size_t(split))
        return;
      recovery_budget(requests.size());
      for (Id sibling : requests) {
        if (sibling == id)
          continue;
        const auto &other = out.appearance_candidates[sibling];
        const auto &key = data.paths[other.link];
        if (other.anchor_link != c.anchor_link || other.evidence != E::eligible ||
            key.parent != saved_group || !key.terminal || child_count[other.link] ||
            key.class_name != "Solid" || !(key.flags & 4) || key.name.empty() ||
            m.paths[other.path].parent != current_group ||
            !index.children(other.path).empty() ||
            index.instances(other.path).size() != key.fragment_checksums.size())
          return;
      }
      if (split) {
        c.revision = R::composite_partition;
        return;
      }
    }
    if ((p.flags & 4) && p.class_name == "Solid" &&
        index.instances(first).size() == 1 &&
        revision_material(m, index, first, p.name, first, parent.entity, c))
      c.revision = R::material_and_entity;
  }

  // Review only failed material selectors. Keep this table separate from
  // mapping: the same link may drive a transform or a saved selection.
  std::map<Id, Id> recover_appearances(
      Id owner, const NwfData &data, const Mapping &mapping, double scale,
      const std::map<Id, const ModelIndex *> &indices,
      std::map<Id, std::vector<PathBoundsCacheEntry>> &boxes) {
    using Evidence = NwfAppearanceEvidence;
    std::map<Id, Id> result;
    if (options.appearance_recovery == NwfAppearanceRecovery::disabled ||
        mapping.empty() || data.path_map_kind != 2 || !(scale > 0) ||
        !(data.path_map_flags & 16) || (data.path_map_flags & 32))
      return result;

    // Scope GUID lookup to one model occurrence, including repeated files.
    // Build a reverse index only for requested GUIDs.
    struct Anchor {
      Id path = none;
      bool duplicate = false;
      std::vector<Id> requests;
    };
    std::map<Id, std::map<Guid, Anchor>> anchors;
    std::map<Location, Id> claimed;
    for (const auto &selection : data.appearance_overrides) {
      if (selection.implicit_set)
        continue;
      for (Id link : selection.paths) {
        if (!link || link >= mapping.size() || result.contains(link))
          continue;
        if (mapping[link].size() == 1) {
          claimed.try_emplace(mapping[link].front(), none);
          continue;
        }
        const auto &p = data.paths[link];
        constexpr unsigned shape_fields = 1 | 2 | 256;
        if (p.type != 22 || (p.flags & shape_fields) != shape_fields ||
            p.class_name.empty() || !p.bounds_bit16 || p.bounds_bit32 ||
            p.fragment_checksums.empty())
          continue;
        Id anchor = none, root = p.parent;
        while (root && data.paths[root].parent) {
          recovery_budget(1);
          const auto &a = data.paths[root];
          if (anchor == none && (a.flags & 512) && a.guid != Guid{})
            anchor = root;
          root = a.parent;
        }
        if (!root || data.paths[root].type != 32 ||
            mapping[root].size() != 1)
          continue;
        auto [node, path] = mapping[root].front();
        const auto &source = out.sources[out.nodes[node].source];
        if (path || source.studio || !source.scene)
          continue;
        require(out.appearance_candidates.size() <
                    std::min<uint64_t>(none, options.reader.max_objects),
                "NWF appearance candidate limit");
        Id id = static_cast<Id>(out.appearance_candidates.size());
        result.emplace(link, id);
        auto &c = out.appearance_candidates.emplace_back();
        c.owner = owner;
        c.link = link;
        c.node = node;
        c.anchor_link = anchor;
        if (anchor != none)
          anchors[node][data.paths[anchor].guid].requests.push_back(id);
      }
    }
    if (anchors.empty())
      return result;
    recovery_budget(data.paths.size());
    std::vector<Id> child_count(data.paths.size());
    for (size_t i = 1; i < data.paths.size(); ++i)
      ++child_count.at(data.paths[i].parent);
    for (auto &[node, by_guid] : anchors) {
      const auto &m = model(node);
      // Missing attributes could conceal a conflicting entity or material.
      if (m.missing_partition() ||
          (m.paged_metadata && !m.paged_metadata->properties_complete()))
        continue;
      const auto &index = *indices.at(node);
      PathFrames frames;
      recovery_budget(m.paths.size());
      for (Id k = 1; k < m.paths.size(); ++k) {
        const auto *guid = path_guid(node, k);
        if (!guid)
          continue;
        auto it = by_guid.find(*guid);
        if (it == by_guid.end())
          continue;
        auto &entry = it->second;
        entry.duplicate = entry.path != none;
        entry.path = k;
      }
      for (const auto &pair : by_guid) {
        const auto &entry = pair.second;
        if (entry.path == none)
          continue;
        std::vector<Id> shapes;
        if (!entry.duplicate) {
          std::vector<Id> pending{entry.path};
          while (!pending.empty()) {
            const Id path = pending.back();
            pending.pop_back();
            if (path != entry.path) {
              const auto *nested = path_guid(node, path);
              if (nested && *nested != Guid{})
                continue;
              if (path_object(m, path).type == 22)
                shapes.push_back(path);
            }
            const auto children = index.children(path);
            recovery_budget(children.size());
            pending.insert(pending.end(), children.begin(), children.end());
          }
        }
        for (Id id : entry.requests) {
          auto &c = out.appearance_candidates[id];
          if (entry.duplicate) {
            c.evidence = Evidence::ambiguous_anchor;
            continue;
          }
          const auto &a = data.paths[c.anchor_link];
          const bool collapsed =
              a.type == 53 && path_object(m, entry.path).type == 22;
          if (!match_path_fields(a, m, entry.path, index, false,
                                 collapsed ? 1u : 0u))
            continue;
          c.anchor_path = entry.path;
          const auto &p = data.paths[c.link];
          recovery_budget(shapes.size());
          for (Id path : shapes)
            if (match_path_fields(p, m, path, index, false, 256) &&
                matches_node_guid(p, node, path)) {
              ++c.target_count;
              c.path = path;
            }
          if (c.target_count != 1) {
            c.path = none;
            c.evidence = c.target_count ? Evidence::ambiguous_target
                                        : Evidence::missing_target;
            continue;
          }
          recovery_budget(index.instances(c.path).size());
          c.checksum_match = match_path_fields(p, m, c.path, index, false);
          const bool close = matches_path_bounds(p, node, c.path, index, scale,
                                                 false, false, boxes);
          c.evidence = Evidence::unavailable_bounds;
          const auto &box = boxes.at(node).at(c.path);
          if (!box.valid)
            continue;
          compare_boxes(c, *p.bounds_bit16, box.bounds, scale);
          if (!c.bounds_similarity)
            continue;
          c.evidence = close ? Evidence::eligible : Evidence::changed_bounds;
          auto [it, fresh] = claimed.emplace(Location{node, c.path}, id);
          if (!fresh) {
            c.evidence = Evidence::conflicting_target;
            if (it->second != none)
              out.appearance_candidates[it->second].evidence = c.evidence;
          }
        }
        if (entry.duplicate)
          continue;
        // A revised exporter can collapse a one-shape group, change
        // its class, or split a composite across several sibling shapes.
        // Bounds alone supply only a review hint. Check identity separately.
        for (Id id : entry.requests) {
          auto &c = out.appearance_candidates[id];
          if (c.evidence == Evidence::changed_bounds)
            check_logical_shape(data, m, index, frames, scale, c);
          if (c.evidence != Evidence::missing_target || c.anchor_path == none)
            continue;
          const auto &p = data.paths[c.link];
          if (p.flags & (8 | 128 | 512))
            continue;
          std::vector<Id> remaining;
          const bool collapsed = path_object(m, entry.path).type == 22;
          if (collapsed && claimed.contains({node, entry.path}))
            continue;
          if (collapsed)
            remaining.push_back(entry.path);
          else {
            recovery_budget(shapes.size());
            for (Id k : shapes)
              if (!claimed.contains({node, k}))
                remaining.push_back(k);
          }
          if (remaining.empty())
            continue;
          const bool split = remaining.size() > 1;
          if (split && (p.class_name != "Composite Part" || !p.name.empty()))
            continue;
          const auto parent = m.paths[remaining.front()].parent;
          size_t count = 0;
          std::array<double, 6> aggregate{};
          bool valid = true;
          for (Id k : remaining) {
            const auto n = index.instances(k).size();
            recovery_budget(n);
            if (!n || m.paths[k].parent != parent ||
                n > p.fragment_checksums.size() - count) {
              valid = false;
              break;
            }
            // Populate or reuse the occurrence-local box. Each part can
            // differ from the saved total, so compare only the union.
            matches_path_bounds(p, node, k, index, scale, false, false, boxes);
            const auto &box = boxes.at(node).at(k);
            if (!box.valid) {
              valid = false;
              break;
            }
            if (!count)
              aggregate = box.bounds;
            else
              for (unsigned i = 0; i < 3; ++i) {
                aggregate[i] = std::min(aggregate[i], box.bounds[i]);
                aggregate[i + 3] =
                    std::max(aggregate[i + 3], box.bounds[i + 3]);
              }
            count += n;
          }
          if (!valid || count != p.fragment_checksums.size() ||
              !within_bounds(p, aggregate, scale, false))
            continue;
          compare_boxes(c, *p.bounds_bit16, aggregate, scale);
          if (!c.bounds_similarity)
            continue;
          c.related_paths = std::move(remaining);
          c.evidence = collapsed ? Evidence::collapsed_group
                       : split   ? Evidence::split_shape
                                 : Evidence::reclassified_shape;
          check_revision(data, m, index, child_count, entry.requests, id,
                         boxes.at(node), scale);
        }
      }
    }
    return result;
  }
  template <class Resolve>
  void bind_saved_paths(Id owner, Resolve resolve,
                        std::span<const NativeCloudTarget> clouds = {},
                        std::span<const Id> families = {}) {
    const auto &source = out.sources[out.nodes[owner].source];
    if (!source.products)
      return;
    for (Id block = 0; block < source.products->blocks.size(); ++block) {
      const auto &inactive = inactive_products[out.nodes[owner].source];
      if (!inactive.empty() && inactive[block])
        continue;
      const auto &b = source.products->blocks[block];
      const auto *saved = std::get_if<SavedItems>(&b.value);
      if (b.status != ProductStatus::decoded || !saved)
        continue;
      std::unordered_set<Id> unique;
      require(saved_path_links(*saved,
                               [&](Id id) {
                                 if (!unique.contains(id)) {
                                   require(out.saved_path_bindings.size() +
                                                   unique.size() <
                                               options.reader.max_objects,
                                           "saved path binding resource limit");
                                   unique.insert(id);
                                 }
                                 return true;
                               }),
              "malformed saved path fields");
      std::vector<Id> ids(unique.begin(), unique.end());
      std::sort(ids.begin(), ids.end());
      const auto &name = source.products->chunks[block].name;
      auto prefix = product_namespace(name);
      bool context = source.nwf && saved->implicit_node_map &&
                     prefix == source.nwf->path_map_namespace;
      const auto *local = saved->embedded_path_map();
      const auto kind = local ? local->kind : source.nwf->path_map_kind;
      for (Id id : ids) {
        require(out.saved_path_bindings.size() < options.reader.max_objects,
                "saved path binding resource limit");
        auto &binding = out.saved_path_bindings.emplace_back();
        binding.owner = owner;
        binding.block = block;
        binding.path_link = id;
        if (id == none || (local && id > uint32_t(INT32_MAX)) ||
            (context && id == 0 && kind == 0 &&
             (local || source.nwf->path_map_chunk != none))) {
          binding.status = ProductBindingStatus::empty;
          continue;
        }
        if (context && id == 0 && kind != 0) {
          binding.status = ProductBindingStatus::resolved;
          binding.node = owner;
          binding.project_root = true;
          continue;
        }
        if (context && !local && id < families.size() && families[id] != none) {
          binding.status = ProductBindingStatus::native_rfa;
          binding.rfa_target = families[id];
          binding.node = out.rfa_targets.at(binding.rfa_target).node;
          continue;
        }
        if (context && !local && id < clouds.size() && clouds[id].node != none) {
          binding.status = ProductBindingStatus::native_cloud;
          binding.cloud = clouds[id];
          binding.node = binding.cloud.node;
          continue;
        }
        if (context)
          if (auto target = resolve(block, local, id)) {
            binding.status = ProductBindingStatus::resolved;
            binding.node = target->first;
            binding.path = target->second;
            continue;
          }
        missing("unresolved NWF saved path " + name + " ID " +
                std::to_string(id));
      }
    }
  }
  uint64_t path_match_work = 0;
  void path_budget(size_t count) {
    require(count <= options.reader.max_objects - path_match_work,
            "NWF path matching traversal limit");
    path_match_work += count;
  }
  struct PathLookup {
    using Key = std::pair<size_t, uint32_t>;
    std::map<Guid, std::vector<Id>> guids;
    std::map<Key, std::vector<Id>> buckets;
    std::vector<LogicalPathBounds> logical;
    size_t tables = 0, last_request = 0;
    bool indexed = false;
  };
  // Work in one project occurrence at a time. Only the requested GUIDs and
  // checksum buckets need reverse lookups. Structural candidates stay local
  // to their saved parent, even if two references share a scene.
  void project_paths(
      NwfPathTable &table, const std::vector<NwfPath> &saved,
      uint32_t kind, uint32_t flags, const std::vector<Id> &scope, double scale,
      std::map<Id, PathLookup> &lookups, bool suppress_competing,
      const std::map<Id, const ModelIndex *> &indices,
      std::map<Id, std::vector<PathBoundsCacheEntry>> &boxes,
      std::map<const Model *, std::vector<Id>> &first_paths) {
    using E = NwfPathEvidence;
    const auto owner = table.owner;
    const bool global = table.domain == NwfPathDomain::global;
    const bool set = table.domain == NwfPathDomain::appearance;
    const LegacyClashMap *chains = nullptr;
    if (table.domain == NwfPathDomain::product) {
      const auto &source = out.sources[out.nodes[owner].source];
      if (source.products && table.record < source.products->blocks.size())
        if (auto *items = std::get_if<SavedItems>(
                &source.products->blocks[table.record].value))
          chains = items->embedded_path_map();
    }
    if (chains && chains->inline_masks.empty())
      chains = nullptr;
    require(!chains || chains->inline_masks.size() == saved.size(),
            "inline path field mask count");
    table.profile = options.nwf_path_profile;
    const bool legacy = table.profile == PathLinkProfile::freedom_2013;
    const uint8_t unavailable = table.missing_state();
    const uint8_t competing = unavailable - 1, candidate_state = unavailable - 2;
    auto &links = table.links;
    NwfPathMatch missing;
    missing.state = unavailable;
    links.resize(saved.size(), missing);
    if (!kind) {
      links[0] = {E::null_root, none, none, 0, 0, 0};
      return;
    }
    links[0] = {E::aggregate, owner, none, 0, 1, 1};
    std::map<Id, std::vector<Id>> partitions;
    for (Id i = 1; i < saved.size(); ++i)
      if (scope[i] != none)
        partitions[scope[i]].push_back(i);

    for (const auto &[node, requests] : partitions) {
      const auto &source = out.sources[out.nodes[node].source];
      if (source.studio || !source.scene)
        continue;
      const auto &m = model(node);
      const auto &index = *indices.at(node);
      if (m.paths.empty())
        continue;
      auto [it, fresh] = first_paths.try_emplace(&m);
      if (fresh) {
        path_budget(m.paths.size());
        it->second = first_source_paths(m);
      }
      const auto &canonical = it->second;
      auto &lookup = lookups.at(node);
      auto &guids = lookup.guids;
      auto &buckets = lookup.buckets;
      // Many small local maps need no reverse lookup at all.
      const size_t scan = lookup.indexed || (guids.empty() && buckets.empty())
                              ? 0 : m.paths.size();
      lookup.indexed = true;
      if (!fresh)
        path_budget(scan);
      for (Id k = 1; k < scan; ++k) {
        if (canonical[k] != k)
          continue;
        if (!guids.empty())
          if (auto g = path_guid(node, k))
            if (auto pos = guids.find(*g); pos != guids.end())
              pos->second.push_back(k);
        if (buckets.empty())
          continue;
        const auto instances = index.instances(k);
        if (instances.empty())
          continue;
        each_first_key(m, instances, [&](uint32_t word) {
          if (auto pos = buckets.find({instances.size(), word});
              pos != buckets.end())
            pos->second.push_back(k);
        });
      }

      // A source path can have only one saved owner. Equal scores keep the
      // first claimant. A shortcut supplies just the requested link.
      std::map<Id, Id> claimed;
      auto assign = [&](Id link, Id path, Id via, E evidence, uint8_t state,
                        double score) {
        auto &target = links[link];
        // A PathSet can contain several terminals for the same object.
        // Keep their wire slots independent, even though FindLink folds them.
        if (set || chains) {
          target = {evidence, node, path, via, state, score};
          return;
        }
        if (target.path != none && state != candidate_state)
          return;
        auto [pos, inserted] = claimed.try_emplace(path, link);
        if (!inserted) {
          if (pos->second == link)
            return;
          auto &other = links[pos->second];
          if (score <= other.score) {
            if (target.path == none)
              target.evidence = E::displaced;
            return;
          }
          other = {E::displaced, none, none, other.via, unavailable, 0};
          pos->second = link;
        }
        if (target.path != none)
          claimed.erase(target.path);
        target = {evidence, node, path, via, state, score};
      };
      auto by_guid = [&](Id link) {
        auto pos = guids.find(saved[link].guid);
        if (pos == guids.end() || pos->second.empty())
          return false;
        const auto &hits = pos->second;
        Id path = hits.front();
        if (hits.size() > 1) {
          // Match ancestor GUIDs in order, allowing intervening groups.
          // Keep a separate upward cursor for each occurrence.
          path_budget(hits.size());
          std::vector<Location> remaining;
          for (Id hit : hits)
            remaining.emplace_back(hit, hit);
          for (Id i = saved[link].parent; i && remaining.size() > 1;
               i = saved[i].parent) {
            path_budget(1);
            if (!(saved[i].flags & 512) || saved[i].guid == Guid{} ||
                (!saved[i].parent && saved[i].type == 32))
              continue;
            for (auto &[hit, cursor] : remaining) {
              while (cursor != none) {
                path_budget(1);
                const auto *g = path_guid(node, cursor);
                if (g && *g == saved[i].guid)
                  break;
                cursor = m.paths[cursor].parent;
              }
            }
            std::erase_if(remaining, [](const auto &item) {
              return item.second == none;
            });
          }
          if (remaining.size() != 1) {
            links[link].evidence = E::ambiguous;
            return false;
          }
          path = remaining.front().first;
        }
        assign(link, path, link, E::guid, 3, 0);
        return true;
      };
      auto &logical = lookup.logical;
      --lookup.tables;
      const bool use_path_box = out.sources[out.nodes[owner].source].version >= 69;
      const auto placement = path_placement(m, node, owner);
      const bool placed = placement.has_value();
      // The spatial walk visits runtime fragments. Intersect their placed
      // boxes before scoring a logical path box. Thin or rotated fragments
      // can give different answers for the two tests.
      auto intersects = [&](const NwfPath &p, Id path) {
        const auto &saved_box = *p.bounds_bit16;
        for (auto id : index.instances(path)) {
          path_budget(1);
          auto ref = m.instances.at(id).geometry_reference;
          if (ref >= m.geometry_references.size())
            continue;
          const auto &raw = m.geometry_references[ref].bounds;
          LogicalBox part{BoxStatus::available};
          for (unsigned a = 0; a < 6; ++a)
            part.bounds[a] = raw[a];
          bool valid = true;
          for (unsigned a = 0; a < 3; ++a)
            valid &= raw[a] <= raw[a + 3];
          if (!valid)
            continue;
          try {
            part = transform_box(part, project_world_matrix(out, node, id));
          } catch (const Error &) {
            continue;
          }
          if (part.status != BoxStatus::available)
            continue;
          for (unsigned a = 0; a < 3; ++a)
            valid &= saved_box[a] * scale <= part.bounds[a + 3] &&
                     saved_box[a + 3] * scale >= part.bounds[a];
          if (valid)
            return true;
        }
        return false;
      };
      auto similarity = [&](const NwfPath &p, Id path,
                            bool intersect = false,
                            bool prefix = false) -> std::optional<double> {
        if (!p.bounds_bit16 && !p.bounds_bit32)
          return 1.;
        const bool full = p.bounds_bit16.has_value();
        if (full && (!placed || !(scale > 0) || !std::isfinite(scale)))
          return {};
        if (intersect && !intersects(p, path))
          return {};
        const auto &saved_box = full ? *p.bounds_bit16 : *p.bounds_bit32;
        double factor = full ? scale : 1.;
        std::array<double, 6> actual;
        if (!full || use_path_box) {
          if (logical.empty()) {
            path_budget(m.instances.size());
            logical = build_logical_bounds(
                m, index, placement.value_or(identity()));
          }
          const auto &pair = logical.at(path);
          const auto &box = full ? pair.path : pair.node;
          if (box.status == BoxStatus::unavailable)
            return {};
          if (box.status == BoxStatus::empty) {
            if (!intersect && saved_box == std::array<double, 6>{1, 1, 1, 0, 0, 0})
              return 1.;
            return {};
          }
          actual = box.bounds;
          // A partition's own transform includes the outer reference.
          if (!full && path == 0) {
            if (!placed || !(scale > 0) || !std::isfinite(scale) ||
                pair.path.status != BoxStatus::available)
              return {};
            actual = pair.path.bounds;
            factor = scale;
          }
        } else {
          // Older path boxes can be accumulated in runtime space.
          matches_path_bounds(p, node, path, index, scale,
                              prefix || !(p.flags & 256), false, boxes, true);
          const auto &box = boxes.at(node).at(path);
          if (!box.valid)
            return {};
          actual = box.bounds;
        }
        return box_similarity(saved_box, actual, factor, nullptr);
      };
      using Order = NwfSiblingOrder;
      struct Candidate {
        Id path, parent = none, slot = none; // parent indexes the previous level
        Order order = Order::unavailable;
        bool different = false;
        NwfPartitionName name = NwfPartitionName::untested;
      };
      struct Level {
        Id link;
        SiblingHistory history;
        std::vector<Candidate> paths;
      };
      // The wire tree is depth first. Discard closed subtrees immediately.
      // A parent can stay open for several terminal requests. Its history
      // may change even if its own source path was already assigned.
      std::vector<Level> stack;
      std::vector<Order> marks;
      std::vector<Id> deferred;
      auto extend = [&](size_t depth) {
        auto &level = stack[depth];
        const auto &p = saved[level.link];
        auto &paths = level.paths;
        paths.clear();
        if (!p.parent && p.type == 32) {
          paths.push_back({0});
          return;
        }
        const auto &parent = stack[depth - 1];
        for (Id j = 0; j < parent.paths.size(); ++j) {
          const auto &base = parent.paths[j];
          const auto children = index.children(base.path);
          path_budget(1 + children.size());
          if (p.sibling >= 0)
            path_budget(parent.history.pairs.size());
          auto visit = [&](Id slot, Order order) {
            const auto k = children[m.fragment_version < 37
                                        ? children.size() - 1 - slot : slot];
            if (canonical[k] != k)
              return;
            bool different = base.different;
            auto name = NwfPartitionName::untested;
            if (legacy) {
              // The old reader compares the complete available key. A
              // resolvable GUID supersedes every other descriptor field.
              auto mask = chains ? chains->inline_masks[level.link] : flags;
              if (auto g = (mask & 512) ? path_guid(node, k) : nullptr) {
                if (p.flags != 512 || *g != p.guid)
                  return;
              } else {
                mask &= ~512u;
                const auto &obj = path_object(m, k);
                if (!geometry_node_type(obj.type))
                  mask &= ~256u;
                if (obj.name == none)
                  mask &= ~4u;
                if (obj.class_name == none)
                  mask &= ~2u;
                const bool partition = obj.type == 32 && (p.flags & 1);
                const uint32_t ignore = partition ? 2u : 0u;
                if (((mask ^ p.flags) & ~(8u | 128u | ignore)) ||
                    !match_path_fields(p, m, k, index, false, 256 | ignore,
                                       mask & (8u | 128u)))
                  return;
              }
            } else {
              const auto &obj = path_object(m, k);
              const bool partition = obj.type == 32;
              const bool compare_name = partition && (p.flags & 4) &&
                  table.profile == PathLinkProfile::manage_2026;
              const uint32_t ignore = 256u | (partition && (p.flags & 1) ? 2u : 0u) |
                                      (compare_name ? 4u : 0u);
              if (((p.flags & 256) && !geometry_node_type(obj.type)) ||
                  !match_path_fields(p, m, k, index, false, ignore))
                return;
              if (compare_name) {
                if (obj.name == none)
                  return;
                const auto ref = path_reference(m, k);
                name = compare_nwf_partition_names(p.name,
                    resolve_string(m.graphs.at(ref.graph), obj.name), table.profile);
                if (name != NwfPartitionName::exact && name != NwfPartitionName::suffix)
                  return;
              }
            }
            if (!legacy && (p.flags & 512)) {
              // Mixed-field structural passes require GUID availability.
              // Pure GUID keys and partitions always require equality.
              const auto *g = path_guid(node, k);
              if (!g)
                return;
              if (*g != p.guid) {
                if (p.flags == 512 || path_object(m, k).type == 32)
                  return;
                different = true;
              }
            }
            paths.push_back({k, j, slot, order, different, name});
          };
          parent.history.visit(p.sibling, children.size(), marks, deferred, visit);
        }
      };
      stack.push_back({0, {}, {{0}}});
      constexpr double tolerance = 1e-10;
      size_t refresh = 0;
      for (Id link : requests) {
        const auto &p = saved[link];
        while (stack.size() > 1 && stack.back().link != p.parent)
          stack.pop_back();
        require(stack.back().link == p.parent, "NWF path partition ancestry");
        // Each TempPath starts with a fresh implicit matcher.
        if (chains && !p.parent)
          stack.front().history = {};
        if (refresh && refresh < stack.size()) {
          // Revisit alternatives in their new order, including the levels
          // whose parent indices point into a reordered candidate list.
          for (size_t depth = refresh; depth < stack.size(); ++depth)
            extend(depth);
        }
        refresh = 0;
        stack.push_back({link, {}, {}});
        extend(stack.size() - 1);
        if (!p.terminal)
          continue;
        auto &paths = stack.back().paths;
        auto &entry = links[link];
        entry.evidence = E::unmatched;
        std::vector<Id> hits;
        if (p.bounds_bit16 && !p.fragment_checksums.empty()) {
          const auto &bucket = buckets.at({p.fragment_checksums.size(),
                                           p.fragment_checksums.front()});
          path_budget(bucket.size());
          for (Id k : bucket) {
            path_budget(p.fragment_checksums.size());
            if (!match_path_fields(p, m, k, index, false, ~256u))
              continue;
            auto ratio = similarity(p, k, true);
            if (ratio && *ratio > 1. - tolerance)
              hits.push_back(k);
          }
        }
        // Spatial candidates require a complete structural chain. Prefer
        // equal GUIDs, then retry with the mixed-field presence rule.
        // Tied spatial shortcuts without a usable chain stay ambiguous.
        Id spatial = none;
        if (!hits.empty()) {
          for (Id i = 0; i < paths.size(); ++i) {
            const auto &candidate = paths[i];
            if (!std::binary_search(hits.begin(), hits.end(), candidate.path))
              continue;
            if (spatial == none || !candidate.different)
              spatial = i;
            if (!candidate.different)
              break;
          }
          if (spatial == none) {
            if (hits.size() == 1)
              assign(link, hits.front(), link, E::fragments_and_bounds, 2, .001);
            else
              entry.evidence = E::ambiguous;
          }
        } else if (!legacy) {
          by_guid(link);
        }

        const bool shortcut = entry.state == 2 || (!legacy && entry.state == 3);
        const bool retry = global && shortcut && p.parent &&
                           links[p.parent].path == none;
        if ((!shortcut || retry) && entry.evidence != E::displaced &&
            (hits.empty() || entry.evidence != E::ambiguous)) {
          Id best = none;
          double score = 0;
          uint8_t state = unavailable;
          bool first_near = false;
          const bool restricted = spatial != none;
          size_t depth = stack.size() - 1;
          while (!set && depth && stack[depth].paths.empty()) {
            path_budget(1);
            --depth;
          }
          if (depth) {
            const auto &level = stack[depth];
            const bool prefix = level.link != link;
            for (Id i = 0; i < level.paths.size(); ++i) {
              path_budget(1);
              if (restricted && i != spatial)
                continue;
              auto ratio = similarity(p, level.paths[i].path, false, prefix);
              if (!ratio) {
                if (!shortcut && !prefix)
                  entry.evidence = E::unavailable;
                continue;
              }
              double value = *ratio;
              if (restricted || !(saved[level.link].flags & 256))
                value += .001;
              const bool close = !restricted && value > 1. - tolerance;
              if (best == none) {
                first_near = close;
                state = candidate_state;
              } else {
                if (state == candidate_state && (!first_near || value > score || close))
                  state = competing;
                if (value <= score)
                  continue;
                if (!first_near && close)
                  state = candidate_state;
              }
              best = i;
              score = value;
              if (value > 1.001 - tolerance) {
                state = 1;
                break;
              }
            }
          }
          if (suppress_competing && state == competing) {
            entry.evidence = E::ambiguous;
            continue;
          }
          if (best != none) {
            // Learn the winning chain before reverse-claim arbitration.
            // GUID and fragment-only shortcuts do not train the history.
            for (size_t j = depth; j; --j) {
              path_budget(1);
              const auto &level = stack[j];
              const auto &winner = level.paths[best];
              const auto i = level.link;
              if (winner.slot != none && saved[i].sibling >= 0) {
                auto &history = stack[j - 1].history;
                path_budget(1 + history.pairs.size());
                history.record(Id(saved[i].sibling), winner.slot, state != competing);
                if (level.paths.size() > 1 && j + 1 < stack.size())
                  refresh = j;
              }
              if (!set || i == link)
                assign(i, winner.path, link, E::structure, state, score);
              auto &target = links[i];
              if (target.via == link && target.evidence == E::structure) {
                target.source_sibling = winner.slot;
                target.sibling_order = winner.order;
                target.guid_difference = winner.different;
                target.partition_name = winner.name;
              }
              best = winner.parent;
            }
          }
        }
        if (global && !legacy && entry.state != 1) {
          for (Id i = p.parent; i; i = saved[i].parent) {
            path_budget(1);
            if (links[i].path == none && (saved[i].parent || saved[i].type != 32))
              by_guid(i);
          }
        }
      }
      if (!lookup.tables)
        lookups.erase(node);
    }
  }
  void bind(Id owner, size_t end, bool ancestor_snapshot) {
    const auto source_id = out.nodes[owner].source;
    auto data = out.sources[source_id].nwf;
    const auto products = out.sources[source_id].products;
    const auto &inactive = inactive_products[source_id];
    // A missing map cannot classify link zero. A present kind-zero map
    // explicitly maps it to null. Other maps put the owning root there.
    const bool null_root = data->path_map_kind == 0 && data->path_map_chunk != none;
    auto empty_link = [null_root](Id id) {
      return id == none || (id == 0 && null_root);
    };
    auto empty_selector = [&](std::span<const Id> paths) {
      return std::all_of(paths.begin(), paths.end(), empty_link);
    };
    auto embedded = [&](Id block) -> const OverridePathMap * {
      const auto &value = products->blocks[block].value;
      const auto *v = std::get_if<NodeOverrides>(&value);
      return v ? v->embedded_map.get() : nullptr;
    };
    const auto texture_block = data->texture_space_chunks.empty()
                                   ? none : data->texture_space_chunks.back();
    auto dictionary = [&](Id block, ProductBindingKind kind)
        -> const LegacyPathDictionary * {
      if (block == texture_block && data->texture_space_map)
        return data->texture_space_map.get();
      const auto &value = products->blocks[block].value;
      if (auto *v = std::get_if<PresenterData>(&value))
        return kind == ProductBindingKind::presenter_texture
                   ? v->texture_map.get() : v->material_map.get();
      if (auto *v = std::get_if<PropertyOverrides>(&value))
        return v->embedded_map.get();
      if (auto *v = std::get_if<HyperlinkOverrides>(&value))
        return v->embedded_map.get();
      if (auto *v = std::get_if<TextureSpaceOverrides>(&value))
        return v->embedded_map.get();
      return nullptr;
    };
    auto empty_dict = [](const LegacyPathDictionary &map, std::span<const Id> paths) {
      return std::all_of(paths.begin(), paths.end(), [&](Id id) {
        return id == none || (!id && !map.kind);
      });
    };
    auto signed_material = [&](Id block) {
      const auto *p = std::get_if<PresenterData>(&products->blocks[block].value);
      return p && p->material_version == 1;
    };
    auto empty_product = [&](Id block, ProductBindingKind kind,
                             std::span<const Id> paths) {
      if (const auto *map = dictionary(block, kind)) {
        if (kind == ProductBindingKind::presenter_material &&
            signed_material(block) && paths.size() == 1 &&
            paths.front() > uint32_t(INT32_MAX))
          return true;
        return empty_dict(*map, paths);
      }
      if (auto map = embedded(block))
        return paths.front() == none || (!paths.front() && !map->kind);
      if (null_root && product_namespace(products->chunks[block].name) !=
                           data->path_map_namespace)
        return std::all_of(paths.begin(), paths.end(),
                           [](Id id) { return id == none; });
      return empty_selector(paths);
    };
    bool have_product_selectors = false, have_embedded = false;
    if (products)
      product_selectors(*products, inactive, [&](Id block, Id, auto kind, bool, auto paths) {
        if (embedded(block) || dictionary(block, kind))
          have_embedded |= !empty_product(block, kind, paths);
        else
          have_product_selectors |= !empty_product(block, kind, paths);
      });
    bool have_saved_paths = false;
    if (products)
      for (Id block = 0; block < products->blocks.size(); ++block) {
        if (!inactive.empty() && inactive[block])
          continue;
        const auto &b = products->blocks[block];
        if (b.status == ProductStatus::decoded)
          if (const auto *saved = std::get_if<SavedItems>(&b.value))
            require(saved_path_links(*saved,
                                     [&](Id id) {
                                       if (auto m = saved->embedded_path_map())
                                         have_embedded |= id <= uint32_t(INT32_MAX) &&
                                                          (id != 0 || m->kind);
                                       else
                                         have_saved_paths |= !empty_link(id);
                                       return true;
                                     }),
                    "malformed saved path fields");
      }
    auto no_saved_target = [](Id, const LegacySelectionMap *, Id)
        -> std::optional<std::pair<Id, Id>> {
      return {};
    };
    auto unresolved_products = [&] {
      if (products)
        product_selectors(*products, inactive,
                          [&](Id block, Id record, ProductBindingKind kind,
                              bool node_scope, std::span<const Id> paths) {
                            ProductBinding b;
                            b.owner = owner;
                            b.block = block;
                            b.record = record;
                            b.kind = kind;
                            b.node_scope = node_scope;
                            if (empty_product(block, kind, paths))
                              b.status = ProductBindingStatus::empty;
                            out.product_bindings.push_back(b);
                          });
    };
    const size_t binding_start = out.transform_bindings.size();
    const auto count = data->transform_overrides.size();
    require(binding_start <= options.reader.max_objects &&
                count <= options.reader.max_objects - binding_start,
            "NWF transform binding resource limit");
    for (Id record = 0; record < count; ++record) {
      auto &binding = out.transform_bindings.emplace_back();
      binding.owner = owner;
      binding.record = record;
      const auto link = data->transform_overrides[record].path;
      if (empty_link(link))
        binding.status = ProductBindingStatus::empty;
      else if (link == 0 && data->path_map_kind != 0) {
        binding.status = ProductBindingStatus::resolved;
        binding.node = owner;
        binding.project_root = true;
      }
    }
    for (const auto &s : data->unparsed_core)
      missing("NWF core override unparsed: " + s);
    std::vector<Id> leaves;
    for (size_t i = owner + 1; i < end; ++i)
      if (out.nodes[i].model != none)
        leaves.push_back(static_cast<Id>(i));
    if (!data->appearance_snapshots.empty()) {
      const auto &snapshots = data->appearance_snapshots;
      const auto initial = std::find_if(snapshots.begin(), snapshots.end(),
          [](const auto &s) { return s.default_appearance != none; });
      for (auto node : leaves) {
        auto &leaf = out.nodes[node];
        leaf.appearance_owner = owner;
        if (leaf.first_default_owner == none && initial != snapshots.end()) {
          leaf.first_default_owner = owner;
          leaf.first_default_snapshot = static_cast<Id>(initial - snapshots.begin());
        }
      }
    }
    // Retain one binding per selector even when no model or no fragment
    // matches. A pre-34 set has its own root independent of the project map.
    size_t binding_slot = out.appearance_bindings.size();
    bool global_appearances = false;
    for (Id record = 0; record < data->appearance_overrides.size(); ++record) {
      const auto &s = data->appearance_overrides[record];
      const auto count = std::max<size_t>(1, s.paths.size());
      require(count <= none && count <= options.reader.max_objects &&
                  out.appearance_bindings.size() <= options.reader.max_objects - count,
              "NWF appearance binding limit");
      for (Id i = 0; i < count; ++i) {
        auto &b = out.appearance_bindings.emplace_back();
        b.owner = owner;
        b.selection = record;
        if (s.paths.empty()) {
          b.status = ProductBindingStatus::empty;
          continue;
        }
        b.slot = i;
        auto link = s.paths[i];
        if (s.implicit_set)
          have_embedded = true;
        else if (empty_link(link))
          b.status = ProductBindingStatus::empty;
        else
          global_appearances = true;
      }
    }
    const auto *texture_map = data->texture_space_map.get();
    const bool have_texture_targets = std::any_of(
        data->texture_spaces.begin(), data->texture_spaces.end(), [&](const auto &r) {
          return texture_map ? !empty_dict(*texture_map, r.paths) : !empty_selector(r.paths);
        });
    have_embedded |= texture_map && have_texture_targets;
    const bool have_transforms = std::any_of(
        data->transform_overrides.begin(), data->transform_overrides.end(),
        [&](const auto &t) { return !empty_link(t.path); });
    const bool need_global = have_transforms || have_product_selectors ||
                             have_saved_paths || global_appearances ||
                             (!texture_map && have_texture_targets);
    const bool review = options.index_nwf_paths;
    if (!need_global && !have_embedded && !review) {
      unresolved_products();
      bind_saved_paths(owner, no_saved_target);
      return;
    }
    // Only topology is shared. Bounds, paths and transforms stay local to
    // each occurrence, including references from distinct NWF sheets.
    std::map<Id, const ModelIndex *> indices;
    std::map<Id, std::vector<PathBoundsCacheEntry>> path_bounds_cache;
    double path_unit_scale = 0;
    try {
      path_unit_scale = unit(data->linear_units);
    } catch (const Error &) {
      // Unknown units make the saved bounds unusable for identity matching,
      // but must not prevent the rest of the NWF from loading.
    }
    for (auto node : leaves)
      indices.emplace(node, model_index(node).get());
    auto nonzero_guid = [](const std::array<uint8_t, 16> &guid) {
      return std::any_of(guid.begin(), guid.end(),
                         [](uint8_t byte) { return byte != 0; });
    };
    // The same source and display name can occur under several references.
    // Index each leaf by its direct occurrence, independent of the model name.
    struct ReferenceModels {
      Id only = none;
      bool multiple = false;
    };
    std::vector<ReferenceModels> reference_models(data->references.size());
    std::map<Id, Id> leaf_references;
    for (Id leaf : leaves) {
      Id occurrence = leaf;
      while (out.nodes[occurrence].parent != owner)
        occurrence = out.nodes[occurrence].parent;
      const auto index = out.nodes[occurrence].reference;
      require(index < reference_models.size(), "NWF reference occurrence");
      leaf_references.emplace(leaf, index);
      auto &models = reference_models[index];
      models.multiple = models.only != none;
      models.only = leaf;
    }
    // Store one ID per key, or none for a duplicate. A sibling ordinal can
    // disambiguate a duplicate only when its reference has the same key.
    std::map<std::string_view, Id> names;
    std::map<std::array<uint8_t, 16>, Id> guids;
    auto index_key = [](auto &table, const auto &key, Id id) {
      auto [it, fresh] = table.try_emplace(key, id);
      if (!fresh && it->second != id)
        it->second = none;
    };
    for (Id i = 0; i < data->references.size(); ++i) {
      const auto &ref = data->references[i];
      if (!ref.name.empty())
        index_key(names, ref.name, i);
      if (nonzero_guid(ref.reference_guid))
        index_key(guids, ref.reference_guid, i);
      if (nonzero_guid(ref.source_guid))
        index_key(guids, ref.source_guid, i);
    }
    auto reference_root = [&](const NwfPath &path) -> std::optional<Id> {
      if (path.parent != 0 || path.type != 32)
        return {};
      const bool by_guid = nonzero_guid(path.guid);
      Id index;
      if (by_guid) {
        auto it = guids.find(path.guid);
        if (it == guids.end())
          return {};
        index = it->second;
      } else {
        auto it = names.find(path.name);
        if (it == names.end())
          return {};
        index = it->second;
      }
      if (index == none && path.sibling >= 0 &&
          static_cast<size_t>(path.sibling) < data->references.size()) {
        const auto &r = data->references[path.sibling];
        if (by_guid ? (r.reference_guid == path.guid ||
                       r.source_guid == path.guid)
                    : r.name == path.name)
          index = static_cast<Id>(path.sibling);
      }
      return index;
    };
    std::map<const Model *, std::vector<Id>> first_paths;
    if (review) {
      using Domain = NwfPathDomain;
      using Name = NwfPartitionName;
      std::map<std::string_view, Id> stems;
      const auto profile = options.nwf_path_profile;
      if (profile == PathLinkProfile::manage_2026)
        for (Id i = 0; i < data->references.size(); ++i) {
          std::string_view name = data->references[i].name;
          if (name.size() > 4 && compare_nwf_partition_names(
                  name, name.substr(0, name.size() - 4), profile) == Name::suffix)
            index_key(stems, name.substr(0, name.size() - 4), i);
        }
      // Group reverse-lookup requests by occurrence. History, score claims
      // and local IDs remain private to each map, including repeated blocks.
      struct Request {
        Domain domain;
        Id record;
        uint32_t kind, flags;
        const std::vector<NwfPath> &paths;
        bool suppress_competing;
        std::vector<Id> scope;
        std::vector<std::pair<Id, Name>> comparisons;
      };
      std::vector<Request> pending;
      std::map<Id, PathLookup> lookups;
      auto queue = [&](Domain domain, Id record, uint32_t kind, uint32_t flags,
                       const std::vector<NwfPath> &paths, bool suppress) {
        if (paths.empty())
          return;
        path_budget(paths.size());
        auto &request = pending.emplace_back(Request{
            domain, record, kind, flags, paths, suppress,
            std::vector<Id>(paths.size(), none), {}});
        auto &scope = request.scope;
        auto &comparisons = request.comparisons;
        for (Id i = 1; i < scope.size(); ++i) {
          const auto &p = paths[i];
          if (p.parent) {
            scope[i] = scope[p.parent];
          } else if (p.type == 32) {
            auto ref = reference_root(p);
            if (!ref && profile == PathLinkProfile::manage_2026 &&
                !nonzero_guid(p.guid) && (p.flags & 4) && !p.name.empty()) {
              // Never expand the native same-suffix bypass into a search
              // across unrelated references. Only a unique stem may help.
              const std::string_view name = p.name;
              if (auto it = stems.find(name); it != stems.end())
                ref = it->second;
              if (name.size() > 4) {
                auto it = names.find(name.substr(0, name.size() - 4));
                if (it != names.end() && compare_nwf_partition_names(
                        name, it->first, profile) == Name::suffix)
                  ref = ref ? none : it->second;
              }
            }
            if (ref && *ref != none) {
              if (p.flags & 4)
                comparisons.emplace_back(i, compare_nwf_partition_names(
                    p.name, data->references[*ref].name, profile));
              if (!reference_models[*ref].multiple)
                scope[i] = reference_models[*ref].only;
            } else if (ref) {
              comparisons.emplace_back(i, Name::untested);
            }
          } else if (leaves.size() == 1 && data->references.size() == 1)
            scope[i] = leaves.front();
          if (scope[i] == none)
            continue;
          auto &lookup = lookups[scope[i]];
          if (lookup.last_request != pending.size()) {
            lookup.last_request = pending.size();
            ++lookup.tables;
          }
          if (profile != PathLinkProfile::freedom_2013 &&
              (p.flags & 512) && p.guid != Guid{})
            lookup.guids.try_emplace(p.guid);
          if (p.terminal && p.bounds_bit16 && !p.fragment_checksums.empty())
            lookup.buckets.try_emplace(PathLookup::Key{
                p.fragment_checksums.size(), p.fragment_checksums.front()});
        }
      };
      queue(Domain::global, none, data->path_map_kind, data->path_map_flags,
            data->paths, false);
      if (products)
        for (Id block = 0; block < products->blocks.size(); ++block) {
          const auto &b = products->blocks[block];
          if ((!inactive.empty() && inactive[block]) ||
              !readable_selectors(b) ||
              product_namespace(products->chunks[block].name) != data->path_map_namespace)
            continue;
          if (texture_map && block == texture_block)
            continue;
          if (const auto *map = dictionary(block, ProductBindingKind::presenter_material)) {
            queue(Domain::product, block, map->kind, map->flags, map->paths, false);
            if (auto *p = std::get_if<PresenterData>(&b.value);
                p && p->texture_map && p->texture_map.get() != map) {
              const auto &t = *p->texture_map;
              queue(Domain::presenter_texture, block, t.kind, t.flags, t.paths, false);
            }
          } else if (const auto *map = embedded(block))
            queue(Domain::product, block, map->kind, map->flags, map->paths, true);
          else if (const auto *items = std::get_if<SavedItems>(&b.value))
            if (const auto *map = items->embedded_path_map())
              queue(Domain::product, block, map->kind, map->flags, map->paths, false);
        }
      for (Id i = 0; i < data->appearance_overrides.size(); ++i)
        if (const auto &set = data->appearance_overrides[i].implicit_set)
          queue(Domain::appearance, i, set->kind, set->flags, set->paths, true);
      if (texture_map && texture_block != none)
        queue(Domain::product, texture_block, texture_map->kind,
              texture_map->flags, texture_map->paths, false);
      for (const auto &request : pending) {
        auto &tables = request.domain == Domain::global ? out.nwf_path_tables
                                                       : out.nwf_local_path_tables;
        auto &table = tables.emplace_back();
        table.owner = owner;
        table.domain = request.domain;
        table.record = request.record;
        table.signed_nulls = request.domain == Domain::product && products &&
            (std::holds_alternative<SavedItems>(products->blocks[request.record].value) ||
             signed_material(request.record));
        project_paths(table, request.paths, request.kind, request.flags,
                      request.scope, path_unit_scale, lookups, request.suppress_competing,
                      indices, path_bounds_cache, first_paths);
        for (auto [i, result] : request.comparisons) {
          table.links[i].partition_name = result;
          if (result == Name::untested)
            table.links[i].evidence = NwfPathEvidence::ambiguous;
        }
      }
      if (!need_global && !have_embedded) {
        unresolved_products();
        bind_saved_paths(owner, no_saved_target);
        return;
      }
    }
    // Keep native IDs out of Mapping, whose consumers dereference Model paths.
    std::vector<NativeCloudTarget> clouds;
    std::vector<Id> families;
    if ((options.bind_native_cloud_paths || options.bind_native_rfa_paths) &&
        need_global && data->path_map_kind == 2 && data->path_map_chunk != none) {
      std::vector<Id> direct;
      bool have_cloud = false, have_family = false;
      for (Id i = owner + 1; i < end; ++i) {
        const auto &node = out.nodes[i];
        if (node.parent != owner || node.status != "loaded" ||
            node.source == none || node.reference >= data->references.size())
          continue;
        const auto &src = out.sources[node.source];
        const auto &ref = data->references[node.reference];
        if (!ref.partition.empty())
          continue;
        if (options.bind_native_cloud_paths && (src.rcs || src.rcp) &&
            ref.plugin == "LcNwcLoaderPlugin:lcldrc")
          have_cloud = true;
        else if (options.bind_native_rfa_paths && src.rfa &&
                 ref.plugin == "LcNwcLoaderPlugin:lcldrevit")
          have_family = true;
        else
          continue;
        if (direct.empty()) {
          require(data->references.size() <=
                      options.reader.max_decoded_chunk / sizeof(Id),
                  "native reference occurrence limit");
          direct.resize(data->references.size(), none);
        }
        direct[node.reference] = i;
      }
      if (!direct.empty()) {
        const auto n = data->paths.size();
        auto limits = options.reader;
        limits.max_decoded_chunk -= direct.size() * sizeof(Id);
        const size_t stride = (have_cloud ? sizeof(NativeCloudTarget) : 0) +
                              (have_family ? sizeof(Id) : 0);
        require(n < none && n <= limits.max_objects &&
                    n <= limits.max_decoded_chunk / stride,
                "native path table limit");
        if (have_cloud)
          clouds.resize(n);
        if (have_family)
          families.resize(n, none);
        for (Id i = 1; i < n; ++i) {
          const auto &p = data->paths[i];
          if (!nonzero_guid(p.guid) || (p.flags & (8 | 128 | 256)))
            continue;
          auto ref = reference_root(p);
          if (!ref || *ref == none || direct[*ref] == none)
            continue;
          const Id node = direct[*ref];
          if (out.sources[out.nodes[node].source].rfa)
            families[i] = node;
          else
            clouds[i].node = node;
        }
        if (have_cloud) {
          auto cloud_limits = limits;
          cloud_limits.max_decoded_chunk -= families.size() * sizeof(Id);
          detail::bind_cloud_paths(out, owner, clouds, cloud_limits);
        }
        if (have_family) {
          limits.max_decoded_chunk -= clouds.size() * sizeof(NativeCloudTarget);
          detail::bind_rfa_paths(out, owner, families, path_unit_scale, limits);
        }
      }
    }
    auto resolve_table = [&](std::span<const NwfPath> paths, uint32_t flags,
                             bool empty_root, bool local,
                             std::span<const uint32_t> masks = {}) {
      require(masks.empty() || masks.size() == paths.size(),
              "inline clash mask count");
      Mapping mapping(paths.size());
      const auto first_studio = out.studio_bindings.size();
      std::vector<const studio_archive::Replay *> studio_keys;
      if (!empty_root && !paths.empty()) {
        require(leaves.size() <= options.reader.max_objects - root_visits,
                "NWF path root expansion limit");
        root_visits += leaves.size();
        for (Id node : leaves)
          mapping[0].emplace_back(node, 0);
      }
      for (size_t i = 1; i < paths.size(); ++i) {
        const auto &p = paths[i];
        if (!local && ((i < clouds.size() && clouds[i].node != none) ||
                       (i < families.size() && families[i] != none)))
          continue;
        const auto reference = reference_root(p);
        if (!masks.empty())
          path_budget(1);
        if (reference) {
          if (*reference == none) {
            missing("NWF path " + std::to_string(i) + " " + p.name +
                    ": ambiguous reference");
            continue;
          }
          const auto &models = reference_models[*reference];
          if (models.only == none) {
            missing("NWF path " + std::to_string(i) + " " + p.name +
                    ": unmatched");
            continue;
          }
          if (!models.multiple) {
            mapping[i].emplace_back(models.only, 0);
            continue;
          }
        }
        // Verified for version 72 snapshots referencing version 103 scenes.
        // Require the complete structural key and a terminal bit-16 box.
        auto legacy_fragments = [&](Id node) {
          constexpr uint32_t required = 1 | 2 | 8 | 64 | 256;
          return out.sources[source_id].version == 72 && p.type == 22 &&
                 (p.flags & required) == required && p.sibling >= 0 &&
                 p.fragment_checksums.size() > 1 && p.bounds_bit16 &&
                 !p.bounds_bit32 &&
                 out.sources[out.nodes[node].source].version == 103;
        };
        std::vector<Location> found;
        for (auto [node, parent] : mapping.at(p.parent)) {
          if (reference && leaf_references.at(node) != *reference)
            continue;
          const auto &m = model(node);
          auto children = path_children(m, *indices.at(node), parent, p);
          if (!masks.empty())
            path_budget(1 + children.size());
          if (p.parent == 0 && p.type == 32 &&
              match(p, m, 0, node, *indices.at(node), false))
            found.emplace_back(node, 0);
          for (auto child : children) {
            // Only the v72 lcodp3ds0 global PathMap has been checked.
            // Do not discard a checksum constraint on native sources.
            constexpr unsigned studio_fields = 1 | 2 | 4 | 16 | 64 | 256;
            if (!local && out.sources[source_id].version == 72 &&
                out.sources[out.nodes[node].source].studio &&
                p.flags == studio_fields &&
                p.sibling >= 0 && p.type == 22 && p.class_name == "Mesh" &&
                p.bounds_bit16 && !p.bounds_bit32 && p.bounds.size() == 6) {
              if (match_path_fields(p, m, child, *indices.at(node), false, 256))
                found.emplace_back(node, child);
            } else if (match(p, m, child, node, *indices.at(node),
                             legacy_fragments(node)))
              found.emplace_back(node, child);
          }
        }
        // Bounds are authoritative when paired with the fragment checksum
        // sequence (verified against real 2023 NWFs). Without checksums, use
        // bounds only to narrow an otherwise ambiguous structural match; some
        // exporters save aggregate-node bounds while others save direct-node
        // bounds, so a unique type/name/sibling match is retained as-is.
        const auto fields = masks.empty() ? flags : masks[i];
        if ((fields & 16) && !(fields & 32) &&
            p.bounds.size() == 6 && ((p.flags & 256) || found.size() > 1)) {
          const bool include_descendants = !(p.flags & 256);
          std::erase_if(found, [&](const Location &candidate) {
            if ((p.flags & 256) &&
                out.sources[out.nodes[candidate.first].source].studio) {
              auto parts = indices.at(candidate.first)->instances(candidate.second);
              if (parts.empty() || p.fragment_checksums.empty())
                return !parts.empty() || !p.fragment_checksums.empty() ||
                       *p.bounds_bit16 != std::array<double, 6>{1, 1, 1, 0, 0, 0};
            }
            auto matches = [&](bool local_union) {
              return matches_path_bounds(
                  p, candidate.first, candidate.second,
                  *indices.at(candidate.first), path_unit_scale,
                  include_descendants, local_union, path_bounds_cache);
            };
            // RuntimeBoundingBox extends each placed fragment. Some older
            // snapshots instead store one transformed common-frame box.
            return !matches(false) &&
                   !(legacy_fragments(candidate.first) && matches(true));
          });
        }
        if (local && !found.empty()) {
          // Embedded overrides call FindLink after rebuilding the node
          // sequence. Repeated identical sequences select the first link.
          for (auto &[node, path] : found) {
            const auto &m = model(node);
            auto [it, fresh] = first_paths.try_emplace(&m);
            if (fresh)
              it->second = first_source_paths(m);
            path = it->second.at(path);
          }
          if (std::all_of(found.begin(), found.end(), [&](auto x) {
                return x == found.front();
              }))
            found.resize(1);
        }
        if (found.size() == 1 && (p.flags & 256) &&
            out.sources[out.nodes[found[0].first].source].studio) {
          const auto [node, path] = found.front();
          require(out.studio_bindings.size() < options.reader.max_objects,
                  "3DS binding limit");
          const auto &studio = *out.sources[out.nodes[node].source].studio;
          const bool multi = !local && out.sources[source_id].version == 72 &&
                             p.fragment_checksums.size() > 1;
          const auto *key =
              multi || (p.fragment_checksums.size() == 1 &&
                        p.fragment_checksums.front())
                  ? studio_cache.request(studio, model(node), path, multi)
                  : nullptr;
          studio_keys.push_back(key);
          const bool empty_group =
              !local && out.sources[source_id].version == 72 &&
              p.fragment_checksums.empty() &&
              indices.at(node)->children(path).empty() &&
              indices.at(node)->instances(path).empty() &&
              studio_archive::empty_group(studio, path, p, paths[p.parent]);
          out.studio_bindings.push_back({owner, static_cast<Id>(i), node, path,
                                         p.fragment_checksums.empty(), false,
                                         {}, false, empty_group, {}});
          continue;
        }
        if (found.size() == 1)
          mapping[i] = std::move(found);
        else
          missing("NWF path " + std::to_string(i) + " " + p.name + ": " +
                  (found.empty() ? "unmatched" : "ambiguous"));
      }
      // Converted Mesh paths are leaves. Replay each shared part once,
      // then publish the occurrence-specific matches in saved path order.
      studio_cache.run(options.reader);
      for (size_t i = 0; i < studio_keys.size(); ++i) {
        auto &b = out.studio_bindings[first_studio + i];
        if (studio_keys[i]) {
          const auto &saved = paths[b.link].fragment_checksums;
          b.replayed_checksum = studio_keys[i]->single;
          b.replayed_checksums = studio_keys[i]->multiple;
          b.checksum_match = b.replayed_checksums
                                 ? *b.replayed_checksums == saved
                                 : b.replayed_checksum && saved.size() == 1 &&
                                       *b.replayed_checksum == saved.front();
        }
        b.accepted = b.checksum_match || b.empty_group_match ||
                     options.accept_studio_bounds;
        if (b.accepted)
          mapping[b.link].emplace_back(b.node, b.path);
        else
          missing((b.replayed_checksum || b.replayed_checksums
                       ? "3DS replay checksum differs for NWF path "
                       : "3DS candidate without native fragment checksum for NWF path ") +
                  std::to_string(b.link));
      }
      return mapping;
    };
    if (need_global && data->paths.empty()) {
      missing("NWF overrides lack path root");
      if (have_transforms && !ancestor_snapshot)
        for (Id leaf : leaves)
          out.nodes[leaf].placement_supported = false;
    }
    const auto mapping = need_global
                             ? resolve_table(data->paths, data->path_map_flags,
                                             null_root, false)
                             : Mapping{};
    const auto candidates = recover_appearances(
        owner, *data, mapping, path_unit_scale, indices, path_bounds_cache);
    Id local_block = none;
    const LegacyPathDictionary *local_dictionary = nullptr;
    Mapping local_mapping;
    for (Id record = 0; record < data->appearance_overrides.size(); ++record) {
      const auto &selection = data->appearance_overrides[record];
      if (selection.paths.empty()) {
        ++binding_slot;
        continue;
      }
      require(selection.appearance < data->appearance_values.appearances.size(),
              "NWF appearance override identity");
      const auto *set = selection.implicit_set.get();
      const auto targets = set ? resolve_table(set->paths, set->flags, false, true)
                               : Mapping{};
      const auto &table = set ? targets : mapping;
      std::map<Location, Id> selected;
      for (auto id : selection.paths) {
        auto &b = out.appearance_bindings.at(binding_slot++);
        if (b.status == ProductBindingStatus::empty || table.empty())
          continue;
        require(id < table.size(), "NWF selection ID bounds");
        std::span<const Location> locations = table[id];
        std::array<Location, 2> recovered;
        if (!set && !candidates.empty()) {
          const auto it = candidates.find(id);
          if (it != candidates.end()) {
            b.candidate = it->second;
            auto &c = out.appearance_candidates[b.candidate];
            const auto mode = options.appearance_recovery;
            const bool revisions = mode == NwfAppearanceRecovery::apply_revisions;
            const bool unique =
                revisions || mode == NwfAppearanceRecovery::apply_unique;
            if ((unique && c.evidence == NwfAppearanceEvidence::eligible) ||
                (revisions && c.revision == NwfRevisionEvidence::logical_shape)) {
              recovered[0] = {c.node, c.path};
              locations = {recovered.data(), 1};
              c.applied = true;
            } else if (revisions && c.revision != NwfRevisionEvidence::none) {
              const size_t count = c.related_paths.size();
              require(count && count <= recovered.size(), "NWF revision targets");
              for (size_t j = 0; j < count; ++j)
                recovered[j] = {c.node, c.related_paths[j]};
              locations = {recovered.data(), count};
              b.multiple_paths = count > 1;
              c.applied = true;
            }
          }
        }
        if (id == 0) {
          b.node = owner;
          b.project_root = true;
        } else if (!set && id < families.size() && families[id] != none) {
          // A direct family has no converted Model in this project.
          // Keep this occurrence separate from the ordinary fragment stack.
          b.status = ProductBindingStatus::native_rfa;
          b.rfa_target = families[id];
          b.node = out.rfa_targets.at(b.rfa_target).node;
          continue;
        } else if (b.multiple_paths || locations.size() == 1) {
          b.node = locations.front().first;
          if (!b.multiple_paths)
            b.path = locations.front().second;
        } else {
          missing("unresolved NWF material assignment " + std::to_string(id));
          continue;
        }
        b.status = ProductBindingStatus::resolved;
        // PathSet::Add folds repeated node sequences before FindLink. Keep
        // every saved terminal visible while applying a target only once.
        if (set && selection.paths.size() > 1) {
          auto [it, fresh] = selected.emplace(Location{b.node, b.path}, b.slot);
          if (!fresh) {
            b.duplicate_of = it->second;
            continue;
          }
        }
        for (auto [node, parent] : locations) {
          std::vector<Id> paths{parent};
          while (!paths.empty()) {
            auto p = paths.back();
            paths.pop_back();
            require(++appearance_visits <= options.reader.max_objects,
                    "NWF appearance path traversal limit");
            for (auto instance : indices.at(node)->instances(p)) {
              require(++appearance_layers <= options.reader.max_objects,
                      "NWF appearance layer limit");
              overrides[{node, instance}].push_back(
                  {node, instance, {source_id, none, selection.appearance},
                   owner, record});
            }
            auto children = indices.at(node)->children(p);
            paths.insert(paths.end(), children.begin(), children.end());
          }
        }
      }
    }
    // The active texture dictionary can be consumed both by core loading
    // and by the product pass. Resolve its private IDs only once.
    const auto texture_targets = texture_map && have_texture_targets
        ? resolve_table(texture_map->paths, texture_map->flags, !texture_map->kind, true)
        : Mapping{};
    auto select_node = [&](std::span<const Id> paths, const Mapping &targets,
                           const LegacyPathDictionary *local = nullptr,
                           bool vote = false) -> std::optional<Location> {
      std::vector<std::pair<Location, size_t>> candidates;
      std::map<std::tuple<Id, Id, Id>, size_t> candidate_indices;
      for (auto id : paths) {
        if (local ? id == none || (!id && !local->kind) : empty_link(id))
          continue;
        if (id == 0 && (local || data->path_map_kind != 0)) {
          auto [same, inserted] = candidate_indices.emplace(
              std::tuple{owner, none, none}, candidates.size());
          if (inserted)
            candidates.push_back({{owner, none}, 1});
          else
            ++candidates[same->second].second;
          continue;
        }
        if (id >= targets.size() || targets[id].size() != 1) {
          if (local && vote)
            continue;
          return {};
        }
        auto location = targets[id].front();
        auto ref = path_reference(model(location.first), location.second);
        auto [same, inserted] = candidate_indices.emplace(
            std::tuple{location.first, ref.graph, ref.object},
            candidates.size());
        if (inserted)
          candidates.push_back({location, 1});
        else
          ++candidates[same->second].second;
      }
      if (candidates.empty())
        return {};
      // ReadNode chooses the most frequent shared node, retaining the first
      // candidate on ties. Keep reference occurrences in separate namespaces.
      auto best = std::max_element(
          candidates.begin(), candidates.end(),
          [](const auto &a, const auto &b) { return a.second < b.second; });
      return best->first;
    };
    auto select_cloud = [&](std::span<const Id> paths)
        -> std::optional<NativeCloudTarget> {
      if (clouds.empty())
        return {};
      // A mixed selector cannot safely choose a native occurrence.
      std::optional<NativeCloudTarget> target;
      for (Id id : paths) {
        if (empty_link(id))
          continue;
        if (id >= clouds.size() || clouds[id].node == none ||
            (target && *target != clouds[id]))
          return {};
        target = clouds[id];
      }
      return target;
    };
    for (Id record = 0; record < data->texture_spaces.size(); ++record) {
      const auto &t = data->texture_spaces[record];
      if (texture_map ? empty_dict(*texture_map, t.paths) : empty_selector(t.paths))
        continue;
      if (!texture_map)
        if (auto target = select_cloud(t.paths)) {
          out.texture_space_assignments.push_back(
              {owner, target->node, none, record, *target});
          continue;
        }
      auto selected = select_node(t.paths, texture_map ? texture_targets : mapping,
                                  texture_map, t.node_scope);
      if (!selected) {
        missing("unresolved NWF texture space assignment " +
                std::to_string(record));
        continue;
      }
      const auto [node, path] = *selected;
      out.texture_space_assignments.push_back({owner, node, path, record});
    }
    if (products)
      product_selectors(*products, inactive, [&](Id block, Id record,
                                       ProductBindingKind kind, bool node_scope,
                                       std::span<const Id> paths) {
        auto &binding = out.product_bindings.emplace_back();
        binding.owner = owner;
        binding.block = block;
        binding.record = record;
        binding.kind = kind;
        binding.node_scope = node_scope;
        if (empty_product(block, kind, paths)) {
          binding.status = ProductBindingStatus::empty;
          return;
        }
        const auto &name = products->chunks[block].name;
        auto prefix = product_namespace(name);
        std::optional<Location> selected;
        if (prefix == data->path_map_namespace) {
          if (const auto *map = dictionary(block, kind)) {
            if (map == texture_map)
              selected = select_node(paths, texture_targets, map, node_scope);
            else {
              if (local_block != block || local_dictionary != map) {
                local_dictionary = map;
                local_mapping = resolve_table(map->paths, map->flags, !map->kind, true);
                local_block = block;
              }
              selected = select_node(paths, local_mapping, map, node_scope);
            }
          } else if (const auto *map = embedded(block)) {
            const auto link = paths.front();
            if (!link)
              selected = Location{owner, none};
            else {
              if (local_block != block) {
                local_mapping = resolve_table(map->paths, map->flags,
                                              !map->kind, true);
                local_block = block;
              }
              if (link < local_mapping.size() && local_mapping[link].size() == 1)
                selected = local_mapping[link].front();
            }
          } else if (!mapping.empty()) {
            // A branch addresses the saved grouping only. It cannot supply
            // a converted graph node, dictionary key or fragment list.
            if (!families.empty() && kind == ProductBindingKind::node_override &&
                !node_scope) {
              Id target = none;
              for (Id id : paths) {
                if (empty_link(id))
                  continue;
                if (id >= families.size() || families[id] == none ||
                    (target != none && families[id] != target)) {
                  target = none;
                  break;
                }
                target = families[id];
              }
              if (target != none) {
                binding.status = ProductBindingStatus::native_rfa;
                binding.rfa_target = target;
                binding.node = out.rfa_targets.at(target).node;
                return;
              }
            }
            if (auto target = select_cloud(paths)) {
              binding.status = ProductBindingStatus::native_cloud;
              binding.cloud = *target;
              binding.node = target->node;
              return;
            }
            selected = select_node(paths, mapping);
          }
        }
        if (selected) {
          binding.status = ProductBindingStatus::resolved;
          binding.node = selected->first;
          binding.path = selected->second;
          binding.project_root = binding.node == owner && binding.path == none;
        } else
          missing("unresolved NWF product assignment " + name + " record " +
                  std::to_string(record));
      });
    bind_saved_paths(owner, [&](Id block, const LegacySelectionMap *local,
                                Id id) -> std::optional<Location> {
      if (local && local_block != block) {
        local_mapping = resolve_table(local->paths, local->flags, !local->kind,
                                      true, local->inline_masks);
        local_block = block;
      }
      const auto &table = local ? local_mapping : mapping;
      if (id < table.size() && table[id].size() == 1)
        return table[id].front();
      return {};
    }, clouds, families);
    if (have_transforms) {
      PathFrames frames;
      const auto version = out.sources[source_id].version;
      std::map<Location, Matrix> snapshots, corrections;
      std::map<Id, std::pair<Matrix, Matrix>> legacy_frames;
      const auto active_chunk =
          ancestor_snapshot ? none : data->transform_chunks.back();
      for (Id record = 0; record < count; ++record) {
        const auto &t = data->transform_overrides[record];
        auto &binding = out.transform_bindings[binding_start + record];
        if (binding.status == ProductBindingStatus::empty)
          continue;
        // The aggregate root has no geometry fragments.
        if (binding.project_root)
          continue;
        if (mapping.empty())
          continue;
        require(t.path < mapping.size(), "transform path bounds");
        if (mapping[t.path].size() != 1) {
          missing("unresolved NWF object transform assignment " +
                  std::to_string(t.path));
          if (t.chunk == active_chunk)
            for (Id leaf : leaves)
              out.nodes[leaf].placement_supported = false;
          continue;
        }
        const auto [leaf, path] = mapping[t.path].front();
        binding.status = ProductBindingStatus::resolved;
        binding.node = leaf;
        binding.path = path;
        // Apply resets the scope once per snapshot. Earlier chunks still
        // own their records and bindings, including when the last is empty.
        if (t.chunk != active_chunk)
          continue;
        const auto &m = model(leaf);
        const auto type = path_object(m, path).type;
        // Snapshot readers keep geometry paths only. In particular an
        // ExGroup entry does not propagate to its geometry descendants.
        if (type == 25 || type == 32 || type == 53)
          continue;
        auto &node = out.nodes[leaf];
        if (!geometry_node_type(type)) {
          missing("unknown NWF transform target type");
          node.placement_supported = false;
          continue;
        }
        const auto instances = indices.at(leaf)->instances(path);
        if (instances.empty())
          continue;
        // Reference placement has already converted each source into the
        // owning scene. Snapshot operations act in that scene's units.
        if (!(path_unit_scale > 0 && m.meters_per_unit > 0) ||
            !std::isfinite(m.meters_per_unit)) {
          missing("unknown NWF object transform units");
          node.placement_supported = false;
          continue;
        }
        auto matrix = nwf_transform_matrix(t);
        const auto key = Location{leaf, path};
        auto previous = snapshots.find(key);
        if (previous != snapshots.end()) {
          // Apply iterates in file order. MultRight in row notation is a
          // left multiply here. Internal frames survive the first override.
          if (auto it = corrections.find(key); it != corrections.end())
            matrix = multiply(matrix, it->second);
          auto &accumulated = previous->second;
          accumulated = multiply(matrix, accumulated);
          for (double v : accumulated)
            require(std::isfinite(v), "nonfinite NWF snapshot product");
          continue;
        }
        const auto first_id = first_fragment(m, instances);
        if (version < 240 && first_id == none &&
            std::any_of(instances.begin(), instances.end(), [&](Id id) {
              return fragment_flags(m, m.instances[id]).has_internal_frame();
            })) {
          missing("unknown pre-5 inline fragment ordering for NWF transform");
          node.placement_supported = false;
          continue;
        }
        if (version < 240 && first_id != none &&
            fragment_flags(m, m.instances[first_id]).has_internal_frame()) {
          const auto &first = m.instances[first_id];
          try {
            auto it = legacy_frames.find(leaf);
            if (it == legacy_frames.end()) {
              // D maps source coordinates to owner coordinates. The source
              // correction C = P * origin * inv(T) becomes D * C * inv(D)
              // because both the path frame and the run frame are placed.
              auto d = identity();
              for (Id id = leaf; id != owner; id = out.nodes[id].parent) {
                require(id > owner && out.nodes[id].parent < id &&
                            out.nodes[id].placement_supported,
                        "invalid legacy placement chain");
                d = multiply(out.nodes[id].to_parent, d);
              }
              for (unsigned col = 0; col < 4; ++col) {
                const double scale =
                    (col == 3 ? 1. : m.meters_per_unit) / path_unit_scale;
                for (unsigned row = 0; row < 3; ++row)
                  d[col * 4 + row] *= scale;
              }
              it = legacy_frames.emplace(leaf, std::pair{d, inverse(d)}).first;
            }
            auto correction = legacy_snapshot_correction(
                m, leaf, path, first, frames, options.reader.max_objects);
            const auto &[placement, undo] = it->second;
            if (placement != identity())
              correction = multiply(multiply(placement, correction), undo);
            matrix = multiply(matrix, correction);
            for (double v : matrix)
              require(std::isfinite(v), "nonfinite legacy snapshot product");
            corrections.emplace(key, correction);
          } catch (const Error &e) {
            missing(std::string("legacy NWF transform: ") + e.what());
            node.placement_supported = false;
            continue;
          }
        }
        snapshots.emplace(key, matrix);
      }
      for (auto &[location, matrix] : snapshots) {
        const auto [leaf, path] = location;
        const auto instances = indices.at(leaf)->instances(path);
        require(instances.size() <= options.reader.max_objects &&
                    transform_overrides.size() <=
                        options.reader.max_objects - instances.size(),
                "NWF applied transform resource limit");
        const auto scale = path_unit_scale;
        for (unsigned i = 0; i < 3; ++i) {
          matrix[12 + i] *= scale;
          matrix[i * 4 + 3] /= scale;
          require(std::isfinite(matrix[12 + i]) &&
                      std::isfinite(matrix[i * 4 + 3]),
                  "nonfinite metric NWF transform");
        }
        for (Id instance : instances)
          transform_overrides.emplace(std::tuple{owner, leaf, instance}, matrix);
      }
    }
    // The occurrence transform cannot stand in for an unresolved active
    // snapshot. A converted path ID is not an FBX node ID.
    if (have_transforms && !ancestor_snapshot &&
        !data->transform_chunks.empty()) {
      for (Id i = 0; i < count; ++i) {
        const auto &binding = out.transform_bindings[binding_start + i];
        if (data->transform_overrides[i].chunk !=
                data->transform_chunks.back() ||
            binding.status != ProductBindingStatus::unresolved)
          continue;
        for (size_t j = owner + 1; j < end; ++j) {
          auto &node = out.nodes[j];
          if (node.source != none && out.sources[node.source].fbx)
            node.placement_supported = false;
        }
        break;
      }
    }
  }
  static void set_root(ProjectNode &target, NwfRootState state,
                       const std::optional<NwfLegacyOverridePatch> &patch) {
    if (patch) {
      const auto merged = patch->apply_to_original(state.applied_2013);
      target.legacy_effective_root_original_overrides = merged;
      state.applied_2013 = static_cast<uint8_t>(merged);
    }
    target.root_overrides = state;
  }
  void visit(const std::filesystem::path &file, Id node, unsigned depth,
             const std::string &partition = {},
             std::string_view nwf_context_namespace = {},
             bool ancestor_snapshot = false, bool studio_reference = false,
             const std::vector<Id> &blocks = {}) {
    if (depth > options.max_reference_depth) {
      out.nodes[node].status = "depth_limit";
      missing("reference depth exceeded: " + utf8(file));
      return;
    }
    Id sid;
    try {
      auto ext = blocks.empty() ? utf8(file.extension()) : std::string{};
      for (char &c : ext)
        if (c >= 'A' && c <= 'Z')
          c += 'a' - 'A';
      const bool cloud = ext == ".rcs" || ext == ".rcp";
      const bool native = ext == ".fbx" || ext == ".rfa";
      if ((!options.resolve_external_geometry && (cloud || (native && depth))) ||
          (cloud && !options.load_external_rcs) ||
          (ext == ".rcp" && !options.max_external_rcp_runtime_records)) {
        out.nodes[node].status = "disabled";
        out.nodes[node].placement_supported = false;
        missing((native ? "external model loading disabled: " : "point cloud loading disabled: ") +
                utf8(file));
        return;
      }
      sid = source(file, depth ? std::string_view(partition)
                               : nwf_context_namespace,
                   studio_reference, depth == 0,
                   cloud || native ? std::string_view(ext) : std::string_view{},
                   blocks);
    } catch (const std::exception &e) {
      out.nodes[node].status = "parse_error";
      missing(utf8(file) + ": " + e.what());
      return;
    }
    // Resolve the context first so implicit and explicit defaults alias, but
    // a reference to another sheet of this same file is not a cycle.
    auto scene = out.sources[sid].scene;
    auto nwf = out.sources[sid].nwf;
    if (nwf && active.contains(sid)) {
      out.nodes[node].status = "cycle";
      missing("cyclic reference: " + utf8(file) + " [" +
              nwf->path_map_namespace + "]");
      return;
    }
    out.nodes[node].source = sid;
    out.nodes[node].status = "loaded";
    if (out.sources[sid].rcs || out.sources[sid].rcp || out.sources[sid].fbx ||
        out.sources[sid].rfa)
      return;
    if (scene) {
      for (const auto &w : scene->warnings)
        if (w.find("external geometry descriptors retained; point/mesh "
                   "coordinates not decoded from external descriptors") ==
            std::string::npos)
          out.warnings.push_back(utf8(file) + ": " + w);
      const auto first_model = out.nodes.size();
      for (size_t i = 0; i < scene->models.size(); ++i) {
        const auto &m = scene->models[i];
        if (!partition.empty() && m.name != partition)
          continue;
        require(out.nodes.size() <
                    std::min<uint64_t>(none, options.reader.max_objects),
                "project occurrence limit");
        ProjectNode n;
        n.parent = node;
        n.source = sid;
        n.model = static_cast<Id>(i);
        n.name = m.name;
        n.status = "loaded";
        if (!m.paths.empty() && !m.graphs.empty() && !m.graphs[0].roots.empty()) {
          const auto &root = path_object(m, 0);
          if (root.type == 32) {
            const auto original = partition_original_overrides(root, scene->version);
            if (original)
              set_root(n, {static_cast<Id>(out.nodes.size()), *original,
                           *original, false},
                       out.nodes[node].legacy_override_patch);
          }
        }
        out.nodes.push_back(std::move(n));
      }
      if (out.nodes.size() == first_model)
        missing("referenced partition not found: " + partition + " in " +
                utf8(file));
      else if (out.nodes.size() - first_model == 1) {
        const auto &model = out.nodes[first_model];
        out.nodes[node].root_overrides = model.root_overrides;
        out.nodes[node].legacy_effective_root_original_overrides =
            model.legacy_effective_root_original_overrides;
      }
      return;
    }
    active.insert(sid);
    struct End {
      std::set<Id> &active;
      Id id;
      ~End() { active.erase(id); }
    } end{active, sid};
    // Apply resets all descendant fragment overrides, even for an empty
    // snapshot. Keep nested bindings but skip materializing superseded
    // matrices. This flag belongs to this occurrence, never the source.
    const bool reset_children =
        ancestor_snapshot || !nwf->transform_chunks.empty();
    bool roots_available = true;
    NwfRootState root{node, 0, 0, true};
    for (size_t i = 0; i < nwf->references.size(); ++i) {
      const auto &r = nwf->references[i];
      require(out.nodes.size() <
                  std::min<uint64_t>(none, options.reader.max_objects),
              "project occurrence limit");
      ProjectNode n;
      n.parent = node;
      n.reference = static_cast<Id>(i);
      n.legacy_override_patch = r.legacy_override_patch;
      n.name = r.display_name.empty() ? r.name : r.display_name;
      n.requested_path = r.original_path;
      auto resolved = resolve_scene(file, sid, *nwf, r, n);
      auto child = static_cast<Id>(out.nodes.size());
      n.status = resolved.status;
      out.nodes.push_back(std::move(n));
      if (resolved.status != "resolved") {
        roots_available = false;
        missing("reference " + resolved.status + ": " + r.original_path);
        continue;
      }
      // Neither an outer container nor a converted NWC has the saved
      // source file's length or necessarily its extension.
      const bool converted = !resolved.blocks.empty() ||
          out.nodes[child].used_nwc_companion ||
          (r.plugin.starts_with("LcNwcLoaderPlugin:") &&
           key(resolved.file.extension()) == ".nwc" &&
           key(path(r.original_path).extension()) != ".nwc");
      if (!converted)
        for (const auto &c : r.cached_files)
          if (c.size &&
              path(c.name).filename() == path(r.original_path).filename()) {
            std::error_code ec;
            auto size = std::filesystem::file_size(resolved.file, ec);
            if (!ec && size != c.size)
              out.warnings.push_back("referenced file differs from saved size: " +
                                     utf8(resolved.file));
          }
      const auto ext = resolved.blocks.empty() ? utf8(resolved.file.extension())
                                               : std::string{};
      const bool dwfx_child =
          r.plugin == "LcNwcLoaderPlugin:lclddwf" &&
          ext.size() == 5 && ext[0] == '.' &&
          (ext[1] == 'd' || ext[1] == 'D') &&
          (ext[2] == 'w' || ext[2] == 'W') &&
          (ext[3] == 'f' || ext[3] == 'F') &&
          (ext[4] == 'x' || ext[4] == 'X');
      if (dwfx_child) {
        // Keep the native drawing separate from Model. It has no converted
        // NWC partition, path IDs, fragment checksums or model placement.
        roots_available = false;
        auto &target = out.nodes[child];
        target.placement_supported = false;
        try {
          out.dwfx_sheets.push_back(dwfx_cache.resolve(
              key(resolved.file), resolved.file, r.partition, options.reader,
              *nwf, node, child));
          target.status = "dwfx_sheet";
          missing("DWFX page read without converted NWC partition: " +
                  utf8(resolved.file) + " [" + r.partition + "]");
        } catch (const std::exception &e) {
          target.status = "parse_error";
          missing(utf8(resolved.file) + ": " + e.what());
        }
        continue;
      }
      const bool studio_child =
          r.plugin == "lcodp3ds0" && (r.load_flags & 3) == 3 &&
          ext.size() == 4 && ext.starts_with(".3") &&
          (ext[2] == 'd' || ext[2] == 'D') && (ext[3] == 's' || ext[3] == 'S');
      visit(resolved.file, child, depth + 1, r.partition, {}, reset_children,
            studio_child, resolved.blocks);
      const auto &child_root = out.nodes[child].root_overrides;
      // A loaded native model contributes to the SceneSet count even if
      // its converted root byte is unavailable. Only a fresh multi-model
      // partition is independent of that byte. Never invent a child root.
      bool native_slot = false;
      if (nwf->references.size() == 1)
        root = child_root;
      auto csid = out.nodes[child].source;
      if (csid != none) {
        const auto &cs = out.sources[csid];
        try {
          if (cs.scene) {
            size_t placed_models = 0;
            for (Id j = child + 1; j < out.nodes.size(); ++j)
              if (out.nodes[j].parent == child && out.nodes[j].model != none) {
                const auto model_id = out.nodes[j].model;
                require(model_id < cs.scene->models.size(),
                        "reference model outside source scene");
                const auto &m = cs.scene->models[model_id];
                out.nodes[j].to_parent =
                    reference_placement_matrix(m, r, nwf->linear_units);
                auto base = base_attribute(m);
                bool old_orientation = base && base->type == 39 &&
                                       !base->integers.empty() &&
                                       base->integers[0] != 0;
                out.nodes[j].orientation_changed =
                    old_orientation != (r.orientation_flag != 0);
                ++placed_models;
              }
            require(placed_models != 0, "reference has no model partition");
          } else if (cs.rfa) {
            native_slot = r.plugin == "LcNwcLoaderPlugin:lcldrevit" &&
                          r.partition.empty() && (r.load_flags & 2) &&
                          !(r.load_flags & ~3u) && !r.orientation_flag &&
                          cs.rfa->diagnostics.empty() &&
                          !cs.rfa->partitions.empty() &&
                          !cs.rfa->partitions.front().documents.empty();
            out.nodes[child].placement_supported = false;
            missing(r.name + ": RFA records without converted NWC partition");
          } else if (cs.fbx) {
            require(r.plugin == "LcNwcLoaderPlugin:lcldfbx" &&
                        r.partition.empty(),
                    "unverified FBX loader or partition");
            const auto units = fbx_loader_units(cs.fbx->centimeters_per_unit);
            auto &occ = out.nodes[child];
            occ.to_parent = detail::reference_placement_matrix(
                units.linear_units, identity(), r, nwf->linear_units);
            occ.orientation_changed = r.orientation_flag != 0;
            native_slot = true;
            if (units.fallback)
              out.warnings.push_back(
                  r.name +
                  ": FBX loader uses centimetres for a nonstandard scale");
          } else if (cs.rcs || cs.rcp) {
            require(r.plugin == "LcNwcLoaderPlugin:lcldrc" &&
                        r.partition.empty(),
                    "unverified cloud loader or partition");
            // SceneSet places the metric source. RCP registration is per scan
            // and is validated separately by project_scan_world_matrix.
            if (cs.rcs)
              (void)rcs_scan_matrix(cs.rcs->index().header);
            auto &occ = out.nodes[child];
            occ.to_parent = detail::reference_placement_matrix(
                0, identity(), r, nwf->linear_units);
            occ.orientation_changed = r.orientation_flag != 0;
            native_slot = bool(cs.rcs);
            if (cs.rcp) {
              const auto scans = cs.rcp->external_rcs_files();
              native_slot = !scans.empty() &&
                            std::all_of(scans.begin(), scans.end(), [](auto &s) {
                              return s.status == RcpExternalRcsStatus::loaded &&
                                     s.scan_guid_matches != false;
                            });
            }
          } else {
            require(bool(cs.nwf), "referenced file has no parsed scene");
            // Saved directions are a model-only override. The transform hint
            // does not apply a second rotation to the metric geometry.
            out.nodes[child].to_parent =
                detail::reference_placement_matrix(
                    cs.nwf->linear_units, identity(), r, nwf->linear_units);
            out.nodes[child].orientation_changed = r.orientation_flag != 0;
          }
        } catch (const Error &e) {
          out.nodes[child].placement_supported = false;
          missing(r.name + ": " + e.what());
        }
      }
      roots_available &= child_root.partition_node != none ||
                         (native_slot && nwf->references.size() > 1 &&
                          out.nodes[child].status == "loaded");
    }
    // An incomplete list must not silently become a single-child alias.
    if (roots_available)
      set_root(out.nodes[node], root, out.nodes[node].legacy_override_patch);
    else if (out.nodes[node].legacy_override_patch)
      missing("unresolved nested NWF override target: " + utf8(file));
    bind(node, out.nodes.size(), ancestor_snapshot);
  }
#include "light_resources.inc"
  void add_inline_file(Id sid, Id mid, ModelRecord record, Id block,
                       PresenterResourceOwnerKind kind, Id entity, Id slot,
                       Id argument, std::string_view name, std::string_view raw,
                       bool null, std::span<const Id> bindings) {
    require(out.inline_presenter_resources.size() <
                std::min<uint64_t>(options.reader.max_objects, none),
            "inline Presenter resource limit");
    require(bindings.size() <= options.reader.max_objects - inline_bindings,
            "inline Presenter binding limit");
    inline_bindings += bindings.size();
    for (auto text : {name, raw}) {
      require(text.size() <= options.reader.max_decoded_chunk - inline_text_bytes,
              "inline Presenter text limit");
      inline_text_bytes += text.size();
    }
    auto &file = out.inline_presenter_resources.emplace_back();
    file.source = sid;
    file.model = mid;
    file.record = record;
    file.block = block;
    file.owner_kind = kind;
    file.entity = entity;
    file.slot = slot;
    file.argument = argument;
    file.shader_name = name;
    file.raw_path = raw;
    file.null_path = null;
    file.binding_records.assign(bindings.begin(), bindings.end());
    auto lookup = file.raw_path;
    if (lookup.starts_with("nwd:.#"))
      lookup.replace(0, 6, "nwd:");
    file.reference = file_reference(sid, lookup, 4, null);
    file.status = file.reference->status;
    if (options.load_textures) {
      if (failed_inline_images.contains(file.reference.get())) {
        file.status = "resource_read_error";
        return;
      }
      try {
        file.bytes = reference_bytes(*file.reference);
      } catch (const std::exception &e) {
        failed_inline_images.insert(file.reference.get());
        file.status = "resource_read_error";
        out.warnings.push_back("inline Presenter resource read failed: " +
                               file.raw_path + ": " + e.what());
      }
    }
  }
  uint64_t inline_bindings = 0, inline_text_bytes = 0;
  std::set<const ProjectFileReference *> failed_inline_images;
  void attribute_files(Id sid, Id mid, ModelRecord record,
                       const ObjectGraph &g) {
    const auto &a = g.objects.at(record.object);
    require(a.type == 97 || a.type == 98, "Presenter attribute resource owner");
    using K = PresenterResourceOwnerKind;
    for (const auto &shader : a.shaders) {
      require(shader.arguments.size() < none, "Presenter shader argument limit");
      for (Id i = 0; i < shader.arguments.size(); ++i) {
        const auto &arg = shader.arguments[i];
        if (arg.value.tag != 10 || resolve_string(g, arg.name) != "file name")
          continue;
        add_inline_file(sid, mid, record, none,
                        a.type == 97 ? K::material : K::texture_binding, none,
                        a.type == 97 ? shader.slot : none, i,
                        resolve_string(g, shader.name),
                        resolve_string(g, arg.value.string),
                        arg.value.string == none, {});
      }
    }
  }
  void legacy_files(Id sid, Id block, Id mid, PresenterResourceOwnerKind kind,
                    Id entity, const std::optional<LegacyShader> &shader,
                    Id slot = none, std::span<const Id> bindings = {}) {
    if (!shader)
      return;
    require(shader->arguments.size() < none, "legacy shader argument limit");
    for (Id i = 0; i < shader->arguments.size(); ++i) {
      const auto &arg = shader->arguments[i];
      if (arg.type == 10 && arg.name == "file name")
        add_inline_file(sid, mid, {}, block, kind, entity, slot, i, shader->name,
                        std::get<std::string>(arg.value), arg.null_string, bindings);
    }
  }
  void presenter_resources() {
    auto collect = [&](Id sid, Id block, Id model_id,
                       std::span<const LightWorksArchive> archives,
                       PresenterResourceOwnerKind owner_kind, Id entity_id,
                       Id archive_id, std::vector<Id> binding_records) {
      if (archive_id == none)
        return;
      require(archive_id < archives.size(),
              "Presenter resource archive outside product block");
      const auto &archive = archives[archive_id];
      for (Id object_id = 0; object_id < archive.objects.size(); ++object_id) {
        const auto &object = archive.objects[object_id];
        auto add = [&](Id name_id, std::string_view property_name,
                       const LightWorksField &value_field, const std::string &raw_path) {
          require(out.presenter_resources.size() < options.reader.max_objects,
                  "Presenter resource record limit");
          PresenterResourceReference result;
          result.source = sid;
          result.model = model_id;
          result.block = block;
          result.entity = entity_id;
          result.archive = archive_id;
          result.object = object_id;
          result.owner_kind = owner_kind;
          result.binding_records = binding_records;
          result.object_type = object.type;
          result.name_field = name_id;
          result.value_field = value_field.id;
          result.property_name = property_name;
          result.raw_path = raw_path;
          result.lookup_path = result.raw_path;
          // This exact legacy spelling is present in the 2014 Presenter
          // sample; its resource-directory identity omits the ".#" marker.
          if (result.lookup_path.starts_with("nwd:.#"))
            result.lookup_path.replace(0, 6, "nwd:");
          result.reference = file_reference(sid, result.lookup_path, 2);
          result.status = result.reference->status;
          if (options.load_textures) {
            try {
              result.bytes = reference_bytes(*result.reference);
            } catch (const std::exception &e) {
              result.status = "resource_read_error";
              out.warnings.push_back(
                  "Presenter resource read failed: " + result.raw_path +
                  ": " + e.what());
            }
          }
          out.presenter_resources.push_back(std::move(result));
        };
        for (const auto &field : object.fields) {
          const auto *name = std::get_if<std::string>(&field.value);
          if (!name)
            continue;
          if (object.type == 1507431 && field.id == 2 &&
              field.type == 10 && field.name == "filename") {
            add(none, field.name, field, *name);
            continue;
          }
          if (field.name != "name" || *name != "file name")
            continue;
          for (const auto &value : object.fields)
            if (value.name == "value")
              if (const auto *path = std::get_if<std::string>(&value.value))
                add(field.id, *name, value, *path);
        }
      }
    };
    for (Id sid = 0; sid < out.sources.size(); ++sid) {
      const auto &source = out.sources[sid];
      if (!source.products)
        continue;
      for (Id block_id = 0; block_id < source.products->blocks.size();
           ++block_id) {
        const auto &inactive = inactive_products[sid];
        if (!inactive.empty() && inactive[block_id])
          continue;
        const auto &block = source.products->blocks[block_id];
        if (block.status == ProductStatus::failed ||
            block.status == ProductStatus::not_handled)
          continue;
        if (const auto *presenter = std::get_if<PresenterData>(&block.value)) {
          legacy_files(sid, block_id, presenter->model,
                       PresenterResourceOwnerKind::background, none,
                       presenter->background.legacy_shader);
          collect(sid, block_id, presenter->model, presenter->archives,
                  PresenterResourceOwnerKind::background, none,
                  presenter->background.archive, {});
          std::vector<std::vector<Id>> material_bindings(
              presenter->materials.size());
          for (Id binding = 0; binding < presenter->material_bindings.size();
               ++binding) {
            const auto material = presenter->material_bindings[binding].material;
            if (material < material_bindings.size())
              material_bindings[material].push_back(binding);
          }
          for (Id material_id = 0; material_id < presenter->materials.size();
               ++material_id) {
            const auto &material = presenter->materials[material_id];
            const auto &slots = material.legacy_material_shaders;
            for (Id slot = 0; slot < slots.size(); ++slot)
              legacy_files(sid, block_id, presenter->model,
                           PresenterResourceOwnerKind::material, material_id,
                           slots[slot], slot, material_bindings[material_id]);
            collect(sid, block_id, presenter->model, presenter->archives,
                    PresenterResourceOwnerKind::material, material_id,
                    material.archive, std::move(material_bindings[material_id]));
          }
          for (Id texture_id = 0;
               texture_id < presenter->texture_bindings.size(); ++texture_id) {
            const auto &binding = presenter->texture_bindings[texture_id];
            if (!binding.entity)
              continue;
            legacy_files(sid, block_id, presenter->model,
                         PresenterResourceOwnerKind::texture_binding, texture_id,
                         binding.entity->legacy_shader, none, {&texture_id, 1});
            collect(sid, block_id, presenter->model, presenter->archives,
                    PresenterResourceOwnerKind::texture_binding, texture_id,
                    binding.entity->archive, {texture_id});
          }
        } else if (const auto *lights =
                       std::get_if<PresenterLights>(&block.value)) {
          for (Id light_id = 0; light_id < lights->lights.size(); ++light_id) {
            const auto &light = lights->lights[light_id];
            legacy_files(sid, block_id, none, PresenterResourceOwnerKind::light,
                         light_id, light.legacy_shader);
            collect(sid, block_id, none, lights->archives,
                    PresenterResourceOwnerKind::light, light_id, light.archive,
                    {});
          }
        } else if (const auto *fg = std::get_if<PresenterForeground>(&block.value)) {
          legacy_files(sid, block_id, none, PresenterResourceOwnerKind::foreground,
                       none, fg->foreground.legacy_shader);
          collect(sid, block_id, none, fg->archives, PresenterResourceOwnerKind::foreground,
                  none, fg->foreground.archive, {});
        } else if (const auto *env = std::get_if<PresenterEnvironment>(&block.value)) {
          collect(sid, block_id, none, {&env->archive, 1},
                  PresenterResourceOwnerKind::environment, none, 0, {});
        } else if (const auto *rpc = std::get_if<PresenterRpcData>(&block.value)) {
          for (Id i = 0; i < rpc->entities.size(); ++i)
            collect(sid, block_id, none, rpc->archives, PresenterResourceOwnerKind::rpc,
                    i, rpc->entities[i].archive, {});
        } else if (const auto *style = std::get_if<RenderStyleData>(&block.value);
                   style) {
          legacy_files(sid, block_id, none, PresenterResourceOwnerKind::render_style,
                       none, style->legacy_shader);
          if (!style->entity)
            continue;
          collect(sid, block_id, none, {&*style->entity, 1},
                  PresenterResourceOwnerKind::render_style, none, 0, {});
        }
      }
    }
  }
  void textures() {
    using AssetKey = std::tuple<Id, Id, Id>;
    std::set<AssetKey> active_assets;
    for (Id node = 0; node < out.nodes.size(); ++node) {
      const auto &n = out.nodes[node];
      if (n.model == none)
        continue;
      const auto &m = model(node);
      auto it = overrides.lower_bound({node, 0});
      for (Id i = 0; i < m.instances.size(); ++i) {
        ProjectAppearanceStack stack{{n.source, n.model,
                                      m.instances[i].appearance}, {}};
        if (it != overrides.end() && it->first == std::pair{node, i}) {
          stack.overrides = it->second;
          ++it;
        }
        const auto selected = resolve_appearance(out, node, i, stack);
        if (selected.appearance == none)
          continue;
        const auto &arena = appearance_arena(out, selected);
        const auto asset = arena.appearances.at(selected.appearance).asset;
        if (asset != none)
          active_assets.emplace(selected.source, selected.model, asset);
      }
    }
    std::map<const ObjectGraph *, ProteinGraphIndex> protein_indices;
    ExternalReferenceTable empty_table;
    ExternalReferenceIndex empty_xrefs(empty_table);
    auto collect = [&](Id sid, Id mid, const Model &arena) {
      auto &s = out.sources.at(sid);
      for (Id aid = 0; aid < arena.assets.size(); ++aid) {
        const auto &a = arena.assets[aid];
        bool active = active_assets.contains({sid, mid, aid});
        if (a.protein) {
          try {
            const auto &ref = *a.protein;
            require(ref.record_graph || ref.graph < arena.graphs.size(),
                    "Protein asset graph outside model");
            const auto &graph =
                ref.record_graph ? *ref.record_graph : arena.graphs[ref.graph];
            auto found = protein_indices.find(&graph);
            if (found == protein_indices.end())
              found = protein_indices
                          .try_emplace(&graph, graph,
                                       ref.record_graph ? 0 : ref.graph)
                          .first;
            const auto &index = found->second;
            auto &context = file_context(s.path, s.embedded_blocks);
            const auto &xrefs = context.xrefs ? *context.xrefs : empty_xrefs;
            for (const auto reachable : index.reachable(ref.object))
              for (const auto &slot : index.uris(reachable.object)) {
                require(out.textures.size() < options.reader.max_objects,
                        "Protein texture record limit");
                const auto uri = xrefs.resolve_protein_uri(
                    index, slot.owner, slot.property, slot.ordinal,
                    options.protein_protocols, options.protein_url_generation);
                TextureFile t;
                t.source = sid;
                t.model = mid;
                t.asset = aid;
                t.protein_uri = slot;
                t.enabled_path = reachable.enabled_path;
                t.active = active && reachable.enabled_path;
                if (slot.string != none)
                  t.alias = graph.strings[slot.string];
                t.requested_path = t.alias;
                if (uri.embedded) {
                  t.status = "embedded";
                  if (ref.record_graph)
                    t.bytes = {ref.record_graph, &uri.embedded->bytes};
                  else if (s.scene)
                    t.bytes = {s.scene, &uri.embedded->bytes};
                  else
                    t.bytes = {s.nwf, &uri.embedded->bytes};
                } else {
                  t.reference = file_reference(sid, t.requested_path, 3,
                                               slot.string == none, &uri);
                  t.status = t.reference->status;
                  t.resolved_path = t.reference->file;
                  try {
                    t.bytes = reference_bytes(*t.reference);
                  } catch (const std::exception &e) {
                    t.status = "resource_read_error";
                    if (t.active)
                      missing("Protein resource read failed: " +
                              t.requested_path + ": " + e.what());
                  }
                  if (!t.bytes && t.active)
                    missing("Protein URI " + t.status + ": " +
                            t.requested_path);
                }
                out.textures.push_back(std::move(t));
              }
          } catch (const Error &e) {
            if (active)
              missing(e.what());
            // Inactive graph failures must also remain inspectable.
            else
              out.warnings.push_back(std::string("inactive Protein asset: ") +
                                     e.what());
          }
          continue;
        }
        AssetGraph graph;
        try {
          if (!a.json.empty())
            graph = asset_graph(a, options.reader.max_objects);
        } catch (const Error &e) {
          if (active)
            missing(e.what());
          else
            out.warnings.push_back(std::string("inactive JSON asset: ") +
                                   e.what());
        }
        const size_t first = out.textures.size();
        append_asset_textures(out, sid, mid, aid, a, graph, active,
                              options.reader.max_objects);
        for (auto &t : std::span(out.textures).subspan(first)) {
          if (t.embedded_file != none) {
            const auto &bytes = a.embedded_files[t.embedded_file].bytes;
            if (s.scene)
              t.bytes = {s.scene, &bytes};
            else
              t.bytes = {s.nwf, &bytes};
            continue;
          }
          const auto &requested = t.requested_path;
          if (t.status == "ambiguous_embedded") {
            const auto msg = "ambiguous embedded texture: " + t.alias +
                             " (" + requested + ")";
            if (t.active && !t.thumbnail)
              missing(msg);
            else
              out.warnings.push_back(msg);
            continue;
          }
          t.reference =
              file_reference(sid, requested, t.asset_file == none ? 2u : 1u);
          t.status = t.reference->status;
          t.resolved_path = t.reference->file;
          try {
            t.bytes = reference_bytes(*t.reference);
          } catch (const std::exception &e) {
            t.status = "resource_read_error";
            if (t.active && !t.thumbnail)
              missing("texture resource read failed: " + requested + ": " +
                      e.what());
          }
          if (!t.bytes && t.active && !t.thumbnail)
            missing("texture " + t.status + ": " + requested);
        }
      }
    };
    for (Id sid = 0; sid < out.sources.size(); ++sid) {
      const auto &s = out.sources[sid];
      if (s.nwf)
        collect(sid, none, s.nwf->appearance_values);
      else if (s.scene)
        for (Id mid = 0; mid < s.scene->models.size(); ++mid)
          collect(sid, mid, s.scene->models[mid]);
    }
  }

public:
  explicit Loader(ProjectOptions o) : options(std::move(o)) {
    require(options.reader.metadata, "project import requires metadata");
    if (options.load_textures)
      options.reader.resources = true;
  }
  Project run(const std::filesystem::path &input) {
    ProjectNode root;
    root.name = utf8(input.filename());
    out.nodes.push_back(root);
    std::error_code ec;
    auto f = std::filesystem::canonical(input, ec);
    if (ec) {
      out.nodes[0].status = "missing";
      missing("input missing: " + utf8(input));
      return std::move(out);
    }
    visit(f, 0, 0, {}, options.nwf_context_namespace);
    prepare_appearance_resets();
    model_resources();
    if (options.reader.products)
      presenter_resources();
    if (options.load_textures)
      textures();
    if (options.load_light_resources)
      light_resources();
    out.appearance_override_layers.reserve(appearance_layers);
    for (const auto &entry : overrides) {
      const auto &layers = entry.second;
      for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
        const auto a = it->appearance;
        if (appearance_arena(out, a).appearances.at(a.appearance).flags & 1) {
          out.appearance_overrides.push_back(*it);
          break;
        }
      }
      out.appearance_override_layers.insert(out.appearance_override_layers.end(),
                                            layers.begin(), layers.end());
    }
    for (const auto &[key, value] : transform_overrides) {
      const auto [owner, node, instance] = key;
      out.transform_overrides.push_back({owner, node, instance, value});
    }
    std::sort(out.nwf_path_tables.begin(), out.nwf_path_tables.end(),
              [](const auto &a, const auto &b) { return a.owner < b.owner; });
    std::sort(out.nwf_local_path_tables.begin(), out.nwf_local_path_tables.end(),
              [](const auto &a, const auto &b) {
                return std::tie(a.owner, a.domain, a.record) <
                       std::tie(b.owner, b.domain, b.record);
              });
    std::sort(out.saved_path_bindings.begin(), out.saved_path_bindings.end(),
              [](const auto &a, const auto &b) {
                return std::tie(a.owner, a.block, a.path_link) <
                       std::tie(b.owner, b.block, b.path_link);
              });
    return std::move(out);
  }
};
} // namespace
std::optional<uint8_t> project_root_overrides(const Project &p, Id occurrence,
                                               NwfOverrideProfile profile) {
  detail::require(occurrence < p.nodes.size(), "root occurrence outside project");
  detail::require(profile == NwfOverrideProfile::native2013 ||
                      profile == NwfOverrideProfile::native2017 ||
                      profile == NwfOverrideProfile::native2026,
                  "unknown NWF override profile");
  const auto partition = p.nodes[occurrence].root_overrides.partition_node;
  if (partition == none)
    return {};
  detail::require(partition < p.nodes.size(), "root partition outside project");
  for (;;) {
    const auto parent = p.nodes[occurrence].parent;
    if (parent == none)
      break;
    detail::require(parent < occurrence, "invalid root occurrence parent");
    if (p.nodes[parent].root_overrides.partition_node != partition)
      break;
    occurrence = parent;
  }
  const auto &state = p.nodes[occurrence].root_overrides;
  return profile == NwfOverrideProfile::native2013 ? state.applied_2013
                                                   : state.original;
}
Project load_project(const std::filesystem::path &path,
                     ProjectOptions options) {
  return Loader(std::move(options)).run(path);
}
const StudioShape *StudioData::shape_at(Id path) const noexcept {
  auto it = std::lower_bound(shapes.begin(), shapes.end(), path,
                             [](const StudioShape &shape, Id key) {
                               return shape.path < key;
                             });
  return it != shapes.end() && it->path == path ? &*it : nullptr;
}
std::vector<LogicalPathBounds> logical_bounds(const Model &model,
                                               const ModelIndex &index) {
  return build_logical_bounds(model, index, identity());
}
const NwfPathTable *nwf_path_table(const Project &p, Id owner) {
  const auto &tables = p.nwf_path_tables;
  const auto it = std::lower_bound(tables.begin(), tables.end(), owner,
      [](const auto &table, Id key) { return table.owner < key; });
  return it != tables.end() && it->owner == owner ? &*it : nullptr;
}
const NwfPathTable *nwf_path_table(const Project &p, Id owner,
                                   NwfPathDomain domain, Id record) {
  if (domain == NwfPathDomain::global)
    return record == none ? nwf_path_table(p, owner) : nullptr;
  const auto &tables = p.nwf_local_path_tables;
  auto key = std::tie(owner, domain, record);
  const auto it = std::lower_bound(tables.begin(), tables.end(), key,
      [](const auto &t, const auto &k) {
        return std::tie(t.owner, t.domain, t.record) < k;
      });
  return it != tables.end() && std::tie(it->owner, it->domain, it->record) == key
             ? &*it : nullptr;
}
NwfPartitionName compare_nwf_partition_names(std::string_view a,
                                              std::string_view b,
                                              PathLinkProfile profile) {
  using Name = NwfPartitionName;
  if (a == b)
    return Name::exact;
  if (profile != PathLinkProfile::manage_2026)
    return Name::mismatch;
  // The native wide character test depends on the active locale.
  // Only classify the portable three-letter subset here.
  auto suffix = [](std::string_view s) -> std::optional<bool> {
    const auto dot = s.rfind('.');
    if (dot == s.npos || !dot)
      return false;
    const auto tail = s.substr(dot + 1);
    if (tail.size() < 3 || tail.size() > 9)
      return false;
    for (unsigned char c : tail)
      if (c >= 128)
        return {};
    return tail.size() == 3 && std::all_of(tail.begin(), tail.end(), [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    });
  };
  const auto left = suffix(a), right = suffix(b);
  if (!left || !right)
    return Name::unknown;
  if (*left == *right)
    return Name::bypassed;
  if (*left)
    a.remove_suffix(4);
  else
    b.remove_suffix(4);
  return a == b ? Name::suffix : Name::mismatch;
}
uint8_t single_path_state(uint8_t state, PathLinkProfile profile, uint32_t mode) {
  const bool legacy = profile == PathLinkProfile::freedom_2013;
  detail::require(state <= (legacy ? 5 : 6), "invalid path match state");
  return !legacy && state == 5 && (mode & 1) ? 6 : state;
}
namespace {
template <class Lookup>
PathLinkSelection filter_path_slots(size_t count, PathLinkProfile profile,
                                    uint32_t mode, Lookup lookup) {
  const bool legacy = profile == PathLinkProfile::freedom_2013;
  const uint8_t missing = legacy ? 5 : 6;
  PathLinkSelection result;
  for (size_t i = 0; i < count; ++i) {
    const auto state = single_path_state(lookup(i), profile, mode);
    if (state == missing || (legacy && state == 4 && (mode & 2)))
      continue;
    result.state = std::max(result.state, state);
    result.slots.push_back(i);
  }
  if (result.slots.size() != count)
    result.state = result.slots.empty() ? missing : missing - 1;
  return result;
}
} // namespace
PathLinkSelection filter_path_states(std::span<const uint8_t> states,
                                     PathLinkProfile profile, uint32_t mode) {
  return filter_path_slots(states.size(), profile, mode,
                           [&](size_t i) { return states[i]; });
}
PathLinkSelection NwfPathTable::filter(std::span<const Id> ids, uint32_t mode) const {
  return filter_path_slots(ids.size(), profile, mode,
                           [&](size_t i) { return state(ids[i]); });
}
const SavedPathBinding *saved_path_binding(const Project &project, Id owner,
                                           Id block, Id path_link) {
  auto key = std::tuple{owner, block, path_link};
  auto it = std::lower_bound(
      project.saved_path_bindings.begin(), project.saved_path_bindings.end(),
      key, [](const auto &entry, const auto &key) {
        return std::tie(entry.owner, entry.block, entry.path_link) < key;
      });
  if (it == project.saved_path_bindings.end() ||
      std::tie(it->owner, it->block, it->path_link) != key)
    return nullptr;
  return &*it;
}
Matrix nwf_transform_matrix(const NwfTransformOverride &t) {
  const size_t count = !t.flags           ? 0
                       : (t.flags & 32)   ? 16
                       : !(t.flags & ~7u) ? 9
                       : t.flags == 16    ? 3
                                          : 12;
  detail::require(t.values.size() == count, "NWF transform payload size");
  for (double v : t.values)
    detail::require(std::isfinite(v), "nonfinite NWF transform");
  if (count == 12)
    return affine(t.values);
  auto matrix = identity();
  if (count == 16)
    std::copy(t.values.begin(), t.values.end(), matrix.begin());
  else if (count == 9)
    for (unsigned col = 0; col < 3; ++col)
      for (unsigned row = 0; row < 3; ++row)
        matrix[col * 4 + row] = t.values[col * 3 + row];
  else if (count == 3)
    for (unsigned i = 0; i < 3; ++i)
      matrix[12 + i] = t.values[i];
  return matrix;
}
double detail::grid_unit_meters(uint32_t units) { return unit(units); }
std::optional<Matrix> detail::rfa_file_frame(const Model &m, Id path) {
  const auto *file = base_attribute(m, path);
  if (!file || file->type != 39)
    return {};
  return multiply(attribute_matrix(base_attribute(m)), attribute_matrix(file));
}
namespace {
void check_fragment_matrix(const Matrix &m) {
  for (double v : m)
    detail::require(std::isfinite(v), "nonfinite fragment matrix");
}
FragmentMatrix compose_frames(const FragmentMatrix &outer,
                              const FragmentMatrix &inner) {
  auto matrix = multiply(outer.matrix, inner.matrix);
  check_fragment_matrix(matrix);
  return {matrix, outer.reverses != inner.reverses};
}
FragmentMatrix inverse_frame(const FragmentMatrix &f) {
  return {inverse(f.matrix), f.reverses};
}
FragmentMatrix auxiliary_frame(const AuxiliaryTransform &a) {
  if (a.type == 0)
    return {affine(a.values), a.orientation};
  detail::require(a.type == 1 || a.type == 2, "unknown auxiliary transform");
  Transform t;
  t.type = a.type == 1 ? 14 : 15;
  std::copy_n(a.values.begin(), a.type == 1 ? 3 : 7, t.values.begin());
  auto matrix = detail::run_matrix(t);
  check_fragment_matrix(matrix);
  return {matrix, false};
}
} // namespace

#include "fragment_updates.inc"

FragmentFrameIndex::FragmentFrameIndex(const Model &m, uint64_t max_paths,
                                       uint64_t max_frames)
    : model_(&m) {
  detail::require(m.paths.size() <= max_paths && m.paths.size() < none,
                  "fragment path count limit");
  paths_.resize(m.paths.size());
  frames_.push_back({identity(), false});
  for (Id id = 0; id < paths_.size(); ++id) {
    const Id parent = m.paths[id].parent;
    detail::require(id ? parent < id : parent == none,
                    "invalid fragment path ancestry");
    auto &entry = paths_[id];
    const Id inherited = id ? paths_[parent].frame : 0;
    // A hierarchy alias cannot supply the missing partition's transform.
    if (!id && m.missing_partition())
      continue;
    FragmentMatrix full;
    try {
      const auto *o = base_attribute(m, id, &entry.attribute);
      if (inherited == none)
        continue;
      if (!o || o->type == 38) {
        entry.frame = inherited;
        continue;
      }
      if (o->type == 39 && o->integers.empty())
        continue;
      const bool reverses = o->type == 39 && o->integers.front() != 0;
      full = compose_frames(frames_[inherited], {attribute_matrix(o), reverses});
    } catch (const Error &) {
      // An unavailable attribute page or invalid frame affects this branch
      // only. Direct geometry, run and explicit auxiliary queries still work.
      continue;
    }
    detail::require(frames_.size() - 1 < max_frames && frames_.size() < none,
                    "fragment frame count limit");
    entry.frame = static_cast<Id>(frames_.size());
    frames_.push_back(full);
  }
}
Reference FragmentFrameIndex::attribute(Id path) const {
  detail::require(path < paths_.size(), "fragment path outside hierarchy");
  return paths_[path].attribute;
}
const FragmentMatrix &FragmentFrameIndex::path_matrix(Id path) const {
  detail::require(path < paths_.size() && paths_[path].frame != none,
                  "fragment path frame unavailable");
  return frames_[paths_[path].frame];
}
FragmentMatrix FragmentFrameIndex::between(Id instance, FragmentSpace from,
                                            FragmentSpace to) const {
  using S = FragmentSpace;
  const auto &m = *model_;
  detail::require(instance < m.instances.size(), "fragment instance outside model");
  detail::require(from <= S::world && to <= S::world,
                  "unknown fragment coordinate space");
  if (from > to)
    return inverse_frame(between(instance, to, from));
  const FragmentMatrix unit{identity(), false};
  if (from == to || from == S::model)
    return unit;
  const auto &item = m.instances[instance];
  const auto flags = fragment_flags(m, item);
  auto run = [&] {
    auto matrix = world_matrix(m, item);
    check_fragment_matrix(matrix);
    return FragmentMatrix{matrix, flags.transform_reverses()};
  };
  // Both destinations use the stored run directly from geometry. Other
  // shortcuts remove just the origin, even with no path attributes.
  const bool final = to >= S::model;
  if (final && from == S::geometry)
    return run();
  auto origin = [&] {
    detail::require(item.geometry_reference < m.geometry_references.size(),
                    "missing fragment geometry reference");
    auto out = unit;
    const auto &v = m.geometry_references[item.geometry_reference].origin;
    std::copy(v.begin(), v.end(), out.matrix.begin() + 12);
    check_fragment_matrix(out.matrix);
    return out;
  };
  auto displaced = [&] {
    const auto t = run();
    const auto &a = t.matrix;
    detail::require(a[3] == 0 && a[7] == 0 && a[11] == 0 && a[15] == 1,
                    "projective fragment decomposition");
    auto g = origin();
    for (unsigned i = 12; i < 15; ++i)
      g.matrix[i] = -g.matrix[i];
    return compose_frames(t, g);
  };
  if (final && (from == S::origin ||
                (from == S::fragment && !flags.fragment_internal()) ||
                (from == S::item && !flags.has_internal_frame())))
    return displaced();
  if (final && from == S::item)
    return path_matrix(item.path);

  // In column notation I * F = inverse(P) * T * inverse(G). When both
  // internal flags are present F is stored explicitly, so only I needs
  // its inverse. Do not treat the serialized bit 29 as a live override.
  auto internal = [&] {
    return compose_frames(inverse_frame(path_matrix(item.path)), displaced());
  };
  auto aux = [&] {
    detail::require(item.auxiliary_transform < m.auxiliary_transforms.size(),
                    "missing explicit fragment frame");
    return auxiliary_frame(m.auxiliary_transforms[item.auxiliary_transform]);
  };
  auto out = from == S::geometry ? origin() : unit;
  if (to == S::origin)
    return out;
  if (from < S::fragment && to == S::item && flags.has_auxiliary_transform()) {
    // The two auxiliary factors cancel. Check invertibility without
    // multiplying a possibly ill-conditioned matrix back into its inverse.
    (void)inverse_frame(aux());
    return compose_frames(internal(), out);
  }
  if (from < S::fragment && flags.fragment_internal()) {
    const auto f = flags.item_internal() ? aux() : internal();
    out = compose_frames(f, out);
  }
  if (to == S::fragment)
    return out;
  if (flags.item_internal()) {
    auto i = internal();
    if (flags.fragment_internal())
      i = compose_frames(i, inverse_frame(aux()));
    out = compose_frames(i, out);
  }
  return final ? compose_frames(path_matrix(item.path), out) : out;
}

Matrix fragment_partition_placement(const Model &target, Id partition,
                                    const Model &source, uint64_t max_paths) {
  detail::require(
      !target.missing_partition() && !source.missing_partition() &&
          partition < target.paths.size() && target.paths.size() <= max_paths &&
          path_object(target, partition).type == 32 && !source.paths.empty() &&
          path_object(source, 0).type == 32,
      "invalid fragment partition");
  for (Id path = partition; path != none;) {
    Id parent = target.paths[path].parent;
    detail::require(path ? parent < path : parent == none,
                    "invalid fragment partition ancestry");
    path = parent;
  }
  PathFrames frames;
  auto dst = cached_path_frame(target, 0, partition, frames, max_paths);
  auto src = model_base_matrix(source);
  (void)inverse(dst);
  auto inv = inverse(src);
  if (src == dst)
    return identity();
  auto placement = multiply(dst, inv);
  for (double v : placement)
    detail::require(std::isfinite(v), "nonfinite fragment placement");
  return placement;
}
Matrix model_base_matrix(const Model &m) {
  detail::require(!m.missing_partition(), "missing model base partition");
  return attribute_matrix(base_attribute(m));
}
detail::ReferenceUnitTransform
detail::reference_unit_transform(const Model &m, const NwfReference &r,
                                 uint32_t parent_units) {
  require(m.linear_units >= 0, "unknown NWF source units");
  const auto source_units = static_cast<uint32_t>(m.linear_units);
  const auto base = (r.load_flags & 2) ? identity() : model_base_matrix(m);
  return reference_unit_transform(source_units, base, r, parent_units);
}
detail::ReferenceUnitTransform detail::reference_unit_transform(
    uint32_t source_units, const std::array<double, 16> &source_base,
    const NwfReference &r, uint32_t parent_units) {
  (void)unit(source_units);
  (void)unit(parent_units);
  require(r.orientation_flag <= 1, "invalid NWF orientation hint");
  const bool replace_transform = (r.load_flags & 2) != 0;
  const auto input = (r.load_flags & 1) ? r.linear_units : source_units;
  const auto old_input = replace_transform ? r.linear_units : source_units;
  const auto old_output = replace_transform ? parent_units : source_units;
  const double input_scale = unit(input) / unit(old_input);
  const double output_scale = unit(old_output) / unit(parent_units);
  auto matrix = replace_transform ? affine(r.affine) : source_base;
  // Native row-vector ScaleLeft changes the linear rows, not translation;
  // after transposition these are the public matrix's first three columns.
  // Preserve the native order of the two scaling stages.
  if (input != old_input)
    for (unsigned col = 0; col < 3; ++col)
      for (unsigned row = 0; row < 3; ++row)
        matrix[col * 4 + row] *= input_scale;
  if (old_output != parent_units)
    for (unsigned col = 0; col < 4; ++col)
      for (unsigned row = 0; row < 3; ++row)
        matrix[col * 4 + row] *= output_scale;
  for (double v : matrix)
    require(std::isfinite(v), "nonfinite NWF unit-adjusted transform");
  return {matrix, input, parent_units, r.orientation_flag != 0};
}
std::array<double, 16> detail::reference_placement_matrix(
    uint32_t source_units, const std::array<double, 16> &source_base,
    const NwfReference &r, uint32_t parent_units) {
  const double source_scale = unit(source_units);
  (void)unit(parent_units);
  const bool replace_units = (r.load_flags & 1) != 0;
  const bool replace_transform = (r.load_flags & 2) != 0;
  require(r.orientation_flag <= 1, "invalid NWF orientation hint");
  if (!replace_transform &&
      (!replace_units || r.linear_units == source_units))
    return identity();

  auto old = source_base;
  auto next = detail::reference_unit_transform(source_units, source_base, r,
                                               parent_units)
                  .matrix;
  const double output_scale = unit(parent_units);
  for (unsigned col = 0; col < 4; ++col)
    for (unsigned row = 0; row < 3; ++row) {
      old[col * 4 + row] *= source_scale;
      next[col * 4 + row] *= output_scale;
    }
  if (old == next)
    return identity();
  return multiply(next, inverse(old));
}
detail::ReferenceBaseAction
detail::prepare_reference_base_action(const Model &m, const NwfReference &r,
                                      uint32_t parent_units) {
  const auto next = reference_unit_transform(m, r, parent_units);
  return {prepare_model_base_action(model_base_matrix(m), next.matrix,
                                    next.orientation_hint),
          next.input_units, next.output_units};
}
static detail::SceneSetRootOrientation
ensure_front_orientation(const detail::ReferenceOrientation &scene,
                         double tolerance) {
  require(std::isfinite(tolerance) && tolerance >= 0,
          "invalid orientation rotation tolerance");
  SceneSetRootOrientation result{{finite_direction(scene.up),
                                  finite_direction(scene.north),
                                  finite_direction(scene.front)},
                                 false};
  if (scene.front != std::array<double, 3>{})
    return result;
  result.front_generated = true;
  auto &front = result.directions.front;
  front = {0, 0, -1};
  // ComputeFront rotates canonical up +Y onto the stored up, then rotates -Z.
  // North is unrelated. Keep the native strict parallel/antiparallel tests.
  const double dot = scene.up[1];
  if (1 - dot < tolerance || 1 + dot < tolerance)
    return result;
  // +Y cross up. At the antipode, native +Y cross +X is -Z, so its half-turn
  // also leaves front=-Z; that special branch has already returned above.
  const auto axis = normalize_direction({scene.up[2], 0, -scene.up[0]});
  const double sin_half = std::sqrt((1 - dot) * .5);
  const double cos_half = std::sqrt((1 + dot) * .5);
  const double x = axis[0] * sin_half, z = axis[2] * sin_half;
  // The row-vector quaternion matrix has no implicit quaternion normalization.
  // Only its third row is needed to transform canonical front=-Z.
  const double twice_x = x + x;
  front = normalize_direction(
      {-(twice_x * z), twice_x * cos_half, -(1 - twice_x * x)});
  return result;
}
detail::SceneSetRootOrientation
detail::scene_set_root_orientation(const NwfData &scene, double tolerance) {
  return ensure_front_orientation({scene.up, scene.north, scene.front},
                                  tolerance);
}

detail::ReferenceOrientation
detail::model_orientation_from_partition(const ReferenceOrientation &partition,
                                         ReferenceOrientationProfile profile) {
  require(profile == ReferenceOrientationProfile::native2017 ||
              profile == ReferenceOrientationProfile::native2026,
          "unknown reference orientation profile");
  const auto copy = profile == ReferenceOrientationProfile::native2026
                        ? normalize_direction
                        : finite_direction;
  return {copy(partition.up), copy(partition.north), copy(partition.front)};
}

detail::ModelPartitionOrientation
detail::orientation_after_base_action(const ModelPartitionOrientation &before,
                                      const PreparedModelBaseAction &action,
                                      ReferenceOrientationProfile profile) {
  require(profile == ReferenceOrientationProfile::native2017 ||
              profile == ReferenceOrientationProfile::native2026,
          "unknown reference orientation profile");
  require((action.delta.flags & ~23u) == 0 &&
              action.update_required == (action.delta.flags != 0),
          "inconsistent prepared orientation action");
  if (!action.update_required)
    return before; // No copy/normalization, including the model/partition
                   // split.
  const auto transform = [&](const std::array<double, 3> &v) {
    finite_direction(v);
    auto result = v;
    if (action.delta.flags & 7) {
      const auto &delta = action.delta.matrix;
      for (unsigned row = 0; row < 3; ++row)
        result[row] =
            (delta[row] * v[0] + delta[4 + row] * v[1]) + delta[8 + row] * v[2];
    }
    // A translation-only action still constructs UnitVec for each direction.
    return normalize_direction(result);
  };
  const ReferenceOrientation partition{transform(before.partition.up),
                                       transform(before.partition.north),
                                       transform(before.partition.front)};
  return {model_orientation_from_partition(partition, profile), partition};
}

detail::ReferenceOrientation detail::orientation_after_reference_override(
    const ReferenceOrientation &model, const NwfReference &reference,
    ReferenceOrientationProfile profile) {
  require(profile == ReferenceOrientationProfile::native2017 ||
              profile == ReferenceOrientationProfile::native2026,
          "unknown reference orientation profile");
  if (!(reference.load_flags & 4))
    return model;
  return model_orientation_from_partition(
      {reference.up, reference.north, reference.front}, profile);
}

detail::InitialPartitionOrientation detail::initialize_partition_orientation(
    const ReferenceOrientation &partition,
    const std::optional<std::array<double, 3>> &world_up,
    const ReferenceOrientation &scene_set, ReferenceOrientationProfile profile,
    double resolution, double rotation_tolerance) {
  require(profile == ReferenceOrientationProfile::native2017 ||
              profile == ReferenceOrientationProfile::native2026,
          "unknown reference orientation profile");
  require(std::isfinite(resolution) && resolution >= 0 &&
              std::isfinite(resolution * resolution),
          "invalid orientation vector resolution");
  InitialPartitionOrientation out;
  out.directions.partition = partition;
  out.scene_set = scene_set;
  auto &p = out.directions.partition;
  finite_direction(p.up);
  if (p.up == std::array<double, 3>{}) {
    out.up_source =
        world_up ? InitialUpSource::view_world_up : InitialUpSource::default_y;
    p.up =
        world_up ? finite_direction(*world_up) : std::array<double, 3>{0, 1, 0};
  }
  const auto cross = [](const std::array<double, 3> &a,
                        const std::array<double, 3> &b) {
    finite_direction(a);
    finite_direction(b);
    return finite_direction({a[1] * b[2] - a[2] * b[1],
                             a[2] * b[0] - a[0] * b[2],
                             a[0] * b[1] - a[1] * b[0]});
  };
  const auto length2 = [](const std::array<double, 3> &v) {
    const auto square = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    require(std::isfinite(square), "orientation cross length overflow");
    return square;
  };
  const double threshold = resolution * resolution;
  const auto sideways = cross(p.north, p.up);
  if (length2(sideways) > threshold) {
    p.north = normalize_direction(cross(p.up, sideways));
  } else {
    auto fallback = cross(p.up, {1, 0, 0});
    out.north_path = InitialNorthPath::cross_x;
    // The two native comparisons deliberately differ at equality.
    if (length2(fallback) < threshold) {
      fallback = cross(p.up, {0, 1, 0});
      out.north_path = InitialNorthPath::cross_y;
    }
    p.north = normalize_direction(fallback);
  }
  const auto front = ensure_front_orientation(p, rotation_tolerance);
  p.front = front.directions.front;
  out.front_generated = front.front_generated;
  out.directions.model = model_orientation_from_partition(p, profile);
  const std::array<const std::array<double, 3> *, 3> model{
      &out.directions.model.up, &out.directions.model.north,
      &out.directions.model.front};
  const std::array<std::array<double, 3> *, 3> target{
      &out.scene_set.up, &out.scene_set.north, &out.scene_set.front};
  for (unsigned i = 0; i < 3; ++i)
    if (*target[i] == std::array<double, 3>{}) {
      *target[i] = *model[i];
      out.scene_set_filled[i] = true;
    }
  return out;
}

detail::ReferenceOrientation detail::reference_orientation(
    const Model &m, const NwfReference &r, uint32_t parent_units,
    const ReferenceOrientation &source, ReferenceOrientationProfile profile) {
  // A final-field projection may skip the old-base computation if the saved
  // override selects all three directions. It is not a full loading operation.
  if (r.load_flags & 4)
    return orientation_after_reference_override({}, r, profile);
  const auto initial = model_orientation_from_partition(source, profile);
  const auto prepared = prepare_reference_base_action(m, r, parent_units);
  return orientation_after_base_action({initial, source}, prepared.action,
                                       profile)
      .model;
}

Matrix reference_placement_matrix(const Model &m, const NwfReference &r,
                                  uint32_t parent_units) {
  detail::require(m.linear_units >= 0, "unknown NWF source units");
  const auto source_units = static_cast<uint32_t>(m.linear_units);
  (void)unit(parent_units);
  const bool replace_units = (r.load_flags & 1) != 0;
  const bool replace_transform = (r.load_flags & 2) != 0;
  detail::require(r.orientation_flag <= 1, "invalid NWF orientation hint");
  // With the source units still selected, an unselected transform leaves the
  // source model's metric placement unchanged. This fast path also avoids
  // inverting a possibly singular base transform.
  if (!replace_transform &&
      (!replace_units || r.linear_units == source_units))
    return identity();
  // ApplyToPartition chooses either the source base or the reference affine;
  // both are projected through the same source-unit-aware helper.
  return detail::reference_placement_matrix(source_units,
                                            model_base_matrix(m), r,
                                            parent_units);
}
SceneSetRootOrientation nwf_root_orientation(const NwfData &data,
                                            double tolerance) {
  return detail::scene_set_root_orientation(data, tolerance);
}

std::optional<NwfReferenceOrientation>
project_reference_orientation(const Project &project, Id id,
                              ReferenceOrientationProfile profile) {
  using namespace detail;
  require(profile == ReferenceOrientationProfile::native2017 ||
              profile == ReferenceOrientationProfile::native2026,
          "unknown reference orientation profile");
  require(id < project.nodes.size(), "orientation node outside project");
  const auto &node = project.nodes[id];
  const bool nested = node.model == none;
  const Id link = nested ? id : node.parent;
  require(link < project.nodes.size(), "orientation reference outside project");
  const auto &occ = project.nodes[link];
  require(occ.parent < project.nodes.size() && occ.reference != none &&
              occ.source < project.sources.size() && occ.source == node.source &&
              occ.placement_supported && node.placement_supported &&
              occ.status == "loaded" && node.status == "loaded",
          "expected a placed NWF reference or referenced model");
  const auto owner = project.nodes[occ.parent].source;
  require(owner < project.sources.size() && project.sources[owner].nwf,
          "orientation requires parent SceneSet");
  const auto &parent = *project.sources[owner].nwf;
  require(occ.reference < parent.references.size(),
          "orientation reference outside SceneSet");
  const auto &r = parent.references[occ.reference];
  const auto &source = project.sources[node.source];
  NwfReferenceOrientation result{};
  result.profile = profile;
  PreparedModelBaseAction action;
  if (nested) {
    require(bool(source.nwf), "select a model node for a scene reference");
    const auto root = nwf_root_orientation(*source.nwf);
    result.source_partition = root.directions;
    result.source_front_generated = root.front_generated;
    const auto next = reference_unit_transform(source.nwf->linear_units,
                                               identity(), r,
                                               parent.linear_units);
    action = prepare_model_base_action(identity(), next.matrix,
                                       next.orientation_hint);
  } else {
    require(source.scene && node.model < source.scene->models.size(),
            "orientation model outside source");
    const auto &model = source.scene->models[node.model];
    if (source.version < 53)
      return std::nullopt;
    const auto &root = path_object(model, 0);
    if (root.type != 32 || root.numbers.empty())
      return std::nullopt;
    const auto fields = partition_orientation_fields(root, source.version);
    result.source_partition = {fields.up, fields.north,
                               fields.front.value_or(std::array<double, 3>{})};
    action = prepare_reference_base_action(model, r, parent.linear_units).action;
  }
  const auto &partition = result.source_partition;
  result.after_base = orientation_after_base_action(
      {model_orientation_from_partition(partition, profile), partition},
      action, profile);
  result.model_after_override =
      orientation_after_reference_override(result.after_base.model, r, profile);
  result.override_selected = (r.load_flags & 4) != 0;
  result.orientation_hint = action.orientation_hint;
  result.base_action_flags = action.delta.flags;
  return result;
}

InitialPartitionOrientation initialize_nwf_orientation(
    const ReferenceOrientation &partition,
    const std::optional<std::array<double, 3>> &world_up,
    const ReferenceOrientation &scene_set, ReferenceOrientationProfile profile,
    double resolution, double tolerance) {
  return detail::initialize_partition_orientation(partition, world_up, scene_set,
                                                  profile, resolution, tolerance);
}

const Model &appearance_arena(const Project &p, ProjectAppearance a) {
  const auto &s = p.sources.at(a.source);
  if (a.model == none) {
    detail::require(bool(s.nwf), "appearance arena is not NWF");
    return s.nwf->appearance_values;
  }
  detail::require(bool(s.scene), "appearance arena is not scene");
  return s.scene->models.at(a.model);
}
ProjectAppearance loaded_appearance(const Project &p, Id node, Id instance) {
  return resolve_appearance(p, node, instance, appearance_stack(p, node, instance));
}
ProjectAppearance effective_appearance(const Project &p, Id node, Id instance) {
  const auto &n = p.nodes.at(node);
  const auto &source = p.sources.at(n.source);
  detail::require(bool(source.scene) && n.model != none,
                  "project node is not a model");
  const auto &m = source.scene->models.at(n.model);
  detail::require(instance < m.instances.size(), "instance bounds");
  auto it = std::lower_bound(
      p.appearance_overrides.begin(), p.appearance_overrides.end(),
      std::pair{node, instance}, [](const AppliedAppearance &a, const auto &b) {
        return std::pair{a.node, a.instance} < b;
      });
  if (it != p.appearance_overrides.end() && it->node == node &&
      it->instance == instance)
    return it->appearance;
  return {n.source, n.model, m.instances[instance].appearance};
}
ProjectAppearanceStack appearance_stack(const Project &p, Id node,
                                        Id instance) {
  const auto &n = p.nodes.at(node);
  const auto &source = p.sources.at(n.source);
  detail::require(bool(source.scene) && n.model != none,
                  "project node is not a model");
  const auto &m = source.scene->models.at(n.model);
  detail::require(instance < m.instances.size(), "instance bounds");
  const auto first = std::lower_bound(
      p.appearance_override_layers.begin(), p.appearance_override_layers.end(),
      std::pair{node, instance}, [](const AppliedAppearance &a, const auto &b) {
        return std::pair{a.node, a.instance} < b;
      });
  auto last = first;
  while (last != p.appearance_override_layers.end() && last->node == node &&
         last->instance == instance)
    ++last;
  return {{n.source, n.model, m.instances[instance].appearance},
          std::span<const AppliedAppearance>(first, last)};
}
FbxLoaderUnits fbx_loader_units(double centimeters_per_unit) {
  detail::require(std::isfinite(centimeters_per_unit) &&
                      centimeters_per_unit > 0,
                  "invalid FBX unit scale");
  for (uint32_t i = 0; i <= 10; ++i) {
    const double meters = unit(i);
    if (std::abs(centimeters_per_unit - meters * 100) < 1e-6)
      return {i, meters, false};
  }
  return {1, unit(1), true};
}
Matrix project_fbx_world_matrix(const Project &p, Id occurrence, Id fbx_node) {
  const auto &node = p.nodes.at(occurrence);
  const auto &source = p.sources.at(node.source);
  detail::require(source.fbx && node.status == "loaded",
                  "expected loaded FBX occurrence");
  const auto &f = *source.fbx;
  const double meters =
      node.parent == none
          ? f.meters_per_unit
          : fbx_loader_units(f.centimeters_per_unit).meters_per_unit;
  detail::require(meters > 0 && std::isfinite(meters), "invalid FBX units");
  auto mat = f.nodes.at(fbx_node).geometry_to_world;
  for (unsigned col = 0; col < 4; ++col)
    for (unsigned row = 0; row < 3; ++row)
      mat[col * 4 + row] *= meters;
  for (Id id = occurrence; id != none;) {
    const auto &part = p.nodes.at(id);
    detail::require(part.parent == none || part.parent < id,
                    "project parent cycle");
    detail::require(part.placement_supported, "unvalidated FBX placement");
    mat = multiply(part.to_parent, mat);
    id = part.parent;
  }
  for (double v : mat)
    detail::require(std::isfinite(v), "nonfinite FBX placement");
  return mat;
}
Matrix project_world_matrix(const Project &p, Id node, Id instance) {
  const auto &n = p.nodes.at(node);
  const auto &source = p.sources.at(n.source);
  detail::require(bool(source.scene) && n.model != none,
                  "project node is not a model");
  const auto &m = source.scene->models.at(n.model);
  auto mat = world_matrix(m, m.instances.at(instance));
  detail::require(m.meters_per_unit > 0, "unknown model units");
  for (unsigned col = 0; col < 4; ++col)
    for (unsigned row = 0; row < 3; ++row)
      mat[col * 4 + row] *= m.meters_per_unit;
  for (Id id = node; id != none; id = p.nodes.at(id).parent) {
    detail::require(p.nodes[id].parent == none || p.nodes[id].parent < id,
                    "project parent cycle");
    detail::require(p.nodes[id].placement_supported,
                    "unvalidated NWF placement; inspect raw NwfReference");
    const auto key = std::tuple{id, node, instance};
    auto it = std::lower_bound(
        p.transform_overrides.begin(), p.transform_overrides.end(), key,
        [](const AppliedTransform &a, const auto &key) {
          return std::tuple{a.owner, a.node, a.instance} < key;
        });
    if (it != p.transform_overrides.end() &&
        std::tuple{it->owner, it->node, it->instance} == key)
      mat = multiply(it->matrix, mat);
    mat = multiply(p.nodes[id].to_parent, mat);
  }
  return mat;
}

namespace {
using ScanMatrix = std::array<double, 16>;
ScanMatrix scan_checked(const ScanMatrix &m) {
  for (double x : m)
    detail::require(std::isfinite(x), "nonfinite point cloud placement");
  return m;
}
} // namespace

ScanMatrix rcp_registered_matrix(const RcpProjectReader &rcp, Id runtime) {
  const auto &doc = rcp.project();
  const auto records = doc.voxel_tree_runtime();
  const auto files = rcp.external_rcs_files();
  detail::require(runtime < records.size() && runtime < files.size(),
                  "invalid RCP runtime index");
  const auto &f = files[runtime];
  detail::require(f.runtime_index == runtime && f.rcs &&
                      f.scan_guid_matches == true && f.runtime_guid &&
                      *f.runtime_guid != std::array<uint8_t, 16>{},
                  "unverified RCP scan identity");
  const auto &c = doc.coordinates();
  const auto &header = f.rcs->index().header;
  const auto crs = header.coordinate_system();
  detail::require(c.coordinate_system &&
                      *c.coordinate_system == crs.value_or("") &&
                      (crs || !header.coordinate_system_bytes[0]),
                  "unverified RCP coordinate system");
  auto m = rcp_scan_matrix(records[runtime]);
  const auto origin = rcp_geo_reference(c);
  // The loader starts with a zero origin and an identity additional transform.
  // It compares the origin by length, but the global transform entry by entry.
  const double norm2 =
      origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2];
  if (std::sqrt(norm2) >= 1e-6)
    for (unsigned i = 0; i < 3; ++i)
      m[12 + i] -= origin[i];
  const auto global = rcp_global_matrix(c);
  const auto identity = detail::matrix4::identity();
  for (unsigned i = 0; i < 16; ++i)
    if (std::abs(global[i] - identity[i]) >= 1e-5)
      return scan_checked(detail::matrix4::multiply(global, m));
  return scan_checked(m);
}

ScanMatrix project_scan_world_matrix(const Project &p, Id occurrence,
                                     Id runtime) {
  const auto &n = p.nodes.at(occurrence);
  const auto &s = p.sources.at(n.source);
  detail::require(n.status == "loaded", "expected loaded scan occurrence");
  ScanMatrix m;
  if (s.rcs) {
    detail::require(runtime == none, "unexpected runtime for standalone RCS");
    m = rcs_scan_matrix(s.rcs->index().header);
  } else {
    detail::require(s.rcp && runtime != none, "expected RCP scan runtime");
    m = rcp_registered_matrix(*s.rcp, runtime);
  }
  for (Id id = occurrence; id != none;) {
    const auto &part = p.nodes.at(id);
    detail::require(part.parent == none || part.parent < id,
                    "project parent cycle");
    detail::require(part.placement_supported,
                    "unvalidated point cloud placement");
    m = detail::matrix4::multiply(part.to_parent, m);
    id = part.parent;
  }
  return scan_checked(m);
}

ScanMatrix project_vxl_world_matrix(const Project &p, Id model_node,
                                    Id instance, Id file) {
  const auto &n = p.nodes.at(model_node);
  const auto &f = p.external_geometry_files.at(file);
  const auto &source = p.sources.at(n.source);
  detail::require(source.scene && n.model != none && f.source == n.source &&
                      f.model == n.model && f.geometry != none &&
                      f.content_status ==
                          ExternalGeometryFile::ContentStatus::loaded &&
                      f.rcs && f.vxl.status == VxlStatus::resolved &&
                      f.rcs_voxel == f.vxl.voxel,
                  "expected resolved VXL for model");
  const auto &model = source.scene->models.at(n.model);
  const auto &ins = model.instances.at(instance);
  const auto &ref = model.geometry_references.at(ins.geometry_reference);
  detail::require(ref.geometry == f.geometry,
                  "VXL geometry does not match instance");
  const auto &g = model.geometries.at(ref.geometry);
  const auto &index = f.rcs->index();
  detail::require(g.external && g.external.get() == external_descriptor(model, f.record) &&
                      g.external->loader == "lcldrc" &&
                      g.external->format == "VXL" && index.scan_guid &&
                      *index.scan_guid == f.vxl.saved_guid &&
                      *index.scan_guid != std::array<uint8_t, 16>{},
                  "unverified VXL scan");
  auto offset = detail::matrix4::identity();
  const auto &box = index.voxels.at(f.rcs_voxel).primary_bounds;
  for (unsigned i = 0; i < 3; ++i)
    offset[12 + i] = -box[i];
  return scan_checked(detail::matrix4::multiply(
      project_world_matrix(p, model_node, instance), offset));
}
} // namespace nwd
