#include <nwd/reader.hpp>
#include <nwd/fbx.hpp>
#include <nwd/rfa.hpp>
#include <nwd/asset_values.hpp>
#include <nwd/primitives.hpp>
#include <nwd/text.hpp>
#include <nwd/studio.hpp>
#include <iostream>
static void print_record(const nwd::ModelRecord &record) {
  using Scope = nwd::ModelRecordScope;
  switch (record.scope) {
  case Scope::geometry: std::cout << "geometry " << record.index; break;
  case Scope::geometry_page: std::cout << "page " << record.index; break;
  case Scope::metadata: std::cout << "graph " << record.index; break;
  case Scope::shared_nodes: std::cout << "shared"; break;
  }
  if (record.object != nwd::none)
    std::cout << " object " << record.object;
}
static const char *content_status(
    nwd::ExternalGeometryFile::ContentStatus status) {
  using Status = nwd::ExternalGeometryFile::ContentStatus;
  switch (status) {
  case Status::not_applicable: return "not_applicable";
  case Status::disabled: return "disabled";
  case Status::unresolved: return "unresolved";
  case Status::loaded: return "loaded";
  case Status::descriptor_index_missing: return "descriptor_index_missing";
  case Status::descriptor_index_ambiguous:
    return "descriptor_index_ambiguous";
  case Status::descriptor_index_invalid: return "descriptor_index_invalid";
  case Status::descriptor_schema_invalid: return "descriptor_schema_invalid";
  case Status::descriptor_scan_invalid: return "descriptor_scan_invalid";
  case Status::descriptor_scan_unavailable: return "descriptor_scan_unavailable";
  case Status::descriptor_guid_mismatch: return "descriptor_guid_mismatch";
  case Status::unsupported: return "unsupported";
  case Status::failed: return "failed";
  }
  return "unknown";
}
// Query each shared asset once, even if several occurrences select it.
static void inspect_assets(const nwd::Model &model) {
  size_t count = 0, nodes = 0, roles = 0, files = 0, embedded = 0;
  size_t dimensions = 0, named_versions = 0;
  for (const auto &asset : model.assets) {
    if (asset.json.empty() || asset.protein)
      continue;
    const auto data = nwd::asset_values(asset);
    const auto &graph = data.graph;
    for (nwd::Id owner = 0; owner < data.nodes.size(); ++owner) {
      const auto mapping = nwd::texture_mapping(data, owner);
      if (mapping && mapping->scale_meters[0] && mapping->scale_meters[1])
        ++dimensions;
      const auto ids = nwd::asset_identifiers(data, owner);
      if (ids.version.status == nwd::AssetIdentifier::Status::text)
        ++named_versions;
    }
    ++count;
    nodes += graph.nodes.size();
    for (size_t i = 0; i < graph.uris.size(); ++i) {
      const auto &uri = graph.description.uris[i];
      if (uri.thumbnail || uri.value.empty() ||
          !graph.nodes.at(uri.owner).enabled_path)
        continue;
      ++roles;
      const auto &match = graph.uris[i];
      if (match.count != 1)
        continue;
      const auto slot = graph.candidates.at(match.first);
      const auto &target = graph.files.at(slot);
      if (target.file != nwd::none)
        ++files; // Match TextureFile::asset_file within this asset.
      else
        ++embedded; // Read asset.embedded_files.at(target.embedded).bytes.
    }
  }
  if (count)
    std::cout << "JSON assets " << count << ", nodes " << nodes
              << ", nonempty texture URIs " << roles << ", file slots "
              << files << ", embedded matches " << embedded
              << ", maps with physical dimensions " << dimensions
              << ", textual versions " << named_versions << '\n';
}
static int run(const std::filesystem::path &file) {
  try {
    nwd::ProjectOptions options;
    options.reader.threads = 8;
    options.reader.products = true;
    // options.search_paths.push_back(texture_directory);
    // options.remaps.emplace_back(original_name, local_file);
    // options.accept_studio_bounds = true; // See the 3DS matching policy.
    // Optional review of unresolved NWF material links, without applying them.
    options.appearance_recovery = nwd::NwfAppearanceRecovery::inspect;
    options.index_nwf_paths = true;
    auto project = nwd::load_project(file, options);
    size_t available = 0, ambiguous = 0, unresolved = 0;
    for (const auto &use : project.texture_uses) {
      if (use.thumbnail || !use.enabled_path)
        continue;
      if (use.count > 1) {
        ++ambiguous;
        continue;
      }
      // A URI can have both a saved embedded slot and a generated request.
      const auto id = use.count ? project.texture_targets.at(use.first)
                                : use.request;
      if (id == nwd::none)
        continue; // no file and no request, e.g. an empty URI
      const auto &texture = project.textures.at(id);
      if (texture.bytes)
        ++available;
      else
        ++unresolved;
    }
    if (!project.texture_uses.empty())
      std::cout << "Enabled material URIs with bytes " << available
                << ", ambiguous " << ambiguous << ", unavailable "
                << unresolved << '\n';
    const nwd::PathDictionaryIndex dictionaries(project);
    for (const auto &binding : project.product_bindings) {
      if (binding.kind != nwd::ProductBindingKind::property_override ||
          binding.node_scope ||
          binding.status != nwd::ProductBindingStatus::resolved)
        continue;
      const auto hit = dictionaries.find(binding.kind, binding.node,
                                         binding.path, binding.owner);
      if (hit.status == nwd::DictionaryStatus::found &&
          hit.block == binding.block && hit.record == binding.record)
        std::cout << "Property override on occurrence " << binding.node
                  << ", categories " << hit.properties->categories.size()
                  << ", replaced records " << hit.replaced << '\n';
    }
    for (const auto &table : project.nwf_path_tables) {
      size_t missing = 0, reordered = 0, different = 0;
      const auto &node = project.nodes.at(table.owner);
      const auto &saved = project.sources.at(node.source).nwf->paths;
      for (size_t i = 0; i < table.links.size(); ++i) {
        const auto &match = table.links[i];
        missing += match.state == table.missing_state();
        different += match.guid_difference;
        if (match.source_sibling != nwd::none && saved[i].sibling >= 0)
          reordered += match.source_sibling != nwd::Id(saved[i].sibling);
      }
      std::cout << "NWF owner " << table.owner << ", path slots "
                << table.links.size() << ", reordered children " << reordered
                << ", differing GUID prefixes " << different
                << ", no projected target " << missing
                << '\n';
    }
    for (const auto &table : project.nwf_local_path_tables) {
      const bool product = table.domain == nwd::NwfPathDomain::product;
      std::cout << "NWF owner " << table.owner
                << (product ? ", product block " : ", appearance selection ")
                << table.record << ", local path slots " << table.links.size()
                << '\n';
    }
    if (!project.appearance_candidates.empty()) {
      size_t eligible = 0, additional = 0, paths = 0;
      for (const auto &candidate : project.appearance_candidates) {
        if (candidate.evidence == nwd::NwfAppearanceEvidence::eligible)
          ++eligible;
        if (candidate.revision != nwd::NwfRevisionEvidence::none) {
          ++additional;
          paths += candidate.path == nwd::none ? candidate.related_paths.size() : 1;
        }
      }
      std::cout << "NWF material links reviewed "
                << project.appearance_candidates.size()
                << ", unique matches " << eligible
                << ", additional revision candidates " << additional
                << " covering " << paths << " paths" << '\n';
    }
    for (const auto &src : project.sources)
      if (src.studio)
        std::cout << "3DS meshes " << src.studio->meshes.size()
                  << ", materials " << src.studio->materials.size()
                  << ", cameras " << src.studio->cameras.size() << '\n';
    if (!project.studio_bindings.empty())
      std::cout << "3DS path candidates " << project.studio_bindings.size()
                << ", accepted " << options.accept_studio_bounds << '\n';
    // Inspect each source once, even if the project places it many times.
    for (const auto &source : project.sources) {
      if (source.nwf)
        inspect_assets(source.nwf->appearance_values);
      if (source.rfa)
        std::cout << "RFA " << source.rfa->title << ", parameters "
                  << source.rfa->parameters.size() << ", elements "
                  << source.rfa->elements.size() << ", partitions "
                  << source.rfa->partitions.size() << '\n';
      if (source.fbx)
        std::cout << "FBX " << source.fbx->version << ", nodes "
                  << source.fbx->nodes.size() << ", meshes "
                  << source.fbx->meshes.size() << ", materials "
                  << source.fbx->materials.size() << '\n';
      if (source.rcs)
        std::cout << "RCS indexed points "
                  << source.rcs->index().header.indexed_points << '\n';
      if (source.rcp)
        std::cout << "RCP scan records "
                  << source.rcp->external_rcs_files().size() << '\n';
      if (!source.scene)
        continue;
      const auto &scene = *source.scene;
      auto inspect = [&](const nwd::ObjectGraph &graph) {
        for (const auto &entry : graph.schema_attributes) {
          nwd::visit_schema_values(entry.instance, scene.schemas, [](auto path) {
            const auto &leaf = path.back();
            if (leaf.value->type == 0)
              std::cout << leaf.field->name << " = " << leaf.value->number << '\n';
            return true;
          });
        }
      };
      for (const auto &model : scene.models) {
        inspect_assets(model);
        size_t texts = 0, styled = 0;
        for (const auto &geometry : model.geometries) {
          if (const auto text = nwd::text_geometry(model, geometry)) {
            ++texts;
            if (text->style)
              ++styled;
          }
          if (!geometry.billboard)
            continue;
          auto child = nwd::billboard_child(model, geometry);
          while (child.special && child.special->billboard)
            child = nwd::billboard_child(child);
          if (child.primitive)
            std::cout << "billboard vertices " << child.primitive->vertex_count
                      << '\n';
          if (const auto text = nwd::text_geometry(model, child))
            if (text->style && text->text)
              std::cout << "billboard text " << *text->text << '\n';
        }
        if (texts)
          std::cout << "text geometries " << texts << ", styled " << styled
                    << '\n';
        inspect(model.shared_nodes);
        for (const auto &graph : model.graphs)
          inspect(graph);
      }
    }
    for (const auto &w : project.warnings)
      std::cerr << w << '\n';
    for (nwd::Id id = 0; id < project.nodes.size(); ++id) {
      const auto &node = project.nodes[id];
      if (node.model == nwd::none)
        continue;
      const auto &model =
          project.sources[node.source].scene->models[node.model];
      if (!model.paths.empty() && !project.sources[node.source].studio) {
        nwd::ModelIndex index(model);
        const auto boxes = nwd::logical_bounds(model, index);
        const auto &root = boxes.front().path;
        if (root.status == nwd::LogicalBoxStatus::available)
          std::cout << "source X range " << root.bounds[0] << " to "
                    << root.bounds[3] << '\n';
      }
      std::cout << model.name << ": " << model.geometries.size()
                << " shared geometries, " << model.instances.size()
                << " instances, " << model.paths.size() << " paths\n";
      if (!model.instances.empty()) {
        if (const auto &studio = project.sources[node.source].studio) {
          const auto path = model.instances.front().path;
          if (const auto *shape = studio->shape_at(path)) {
            const auto &track = studio->nodes.at(shape->node);
            const auto &mesh = studio->meshes.at(track.mesh);
            const auto &part = mesh.parts.at(shape->part);
            std::cout << "3DS node " << track.id << ", position keys "
                      << track.position.size() << ", source faces "
                      << part.strip_faces.size() << '\n';
          }
        }
        const auto item = nwd::fragment_view(project, id, 0);
        if (item.data && item.data->type >= 94 && item.data->type <= 96) {
          const nwd::PrimitiveView view(*item.data);
          std::cout << "First fragment path " << item.path << ", geometry "
                    << item.geometry << ", primitives " << view.size()
                    << ", texture requests " << item.textures.size() << '\n';
        } else if (item.data) {
          if (const auto circle = nwd::circular_geometry(*item.data))
            std::cout << (circle->second_origin ? "Cylinder" : "Circle")
                      << " radius in geometry space " << circle->radius << '\n';
        }
        if (item.appearance) {
          if (item.material) {
            const auto &m = *item.material;
            auto rgb = m.diffuse();
            std::cout << "diffuse " << rgb[0] << ' ' << rgb[1] << ' ' << rgb[2]
                      << " transparency " << m.transparency() << '\n';
          }
          if (item.asset) {
            const auto &asset = *item.asset;
            if (asset.protein) {
              const auto ref = item.selected;
              const auto &arena = nwd::appearance_arena(project, ref);
              const auto &origin = *asset.protein;
              const auto &graph = origin.record_graph
                                      ? *origin.record_graph
                                      : arena.graphs.at(origin.graph);
              const auto graph_id = origin.record_graph ? 0 : origin.graph;
              const auto fields = nwd::protein_asset_fields(
                  graph, origin.object, project.sources.at(ref.source).version,
                  graph_id);
              nwd::ProteinGraphIndex assets(graph, graph_id);
              std::cout << assets.reachable(origin.object).size()
                        << " connected Protein assets";
              if (fields.ui_name && *fields.ui_name != nwd::none)
                std::cout << ": " << graph.strings.at(*fields.ui_name);
              std::cout << '\n';
            }
          }
        }
        // Throws for unsupported placements such as singular base replacement
        // or nested NWF placement; inspect the raw reference.
        auto matrix = nwd::project_world_matrix(project, id, 0);
        (void)matrix;
      }
    }
    // bytes owns/aliases immutable source storage; no image conversion is
    // required.
    for (const auto &t : project.textures) {
      std::cout << t.alias << ": " << t.status;
      if (t.bytes)
        std::cout << ", " << t.bytes->size() << " bytes";
      if (t.reference)
        std::cout << ", XRef entry " << t.reference->xref_entry
                  << ", resource block " << t.reference->resource_block;
      if (t.asset_file != nwd::none)
        std::cout << ", asset/file " << t.asset << '/' << t.asset_file;
      if (t.protein_uri)
        std::cout << ", Protein object/property/ordinal "
                  << t.protein_uri->owner << '/' << t.protein_uri->property
                  << '/' << t.protein_uri->ordinal << ", enabled path "
                  << t.enabled_path;
      std::cout << '\n';
    }
    for (const auto &r : project.presenter_resources)
      std::cout << "Presenter " << r.source << '/' << r.block << '/'
                << r.archive << '/' << r.object << " " << r.property_name
                << " = " << r.raw_path << " (" << r.status << ", "
                << (r.bytes ? r.bytes->size() : 0) << " bytes)\n";
    for (const auto &r : project.plot_resources) {
      std::cout << "drawing source/model " << r.source << '/' << r.model << ' ';
      print_record(r.record);
      std::cout << " " << r.status << ", file bytes "
                << (r.bytes ? r.bytes->size() : 0) << ", pixel bytes "
                << (r.pixels ? r.pixels->size() : 0) << '\n';
    }
    for (const auto &g : project.external_geometry_files) {
      std::cout << "external source/model " << g.source << '/' << g.model << ' ';
      print_record(g.record);
      std::cout << " " << g.reference->status << ", content "
                << content_status(g.content_status);
      if (g.rcs && g.rcs_voxel != nwd::none) {
        const auto &voxel = g.rcs->index().voxels.at(g.rcs_voxel);
        std::cout << ", RCS voxel " << g.rcs_voxel << ", "
                  << voxel.point_count << " points";
      }
      if (!g.diagnostic.empty())
        std::cout << ", " << g.diagnostic;
      std::cout << '\n';
    }
    return project.complete ? 0 : 3;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
  if (argc != 2) {
    std::cerr << "nwd_project_example INPUT\n";
    return 2;
  }
  return run(std::filesystem::path(argv[1]));
}
