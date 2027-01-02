#include <nwd/grid.hpp>
#include <nwd/light.hpp>
#include "light_block.hpp"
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

namespace {
const ProjectSource &placement_source(const Project &project, Id node) {
  require(node < project.nodes.size(), "occurrence outside project");
  const auto id = project.nodes[node].source;
  require(id < project.sources.size(), "source outside project");
  return project.sources[id];
}

// Replay Action2 from the owning model or SceneSet outward. Each consumer
// decides which properties change and whether a scale factor is needed.
template <class Visit>
uint32_t placement_actions(const Project &project, Id node,
                           const ProjectSource &source, std::string_view name,
                           Visit visit) {
  const auto &start = project.nodes[node];
  uint32_t units;
  require(start.status == "loaded" && start.placement_supported,
          "unplaced element node");
  const Model *model = nullptr;
  Id link = node;
  if (source.nwf) {
    require(start.model == none && source.nwf->path_map_namespace == name,
            "wrong NWF element context");
    units = source.nwf->linear_units;
  } else {
    require(source.scene && start.model < source.scene->models.size(),
            "expected element model occurrence");
    model = &source.scene->models[start.model];
    require(model->name == name && model->linear_units >= 0,
            "wrong element model or unknown units");
    for (const auto &other : source.scene->models)
      require(&other == model || other.name != name,
              "ambiguous element model namespace");
    units = static_cast<uint32_t>(model->linear_units);
    link = start.parent;
    require(link < node && project.nodes[link].source == start.source,
            "invalid element model parent");
  }
  for (;;) {
    const auto &occ = project.nodes[link];
    require(occ.status == "loaded" && occ.placement_supported &&
                occ.model == none,
            "unplaced element reference");
    if (occ.parent == none) {
      require(occ.reference == none, "element reference without parent");
      break;
    }
    require(occ.parent < link, "invalid element reference ancestry");
    const auto &parent = project.nodes[occ.parent];
    require(parent.source < project.sources.size() &&
                project.sources[parent.source].nwf,
            "element reference without SceneSet");
    const auto &nwf = *project.sources[parent.source].nwf;
    require(occ.reference < nwf.references.size(),
            "element reference outside SceneSet");
    const auto &ref = nwf.references[occ.reference];
    if (model) {
      visit(link, detail::prepare_reference_base_action(*model, ref,
                                                        nwf.linear_units));
      model = nullptr;
    } else {
      const auto identity = detail::matrix4::identity();
      const auto next = detail::reference_unit_transform(units, identity, ref,
                                                         nwf.linear_units);
      const auto action = detail::prepare_model_base_action(
          identity, next.matrix, next.orientation_hint);
      visit(link, detail::ReferenceBaseAction{action, next.input_units,
                                              next.output_units});
    }
    units = nwf.linear_units;
    link = occ.parent;
  }
  return units;
}
} // namespace

ProjectGridPlacement::ProjectGridPlacement(const Project &project, Id node,
                                           Id block) {
  const auto &source = placement_source(project, node);
  const auto *products = products_of(source);
  require(products != nullptr, "grid placement requires product data");
  const auto name = prefix(*products, block);
  const auto &record = products->blocks[block];
  grids_ = std::get_if<Grids>(&record.value);
  require(record.status == ProductStatus::decoded && grids_,
          "grid block not decoded");
  root_units_ = placement_actions(
      project, node, source, name, [&](Id link, const auto &a) {
        steps_.push_back(step(link, a));
      });
  meters_per_unit_ = detail::grid_unit_meters(root_units_);
}

ProjectLightPlacement::ProjectLightPlacement(const Project &project, Id node,
                                             Id block) {
  const auto &source = placement_source(project, node);
  const auto *products = products_of(source);
  require(products != nullptr, "light placement requires product data");
  const auto b = detail::light_block(*products, block, nullptr);
  saved_ = &b.saved;
  root_units_ = placement_actions(
      project, node, source, b.prefix, [&](Id link, const auto &a) {
        const auto &d = a.action.delta;
        auto m = detail::affine_from_tagged_transform(d.matrix, d.flags);
        steps_.push_back({link, d.flags, a.input_units, a.output_units, m});
      });
  meters_per_unit_ = detail::grid_unit_meters(root_units_);
}

PlacedLight ProjectLightPlacement::light(Id item) const {
  require(item < saved_->items.size(), "light item outside block");
  const auto &entry = saved_->items[item];
  require(entry.light && entry.parent == none, "expected top-level light item");
  PlacedLight out;
  out.handles = *entry.light;
  auto &h = out.handles;
  const auto type = detail::checked_light_type(entry);
  if (h.object != none) {
    require(h.object < saved_->objects.objects.size(), "saved light ID");
    const auto &o = saved_->objects.objects[h.object];
    require(o.type == type, "inconsistent light object");
    if (auto f = metadata_distant_light_fields(o))
      out.direction = f->direction;
    else if (auto fields = metadata_light_fields(o)) {
      out.position = fields->position;
      out.direction = fields->direction;
    } else
      throw Error("invalid light geometry");
  }
  for (const auto &s : steps_) {
    if (!s.flags)
      continue;
    auto transform = [&](std::array<double, 3> &point) {
      const auto p = point;
      const auto &m = s.affine;
      for (unsigned i = 0; i < 3; ++i) {
        point[i] = ((m[i] * p[0] + m[i + 4] * p[1]) + m[i + 8] * p[2]) +
                   m[i + 12];
        require(std::isfinite(point[i]), "nonfinite light placement");
      }
    };
    transform(h.position);
    transform(h.target);
    if (h.object != none)
      out.geometry_updated = true;
  }
  if (out.geometry_updated) {
    if (h.kind != SavedLightKind::distant)
      out.position = h.position;
    out.direction = h.direction();
  }
  return out;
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
