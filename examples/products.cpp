#include <nwd/reader.hpp>
#include <nwd/timeliner.hpp>
#include <nwd/clash.hpp>
#include <iostream>

static const char *status_name(nwd::ProductStatus status) {
  switch (status) {
  case nwd::ProductStatus::decoded:
    return "decoded";
  case nwd::ProductStatus::partial:
    return "partial";
  case nwd::ProductStatus::failed:
    return "failed";
  default:
    return "not handled by product reader";
  }
}
static int run(const std::filesystem::path &path) {
  try {
    nwd::Options options;
    options.threads = 0;
    auto data = nwd::Document(path, options).read_products();
    nwd::SavedReferenceIndex links(data);
    auto refs = links.references();
    for (nwd::Id row = 0; row < refs.size(); ++row) {
      const auto &r = refs[row];
      if (r.target.status == nwd::SavedItemPathStatus::resolved)
        std::cout << "saved reference from block " << r.block << " to "
                  << r.target.block << "/" << r.target.item
                  << " duplicate names=" << r.target.duplicate_names << '\n';
      if (auto matches = links.candidates(row); !matches.empty())
        std::cout << "name candidates for row " << row << ": "
                  << matches.size() << '\n';
    }
    nwd::SelectionSetIndex selection_index(data);
    bool incomplete = false;
    for (std::size_t i = 0; i < data.blocks.size(); ++i) {
      const auto &block = data.blocks[i];
      std::cout << data.chunks[i].name << ": " << status_name(block.status)
                << '\n';
      incomplete |= block.status == nwd::ProductStatus::partial ||
                    block.status == nwd::ProductStatus::failed;
      if (!block.diagnostic.empty())
        std::cerr << block.diagnostic << '\n';
      if (const auto *view = std::get_if<nwd::CurrentView>(&block.value)) {
        if (const auto viewer = view->named_viewer()) {
          std::cout << "  viewer radius=" << viewer->radius
                    << " height=" << viewer->height
                    << " collision=" << viewer->collision_detection
                    << " gravity=" << viewer->gravity << '\n';
          if (viewer->avatar)
            std::cout << "    avatar=" << *viewer->avatar << '\n';
          else
            std::cout << "    avatar=NULL\n";
        }
        if (const auto clip = view->named_clip_settings()) {
          std::cout << "  clip planes=" << view->clip_planes.size()
                    << " linked=" << clip->linked
                    << " current plane=" << clip->current_plane << '\n';
          if (view->clip_declared_plane_count)
            std::cout << "    declared count=" << *view->clip_declared_plane_count << '\n';
          for (std::size_t p = 0; p < view->clip_planes.size(); ++p) {
            const auto plane = view->named_clip_plane(p);
            std::cout << "    alignment=" << plane.alignment;
            if (const auto *frame = std::get_if<nwd::ClipPlaneFrame>(&plane.value))
              std::cout << " state=" << frame->state;
            else
              std::cout << " enabled=" << std::get<nwd::LegacyClipPlane>(plane.value).enabled;
            std::cout << '\n';
          }
        }
        const auto state = view->named_state();
        if (state.focal_distance)
          std::cout << "  focal distance=" << *state.focal_distance << '\n';
        if (state.tool)
          std::cout << "  navigation tool=" << *state.tool
                    << " serialized=" << *state.serialized_tool << '\n';
        if (state.render_settings)
          std::cout << "  viewpoint near=" << state.render_settings->near_distance
                    << " far=" << state.render_settings->far_distance
                    << " shutter seconds=" << state.render_settings->shutter_speed
                    << '\n';
        if (view->parts & 1) {
          const auto &camera = view->camera;
          std::cout << "  camera projection=" << camera.projection
                    << " aspect=" << camera.aspect_ratio()
                    << " height/angle=" << camera.height_field()
                    << " near=" << camera.near_distance()
                    << " far=" << camera.far_distance() << '\n';
          if (const auto up = camera.up_offset_factor())
            std::cout << "    up offset factor=" << *up << '\n';
          if (const auto right = camera.right_offset_factor())
            std::cout << "    right offset factor=" << *right << '\n';
        }
      }
      if (const auto *database =
              std::get_if<nwd::DatabaseLinks>(&block.value)) {
        std::cout << "  database links=" << database->links.size() << '\n';
        for (const auto &link : database->links)
          std::cout << "    name object=" << link.name
                    << " fields=" << link.fields.size()
                    << " connection decoded="
                    << link.tagged_connection.has_value() << '\n';
      }
      if (const auto *database = std::get_if<nwd::FileDatabase>(&block.value)) {
        for (const auto &table : database->tables)
          std::cout << "  table=" << table.name
                    << " columns=" << table.columns.size()
                    << " rows=" << table.rows.size()
                    << " foreign keys=" << table.foreign_keys.size() << '\n';
        for (const auto &name : database->unread_virtual_tables)
          std::cout << "  virtual table not evaluated=" << name << '\n';
      }
      if (const auto *spatial =
              std::get_if<nwd::SpatialHierarchy>(&block.value))
        std::cout << "  spatial nodes=" << spatial->nodes.size()
                  << " associations verified=" << spatial->associations_verified
                  << '\n';
      if (const auto *presenter =
              std::get_if<nwd::PresenterData>(&block.value)) {
        std::cout << "  Presenter materials=" << presenter->materials.size()
                  << " texture mappings=" << presenter->texture_bindings.size()
                  << '\n';
        for (const auto &archive : presenter->archives)
          for (const auto &object : archive.objects)
            for (const auto &field : object.fields)
              if (const auto *text = std::get_if<std::string>(&field.value))
                std::cout << "    " << field.name << ": " << *text << '\n';
      }
      if (const auto *lights = std::get_if<nwd::PresenterLights>(&block.value))
        std::cout << "  Presenter lights=" << lights->lights.size() << '\n';
      if (const auto *fg = std::get_if<nwd::PresenterForeground>(&block.value))
        std::cout << "  foreground archives=" << fg->archives.size() << '\n';
      if (const auto *env = std::get_if<nwd::PresenterEnvironment>(&block.value))
        std::cout << "  environment objects=" << env->archive.objects.size() << '\n';
      if (const auto *rpc = std::get_if<nwd::PresenterRpcData>(&block.value)) {
        for (const auto &entity : rpc->entities)
          std::cout << "  RPC archive=" << entity.archive
                    << " instances=" << entity.positions.size() << '\n';
      }
      if (const auto *style = std::get_if<nwd::RenderStyleData>(&block.value)) {
        if (style->saved_style)
          std::cout << "  saved render style=" << *style->saved_style << '\n';
        if (style->auto_exposure)
          std::cout << "  auto exposure=" << *style->auto_exposure << '\n';
        if (style->legacy_shader)
          std::cout << "  render shader=" << style->legacy_shader->name << '\n';
        if (style->entity)
          std::cout << "  render-style entity objects="
                    << style->entity->objects.size()
                    << " complete=" << style->entity->complete << '\n';
      }
      if (const auto *publish =
              std::get_if<nwd::PublishInformation>(&block.value))
        std::cout << "  title=" << publish->title
                  << " author=" << publish->author << '\n';
      if (const auto *overrides =
              std::get_if<nwd::PropertyOverrides>(&block.value)) {
        for (const auto &record : overrides->records)
          for (const auto &category : record.categories)
            std::cout << (record.node_scope ? "  node" : "  path")
                      << " category=" << category.name
                      << " properties=" << category.properties.size() << '\n';
      }
      if (const auto *links =
              std::get_if<nwd::HyperlinkOverrides>(&block.value))
        std::cout << "  hyperlink paths=" << links->paths.size() << '\n';
      if (const auto *grids = std::get_if<nwd::Grids>(&block.value))
        for (const auto &system : grids->systems)
          std::cout << "  grid=" << system.label
                    << " lines=" << system.lines.size()
                    << " levels=" << system.levels.size() << '\n';
      if (const auto *store = std::get_if<nwd::GuidStore>(&block.value))
        std::cout << "  GUID store present=" << store->present
                  << " entries=" << store->guids.size() << '\n';
      if (const auto *stats = std::get_if<nwd::SceneStatistics>(&block.value))
        std::cout << "  statistics text bytes=" << stats->text.size() << '\n';
      if (block.status == nwd::ProductStatus::decoded) {
        if (auto sim = std::get_if<nwd::TimeLinerSimulation>(&block.value)) {
          const auto settings = sim->settings();
          std::cout << "  duration (seconds)=" << settings.duration_seconds
                    << " interval=" << settings.interval_size
                    << " unit=" << settings.interval_unit_code << '\n';
        }
        const std::string_view name = data.chunks[i].name;
        const auto kind = name.substr(name.rfind('\\') + 1);
        if (kind == "LcTlTimelinerElement" || kind == "LcTlExternalLinksElement") {
          const auto &saved = std::get<nwd::SavedItems>(block.value);
          for (nwd::Id j = 0; j < saved.items.size(); ++j) {
            if (saved.items[j].type != 60)
              continue;
            auto info = nwd::timeliner_source_info(
                data, static_cast<nwd::Id>(i), j,
                nwd::TimeLinerProviderProfile::manage_2026);
            std::cout << "  provider=" << info.provider_id << '\n';
            const auto &source = std::get<nwd::TimeLinerDataSource>(
                saved.items[j].timeliner);
            if (auto csv = nwd::timeliner_csv_mapping(source);
                csv && csv->task_name.position != nwd::none)
              std::cout << "    CSV task name column="
                        << csv->task_name.position << '\n';
            for (const auto &f : info.fields)
              if (f.status == nwd::TimeLinerFieldStatus::resolved)
                std::cout << "    field role=" << static_cast<int>(f.role)
                          << " available index=" << f.available << '\n';
          }
        }
        if (kind == "LcTlTimelinerElement" || kind == "LcTlTasksElement") {
          const auto timeline =
              nwd::timeliner_events(data, static_cast<nwd::Id>(i));
          const auto &playback = timeline.playback;
          const auto &report = playback.source;
          if (playback.status == nwd::TimeLinerPlaybackStatus::ready) {
            std::cout << "  playback start=" << *playback.start
                      << " end=" << *playback.end
                      << " milestones=" << playback.milestones.size()
                      << " events=" << timeline.events.size()
                      << " task paths=" << timeline.bindings.size()
                      << " script actions=" << timeline.actions.size()
                      << " palette=" << timeline.palette.size()
                      << " selection groups=" << timeline.selections.size();
            if (playback.step_seconds)
              std::cout << " step=" << *playback.step_seconds;
            std::cout << '\n';
          }
          const auto &tree = report.tree;
          for (auto r = tree.first_root; r != nwd::none;
               r = tree.nodes[r].next_sibling) {
            if (tree.nodes[r].item == nwd::none)
              std::cout << "  generated root for source slot="
                        << tree.nodes[r].source.index << '\n';
            if (auto cost = report.summaries[r].costs.total())
              std::cout << "  root node=" << r << " cost=" << *cost << '\n';
          }
          const auto summaries =
              nwd::timeliner_task_summaries(data, static_cast<nwd::Id>(i));
          for (const auto &row : summaries) {
            std::cout << "  task item=" << row.item
                      << " children=" << row.child_count
                      << " summary status=" << static_cast<int>(row.schedule.status());
            if (row.source_root != nwd::none)
              std::cout << " source root=" << row.source_root;
            if (row.source_conflict)
              std::cout << " source conflict";
            if (auto cost = row.costs.total())
              std::cout << " cost=" << *cost
                        << " complete=" << row.costs.complete();
            std::cout << '\n';
          }
        }
        if (auto rows = std::get_if<nwd::SavedItems>(&block.value);
            rows && rows->legacy_timeliner &&
            !rows->legacy_timeliner->tasks.empty()) {
          const auto tasks =
              nwd::legacy_timeliner_links(data, static_cast<nwd::Id>(i));
          for (std::size_t j = 0; j < tasks.size(); ++j) {
            const auto &task = tasks[j];
            const auto schedule =
                rows->timeliner_schedule(static_cast<nwd::Id>(j));
            std::cout << "  task=" << rows->items[j].name
                      << " date status=" << static_cast<int>(schedule.status());
            if (task.parent.status == nwd::LegacyTimeLinerLinkStatus::resolved)
              std::cout << " parent row=" << task.parent.index;
            if (task.selection_set.status ==
                nwd::LegacyTimeLinerLinkStatus::resolved)
              std::cout << " selection=" << task.selection_set.block << "/"
                        << task.selection_set.index;
            std::cout << '\n';
          }
        }
      }
      if (const auto *definitions =
              std::get_if<nwd::LegacyTimeLinerDefinitions>(&block.value)) {
        std::cout << "  legacy appearances=" << definitions->appearances.size()
                  << " task types=" << definitions->task_types.size()
                  << " default status="
                  << definitions->default_status.has_value() << '\n';
        if (block.status == nwd::ProductStatus::decoded &&
            (!definitions->task_types.empty() || definitions->default_status)) {
          const auto links = nwd::legacy_timeliner_appearance_links(
              data, static_cast<nwd::Id>(i));
          for (const auto &link : links)
            if (link.appearance.status == nwd::LegacyTimeLinerLinkStatus::resolved) {
              const auto &table = std::get<nwd::LegacyTimeLinerDefinitions>(
                  data.blocks[link.appearance.block].value);
              const auto &a = table.appearances[link.appearance.index];
              std::cout << "    appearance=" << a.name
                        << " transparency=" << a.transparency() << '\n';
            }
        }
        for (const auto &task : definitions->task_types)
          std::cout << "    task type=" << task.name
                    << " states=" << task.states.size() << '\n';
      }
      if (const auto *saved = std::get_if<nwd::SavedItems>(&block.value)) {
        auto locate = [&](const nwd::SavedSelection &selection) {
          if (selection.locator.empty())
            return;
          const auto locator = nwd::parse_selection_locator(selection.locator);
          const auto result =
              selection_index.resolve(data.chunks[i].name, locator);
          if (result.select_all)
            std::cout << "    selection scope: all\n";
          for (const auto &target : result.targets) {
            if (target.status == nwd::SelectionTargetStatus::resolved)
              std::cout << "    selection target: block=" << target.block
                        << " item=" << target.item << '\n';
            else
              std::cout << "    selection target status="
                        << static_cast<int>(target.status) << '\n';
          }
          // A resolved saved item can itself contain a dynamic search.
          // Identity lookup does not evaluate that search or expand geometry.
        };
        for (const auto &item : saved->items) {
          std::cout << "  type=" << item.type << " parent=" << item.parent
                    << " name=" << item.name << " complete=" << item.complete
                    << '\n';
          if (item.selection)
            locate(*item.selection);
          if (const auto *test = std::get_if<nwd::ClashTest>(&item.clash)) {
            for (const auto &selection : test->selections)
              locate(selection);
            const auto timing = nwd::clash_test_timing(*test, data.version);
            if (auto run = timing.last_run_unix_seconds)
              std::cout << "    last run (Unix seconds)=" << *run << '\n';
            if (auto step = timing.effective_step_seconds)
              std::cout << "    step (seconds)=" << *step
                        << (timing.stored_step_seconds ? " stored" : " default")
                        << '\n';
          }
          if (const auto *task =
                  std::get_if<nwd::TimeLinerTask>(&item.timeliner)) {
            if (task->implicit_selection)
              locate(*task->implicit_selection);
            if (task->find_selection)
              locate(*task->find_selection);
          }
          if (const auto *result = std::get_if<nwd::ClashResult>(&item.clash)) {
            std::cout << "    distance=" << result->distance
                      << " path links=" << result->path_links[0] << ','
                      << result->path_links[1] << '\n';
            const auto &event = result->simulation;
            if (event.kind() == nwd::ClashSimulationType::timeliner)
              std::cout << "    task=" << event.name
                        << " source=" << event.task_source().value_or("")
                        << " sync ID=" << event.task_sync_id().value_or("") << '\n';
            if (auto time = nwd::clash_event_timing(event)) {
              std::cout << (time->clock == nwd::ClashClock::unix_utc
                                ? "    Unix seconds "
                                : "    animation seconds ")
                        << time->start_seconds << " to " << time->end_seconds
                        << '\n';
              if (auto at = time->minimum())
                std::cout << "    minimum distance at " << at->seconds
                          << " + " << at->fraction << " s\n";
            }
          }
          if (item.sheet_info)
            std::cout << "    sheet=" << item.sheet_info->sheet_id << '\n';
          if (item.file_info)
            std::cout << "    default sheet matches="
                      << item.file_info->default_sheet_matches.size() << '\n';
          if (item.light)
            std::cout << "    light object=" << item.light->object
                      << " position=" << item.light->position[0] << ','
                      << item.light->position[1] << ','
                      << item.light->position[2] << '\n';
          if (item.material_asset != nwd::none)
            std::cout << "    material asset=" << item.material_asset << '\n';
          if (item.keyframe)
            std::cout << "    time=" << item.keyframe->time << '\n';
          if (const auto *task =
                  std::get_if<nwd::TimeLinerTask>(&item.timeliner))
            std::cout << "    task=" << task->display_id
                      << " progress=" << task->progress_percent << '\n';
        }
      }
    }
    // The product reader leaves core model blocks to read_scene()/read_nwf().
    // Exit success here does not imply full document coverage.
    return incomplete ? 3 : 0;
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
    std::cerr << "Usage: nwd_products_example FILE\n";
    return 2;
  }
  return run(argv[1]);
}
