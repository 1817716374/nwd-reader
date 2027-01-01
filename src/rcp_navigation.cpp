#include "nwd/rcp_navigation.hpp"
#include "rcp_fields.hpp"
#include "rcp_geometry_internal.hpp"
#include "rcp_navigation_internal.hpp"
#include <map>
namespace nwd {
namespace {
using detail::require;
using detail::rcp_geometry::layer_flag;
using Link = RcpIdentityLinkStatus;
using Source = RcpRegionCode::Source;
} // namespace
struct RcpRegionNavigator::Impl : detail::RcpFields {
  std::vector<RcpNavigatorRegionGroup> groups;
  std::vector<RcpNavigatorRegion> regions;
  std::vector<std::vector<Id>> reverse;
  std::array<RcpRegionCode, 128> codes{};
  std::optional<bool> isolated;
  Id first_user = 0;
  bool valid_manager = false, valid_users = false, valid_default = false;
  RcpLayerLink at(int32_t index) const noexcept {
    if (index < -1)
      return {Link::no_match};
    if (!valid_manager)
      return {Link::ambiguous};
    if (index == -1) {
      if (!valid_default || first_user > 1)
        return {Link::ambiguous};
      return first_user == 1 ? RcpLayerLink{Link::unique, 0}
                             : RcpLayerLink{Link::no_match};
    }
    if (!valid_users)
      return {Link::ambiguous};
    auto i = static_cast<size_t>(first_user) + static_cast<size_t>(index);
    if (i >= doc.region_layers().size())
      return {Link::no_match};
    return {Link::unique, static_cast<Id>(i)};
  }
  void check_manager() {
    auto before = issues.size();
    Id list = child(xml.root(), "PointCloudSegmentList");
    Id manager = child(list, "RegionManager");
    valid_manager = issues.size() == before;
    auto check = [&](Key container) {
      auto prev = issues.size();
      Id node = child(manager, container);
      if (node != none) {
        auto all = xml.nodes();
        for (Id i = all[node].first_child; i != none; i = all[i].next_sibling)
          if (all[i].kind == RcpXmlNodeKind::element && all[i].name != "Layer")
            issue(i, "unexpected RCP region layer element");
      }
      return prev == issues.size();
    };
    valid_users = check("RegionArray");
    valid_default = check("DefaultLayer");
    auto layers = doc.region_layers();
    while (first_user < layers.size() && layers[first_user].default_layer)
      ++first_user;
    if (first_user > 1)
      issue(layers[1].xml_node, "multiple default region layers");
    for (const auto &layer : layers)
      if (!layer_flag(layer.visible))
        issue(layer.xml_node, "invalid region Visible flag");
  }
  void build_codes() {
    auto layers = doc.region_layers();
    auto base = at(-1);
    for (int32_t n = 0; n < 128; ++n) {
      auto &out = codes[n];
      if (n == 61) {
        out.source = Source::deleted;
        out.visible = false;
        continue;
      }
      auto target = at(n - 1);
      if (target.status == Link::no_match && n > 0) {
        out.source = Source::outside_array;
        out.visible = true;
        continue;
      }
      if (target.status != Link::unique)
        continue;
      out.layer = target.region_layer;
      out.visibility_layer = out.layer;
      out.source = Source::default_layer;
      if (n) {
        const auto &layer = layers[out.layer];
        auto removed = layer_flag(layer.removed);
        if (!removed) {
          issue(layer.xml_node, "invalid region Removed flag");
          out.source = Source::unresolved;
          out.visibility_layer = none;
          continue;
        }
        out.source = *removed ? Source::removed : Source::user_layer;
        if (*removed)
          out.visibility_layer = base.region_layer;
      }
      if (out.visibility_layer != none)
        out.visible = layer_flag(layers[out.visibility_layer].visible);
    }
  }
  Impl(const RcpProjectDocument &d, uint64_t limit)
      : RcpFields(d, limit, "RCP navigator region record limit") {
    auto layers = doc.region_layers();
    require(layers.size() <= remaining, limit_message);
    remaining -= layers.size();
    reverse.resize(layers.size());
    check_manager();
    build_codes();
    Id nav = child(xml.root(), "ProjectNavigator");
    Id defaults = child(nav, "DefaultRegion");
    Id tree = child(nav, "Regions");
    isolated = flag(tree, "Isolated");
    if (defaults == none && tree == none)
      return;
    std::map<Key, Id> ids;
    for (Id i = 0; i < layers.size(); ++i) {
      auto id = layers[i].id;
      if (!id || id->empty())
        continue;
      auto [it, added] = ids.emplace(*id, i);
      if (!added)
        it->second = none;
    }
    auto add = [&](Id node, Id parent, bool is_default) {
      take();
      Id index = static_cast<Id>(regions.size());
      auto &row = regions.emplace_back();
      detail::rcp_navigator_fields(xml, row, node, parent);
      row.default_region = is_default;
      row.index = integer(node, "Index");
      bool has_index = field(node, "Index").has_value();
      bool has_id = row.id && !row.id->empty();
      if (row.index)
        row.by_index = at(*row.index);
      if (has_id) {
        auto it = ids.find(*row.id);
        if (it == ids.end())
          row.by_id.status = Link::no_match;
        else if (it->second == none || !valid_manager || !valid_users ||
                 !valid_default || (first_user > 1 && it->second < first_user))
          row.by_id.status = Link::ambiguous;
        else
          row.by_id = {Link::unique, it->second};
      }
      // Resolve only when every supplied key supports the same layer and role.
      auto link = has_index ? row.by_index : row.by_id;
      if (has_index && !row.index)
        link = {Link::no_match};
      if (has_index && has_id && row.by_id.region_layer != link.region_layer)
        link = {Link::ambiguous};
      if (row.by_id.status == Link::ambiguous ||
          row.by_index.status == Link::ambiguous)
        link = {Link::ambiguous};
      if (link.status == Link::unique &&
          layers[link.region_layer].default_layer != is_default)
        link = {Link::ambiguous};
      row.layer = link;
      if (link.status == Link::unique)
        reverse[link.region_layer].push_back(index);
      else
        issue(node, "unresolved navigator region identity");
    };
    auto group = [&](Id node, Id parent) {
      take();
      Id slot = static_cast<Id>(groups.size());
      detail::rcp_navigator_fields(xml, groups.emplace_back(), node, parent);
      return slot;
    };
    auto walk = [&] {
      detail::rcp_visit_tree(xml, tree, "RegionGroup", "Region", group,
                             [&](Id i, Id p) { add(i, p, false); });
    };
    if (tree < defaults)
      walk();
    each(defaults, "Region", [&](Id i) { add(i, none, true); });
    if (tree >= defaults)
      walk();
  }
  void check_options(const RcpSavedViewQuery &view,
                     RcpViewFallback fallback) const {
    check_view(view);
    require(fallback == RcpViewFallback::unknown ||
                fallback == RcpViewFallback::project,
            "invalid RCP region fallback");
  }
  static void apply(RcpRegionCode &result, const RcpSavedViewQuery &view,
                    RcpViewFallback fallback) {
    if (result.visibility_layer != none) {
      auto flag = view.layer(result.visibility_layer);
      if (flag.source != RcpViewVisibility::Source::absent ||
          fallback != RcpViewFallback::project)
        result.visible = flag.visible;
    }
  }
  void check_view(const RcpSavedViewQuery &view) const {
    require(&doc.xml() == &view.document().xml(),
            "RCP navigator and view belong to different projects");
  }
};
RcpRegionNavigator::RcpRegionNavigator(const RcpProjectDocument &doc,
                                       uint64_t limit)
    : impl_(std::make_shared<Impl>(doc, limit)) {}
const RcpProjectDocument &RcpRegionNavigator::document() const noexcept {
  return impl_->doc;
}
std::span<const RcpNavigatorRegionGroup>
RcpRegionNavigator::groups() const noexcept {
  return impl_->groups;
}
std::span<const RcpNavigatorRegion>
RcpRegionNavigator::regions() const noexcept {
  return impl_->regions;
}
std::optional<bool> RcpRegionNavigator::isolated() const noexcept {
  return impl_->isolated;
}
std::span<const Id> RcpRegionNavigator::occurrences(Id layer) const {
  require(layer < impl_->reverse.size(), "invalid RCP region layer");
  return impl_->reverse[layer];
}
RcpLayerLink RcpRegionNavigator::layer_at(int32_t index) const noexcept {
  return impl_->at(index);
}
RcpRegionCode RcpRegionNavigator::code(Id n) const {
  require(n < impl_->codes.size(), "RCP region code exceeds seven bits");
  return impl_->codes[n];
}
RcpRegionNavigator::CodeTable RcpRegionNavigator::codes() const noexcept {
  return impl_->codes;
}
RcpRegionNavigator::CodeTable
RcpRegionNavigator::codes(const RcpSavedViewQuery &view,
                          RcpViewFallback fallback) const {
  impl_->check_options(view, fallback);
  auto table = codes();
  for (auto &entry : table)
    Impl::apply(entry, view, fallback);
  return table;
}
RcpRegionCode RcpRegionNavigator::code(Id n, const RcpSavedViewQuery &view,
                                       RcpViewFallback fallback) const {
  impl_->check_options(view, fallback);
  auto result = code(n);
  Impl::apply(result, view, fallback);
  return result;
}
RcpViewVisibility
RcpRegionNavigator::saved_visibility(Id region,
                                     const RcpSavedViewQuery &view) const {
  impl_->check_view(view);
  require(region < impl_->regions.size(), "invalid RCP navigator region");
  const auto &row = impl_->regions[region];
  if (row.layer.status != Link::unique)
    return {RcpViewVisibility::Source::unresolved, row.xml_node, {}};
  return view.layer(row.layer.region_layer);
}
std::span<const RcpViewIssue> RcpRegionNavigator::issues() const noexcept {
  return impl_->issues;
}
} // namespace nwd
