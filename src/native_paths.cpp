#include "nwd/native_paths.hpp"
#include "nwd/cloud_conversion.hpp"
#include "nwd/rcs_spatial.hpp"
#include "grid_project.hpp"
#include "cloud_paths.hpp"
#include "archive_checksum.hpp"
#include "matrix4.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace nwd {
namespace {
using Guid = std::array<uint8_t, 16>;
struct Budget {
  uint64_t count, bytes;
  void take(size_t n, size_t width) {
    if (n >= none || n > count || n > bytes / width)
      throw Error("native path limit");
    count -= n;
    bytes -= n * width;
  }
};
bool entity_path(const NwfPath &s) {
  return (s.flags & 8) && s.entity && s.entity < none;
}
void append_elements(const RfaData &data, const NwfPath &saved, Id node,
                     std::vector<RfaPathCandidate> &result, Budget &budget) {
  std::optional<bool> guid_match;
  if (saved.guid != Guid{}) {
    if (auto candidate = rfa_element_guid(data, static_cast<Id>(saved.entity)))
      guid_match = *candidate == saved.guid;
  }
  budget.take(data.partitions.size(), 1);
  for (Id j = 0; j < data.partitions.size(); ++j) {
    if (data.partitions[j].documents.empty())
      continue;
    const auto &doc = data.partitions[j].documents.front();
    auto it = std::lower_bound(
        doc.by_id.begin(), doc.by_id.end(), saved.entity,
        [&](Id k, uint64_t key) { return doc.elements[k].id < key; });
    for (; it != doc.by_id.end() && doc.elements[*it].id == saved.entity;
         ++it) {
      budget.take(1, sizeof(RfaPathCandidate));
      result.push_back({node, j, *it, guid_match});
    }
  }
}
const NwfData &context(const ProjectSource &source) {
  if (!source.nwf)
    throw Error("native binding requires a SceneSet owner");
  return *source.nwf;
}
using Prefix = std::optional<detail::ArchiveChecksum>;
Prefix vxl_prefix(std::string_view path) {
  if (path.empty())
    return {};
  detail::ArchiveChecksum sink;
  sink.word(100);
  sink.word(181);
  if (!sink.string("lcldrc") || !sink.string("VXL") || !sink.string(path))
    return {};
  return sink;
}
uint32_t vxl_checksum(detail::ArchiveChecksum sink, Id schema, Id scan,
                      const Guid &guid, Id voxel, uint32_t flags,
                      const std::array<float, 6> &bounds, uint32_t flags2,
                      uint32_t kind) {
  sink.word(schema + 1);
  sink.word(scan);
  sink.append(guid.data(), guid.size());
  sink.word(voxel);
  sink.word(flags);
  sink.append(bounds.data(), bounds.size() * sizeof(float));
  sink.word(flags2);
  sink.word(kind);
  sink.align(8);
  return sink.sum;
}
struct CloudMatrices {
  using Matrix = detail::matrix4::Matrix;
  Budget &budget;
  std::map<std::pair<Id, Id>, std::optional<Matrix>> scans;

  using Key = std::pair<Id, Id>;
  std::map<Key, RcsVoxelOrder> orders, overrides;

  RcsVoxelOrder make_order(const RcsFileIndex &index, RcsRegions regions) {
    budget.take(1, sizeof(RcsVoxelOrder) + 96);
    budget.take(index.voxels.size(), sizeof(RcsVoxelOrder::Entry) + sizeof(Id));
    return rcs_voxel_order(index, regions, index.voxels.size());
  }
  void add_override(const Project &p, Id owner, const NwfScanRegions &item) {
    if (item.node >= p.nodes.size())
      throw Error("unknown region occurrence");
    const auto &node = p.nodes[item.node];
    if (node.parent != owner || node.status != "loaded" ||
        node.reference == none || node.source >= p.sources.size())
      throw Error("invalid region occurrence");
    const auto &source = p.sources[node.source];
    const RcsReader *reader = nullptr;
    if (source.rcp) {
      const auto files = source.rcp->external_rcs_files();
      if (item.runtime < files.size() &&
          files[item.runtime].scan_guid_matches == true)
        reader = files[item.runtime].rcs.get();
    } else if (item.runtime == none)
      reader = source.rcs.get();
    if (!reader)
      throw Error("invalid region scan");
    const Key key{item.node, item.runtime};
    if (overrides.contains(key))
      throw Error("duplicate scan regions");
    overrides.emplace(key, make_order(reader->index(), item.regions));
  }
  const RcsVoxelOrder &default_order(Id source, Id runtime,
                                     const RcsFileIndex &index) {
    const Key key{source, runtime};
    auto it = orders.lower_bound(key);
    if (it == orders.end() || it->first != key)
      it = orders.emplace_hint(it, key, make_order(index, {}));
    return it->second;
  }

  const std::optional<Matrix> &get(const ProjectSource &source, Id source_id,
                                   Id runtime) {
    const auto key = std::pair{source_id, runtime};
    auto pos = scans.lower_bound(key);
    if (pos != scans.end() && pos->first == key)
      return pos->second;
    budget.take(1, sizeof(Matrix) + 96);
    pos = scans.emplace_hint(pos, key, std::nullopt);
    try {
      pos->second = source.rcp ? rcp_registered_matrix(*source.rcp, runtime)
                               : rcs_scan_matrix(source.rcs->index().header);
    } catch (const Error &) {
      // Preserve the scan identity and cache the failed registration too.
    }
    return pos->second;
  }
};
void cloud_path(NwfNativePath &out, const NwfData &nwf, const NwfReference &ref,
                const ProjectNode &node, const ProjectSource &source,
                CloudMatrices &matrices) {
  const auto &p = nwf.paths[out.path];
  const auto &parent = nwf.paths[p.parent];
  const bool voxel =
      p.type == 22 && parent.type == 53 && parent.parent == out.file_path;
  if (!voxel && !(p.type == 53 && p.parent == out.file_path))
    return;
  const auto &scan = voxel ? parent : p;
  out.kind =
      voxel ? NwfNativePath::Kind::rcs_voxel : NwfNativePath::Kind::rcs_scan;
  if (voxel && (p.flags & 64) && p.sibling >= 0)
    out.saved_sibling = static_cast<Id>(p.sibling);
  const RcsReader *reader = source.rcs.get();
  if (source.rcp) {
    out.rcp_scan = source.rcp->find_scan(scan.guid);
    using Status = RcpScanMatch::Status;
    if (out.rcp_scan->status == Status::mismatch)
      out.scan_guid_match = false;
    if (out.rcp_scan->status != Status::matched)
      return;
    reader = source.rcp->external_rcs_files()[out.rcp_scan->runtime].rcs.get();
  }
  const auto &index = reader->index();
  if (scan.guid != Guid{} && index.scan_guid && *index.scan_guid != Guid{})
    out.scan_guid_match = scan.guid == *index.scan_guid;
  const Id runtime = out.rcp_scan ? out.rcp_scan->runtime : none;
  const auto it = matrices.overrides.find({out.node, runtime});
  out.regions_supplied = it != matrices.overrides.end();
  out.scan_excluded = out.regions_supplied && it->second.scan_excluded;
  if (out.scan_excluded || out.saved_sibling == none)
    return;
  const auto &order = out.regions_supplied
                          ? it->second
                          : matrices.default_order(node.source, runtime, index);
  if (out.saved_sibling >= order.children.size()) {
    out.order_incomplete = order.incomplete;
    return;
  }
  out.voxel = order.children[out.saved_sibling];
  if (order.entries[out.voxel].points != index.voxels[out.voxel].point_count)
    return;
  if (!p.bounds_bit16)
    return;
  if (!ref.partition.empty() || !node.placement_supported ||
      node.status != "loaded" || (ref.load_flags & ~7u) ||
      (!(ref.load_flags & 2) &&
       ref.affine !=
           std::array<double, 12>{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0})) {
    out.placement_unavailable = true;
    return;
  }
  const auto &v = index.voxels[out.voxel];
  const auto &box = v.primary_bounds;
  const auto &saved = *p.bounds_bit16;
  // Converted VXL stores a double origin and float side lengths.
  std::array<double, 3> extent;
  for (unsigned i = 0; i < 3; ++i) {
    const double width = box[i + 3] - box[i];
    if (!(width > 0 && width <= std::numeric_limits<float>::max()) ||
        !(saved[i] <= saved[i + 3]))
      return;
    extent[i] = static_cast<float>(width);
    if (!extent[i])
      return;
  }
  const auto &local = matrices.get(source, node.source,
                                   out.rcp_scan ? out.rcp_scan->runtime : none);
  if (!local) {
    out.placement_unavailable = true;
    return;
  }
  // A PathMap belongs to this SceneSet. Do not include outer occurrences.
  try {
    const auto m = detail::matrix4::multiply(node.to_parent, *local);
    const double scale = detail::grid_unit_meters(nwf.linear_units);
    double error = 0;
    for (unsigned row = 0; row < 3; ++row) {
      double origin = m[12 + row];
      for (unsigned axis = 0; axis < 3; ++axis)
        origin += m[axis * 4 + row] * box[axis];
      double lo = origin, hi = origin;
      for (unsigned axis = 0; axis < 3; ++axis) {
        const double d = m[axis * 4 + row] * extent[axis];
        if (d < 0)
          lo += d;
        else
          hi += d;
      }
      const double lower = std::abs(lo - saved[row] * scale),
                   upper = std::abs(hi - saved[row + 3] * scale);
      if (!std::isfinite(lower) || !std::isfinite(upper))
        return;
      error = std::max({error, lower, upper});
    }
    out.max_bounds_error = error;
    out.bounds_match = error <= 1e-6;
  } catch (const Error &) {
    // Identity is still useful when the coordinate frame cannot be verified.
    out.placement_unavailable = true;
  }
}
std::span<const Id> selector(const ProductBlock &block,
                             const ProductBinding &b) {
  return std::visit(
      [&](const auto &v) -> std::span<const Id> {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, PresenterData>) {
          if (!v.implicit_node_map)
            return {};
          if (b.kind == ProductBindingKind::presenter_material &&
              !v.material_map)
            return v.material_bindings.at(b.record).paths;
          if (b.kind == ProductBindingKind::presenter_texture && !v.texture_map)
            return v.texture_bindings.at(b.record).paths;
        } else if constexpr (std::is_same_v<T, TextureSpaceOverrides> ||
                             std::is_same_v<T, PropertyOverrides>) {
          if (v.implicit_node_map && !v.embedded_map)
            return v.records.at(b.record).paths;
        } else if constexpr (std::is_same_v<T, NodeOverrides> ||
                             std::is_same_v<T, HyperlinkOverrides>) {
          if (!v.implicit_node_map || v.embedded_map)
            return {};
          if (b.node_scope)
            return v.nodes.at(b.record).paths;
          return {&v.paths.at(b.record).path_link, 1};
        }
        return {};
      },
      block.value);
}
void collect_uses(NwfNativePaths &out, const Project &p,
                  const ProjectSource &source, Budget &budget) {
  const auto &nwf = *source.nwf;
  const auto *products = source.products.get();
  using K = NwfNativeUse::Kind;
  auto block = [&](Id id) -> const ProductBlock * {
    if (!products || id >= products->blocks.size() ||
        id >= products->chunks.size())
      return nullptr;
    const auto &b = products->blocks[id];
    if (b.status != ProductStatus::decoded)
      return nullptr;
    std::string_view name = products->chunks[id].name;
    auto sep = name.rfind('\\');
    auto ns = sep == name.npos ? std::string_view{} : name.substr(0, sep);
    return ns == nwf.path_map_namespace ? &b : nullptr;
  };
  auto use = [&](K k, Id i, Id slot, Id path) {
    if (!path || path == none || out.find(path).empty())
      return;
    budget.take(1, sizeof(NwfNativeUse));
    out.uses.push_back({k, i, slot, path});
  };
  auto each = [&](const auto &list, auto visit) {
    for (size_t i = 0; i < list.size(); ++i) {
      const auto &b = list[i];
      if (b.owner != out.owner || b.status == ProductBindingStatus::empty)
        continue;
      if (i >= none)
        throw Error("native binding index");
      visit(static_cast<Id>(i), b);
    }
  };
  each(p.saved_path_bindings, [&](Id i, const auto &b) {
    if (auto *v = block(b.block))
      if (auto *s = std::get_if<SavedItems>(&v->value);
          s && s->implicit_node_map && !s->embedded_path_map())
        use(K::saved, i, none, b.path_link);
  });
  each(p.product_bindings, [&](Id i, const auto &b) {
    if (auto *v = block(b.block)) {
      auto links = selector(*v, b);
      if (links.size() >= none)
        throw Error("native selector index");
      bool scalar =
          !b.node_scope && (b.kind == ProductBindingKind::hyperlink ||
                            b.kind == ProductBindingKind::node_override);
      for (Id j = 0; j < links.size(); ++j)
        use(K::product, i, scalar ? none : j, links[j]);
    }
  });
  each(p.appearance_bindings, [&](Id i, const auto &b) {
    const auto &sel = nwf.appearance_overrides.at(b.selection);
    if (!sel.implicit_set && b.slot < sel.paths.size())
      use(K::appearance, i, b.slot, sel.paths[b.slot]);
  });
  each(p.transform_bindings, [&](Id i, const auto &b) {
    use(K::transform, i, none, nwf.transform_overrides.at(b.record).path);
  });
}
} // namespace
void detail::bind_cloud_paths(const Project &p, Id owner,
                              std::span<NativeCloudTarget> paths,
                              const Options &opts) {
  using Kind = NativeCloudTarget::Kind;
  const auto &nwf = context(p.sources.at(p.nodes.at(owner).source));
  if (paths.size() != nwf.paths.size())
    throw Error("invalid cloud path table");
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  budget.take(paths.size(), sizeof(NativeCloudTarget));
  CloudMatrices matrices{budget, {}, {}, {}};
  for (Id i = 1; i < paths.size(); ++i) {
    const auto &path = nwf.paths[i];
    if (!path.parent || path.parent >= i)
      continue;
    const auto &parent = paths[path.parent];
    if (parent.node == none)
      continue;
    const bool scan = path.type == 53 && parent.kind == Kind::file;
    const bool voxel = path.type == 22 && parent.kind == Kind::scan;
    if (!scan && !voxel)
      continue;
    const auto &node = p.nodes[parent.node];
    const auto &source = p.sources[node.source];
    const auto &ref = nwf.references[node.reference];
    NwfNativePath match;
    match.path = i;
    match.node = parent.node;
    match.file_guid = true;
    match.file_path = scan ? path.parent : nwf.paths[path.parent].parent;
    cloud_path(match, nwf, ref, node, source, matrices);
    if (match.scan_guid_match != true)
      continue;
    Id runtime = match.rcp_scan ? match.rcp_scan->runtime : none;
    if (scan && !(path.flags & (8 | 128 | 256)))
      paths[i] = {Kind::scan, parent.node, runtime};
    else if (match.corroborated_voxel() && path.terminal &&
             !path.bounds_bit32 && !(path.flags & (8 | 128 | 512)) &&
             (!(path.flags & 256) || path.fragment_checksums.size() == 1))
      paths[i] = {Kind::voxel, parent.node, runtime, match.voxel};
  }
}

const RcsReader &native_cloud_scan(const Project &p, NativeCloudTarget target) {
  using Kind = NativeCloudTarget::Kind;
  if (target.node >= p.nodes.size() ||
      (target.kind != Kind::scan && target.kind != Kind::voxel) ||
      (target.kind == Kind::scan && target.voxel != none))
    throw Error("invalid native cloud scan target");
  const auto &node = p.nodes[target.node];
  if (node.source >= p.sources.size() || node.status != "loaded")
    throw Error("unavailable native cloud source");
  const auto &source = p.sources[node.source];
  const RcsReader *reader = nullptr;
  if (target.runtime == none)
    reader = source.rcs.get();
  else if (source.rcp) {
    auto files = source.rcp->external_rcs_files();
    if (target.runtime < files.size() &&
        files[target.runtime].scan_guid_matches == true)
      reader = files[target.runtime].rcs.get();
  }
  if (!reader || (target.kind == Kind::voxel &&
                  target.voxel >= reader->index().voxels.size()))
    throw Error("invalid native cloud descriptor");
  return *reader;
}
std::span<const NwfNativePath> NwfNativePaths::find(Id path) const noexcept {
  auto first =
      std::lower_bound(paths.begin(), paths.end(), path,
                       [](const auto &a, Id key) { return a.path < key; });
  auto last =
      std::upper_bound(first, paths.end(), path,
                       [](Id key, const auto &a) { return key < a.path; });
  return {first, last};
}
std::span<const NwfNativePath>
NwfNativePaths::find_saved(Id binding) const noexcept {
  // collect_uses appends saved bindings in Project index order, then other
  // kinds. Link numbers alone can collide with block-local path tables.
  auto it = std::lower_bound(
      uses.begin(), uses.end(), binding, [](const NwfNativeUse &u, Id i) {
        return u.kind == NwfNativeUse::Kind::saved && u.binding < i;
      });
  if (binding == none || it == uses.end() ||
      it->kind != NwfNativeUse::Kind::saved || it->binding != binding)
    return {};
  return find(it->path);
}
NwfNativePaths nwf_native_paths(const Project &p, Id owner,
                                const Options &opts) {
  return nwf_native_paths(p, owner, opts, {});
}
NwfNativePaths nwf_native_paths(const Project &p, Id owner, const Options &opts,
                                std::span<const NwfScanRegions> regions) {
  const auto &source = p.sources.at(p.nodes.at(owner).source);
  const auto &nwf = context(source);
  NwfNativePaths out;
  out.owner = owner;
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  CloudMatrices matrices{budget, {}, {}, {}};
  for (const auto &item : regions)
    matrices.add_override(p, owner, item);
  std::map<Guid, std::vector<Id>> guids;
  std::map<std::string_view, std::vector<Id>> names;
  std::map<Id, Prefix> prefixes;
  if (p.nodes.size() >= none)
    throw Error("native node index");
  for (Id i = 0; i < p.nodes.size(); ++i) {
    const auto &node = p.nodes[i];
    if (node.parent != owner || node.reference == none || node.source == none)
      continue;
    const auto &s = p.sources.at(node.source);
    if (!s.rcs && !s.rfa && !s.fbx && !s.rcp)
      continue;
    const auto &ref = nwf.references.at(node.reference);
    auto add = [&](auto &map, const auto &key) {
      budget.take(1, 128);
      map[key].push_back(i);
    };
    if (ref.reference_guid != Guid{})
      add(guids, ref.reference_guid);
    if (ref.source_guid != Guid{} && ref.source_guid != ref.reference_guid)
      add(guids, ref.source_guid);
    if (!ref.name.empty())
      add(names, ref.name);
  }
  if (guids.empty() && names.empty())
    return out;
  // Propagate file membership once in parent-before-child wire order.
  struct File {
    Id path = none;
    const std::vector<Id> *nodes = nullptr;
  };
  budget.take(nwf.paths.size(), sizeof(File));
  std::vector<File> files(nwf.paths.size());
  for (Id i = 1; i < nwf.paths.size(); ++i) {
    const auto &path = nwf.paths[i];
    auto &file = files[i];
    if (path.type == 32) {
      file.path = i;
      if (path.guid != Guid{}) {
        if (auto it = guids.find(path.guid); it != guids.end())
          file.nodes = &it->second;
      } else if (auto it = names.find(path.name); it != names.end())
        file.nodes = &it->second;
    } else if (path.parent < i)
      file = files[path.parent];
    if (!file.nodes)
      continue;
    budget.take(file.nodes->size(), sizeof(NwfNativePath));
    for (Id id : *file.nodes) {
      auto &entry = out.paths.emplace_back();
      entry.path = i;
      entry.node = id;
      entry.file_path = file.path;
      entry.file_guid = nwf.paths[file.path].guid != Guid{};
      const auto &node = p.nodes[id];
      const auto &s = p.sources[node.source];
      const auto &ref = nwf.references[node.reference];
      if (i == file.path)
        entry.kind = NwfNativePath::Kind::file;
      else if ((s.rcs || s.rcp) && ref.plugin == "LcNwcLoaderPlugin:lcldrc") {
        cloud_path(entry, nwf, ref, node, s, matrices);
        // Single-scan grouped v1 profile. The NWF does not carry the
        // converted schema table, so report the comparison separately.
        if (source.version >= 434 && s.rcs && entry.corroborated_voxel() &&
            path.terminal && (path.flags & 256) &&
            path.fragment_checksums.size() == 1) {
          auto [at, fresh] = prefixes.try_emplace(node.reference);
          if (fresh) {
            budget.take(1, 96);
            at->second = vxl_prefix(ref.original_path);
          }
          auto &index = s.rcs->index();
          auto &v = index.voxels.at(entry.voxel);
          if (at->second && index.version_major == 3 &&
              index.version_minor == 2) {
            std::array<float, 6> bounds{};
            for (unsigned j = 0; j < 3; ++j)
              bounds[3 + j] = static_cast<float>(v.primary_bounds[3 + j] -
                                                 v.primary_bounds[j]);
            entry.vxl_checksum =
                vxl_checksum(*at->second, 0, 0, *index.scan_guid, entry.voxel,
                             3, bounds, v.point_count, 4);
            entry.checksum_match =
                *entry.vxl_checksum == path.fragment_checksums.front();
          }
        }
      } else if (s.rfa && ref.plugin == "LcNwcLoaderPlugin:lcldrevit" &&
                 entity_path(path)) {
        entry.kind = NwfNativePath::Kind::rfa_entity;
        append_elements(*s.rfa, path, id, entry.elements, budget);
      }
    }
  }
  if (!out.paths.empty())
    collect_uses(out, p, source, budget);
  return out;
}
std::vector<RfaPathCandidate> rfa_path_candidates(const Project &p, Id owner,
                                                  Id path) {
  const auto &root = p.nodes.at(owner);
  const auto *nwf = &context(p.sources.at(root.source));
  Budget budget{UINT64_MAX, UINT64_MAX};
  const auto &saved = nwf->paths.at(path);
  if (!entity_path(saved))
    return {};
  auto link = path;
  while (nwf->paths[link].type != 32) {
    auto parent = nwf->paths[link].parent;
    if (parent >= link)
      return {};
    link = parent;
  }
  const auto &file = nwf->paths[link];
  const bool guid = std::any_of(file.guid.begin(), file.guid.end(),
                                [](auto x) { return x != 0; });
  if (!guid && file.name.empty())
    return {};
  std::vector<RfaPathCandidate> result;
  for (Id i = 0; i < p.nodes.size(); i++) {
    const auto &node = p.nodes[i];
    if (node.parent != owner || node.reference == none || node.source == none)
      continue;
    const auto &ref = nwf->references.at(node.reference);
    const auto &data = p.sources.at(node.source).rfa;
    if (!data || ref.plugin != "LcNwcLoaderPlugin:lcldrevit")
      continue;
    if (guid ? (file.guid != ref.reference_guid && file.guid != ref.source_guid)
             : file.name != ref.name)
      continue;
    append_elements(*data, saved, i, result, budget);
  }
  return result;
}
#include "cloud_conversion.inc"
} // namespace nwd
