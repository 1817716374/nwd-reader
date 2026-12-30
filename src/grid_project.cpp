#include <nwd/grid.hpp>
#include "internal.hpp"
#include "matrix4.hpp"
#include "model_base_action.hpp"
#include "tagged_transform.hpp"
#include "grid_project.hpp"
#include <cmath>
#include <map>

namespace nwd {
namespace {
using detail::require;
std::string_view prefix(const ProductData &products, Id block) {
  require(block < products.blocks.size() && block < products.chunks.size(),
          "grid block outside products");
  const std::string_view name = products.chunks[block].name;
  const auto slash = name.rfind('\\');
  require(name.substr(slash == name.npos ? 0 : slash + 1) == "LcOpGridElement",
          "unexpected grid block kind");
  return slash == name.npos ? std::string_view{} : name.substr(0, slash);
}
const ProductData *products_of(const ProjectSource &source) {
  return source.products
             ? source.products.get()
             : (source.scene ? source.scene->products.get() : nullptr);
}
struct Owner {
  Id model = none;
  GridBindingStatus status = GridBindingStatus::unmatched_namespace;
};
using Owners = std::map<std::string_view, Owner, std::less<>>;
Owners owners(const ProjectSource &source) {
  Owners table;
  if (source.nwf) {
    table.emplace(source.nwf->path_map_namespace,
                  Owner{none, GridBindingStatus::bound});
  } else if (source.scene) {
    const auto &models = source.scene->models;
    require(models.size() < none, "grid model count limit");
    for (Id i = 0; i < models.size(); ++i) {
      auto [it, inserted] =
          table.try_emplace(models[i].name, Owner{i, GridBindingStatus::bound});
      if (!inserted)
        it->second = {none, GridBindingStatus::ambiguous_namespace};
    }
  }
  return table;
}
GridPlacementStep step(Id link, const detail::ReferenceBaseAction &action) {
  const auto &delta = action.action.delta;
  GridPlacementStep result;
  result.reference_node = link;
  result.flags = delta.flags;
  result.input_units = action.input_units;
  result.output_units = action.output_units;
  result.affine =
      detail::affine_from_tagged_transform(delta.matrix, delta.flags);
  if (action.action.update_required) {
    const auto s =
        detail::factor_tagged_transform(delta.matrix, delta.flags).scales;
    result.scale = std::abs(((s[0] + s[1]) + s[2]) / 3);
    require(std::isfinite(result.scale) && result.scale > 0,
            "invalid reference grid scale");
  }
  return result;
}
} // namespace

std::vector<ProjectGridBlock> project_grid_blocks(const Project &project,
                                                  uint64_t limit) {
  require(project.nodes.size() < none && project.sources.size() < none,
          "grid project size limit");
  std::vector<ProjectGridBlock> result;
  using Key = std::pair<Id, Id>;
  std::map<Key, std::vector<Id>> occurrences;
  std::vector<bool> placed(project.nodes.size());
  for (Id i = 0; i < project.nodes.size(); ++i) {
    const auto &node = project.nodes[i];
    placed[i] =
        node.status == "loaded" && node.placement_supported &&
        (node.parent == none || (node.parent < i && placed[node.parent]));
    if (node.source >= project.sources.size())
      continue;
    const auto &s = project.sources[node.source];
    if ((s.nwf && node.model == none) || (s.scene && node.model != none))
      occurrences[{node.source, node.model}].push_back(i);
  }
  for (Id sid = 0; sid < project.sources.size(); ++sid) {
    const auto &source = project.sources[sid];
    const auto *products = products_of(source);
    if (!products)
      continue;
    require(products->chunks.size() == products->blocks.size() &&
                products->blocks.size() < none,
            "invalid grid product directory");
    Owners table;
    bool initialized = false;
    for (Id b = 0; b < products->blocks.size(); ++b) {
      const auto &name = products->chunks[b].name;
      if (name != "LcOpGridElement" && !name.ends_with("\\LcOpGridElement"))
        continue;
      const auto &block = products->blocks[b];
      auto append = [&](Id node, GridBindingStatus status) {
        require(result.size() < limit, "grid occurrence limit");
        result.push_back({sid, b, node, status});
      };
      if (!initialized) {
        table = owners(source);
        initialized = true;
      }
      const auto it = table.find(prefix(*products, b));
      if (it == table.end()) {
        append(none, source.nwf ? GridBindingStatus::outside_selection
                                : GridBindingStatus::unmatched_namespace);
        continue;
      }
      if (it->second.status != GridBindingStatus::bound) {
        append(none, it->second.status);
        continue;
      }
      const auto found = occurrences.find({sid, it->second.model});
      if (found == occurrences.end()) {
        append(none, GridBindingStatus::outside_selection);
        continue;
      }
      for (Id node : found->second) {
        const bool decoded = block.status == ProductStatus::decoded &&
                             std::holds_alternative<Grids>(block.value);
        append(node, !decoded        ? GridBindingStatus::incomplete_block
                     : !placed[node] ? GridBindingStatus::unplaced
                                     : GridBindingStatus::bound);
      }
    }
  }
  return result;
}

ProjectGridPlacement::ProjectGridPlacement(const Project &project, Id node,
                                           Id block) {
  require(node < project.nodes.size(), "grid occurrence outside project");
  const auto &start = project.nodes[node];
  require(start.source < project.sources.size(), "grid source outside project");
  const auto &source = project.sources[start.source];
  const auto *products = products_of(source);
  require(products != nullptr, "grid placement requires product data");
  const auto name = prefix(*products, block);
  const auto &record = products->blocks[block];
  grids_ = std::get_if<Grids>(&record.value);
  require(record.status == ProductStatus::decoded && grids_,
          "grid block not decoded");
  require(start.status == "loaded" && start.placement_supported,
          "unplaced grid node");
  const Model *model = nullptr;
  Id link = node;
  if (source.nwf) {
    require(start.model == none && source.nwf->path_map_namespace == name,
            "wrong NWF grid context");
    root_units_ = source.nwf->linear_units;
  } else {
    require(source.scene && start.model < source.scene->models.size(),
            "expected grid model occurrence");
    model = &source.scene->models[start.model];
    require(model->name == name && model->linear_units >= 0,
            "wrong grid model or unknown units");
    for (const auto &other : source.scene->models)
      require(&other == model || other.name != name,
              "ambiguous grid model namespace");
    root_units_ = static_cast<uint32_t>(model->linear_units);
    link = start.parent;
    require(link < node && project.nodes[link].source == start.source,
            "invalid grid model parent");
  }
  for (;;) {
    const auto &occ = project.nodes[link];
    require(occ.status == "loaded" && occ.placement_supported &&
                occ.model == none,
            "unplaced grid reference");
    if (occ.parent == none) {
      require(occ.reference == none, "grid reference without parent");
      break;
    }
    require(occ.parent < link, "invalid grid reference ancestry");
    const auto &parent = project.nodes[occ.parent];
    require(parent.source < project.sources.size() &&
                project.sources[parent.source].nwf,
            "grid reference without SceneSet");
    const auto &nwf = *project.sources[parent.source].nwf;
    require(occ.reference < nwf.references.size(),
            "grid reference outside SceneSet");
    const auto &ref = nwf.references[occ.reference];
    if (model) {
      steps_.push_back(step(link, detail::prepare_reference_base_action(
                                      *model, ref, nwf.linear_units)));
      model = nullptr;
    } else {
      const auto identity = detail::matrix4::identity();
      const auto next = detail::reference_unit_transform(root_units_, identity,
                                                         ref, nwf.linear_units);
      steps_.push_back(
          step(link, {detail::prepare_model_base_action(identity, next.matrix,
                                                        next.orientation_hint),
                      next.input_units, next.output_units}));
    }
    root_units_ = nwf.linear_units;
    link = occ.parent;
  }
  meters_per_unit_ = detail::grid_unit_meters(root_units_);
}

GridSystemView ProjectGridPlacement::view(Id id) const {
  require(id < grids_->systems.size(), "grid system outside block");
  GridSystemView result(grids_->systems[id]);
  for (const auto &s : steps_)
    if (s.flags)
      result = result.apply(s.affine, s.scale);
  return result;
}
} // namespace nwd
