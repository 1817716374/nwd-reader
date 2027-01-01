#include "internal.hpp"
#include "nwd/native_paths.hpp"
#include <tuple>

namespace nwd {
namespace {
using detail::require;
using Kind = ProductBindingKind;
using Status = DictionaryStatus;
std::string_view fallback_category(std::string_view url) noexcept {
  return url.empty() || url.front() == '\0' ? "LcOaURLCategoryTag"
                                            : "LcOaURLCategoryHyperlink";
}
bool dictionary_kind(Kind kind) {
  return kind == Kind::property_override || kind == Kind::hyperlink ||
         kind == Kind::texture_space;
}
} // namespace

std::string_view Hyperlink::default_category() const noexcept {
  return category == none ? fallback_category(url) : std::string_view{};
}
std::string_view MetadataHyperlink::default_category(const ObjectGraph &g) const {
  return category.object == none ? fallback_category(resolve_string(g, url))
                                 : std::string_view{};
}
std::vector<MetadataHyperlink> metadata_hyperlinks(const Object &o) {
  if (o.type != 77 && o.type != 79)
    return {};
  const size_t n = o.references.size();
  require(o.integers.size() == n + 1 && o.integers.front() == n &&
              o.strings.size() == 2 * n,
          "URL attribute fields");
  std::vector<MetadataHyperlink> result;
  result.reserve(n);
  auto positions = std::span(o.numbers);
  for (size_t i = 0; i < n; ++i) {
    const size_t count = size_t(o.integers[i + 1]) * 3;
    require(count <= positions.size(), "truncated URL positions");
    result.push_back({o.strings[2 * i], o.strings[2 * i + 1],
                      o.references[i], positions.first(count)});
    positions = positions.subspan(count);
  }
  require(positions.empty(), "trailing URL positions");
  return result;
}
std::optional<Reference> url_attribute(const Model &model, Id path) {
  for (auto ref : path_object(model, path).attributes) {
    if (ref.object == none)
      continue;
    const auto type = resolve_object(model, ref).type;
    if (type == 77 || type == 79)
      return ref;
  }
  return {};
}

// Scene keys are shared across every occurrence of a source. NWF keys
// carry both occurrence IDs. Neither table expands a shared node to paths.
struct PathDictionaryIndex::Impl {
  const Scene *scene = nullptr;
  const Project *project = nullptr;
  uint64_t remaining;
  struct Key {
    bool nwf;
    Kind kind;
    Id source, target; // source/model or owner/occurrence
    bool node;
    Id graph, id;
    // Distinguish a direct scan (no runtime) from its file root.
    uint8_t cloud = 0;
    auto tuple() const {
      return std::tie(nwf, kind, source, target, node, cloud, graph, id);
    }
  };
  struct Entry {
    Key key;
    Id block, record, replaced = 0;
  };
  std::vector<Entry> entries;
  using Incomplete = std::tuple<bool, Kind, Id, Id>;
  std::vector<Incomplete> incomplete;

  explicit Impl(uint64_t limit) : remaining(limit) {}
  void charge() {
    require(remaining != 0, "path dictionary index limit");
    --remaining;
  }
  void missing(bool nwf, Kind kind, Id source, Id target) {
    Incomplete error{nwf, kind, source, target};
    if (!incomplete.empty() && incomplete.back() == error)
      return;
    charge();
    incomplete.push_back(error);
  }
  static Key key(bool nwf, Kind kind, Id source, Id target, bool node,
                 const Model *model, Id path) {
    Reference ref{none, path};
    if (model) {
      require(path < model->paths.size(), "dictionary path outside model");
      if (node) {
        ref = path_reference(*model, path);
        require(ref.object != none, "missing dictionary node");
      }
    }
    return {nwf, kind, source, target, node, ref.graph, ref.object};
  }
  // A failed envelope may have no variant payload. Do not report a
  // confirmed absence when its directory entry identifies a dictionary.
  static std::optional<Kind> failed_kind(const ProductData &data, Id b,
                                         std::string_view &scope) {
    if (b >= data.chunks.size() ||
        data.blocks[b].status == ProductStatus::decoded)
      return {};
    std::string_view name = data.chunks[b].name;
    auto split = name.rfind('\\');
    scope = split == name.npos ? std::string_view{} : name.substr(0, split);
    if (split != name.npos)
      name.remove_prefix(split + 1);
    if (name == "LcOpPropertyOverrideElement")
      return Kind::property_override;
    if (name == "LcOpHyperlinksOverrideElement")
      return Kind::hyperlink;
    if (name == "LcOpTextureSpaceElement")
      return Kind::texture_space;
    return {};
  }
  void add_scene(const Scene &s, Id source) {
    if (!s.products)
      return;
    require(s.models.size() < none, "dictionary model limit");
    std::unordered_multimap<std::string_view, Id> models;
    const auto &blocks = s.products->blocks;
    require(blocks.size() < none, "dictionary block limit");
    for (Id b = 0; b < blocks.size(); ++b) {
      const auto &block = blocks[b];
      std::string_view scope;
      if (auto kind = failed_kind(*s.products, b, scope)) {
        // Resolve a failed block only to its own model namespace.
        if (models.empty())
          for (Id m = 0; m < s.models.size(); ++m)
            models.emplace(s.models[m].name, m);
        auto [first, last] = models.equal_range(scope);
        for (; first != last; ++first)
          missing(false, *kind, source, first->second);
        continue;
      }
      auto insert = [&](Kind kind, const auto &value) {
        if (block.status != ProductStatus::decoded ||
            !value.associations_verified || value.model >= s.models.size()) {
          missing(false, kind, source, value.model);
          return;
        }
        auto add = [&](bool node, Id record, Id path) {
          if (path == none)
            return;
          charge();
          entries.push_back({key(false, kind, source, value.model, node,
                                 &s.models[value.model], path), b, record});
        };
        if (value.embedded_map) {
          const auto &keys = value.embedded_map->entries;
          require(keys.size() == value.embedded_targets.size(),
                  "dictionary targets missing");
          for (size_t i = 0; i < keys.size(); ++i)
            add(keys[i].node_scope, keys[i].record, value.embedded_targets[i]);
          return;
        }
        auto list = [&](const auto &items, auto is_node) {
          require(items.size() < none, "dictionary record limit");
          for (Id i = 0; i < items.size(); ++i) {
            require(items[i].paths.size() == 1, "expected explicit selector");
            add(is_node(items[i]), i, items[i].paths.front());
          }
        };
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>,
                                     HyperlinkOverrides>) {
          require(value.paths.size() < none, "hyperlink record limit");
          for (Id i = 0; i < value.paths.size(); ++i)
            add(false, i, value.paths[i].path_link);
          list(value.nodes, [](const auto &) { return true; });
        } else {
          list(value.records, [](const auto &item) { return item.node_scope; });
        }
      };
      if (auto *p = std::get_if<PropertyOverrides>(&block.value))
        insert(Kind::property_override, *p);
      else if (auto *h = std::get_if<HyperlinkOverrides>(&block.value))
        insert(Kind::hyperlink, *h);
      else if (auto *t = std::get_if<TextureSpaceOverrides>(&block.value))
        insert(Kind::texture_space, *t);
    }
  }
  const Model &model_at(Id target) const {
    const auto &node = project->nodes.at(target);
    const auto &s = project->sources.at(node.source);
    require(s.scene && node.model < s.scene->models.size(),
            "dictionary target is not a model occurrence");
    return s.scene->models[node.model];
  }
  Key project_key(Kind kind, Id owner, Id target, bool node, Id path) const {
    if (path == none) {
      require(target == owner, "dictionary root owner mismatch");
      // A single referenced partition may be the project's root as well.
      const auto &root = project->nodes.at(owner).root_overrides;
      if (root.generated || root.partition_node == none ||
          project->nodes.at(root.partition_node).model == none)
        return key(true, kind, owner, owner, node, nullptr, none);
      target = root.partition_node;
      path = 0;
    }
    return key(true, kind, owner, target, node, &model_at(target), path);
  }
  Key cloud_key(Kind kind, Id owner, NativeCloudTarget c, bool node) const {
    const auto &occ = project->nodes.at(c.node);
    require(owner < project->nodes.size() && occ.parent == owner &&
                occ.status == "loaded" && occ.source < project->sources.size(),
            "invalid cloud owner");
    if (c.kind == NativeCloudTarget::Kind::file) {
      const auto &s = project->sources.at(occ.source);
      require((s.rcp || s.rcs) && c.runtime == none && c.voxel == none,
              "invalid cloud file");
    } else
      (void)native_cloud_scan(*project, c);
    return {true, kind, owner, c.node, node, c.runtime, c.voxel,
            static_cast<uint8_t>(1 + static_cast<unsigned>(c.kind))};
  }
  void add_project(const Project &p) {
    project = &p;
    require(p.sources.size() < none && p.nodes.size() < none,
            "dictionary project identity limit");
    for (Id i = 0; i < p.sources.size(); ++i) {
      const auto &source = p.sources[i];
      if (source.scene)
        add_scene(*source.scene, i);
      if (!source.nwf || !source.products)
        continue;
      const auto &data = *source.products;
      require(data.blocks.size() < none, "dictionary block limit");
      for (Id b = 0; b < data.blocks.size(); ++b) {
        std::string_view scope;
        if (auto kind = failed_kind(data, b, scope);
            kind && scope == source.nwf->path_map_namespace)
          missing(true, *kind, none, i);
      }
    }
    for (const auto &binding : p.product_bindings) {
      if (!dictionary_kind(binding.kind) ||
          binding.status == ProductBindingStatus::empty)
        continue;
      if (binding.status == ProductBindingStatus::native_cloud) {
        charge();
        entries.push_back({cloud_key(binding.kind, binding.owner, binding.cloud,
                                     binding.node_scope),
                           binding.block, binding.record});
        continue;
      }
      if (binding.status != ProductBindingStatus::resolved) {
        missing(true, binding.kind, binding.owner, none);
        continue;
      }
      charge();
      entries.push_back({project_key(binding.kind, binding.owner, binding.node,
                                     binding.node_scope, binding.path),
                         binding.block, binding.record});
    }
  }
  void finish() {
    std::sort(incomplete.begin(), incomplete.end());
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
      if (a.key.tuple() != b.key.tuple())
        return a.key.tuple() < b.key.tuple();
      return std::tie(a.block, a.record) < std::tie(b.block, b.record);
    });
    size_t end = 0;
    for (const auto &e : entries) {
      if (!end || entries[end - 1].key.tuple() != e.key.tuple()) {
        entries[end++] = e;
        continue;
      }
      auto &current = entries[end - 1];
      // Enter replaces one key in one dictionary, even with an empty list.
      // Independent chunks with matching keys have no proven load order.
      if (current.block != e.block)
        current.block = none;
      else {
        current.record = e.record;
        ++current.replaced;
      }
    }
    entries.resize(end);
  }
  DictionaryMatch lookup(Key k, const ProductData *data) const {
    DictionaryMatch match;
    auto unknown = [&](Id target) {
      return std::binary_search(incomplete.begin(), incomplete.end(),
                                Incomplete{k.nwf, k.kind, k.source, target});
    };
    const bool source_error = k.nwf && std::binary_search(
        incomplete.begin(), incomplete.end(),
        Incomplete{true, k.kind, none, project->nodes.at(k.source).source});
    if (!data || source_error || unknown(none) || (!k.nwf && unknown(k.target))) {
      match.status = Status::incomplete;
      return match;
    }
    auto it = std::lower_bound(entries.begin(), entries.end(), k,
        [](const Entry &e, const Key &wanted) {
          return e.key.tuple() < wanted.tuple();
        });
    if (it == entries.end() || it->key.tuple() != k.tuple())
      return match;
    if (it->block == none) {
      match.status = Status::ambiguous;
      return match;
    }
    match.block = it->block;
    match.record = it->record;
    match.replaced = it->replaced;
    const auto &value = data->blocks.at(it->block).value;
    if (k.kind == Kind::property_override) {
      const auto &v = std::get<PropertyOverrides>(value);
      match.properties = &v.records.at(it->record);
      match.objects = &v.objects;
    } else if (k.kind == Kind::hyperlink) {
      const auto &v = std::get<HyperlinkOverrides>(value);
      match.links = k.node ? &v.nodes.at(it->record).links
                           : &v.paths.at(it->record).links;
      match.objects = &v.objects;
    } else {
      match.texture = &std::get<TextureSpaceOverrides>(value)
                           .records.at(it->record).value;
    }
    match.status = Status::found;
    return match;
  }
};
PathDictionaryIndex::PathDictionaryIndex(const Scene &s, uint64_t limit) {
  auto index = std::make_shared<Impl>(limit);
  index->scene = &s;
  index->add_scene(s, none);
  index->finish();
  impl_ = std::move(index);
}
PathDictionaryIndex::PathDictionaryIndex(const Project &p, uint64_t limit) {
  auto index = std::make_shared<Impl>(limit);
  index->add_project(p);
  index->finish();
  impl_ = std::move(index);
}
size_t PathDictionaryIndex::size() const noexcept {
  return impl_->entries.size();
}
DictionaryMatch PathDictionaryIndex::find_cloud(
    Kind kind, NativeCloudTarget target, std::optional<bool> scope) const {
  const auto &index = *impl_;
  require(dictionary_kind(kind) && index.project, "invalid cloud dictionary");
  const auto &p = *index.project;
  require(target.node < p.nodes.size(), "invalid cloud target");
  Id owner = p.nodes[target.node].parent;
  const auto key = index.cloud_key(
      kind, owner, target, scope.value_or(kind == Kind::texture_space));
  const auto &source = p.sources.at(p.nodes.at(owner).source);
  require(bool(source.nwf), "dictionary owner is not an NWF");
  return index.lookup(key, source.products.get());
}
DictionaryMatch PathDictionaryIndex::find(Kind kind, Id target, Id path,
                                         Id owner, std::optional<bool> scope) const {
  require(dictionary_kind(kind), "not a path dictionary");
  const bool node = scope.value_or(kind == Kind::texture_space);
  const auto &index = *impl_;
  if (owner != none) {
    require(index.project, "NWF lookup requires a project");
    const auto &p = *index.project;
    const auto &source = p.sources.at(p.nodes.at(owner).source);
    require(bool(source.nwf), "dictionary owner is not an NWF");
    return index.lookup(index.project_key(kind, owner, target, node, path),
                        source.products.get());
  }
  const auto *s = index.scene;
  Id source = none;
  if (index.project) {
    const auto &occurrence = index.project->nodes.at(target);
    source = occurrence.source;
    s = index.project->sources.at(source).scene.get();
    target = occurrence.model;
  }
  require(s && target < s->models.size(), "invalid dictionary model");
  return index.lookup(Impl::key(false, kind, source, target, node,
                                &s->models[target], path), s->products.get());
}
} // namespace nwd
