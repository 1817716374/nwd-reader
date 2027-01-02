#include "internal.hpp"
#include "fbx_bindings.hpp"
#include <nwd/project_overrides.hpp>
#include <nwd/fbx.hpp>
#include <nwd/cloud_conversion.hpp>
#include <nwd/rfa_conversion.hpp>
#include <tuple>
#include <map>
#include <mutex>
namespace nwd {
using detail::require;
std::optional<uint8_t> node_original_overrides(const Object &o,
                                               uint32_t version) {
  if (!logical_node_type(o.type))
    return {};
  auto flags = uint8_t(o.flags >> 24);
  if (version < 78)
    flags &= uint8_t(~4u);
  if (version == 0)
    flags |= uint8_t((o.flags >> 16) & 3);
  return flags;
}
namespace {
void enter_override(uint16_t &word, uint32_t flags, uint32_t version) {
  if (version >= 437) {
    require(flags <= 0xffff, "override mask/value word overflow");
    word = uint16_t(flags); // Enter replaces a duplicate key
  } else {
    word |= uint16_t(flags & (version < 78 ? 0x13u : 0x17u));
  }
}
uint8_t apply_override(uint8_t base, bool legacy, uint16_t word) {
  if (legacy)
    return uint8_t((base & ~0x17u) | word); // whole partition snapshot
  const auto values = uint8_t(word >> 8);
  // PostReadSceneOrSet drops redundant mask bits.
  const auto mask = uint8_t(word & (values ^ (base & 0x17)));
  return uint8_t((base & ~mask) | (values & mask));
}
template <class Binding>
void override_directory(const Scene &scene, std::vector<Binding> &models) {
  require(scene.models.size() < none, "override model limit");
  models.resize(scene.models.size());
  std::map<std::string_view, Id, std::less<>> names;
  for (Id m = 0; m < scene.models.size(); ++m) {
    auto [it, unique] = names.try_emplace(scene.models[m].name, m);
    if (!unique) {
      models[m].status = NodeOverrideStatus::ambiguous;
      models[it->second].status = NodeOverrideStatus::ambiguous;
    }
  }
  // The directory must remain inspectable even if product loading was disabled.
  const auto &chunks = scene.chunks;
  require(chunks.size() < none, "override chunk limit");
  for (Id b = 0; b < chunks.size(); ++b) {
    auto chunk = std::string_view(chunks[b].name);
    const auto slash = chunk.rfind('\\');
    const auto kind = slash == chunk.npos ? chunk : chunk.substr(slash + 1);
    if (kind != "LcOpShadOverridesElement")
      continue;
    const auto scope =
        slash == chunk.npos ? std::string_view{} : chunk.substr(0, slash);
    const auto match = names.find(scope);
    if (match == names.end())
      continue;
    const auto m = match->second;
    auto &binding = models[m];
    if (binding.status == NodeOverrideStatus::ambiguous)
      continue;
    if (binding.block != none) {
      binding.status = NodeOverrideStatus::ambiguous;
      continue;
    }
    binding.block = b;
    binding.status = NodeOverrideStatus::unavailable;
    if (!scene.products)
      continue;
    const auto &products = *scene.products;
    require(products.chunks.size() == chunks.size() &&
                products.blocks.size() == chunks.size() &&
                products.chunks[b].name == chunks[b].name &&
                products.version == scene.version,
            "override product source mismatch");
    const auto &block = products.blocks[b];
    const auto *v = std::get_if<NodeOverrides>(&block.value);
    if (block.status != ProductStatus::decoded || !v ||
        !v->associations_verified || v->model != m || v->implicit_node_map)
      continue;
    binding.status = v->nodes.empty()
                         ? NodeOverrideStatus::resolved
                         : NodeOverrideStatus::unverified_node_scope;
    binding.legacy_snapshot = !v->mask_value_encoding;
  }
  for (Id m = 0; m < scene.models.size(); ++m) {
    auto &binding = models[m];
    if (binding.status != NodeOverrideStatus::resolved)
      continue;
    for (const auto &graph : scene.models[m].graphs)
      for (const auto &o : graph.objects)
        if (o.type == 89 && !o.strings.empty() && o.strings[0] != none &&
            resolve_string(graph, o.strings[0]) == "LcOpShadOverridesElement")
          binding.status = NodeOverrideStatus::unverified_inline_copy;
  }
}
} // namespace
struct NodeOverrideIndex::Impl {
  using Words = std::unordered_map<Id, uint16_t>;
  struct SavedCache {
    std::mutex mutex;
    std::unordered_map<uint64_t, std::shared_ptr<const Words>> words;
    uint64_t remaining = 0;
  };
  struct Binding {
    NodeOverrideStatus status = NodeOverrideStatus::resolved;
    Id block = none;
    bool legacy_snapshot = false;
    std::shared_ptr<const Words> words;
    Id saved_item = none, record = none;
  };
  const Scene *scene = nullptr;
  std::vector<Binding> models;
  std::shared_ptr<SavedCache> saved_cache = std::make_shared<SavedCache>();
};
NodeOverrideIndex::NodeOverrideIndex(const Scene &scene, uint64_t max_records) {
  auto out = std::make_shared<Impl>();
  out->scene = &scene;
  override_directory(scene, out->models);
  for (Id m = 0; m < out->models.size(); ++m) {
    auto &binding = out->models[m];
    if (binding.block == none || binding.status != NodeOverrideStatus::resolved)
      continue;
    const auto *v =
        &std::get<NodeOverrides>(scene.products->blocks[binding.block].value);
    require(v->mask_value_encoding == (scene.version >= 437),
            "override encoding/version mismatch");
    require(v->paths.size() <= max_records, "override record budget");
    max_records -= v->paths.size();
    auto words = std::make_shared<Impl::Words>();
    for (const auto &record : v->paths) {
      if (record.path_link == none)
        continue; // native ignores unresolved/null keys after reading the value
      (void)path_object(scene.models[m], record.path_link);
      enter_override((*words)[record.path_link], record.flags, scene.version);
    }
    binding.words = std::move(words);
  }
  out->saved_cache->remaining = max_records;
  impl_ = std::move(out);
}
NodeOverrideResult NodeOverrideIndex::resolve(Id model, Id path) const {
  require(impl_ && model < impl_->models.size(),
          "override model outside scene");
  const auto &source = impl_->scene->models[model];
  const auto &binding = impl_->models[model];
  if (!path && source.missing_partition())
    return {NodeOverrideStatus::unavailable, 0, none, &source, path};
  const auto base =
      node_original_overrides(path_object(source, path), impl_->scene->version);
  require(base.has_value(), "override path does not name a node");
  NodeOverrideResult result{binding.status, *base, binding.block,
                            &source,        path,  binding.saved_item,
                            binding.record};
  if (binding.status != NodeOverrideStatus::resolved)
    return result;
  std::optional<uint16_t> word;
  if (binding.words) {
    const auto it = binding.words->find(path);
    if (it != binding.words->end())
      word = it->second;
  }
  result.flags =
      apply_override(*base, binding.legacy_snapshot, word.value_or(0));
  return result;
}
NodeOverrideIndex
NodeOverrideIndex::with_saved_overrides(Id block, Id item,
                                        uint64_t max_records) const {
  require(impl_ && impl_->scene->products, "saved overrides require products");
  const auto &scene = *impl_->scene;
  const auto &products = *scene.products;
  require(products.version == scene.version &&
              products.blocks.size() == products.chunks.size() &&
              products.chunks.size() == scene.chunks.size() &&
              block < products.blocks.size() &&
              products.chunks[block].name == scene.chunks[block].name,
          "saved override product source mismatch");
  const auto &b = products.blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  require(b.status == ProductStatus::decoded && saved &&
              item < saved->items.size(),
          "saved overrides require a decoded saved item");
  const auto &view = saved->items[item];
  require(view.type == 0 && view.complete &&
              view.element_record_count == view.element_records.size(),
          "saved overrides require a complete saved view");
  require(view.element_records.size() <= max_records,
          "saved override record budget");
  max_records -= view.element_records.size();
  std::vector<Id> copies;
  for (const auto id : view.element_records) {
    require(id != none && id < saved->objects.objects.size(),
            "saved override element reference");
    const auto &o = saved->objects.objects[id];
    require(o.type == 89 && o.strings.size() == 1,
            "saved override element type");
    // A null serialized class name leaves ElementRecord.class_id=-1; Apply
    // returns without changing the element, not an empty override snapshot.
    if (o.strings[0] == none)
      continue;
    if (resolve_string(saved->objects, o.strings[0]) ==
        "LcOpShadOverridesElement") {
      require(o.integers.size() % 2 == 0, "saved override pair count");
      require(o.integers.size() / 2 <= max_records,
              "saved override pair budget");
      max_records -= o.integers.size() / 2;
      copies.push_back(id);
    }
  }
  if (copies.empty())
    return *this;
  const auto chunk = std::string_view(products.chunks[block].name);
  const auto slash = chunk.rfind('\\');
  const auto scope =
      slash == chunk.npos ? std::string_view{} : chunk.substr(0, slash);
  Id model = none;
  for (Id m = 0; m < scene.models.size(); ++m)
    if (scene.models[m].name == scope) {
      require(model == none, "ambiguous saved override model namespace");
      model = m;
    }
  require(model != none, "saved override source model missing");
  require(!saved->implicit_node_map, "saved override implicit path context");
  auto out =
      std::make_shared<Impl>(*impl_); // unchanged sparse maps stay shared
  auto &binding = out->models[model];
  for (const auto id : copies) {
    const auto &o = saved->objects.objects[id];
    const uint64_t key = (uint64_t(block) << 32) | id;
    const uint64_t units = 1 + o.integers.size() / 2;
    std::shared_ptr<const Impl::Words> words;
    {
      std::lock_guard lock(out->saved_cache->mutex);
      if (const auto it = out->saved_cache->words.find(key);
          it != out->saved_cache->words.end())
        words = it->second;
      else
        require(units <= out->saved_cache->remaining,
                "saved override cache budget");
    }
    if (!words) {
      auto compiled = std::make_shared<Impl::Words>();
      const auto *copy = legacy_element_copy(saved->objects, id);
      SavedElementTargets local;
      if (copy) {
        require(bool(copy->node_map), "saved override requires a node map");
        local = resolve_saved_element_paths(scene, model, *saved, id);
        require(local.complete, "unresolved saved override path map");
      }
      for (size_t i = 0; i < o.integers.size(); i += 2) {
        require(o.integers[i] != 0, "saved override embedded terminator");
        const auto path = copy ? local.nodes.at(i / 2) : o.integers[i + 1];
        if (path == none)
          continue;
        require(copy || (saved->associations_verified && saved->model == model),
                "saved override path association unavailable");
        (void)path_object(scene.models[model], path);
        const auto mask = scene.version < 78 ? 0x13u : 0x17u;
        (*compiled)[path] |= uint16_t(o.integers[i] & mask);
      }
      // Compilation is outside the lock. Racing compilers converge on one
      // immutable shared map; ordinary per-path resolve never locks.
      std::lock_guard lock(out->saved_cache->mutex);
      if (const auto it = out->saved_cache->words.find(key);
          it != out->saved_cache->words.end())
        words = it->second;
      else {
        require(units <= out->saved_cache->remaining,
                "saved override cache budget");
        words = out->saved_cache->words.emplace(key, std::move(compiled))
                    .first->second;
        out->saved_cache->remaining -= units;
      }
    }
    // ElementCopy::Apply replaces its complete element even in version>=437;
    // the copy payload remains the legacy zero-terminated list format.
    binding = {
        NodeOverrideStatus::resolved, block, true, std::move(words), item, id};
  }
  auto result = *this;
  result.impl_ = std::move(out);
  return result;
}
#include "project_overrides.inc"
} // namespace nwd
