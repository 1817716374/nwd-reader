#pragma once
#include "internal.hpp"

namespace nwd::detail {
struct LightBlock {
  const SavedItems &saved;
  Id model = none;
  std::string_view prefix;
};

inline uint32_t checked_light_type(const SavedItem &item) {
  require(item.light.has_value(), "missing saved light");
  const auto kind = static_cast<uint32_t>(item.light->kind);
  require(kind >= 82 && kind <= 85 && item.type == kind,
          "inconsistent saved light type");
  return kind == 82 ? 28u : kind == 83 ? 27u : 29u;
}

inline LightBlock light_block(const ProductData &data, Id block,
                              const Scene *scene) {
  require(block < data.blocks.size() && block < data.chunks.size(),
          "saved light block missing");
  const auto &b = data.blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  const std::string_view name = data.chunks[block].name;
  const auto split = name.rfind('\\');
  const auto prefix =
      split == name.npos ? std::string_view{} : name.substr(0, split);
  require(saved && b.status == ProductStatus::decoded &&
              name.substr(split == name.npos ? 0 : split + 1) ==
                  "LcOpLightsElement",
          "expected decoded saved light block");
  require((!scene || scene->models.size() < none) && saved->items.size() < none,
          "light index limit");
  Id model = none;
  if (scene) {
    for (Id i = 0; i < scene->models.size(); ++i) {
      if (scene->models[i].name != prefix)
        continue;
      if (model != none)
        return {*saved, none, prefix};
      model = i;
    }
  }
  return {*saved, model, prefix};
}
} // namespace nwd::detail
