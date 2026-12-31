#include "internal.hpp"
#include "guid_store.hpp"
#include <map>
namespace nwd {
std::optional<uint32_t> node_guid_index(const Object &object) {
  size_t slot = 0;
  switch (object.type) {
  case 32:
    slot = 1;
    break;
  case 22:
  case 99:
  case 25:
  case 53:
    break;
  default:
    return std::nullopt;
  }
  detail::require(object.integers.size() > slot, "incomplete node GUID index");
  return object.integers[slot];
}
std::optional<std::array<uint8_t, 16>> guid_attribute(const Object &object) {
  if (object.type != 180)
    return std::nullopt;
  detail::require(object.bytes.size() == 16, "incomplete GUID attribute");
  std::array<uint8_t, 16> guid;
  std::memcpy(guid.data(), object.bytes.data(), guid.size());
  return guid;
}
NodePathIndex::NodePathIndex(const Model &model) : model_(&model) {
  using detail::require;
  require(!model.paths.empty() && model.paths.size() < none &&
              model.paths.front().parent == none,
          "node path index requires a loaded hierarchy");
  root_ = path_reference(model, 0);
  require(resolve_object(model, root_).type == 32, "invalid partition root");
  require(model.hierarchy_graph < model.graphs.size(), "missing hierarchy graph");
  const auto n = model.graphs[model.hierarchy_graph].objects.size();
  require(n < none, "node path index object limit");
  if (model.hierarchy_root_alias != none) {
    const Reference alias{model.hierarchy_graph, model.hierarchy_root_alias};
    require((model.missing_partition()
                 ? alias.graph == root_.graph && alias.object == root_.object
                 : alias.graph != root_.graph) &&
                resolve_object(model, alias).type == 32,
            "invalid hierarchy root alias");
  }
  // Keep the one partition root out of the child table. Count, prefix sum
  // and fill backwards, reusing the end offsets as insertion cursors.
  offsets_.resize(n + 1);
  for (size_t i = 1; i < model.paths.size(); ++i) {
    const auto &p = model.paths[i];
    require(p.parent < i && p.object < n &&
                p.object != model.hierarchy_root_alias &&
                (model.hierarchy_graph != root_.graph || p.object != root_.object),
            "invalid node path");
    ++offsets_[p.object];
  }
  for (size_t i = 1; i <= n; ++i)
    offsets_[i] += offsets_[i - 1];
  paths_.resize(model.paths.size() - 1);
  for (size_t i = model.paths.size(); i-- > 1;)
    paths_[--offsets_[model.paths[i].object]] = static_cast<Id>(i);
}
Reference NodePathIndex::canonical(Reference object) const {
  (void)resolve_object(*model_, object);
  if (object.graph == model_->hierarchy_graph &&
      object.object == model_->hierarchy_root_alias)
    return root_;
  return object;
}
std::span<const Id> NodePathIndex::paths(Reference object) const {
  object = canonical(object);
  if (object.graph == root_.graph && object.object == root_.object)
    return {&root_path_, 1};
  if (object.graph != model_->hierarchy_graph)
    return {};
  const auto id = object.object;
  return std::span(paths_).subspan(offsets_[id], offsets_[id + 1] - offsets_[id]);
}
size_t NodePathIndex::storage_bytes() const {
  return (offsets_.size() + paths_.size()) * sizeof(Id);
}
std::vector<detail::GuidScope>
detail::guid_scopes(const Scene &scene, std::span<const Chunk> chunks) {
  require(scene.models.size() < none, "GUID model limit");
  std::vector<GuidScope> bindings(scene.models.size());
  std::map<std::string_view, Id, std::less<>> models;
  for (Id m = 0; m < scene.models.size(); ++m) {
    const auto &model = scene.models[m];
    auto &binding = bindings[m];
    auto [it, inserted] = models.try_emplace(model.name, m);
    if (!inserted) {
      binding.status = NodeGuidStatus::ambiguous_store;
      bindings[it->second].status = NodeGuidStatus::ambiguous_store;
    }
  }
  require(chunks.size() < none, "GUID block limit");
  for (Id b = 0; b < chunks.size(); ++b) {
    const auto chunk = std::string_view(chunks[b].name);
    const auto split = chunk.rfind('\\');
    const auto kind = split == chunk.npos ? chunk : chunk.substr(split + 1);
    if (kind != "LcOpGuidStore")
      continue;
    const auto scope =
        split == chunk.npos ? std::string_view{} : chunk.substr(0, split);
    const auto it = models.find(scope);
    if (it == models.end())
      continue;
    auto &binding = bindings[it->second];
    if (binding.status == NodeGuidStatus::ambiguous_store)
      continue;
    if (binding.block != none) {
      binding = {NodeGuidStatus::ambiguous_store, none};
      continue;
    }
    binding.block = b;
  }
  return bindings;
}
struct NodeGuidIndex::Impl {
  const Scene *scene = nullptr;
  std::vector<detail::GuidScope> bindings;
};
NodeGuidIndex::NodeGuidIndex(const Scene &scene) {
  auto out = std::make_shared<Impl>();
  out->scene = &scene;
  if (scene.products) {
    const auto &products = *scene.products;
    detail::require(products.chunks.size() == products.blocks.size(),
                    "GUID product chunk table mismatch");
    out->bindings = detail::guid_scopes(scene, products.chunks);
    for (auto &binding : out->bindings) {
      if (binding.block == none)
        continue;
      const auto &block = products.blocks[binding.block];
      binding.store = std::get_if<GuidStore>(&block.value);
      binding.status =
          block.status == ProductStatus::decoded && binding.store
              ? (binding.store->present ? NodeGuidStatus::resolved
                                        : NodeGuidStatus::missing_store)
              : NodeGuidStatus::unavailable_store;
    }
  } else
    out->bindings = detail::guid_scopes(scene, {});
  impl_ = std::move(out);
}
NodeGuidResult NodeGuidIndex::resolve(Id model, Id path) const {
  detail::require(impl_ && model < impl_->bindings.size(),
                  "GUID model outside scene");
  const auto &source = impl_->scene->models[model];
  if (!path && source.missing_partition())
    return {NodeGuidStatus::missing_partition};
  const auto index = node_guid_index(path_object(source, path));
  detail::require(index.has_value(), "GUID path does not name a node");
  NodeGuidResult result;
  result.index = *index;
  if (!*index)
    return result;
  const auto &binding = impl_->bindings[model];
  result.block = binding.block;
  result.status = binding.status;
  if (result.status == NodeGuidStatus::resolved) {
    if (*index > binding.store->guids.size())
      result.status = NodeGuidStatus::index_out_of_range;
    else
      result.guid = &binding.store->guids[*index - 1];
  }
  return result;
}
ObjectGuidResult NodeGuidIndex::resolve_node(Id model, Reference object,
                                              const NodePathIndex &paths) const {
  using detail::require;
  require(impl_ && model < impl_->bindings.size(), "GUID model outside scene");
  const auto &m = impl_->scene->models[model];
  require(paths.model_ == &m, "node path index belongs to another model");
  const auto occurrences = paths.paths(object);
  ObjectGuidResult result;
  if (!occurrences.empty()) {
    const auto bound = resolve(model, occurrences.front());
    result.status = bound.status;
    result.index = bound.index;
    result.block = bound.block;
    if (bound.guid)
      result.guid = *bound.guid;
    return result;
  }
  const auto &node = resolve_object(m, object);
  const auto index = node_guid_index(node);
  require(index.has_value(), "GUID object does not name a node");
  result.index = *index;
  if (*index) {
    result.status = NodeGuidStatus::detached_index;
    return result;
  }
  for (auto ref : node.attributes) {
    if (ref.object == none)
      continue;
    if (auto guid = guid_attribute(resolve_object(m, ref))) {
      result.guid = guid;
      result.attribute = ref;
      result.status = NodeGuidStatus::resolved;
      break;
    }
  }
  return result;
}
} // namespace nwd
