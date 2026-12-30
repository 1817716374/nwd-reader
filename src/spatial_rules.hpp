#pragma once
#include "internal.hpp"

namespace nwd::detail {
// Tags in the hierarchy stream. ObjectGraph static group/leaf class
// numbers are 1/2 and must be translated before calling this helper.
inline void check_spatial_tag(uint32_t version, Id parent_tag, Id tag) {
  if (tag > 5)
    throw UnsupportedLayout("spatial node type " + std::to_string(tag));
  if (tag >= 4 && version < 77)
    throw UnsupportedLayout("spatial node requires version 77");
  switch (parent_tag) {
  case none: // root: nullable traversable
    require(tag != 1, "bare spatial shape at partition root");
    return;
  case 2: // static leaf
    require(tag == 1, "static spatial leaf requires shape children");
    return;
  case 3: // static group: a direct shape gets a runtime leaf wrapper
    require(tag != 0 && tag != 5, "invalid static spatial group child");
    return;
  case 5: // dynamic group
    require(tag == 2 || tag == 4 || tag == 5,
            "invalid dynamic spatial group child");
    return;
  default:
    throw Error("invalid spatial parent");
  }
}
} // namespace nwd::detail
