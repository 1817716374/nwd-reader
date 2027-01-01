#pragma once
#include "nwd/reader.hpp"

namespace nwd::detail {
// Follow only the named navigator group and leaf, without native recursion.
template <class Group, class Leaf>
void rcp_visit_tree(const RcpXmlDocument &xml, Id tree, std::string_view group,
                    std::string_view leaf, Group on_group, Leaf on_leaf) {
  if (tree == none)
    return;
  struct Frame {
    Id next, parent;
  };
  const auto all = xml.nodes();
  std::vector<Frame> stack{{all[tree].first_child, none}};
  while (!stack.empty()) {
    const auto [node, parent] = stack.back();
    if (node == none) {
      stack.pop_back();
      continue;
    }
    const auto &item = all[node];
    stack.back().next = item.next_sibling;
    if (item.kind != RcpXmlNodeKind::element)
      continue;
    if (item.name == group) {
      Id id = on_group(node, parent);
      stack.push_back({item.first_child, id});
    } else if (item.name == leaf)
      on_leaf(node, parent);
  }
}
template <class T>
void rcp_navigator_fields(const RcpXmlDocument &xml, T &record, Id node,
                          Id parent) {
  record.xml_node = node;
  record.parent_group = parent;
  record.id = xml.attribute(node, "ID");
  record.title = xml.attribute(node, "Title");
  if constexpr (requires { record.visible; }) {
    record.visible = xml.attribute(node, "Visible");
    record.isolate_visible = xml.attribute(node, "IsolateVisible");
  }
  if constexpr (requires { record.virtual_scan; })
    record.virtual_scan = xml.attribute(node, "VirtualScan");
}
} // namespace nwd::detail
