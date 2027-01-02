// Included inside namespace nwd in project.cpp to reuse the source-model
// attribute decoder and the same checked matrix composition as frame queries.
namespace {
bool single_priority(MetadataRegistry profile) {
  return profile == MetadataRegistry::manage_2026 ||
         profile == MetadataRegistry::freedom_2027;
}
double priority_product(double a, double b, MetadataRegistry profile) {
  if (!std::isfinite(a) || !std::isfinite(b))
    return 0;
  if (single_priority(profile)) {
    constexpr double limit = std::numeric_limits<float>::max();
    if (std::abs(a) > limit || std::abs(b) > limit)
      return 0;
    return static_cast<float>(a) * static_cast<float>(b);
  }
  return a * b;
}
} // namespace

std::vector<FragmentOverrides>
fragment_overrides(const Model &source, const NodeOverrideIndex &state,
                   Id model_id, uint64_t max_paths) {
  detail::require(source.paths.size() <= max_paths && source.paths.size() < none,
                  "fragment override path limit");
  std::vector<FragmentOverrides> out;
  out.reserve(source.paths.size());
  for (Id id = 0; id < source.paths.size(); ++id) {
    const Id parent = source.paths[id].parent;
    detail::require(id ? parent < id : parent == none,
                    "invalid fragment override ancestry");
    if (id && out[parent].status != NodeOverrideStatus::resolved) {
      out.push_back(out[parent]);
      continue;
    }
    const auto current = state.resolve(model_id, id);
    detail::require(current.model == &source, "fragment override model mismatch");
    uint8_t mask = 0;
    if (current.status == NodeOverrideStatus::resolved)
      mask = uint8_t((current.flags & 0x17) | (id ? out[parent].mask : 0));
    out.push_back({current.status, mask});
  }
  return out;
}

FragmentUpdateIndex::FragmentUpdateIndex(const Model &m, MetadataRegistry profile,
                                         uint64_t max_paths, uint64_t max_frames,
                                         uint64_t max_attributes)
    : model_(&m), profile_(profile) {
  detail::require(single_priority(profile) ||
                      profile == MetadataRegistry::freedom_2013 ||
                      profile == MetadataRegistry::exporter_2017,
                  "invalid fragment update profile");
  detail::require(m.paths.size() <= max_paths && m.paths.size() < none,
                  "fragment update path limit");
  paths_.resize(m.paths.size());
  frames_.push_back({identity(), false});
  for (Id id = 0; id < paths_.size(); ++id) {
    const Id parent = m.paths[id].parent;
    detail::require(id ? parent < id : parent == none,
                    "invalid fragment update ancestry");
    if (id ? !paths_[parent].available : m.missing_partition())
      continue;
    auto &e = paths_[id];
    if (id)
      e = paths_[parent];
    e.available = false;
    const Object *node;
    try {
      node = &path_object(m, id);
    } catch (const Error &) {
      continue;
    }
    const auto original = node_original_overrides(*node, m.fragment_version);
    if (!original)
      continue;
    e.original |= *original;
    detail::require(node->attributes.size() <= max_attributes,
                    "fragment update attribute limit");
    max_attributes -= node->attributes.size();
    FragmentMatrix full;
    bool changed = false;
    try {
      for (auto ref : node->attributes) {
        if (ref.object == none) {
          require_attribute_page(m, ref);
          continue;
        }
        const auto &o = resolve_object(m, ref);
        if (o.type == 35) {
          ++e.priorities;
          const auto p = semantic_priority(o);
          e.product = p ? priority_product(e.product, p->priority, profile) : 0;
        } else if (o.type >= 38 && o.type <= 41) {
          ++e.transforms;
          if (o.type == 38 || e.frame == none)
            continue;
          try {
            detail::require(o.type != 39 || !o.integers.empty(),
                            "missing transform orientation");
            const bool reverse = o.type == 39 && o.integers.front() != 0;
            full = compose_frames(changed ? full : frames_[e.frame],
                                  {attribute_matrix(&o), reverse});
            changed = true;
          } catch (const Error &) {
            e.frame = none; // retain independent priority and overrides
          }
        }
      }
    } catch (const Error &) {
      continue;
    }
    if (changed && e.frame != none) {
      detail::require(frames_.size() - 1 < max_frames && frames_.size() < none,
                      "fragment update frame limit");
      e.frame = static_cast<Id>(frames_.size());
      frames_.push_back(full);
    }
    e.available = true;
  }
}
const FragmentUpdateIndex::Entry &FragmentUpdateIndex::entry(Id path) const {
  detail::require(path < paths_.size() && paths_[path].available,
                  "fragment update path unavailable");
  return paths_[path];
}
std::optional<double> FragmentUpdateIndex::factor(const Entry &e) const {
  return SemanticPriority{e.product, {}}.instance_factor(profile_);
}
FragmentPathUpdate FragmentUpdateIndex::path(Id path) const {
  const auto &e = entry(path);
  return {e.original, e.priorities, e.transforms, factor(e)};
}
const FragmentMatrix &FragmentUpdateIndex::path_matrix(Id path) const {
  const Id frame = entry(path).frame;
  detail::require(frame != none, "fragment update matrix unavailable");
  return frames_[frame];
}
std::optional<double> FragmentUpdateIndex::precision(Id id) const {
  const auto &m = *model_;
  detail::require(id < m.instances.size(), "invalid fragment update instance");
  const auto &i = m.instances[id];
  const auto scale = factor(entry(i.path));
  detail::require(i.geometry_reference < m.geometry_references.size(),
                  "invalid fragment update geometry reference");
  const float t = m.geometry_references[i.geometry_reference].tolerance;
  if (!scale || !std::isfinite(t))
    return {};
  const double value = priority_product(t, *scale, profile_);
  if (!std::isfinite(value))
    return {};
  return value;
}
std::optional<FragmentRunCandidate> FragmentUpdateIndex::run(Id id) const {
  const auto &m = *model_;
  detail::require(id < m.instances.size(), "invalid fragment update instance");
  const auto &i = m.instances[id];
  if (fragment_flags(m, i).has_internal_frame())
    return {};
  detail::require(i.geometry_reference < m.geometry_references.size(),
                  "invalid fragment update geometry reference");
  const auto &origin = m.geometry_references[i.geometry_reference].origin;
  auto g = identity();
  std::copy(origin.begin(), origin.end(), g.begin() + 12);
  auto raw = compose_frames(path_matrix(i.path), {g, false});
  const double tol = profile_ == MetadataRegistry::freedom_2027
                         ? static_cast<double>(1e-5f)
                         : 1e-5;
  const auto ev = detail::evaluate_tagged_transform(raw.matrix, 23, tol);
  const auto f = ev.flags;
  const uint32_t type = (f & 4) ? 17 : (f & 2) ? 16 : (f & 1) ? 15 : f ? 14 : 0;
  // SetTransform elides a translation only on exact component equality.
  // Older streams serialize that translation explicitly.
  const bool fallback = type == 14 && m.fragment_version >= 27 &&
                        std::equal(origin.begin(), origin.end(),
                                   ev.matrix.begin() + 12);
  return FragmentRunCandidate{raw, {ev.matrix, raw.reverses}, type, fallback};
}
