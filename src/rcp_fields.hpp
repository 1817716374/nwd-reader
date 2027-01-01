#pragma once
#include "nwd/rcp_annotations.hpp"
#include "rcp_number.hpp"

namespace nwd::detail {
// Shared document, diagnostics and bounded field readers for derived indexes.
struct RcpFields {
  using Key = std::string_view;
  RcpProjectDocument doc;
  const RcpXmlDocument &xml;
  Key limit_message;
  RcpFields(const RcpProjectDocument &source, uint64_t limit, Key message)
      : doc(source), xml(doc.xml()), limit_message(message), remaining(limit) {}
  RcpFields(const RcpFields &) = delete;
  RcpFields &operator=(const RcpFields &) = delete;
  std::vector<RcpViewIssue> issues;
  uint64_t remaining;
  void take() {
    require(remaining != 0, limit_message);
    --remaining;
  }
  void issue(Id i, std::string msg) {
    take();
    issues.push_back({i, std::move(msg)});
  }
  RcpField field(Id i, Key name) const {
    return i == none ? RcpField{} : xml.attribute(i, name);
  }
  template <class F> void each(Id parent, Key name, F f) const {
    if (parent == none)
      return;
    auto nodes = xml.nodes();
    for (Id i = nodes[parent].first_child; i != none; i = nodes[i].next_sibling)
      if (nodes[i].kind == RcpXmlNodeKind::element && nodes[i].name == name)
        f(i);
  }
  Id child(Id parent, Key name) {
    Id result = none;
    bool duplicate = false;
    each(parent, name, [&](Id i) {
      if (result != none)
        duplicate = true;
      result = i;
    });
    if (duplicate) {
      issue(parent, "duplicate RCP element " + std::string(name));
      return none;
    }
    return result;
  }
  std::optional<RcpSavedTransform> transform(Id i) {
    Id node = child(i, "tform");
    if (node == none)
      return {};
    try {
      return rcp_saved_transform(doc, node);
    } catch (const Error &e) {
      issue(node, e.what());
      return {};
    }
  }
  std::optional<int32_t> integer(Id i, Key name) {
    auto text = field(i, name);
    if (!text)
      return {};
    auto n = detail::rcp_integer(*text);
    if (!n)
      issue(i, "invalid integer " + std::string(name));
    return n;
  }
  std::optional<bool> flag(Id i, Key name) {
    if (auto v = integer(i, name))
      return *v != 0;
    return {};
  }
  std::optional<double> number(Id i, Key name) {
    auto text = field(i, name);
    if (!text)
      return {};
    try {
      return detail::rcp_number(text);
    } catch (const Error &) {
      issue(i, "invalid number " + std::string(name));
      return {};
    }
  }
};
} // namespace nwd::detail
