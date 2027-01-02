namespace {
ClashTargetMap expand_clashes(detail::SavedPathContext context, Id block,
                              SelectionMemberLimits limits,
                              std::span<const AnimatorFamily> families,
                              std::span<const AnimatorCloud> clouds,
                              std::span<const AnimatorFbx> fbxs) {
  MembershipReader reader(context, limits);
  const auto &data = reader.data;
  require(block < data.blocks.size(), "invalid clash block");
  const auto &name = data.chunks[block].name;
  require(std::string_view(name).substr(name.rfind('\\') + 1) ==
              "LcOpClashElement",
          "expected clash block");
  const auto &b = data.blocks[block];
  const auto *saved = std::get_if<SavedItems>(&b.value);
  require(b.status == ProductStatus::decoded && saved,
          "expected decoded clash block");
  reader.work(saved->items.size());
  require(saved->items.size() < none, "clash item limit");
  AnimatorReader expansion(reader, families, clouds, fbxs);
  auto &map = expansion.out;
  map.owner = context.owner;
  map.block = block;
  auto paths = context.project
                   ? ClashPathIndex(*context.project, fbxs, reader.limits.max_work)
                   : ClashPathIndex(*context.scene, reader.limits.max_work);
  expansion.prepare_conversions(false);
  reader.work(fbxs.size());
  for (auto &input : fbxs)
    if (input.conversion->complete())
      reader.work(input.conversion->links.size());
  ClashTargetMap result;
  result.owner = context.owner;
  result.block = block;
  using S = ClashPathStatus;
  using Key = std::tuple<S, Id, Id, Id, Id, Id, NativeCloudTarget::Kind, Id, Id>;
  std::map<Key, Id> shared;
  for (Id i = 0; i < saved->items.size(); ++i) {
    if (!std::holds_alternative<ClashResult>(saved->items[i].clash))
      continue;
    reader.record(result.results.size());
    auto &row = result.results.emplace_back();
    row.item = i;
    for (size_t side = 0; side < 2; ++side) {
      reader.work();
      auto &v = row.sides[side];
      v = paths.resolve(context.owner, block, i, side);
      // The fallback group describes how we arrived at the leaf. It is
      // not another geometry target. Keep that provenance on the side.
      auto status = v.status == S::fallback ? S::primary : v.status;
      Key key{status, v.node, v.model, v.path, v.fbx, v.rfa_target,
              v.cloud.kind, v.cloud.runtime, v.cloud.voxel};
      Id group = static_cast<Id>(map.groups.size());
      if (status == S::primary || status == S::native_rfa ||
          status == S::native_cloud || status == S::project_root) {
        auto [it, fresh] = shared.try_emplace(key, group);
        if (!fresh) {
          row.groups[side] = it->second;
          continue;
        }
      }
      reader.record(map.groups.size());
      row.groups[side] = expansion.current_group = group;
      auto &g = map.groups.emplace_back();
      switch (status) {
      case S::primary:
        if (v.fbx == none)
          expansion.model(g, none, v.node, v.model, v.path);
        else
          expansion.fbx_file(g, none, v.node, v.path);
        break;
      case S::native_cloud:
        expansion.cloud(g, none, v.cloud);
        break;
      case S::native_rfa:
        expansion.family(g, none, v.node, v.rfa_target);
        break;
      case S::project_root:
        expansion.all(g, none, *saved, i);
        break;
      case S::empty:
        break;
      default:
        expansion.gap(g, AnimatorGap::Reason::unbound, none, v.node);
        break;
      }
    }
  }
  expansion.finish_targets();
  result.groups = std::move(map.groups);
  result.instances = std::move(map.instances);
  return result;
}
} // namespace
ClashTargetMap clash_targets(const Scene &scene, Id block,
                             SelectionMemberLimits limits) {
  return expand_clashes({&scene}, block, limits, {}, {}, {});
}
ClashTargetMap clash_targets(const Project &project, Id owner, Id block,
                             SelectionMemberLimits limits,
                             std::span<const AnimatorFamily> families,
                             std::span<const AnimatorCloud> clouds,
                             std::span<const AnimatorFbx> fbxs) {
  return expand_clashes({nullptr, &project, owner}, block, limits, families,
                        clouds, fbxs);
}
