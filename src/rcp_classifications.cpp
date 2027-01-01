#include "nwd/rcp_classifications.hpp"
#include "rcp_number.hpp"

namespace nwd {
namespace {
using detail::require;
using Issues = std::vector<RcpClassificationIssue>;
using Field = std::optional<std::string_view>;
struct Parser {
  const RcpXmlDocument &xml;
  Issues &errors;
  uint64_t remaining;
  void take() {
    require(remaining != 0, "RCP classification record limit");
    --remaining;
  }
  void issue(Id node, std::string message) {
    errors.push_back({node, std::move(message)});
  }
  template <class F> void children(Id parent, std::string_view name, F f) {
    if (parent == none)
      return;
    auto nodes = xml.nodes();
    for (Id i = nodes[parent].first_child; i != none; i = nodes[i].next_sibling)
      if (nodes[i].kind == RcpXmlNodeKind::element && nodes[i].name == name) {
        take();
        f(i);
      }
  }
  std::optional<Id> child(Id parent, std::string_view name) {
    std::optional<Id> found = none;
    children(parent, name, [&](Id i) {
      if (!found)
        return;
      if (*found == none)
        found = i;
      else {
        issue(i, "duplicate " + std::string(name));
        found.reset();
      }
    });
    return found;
  }
  static std::optional<int32_t> integer(Field field) {
    if (!field || field->empty())
      return {};
    auto v = *field;
    if (v.front() == '+' && v.size() > 1 && v[1] != '-')
      v.remove_prefix(1);
    int32_t n{};
    auto end = v.data() + v.size();
    auto r = std::from_chars(v.data(), end, n);
    if (r.ec != std::errc{} || r.ptr != end)
      return {};
    return n;
  }
  std::optional<bool> flag(Id node, Field v) {
    if (!v)
      return {};
    auto n = integer(v);
    if (!n) {
      issue(node, "invalid classification flag");
      return {};
    }
    return *n != 0;
  }
  RcpClassificationDefinition definition(Id node) {
    RcpClassificationDefinition row;
    row.xml_node = node;
    auto id = integer(xml.attribute(node, "Id"));
    if (id && *id >= 0 && *id < 256)
      row.id = static_cast<uint8_t>(*id);
    else
      issue(node, "invalid classification Id");
    row.name = xml.attribute(node, "Name");
    row.visible = flag(node, xml.attribute(node, "Visible"));
    row.locked = flag(node, xml.attribute(node, "Locked"));
    auto c = child(node, "Color");
    if (c && *c != none) {
      try {
        row.rgb = std::array{detail::rcp_number(xml.attribute(*c, "R")),
                             detail::rcp_number(xml.attribute(*c, "G")),
                             detail::rcp_number(xml.attribute(*c, "B"))};
      } catch (const Error &) {
        issue(*c, "invalid classification Color");
      }
    }
    return row;
  }
  RcpClassList list(Id parent, std::string_view key) {
    RcpClassList out;
    auto node = child(parent, key);
    if (!node) {
      out.complete = false;
      return out;
    }
    if (*node == none)
      return out;
    out.xml_node = *node;
    out.value = xml.attribute(*node, "Value");
    if (!out.value) {
      issue(*node, "missing classification Value");
      out.complete = false;
      return out;
    }
    // Native writers terminate each entry with a space, including the last.
    auto text = *out.value;
    while (!text.empty()) {
      take();
      auto space = text.find(' ');
      if (space == std::string_view::npos) {
        issue(*node, "unterminated classification token ignored");
        out.complete = false;
        break;
      }
      auto n = integer(text.substr(0, space));
      if (!n || *n < 0 || *n > 255) {
        issue(*node, "invalid classification token");
        out.complete = false;
        if (space == 0)
          break;
      } else if (out.ids[*n])
        issue(*node, "duplicate classification token");
      else
        out.ids.set(*n);
      text.remove_prefix(space + 1);
    }
    return out;
  }
  void hidden(RcpClassificationTable &t, const RcpSavedViewQuery &view) {
    t.saved_view = view.index();
    auto node = child(view.view().xml_node, "HiddenClassifications");
    if (!node)
      return;
    t.hidden_complete = true;
    if (*node == none)
      return;
    auto nodes = xml.nodes();
    for (Id i = nodes[*node].first_child; i != none; i = nodes[i].next_sibling)
      if (nodes[i].kind == RcpXmlNodeKind::element &&
          nodes[i].name != "intValue") {
        take();
        issue(i, "unexpected hidden classification");
        t.hidden_complete = false;
      }
    for (auto &entry : view.hidden_classifications()) {
      take();
      if (!entry.value || *entry.value < 0 || *entry.value > 255) {
        issue(entry.xml_node, "invalid hidden classification");
        t.hidden_complete = false;
      } else
        t.hidden.set(*entry.value);
    }
  }
};
} // namespace
struct RcpClassificationIndex::Impl {
  RcpProjectReader project;
  std::vector<RcpClassificationDefinition> rows;
  std::array<Id, 256> first;
  Issues errors;
  Impl(const RcpProjectReader &reader, uint64_t max_records) : project(reader) {
    first.fill(none);
    Parser p{project.project().xml(), errors, max_records};
    auto segments = p.child(p.xml.root(), "PointCloudSegmentList");
    if (!segments)
      return;
    auto manager = p.child(*segments, "ClassificationManager");
    if (!manager)
      return;
    p.children(*manager, "Classification", [&](Id node) {
      auto row = p.definition(node);
      if (row.id) {
        auto &slot = first[*row.id];
        if (slot == none)
          slot = static_cast<Id>(rows.size());
        else
          p.issue(node,
                  "duplicate classification Id, first definition retained");
      }
      rows.push_back(row);
    });
  }
};
RcpClassificationIndex::RcpClassificationIndex(const RcpProjectReader &reader,
                                               uint64_t limit)
    : impl_(std::make_shared<Impl>(reader, limit)) {}
const RcpProjectReader &RcpClassificationIndex::project() const noexcept {
  return impl_->project;
}
std::span<const RcpClassificationDefinition>
RcpClassificationIndex::definitions() const noexcept {
  return impl_->rows;
}
const RcpClassificationDefinition *
RcpClassificationIndex::definition(uint8_t id) const noexcept {
  auto i = impl_->first[id];
  return i == none ? nullptr : &impl_->rows[i];
}
std::span<const RcpClassificationIssue>
RcpClassificationIndex::issues() const noexcept {
  return impl_->errors;
}
struct RcpClassificationScan::Impl {
  RcpClassificationIndex index;
  Id runtime;
  RcpClassificationTable table;
  const RcsReader *reader = nullptr;
  Issues errors;
  Impl(const RcpClassificationIndex &ix, Id id, const RcpSavedViewQuery *view,
       uint64_t limit)
      : index(ix), runtime(id) {
    const auto &project = index.project();
    auto records = project.project().voxel_tree_runtime();
    require(runtime < records.size(),
            "RCP classification runtime out of range");
    Parser p{project.project().xml(), errors, limit};
    const auto &record = records[runtime];
    auto node = record.xml_node;
    if (view) {
      require(&view->document().xml() == &p.xml,
              "RCP classification view belongs to a different document");
      p.hidden(table, *view);
    }
    table.listed = p.list(node, "LidarClassification");
    table.removed = p.list(node, "DeletedClassification");
    table.is_lidar = p.flag(node, record.is_lidar_data);
    const auto &file = project.external_rcs_files()[runtime];
    if (file.runtime_guid) {
      auto match = project.find_scan(*file.runtime_guid);
      if (match.status == RcpScanMatch::Status::matched &&
          match.runtime == runtime)
        reader = file.rcs.get();
    }
    if (file.rcs && !reader)
      p.issue(node, "unverified RCS identity, using project metadata only");
    using Source = RcpClassificationTable::Source;
    bool invalid = false;
    if (reader) {
      const auto &fields = reader->index().other_data_fields;
      for (Id i = 0; i < fields.size(); ++i) {
        auto &field = fields[i];
        if (field.code != 301 && field.code != 302)
          continue;
        p.take();
        if (!field.payload_size_matches_native) {
          p.issue(node, "invalid RCS classification field width");
          if (field.code == 302)
            invalid = true;
          else
            table.is_lidar.reset();
          continue;
        }
        if (field.code == 301)
          table.is_lidar = std::get<bool>(reader->other_data_value(i));
        else {
          auto bytes = reader->raw_other_data_payload(i);
          auto &mask = table.bitmap.emplace();
          for (size_t j = 0; j < mask.size(); ++j)
            mask[j] = bytes[j] != 0;
        }
      }
    }
    if (invalid)
      table.source = Source::unresolved;
    else if (table.bitmap && table.bitmap->any())
      table.source = Source::scan;
    else if (!table.listed.complete)
      table.source = Source::unresolved;
    if (table.source != Source::unresolved && table.removed.complete) {
      auto ids =
          table.source == Source::scan ? *table.bitmap : table.listed.ids;
      table.active = ids & ~table.removed.ids;
    }
  }
  RcpPointClassification classify(uint8_t id, bool raw,
                                  std::optional<bool> region) const noexcept {
    std::optional<bool> removed;
    if (table.removed.ids[id])
      removed = true;
    else if (table.removed.complete)
      removed = false;
    return {id, raw, removed, region};
  }
};
RcpClassificationScan::RcpClassificationScan(
    const RcpClassificationIndex &index, Id runtime,
    const RcpSavedViewQuery *view, uint64_t limit)
    : impl_(std::make_shared<Impl>(index, runtime, view, limit)) {}
Id RcpClassificationScan::runtime() const noexcept { return impl_->runtime; }
const RcpClassificationIndex &RcpClassificationScan::index() const noexcept {
  return impl_->index;
}
const RcpClassificationTable &RcpClassificationScan::table() const noexcept {
  return impl_->table;
}
const RcsReader *RcpClassificationScan::reader() const noexcept {
  return impl_->reader;
}
std::span<const RcpClassificationIssue>
RcpClassificationScan::issues() const noexcept {
  return impl_->errors;
}
std::optional<bool> RcpPointClassification::deleted() const noexcept {
  if (raw_deleted || class_deleted == true || region_deleted == true)
    return true;
  if (class_deleted && region_deleted)
    return false;
  return {};
}
RcpPointClassification
RcpClassificationScan::classify(const RcsRawPoint &point,
                                const RcpPointRegion &region) const noexcept {
  return impl_->classify(point.lidar_classification, point.deleted,
                         region.deleted());
}
// Bytes 6 and 7 of the little-endian position word hold bits 54..61
// and bit 63. Bit 62 is independent of the classification.
static uint8_t packed_class(const uint8_t *point) noexcept {
  return static_cast<uint8_t>((point[6] >> 6) | (point[7] << 2));
}
RcsClassificationCounts rcs_classification_counts(const RcsReader &reader,
                                                  Id voxel) {
  auto bytes = reader.raw_points(voxel);
  RcsClassificationCounts counts;
  for (size_t at = 0; at < bytes.size(); at += 16) {
    const auto *point = bytes.data() + at;
    auto id = packed_class(point);
    ++counts.total[id];
    if (point[7] & 128)
      ++counts.raw_deleted[id];
  }
  return counts;
}
void RcpClassificationScan::points(
    Id voxel, Id first, std::span<RcpPointClassification> output,
    std::span<const RcpPointRegion> regions) const {
  require(reader() != nullptr, "RCP classification requires a matching RCS");
  require(regions.empty() || regions.size() == output.size(),
          "RCP classification region count mismatch");
  auto bytes = reader()->raw_points(voxel);
  const size_t count = bytes.size() / 16;
  require(first <= count && output.size() <= count - first,
          "RCP classification point range");
  // Only the top two bytes of the little-endian position word are needed.
  for (size_t i = 0; i < output.size(); ++i) {
    auto point = bytes.data() + (first + i) * 16;
    output[i] =
        impl_->classify(packed_class(point), (point[7] & 128) != 0,
                        regions.empty() ? std::nullopt : regions[i].deleted());
  }
}
} // namespace nwd
