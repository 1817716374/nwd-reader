#pragma once
#include "nwd/rcp_annotations.hpp"
#include <map>

namespace nwd::detail {
inline RcpAnnotationLink
rcp_guid_link(const std::map<RcpAnnotationGuid, Id> &by_guid,
              const RcpAnnotationGuid &guid) noexcept {
  if (guid == RcpAnnotationGuid{})
    return {};
  auto it = by_guid.find(guid);
  if (it == by_guid.end())
    return {RcpIdentityLinkStatus::no_match, none};
  if (it->second == none)
    return {RcpIdentityLinkStatus::ambiguous, none};
  return {RcpIdentityLinkStatus::unique, it->second};
}
} // namespace nwd::detail
