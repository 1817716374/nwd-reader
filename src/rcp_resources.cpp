#include "nwd/rcp_resources.hpp"
#include "nwd/rcp_registration.hpp"
#include "guid_text.hpp"
#include "rcp_fields.hpp"
#include "rcp_guid_link.hpp"
#include <map>

namespace nwd {
namespace {
using detail::require;
using Guid = RcpAnnotationGuid;
using Link = RcpAnnotationLink;
using Status = RcpIdentityLinkStatus;
using Lookup = std::map<Guid, Id>;
using ImageStatus = RcpImageMember::Status;
Link pair_link(const Lookup &from, const Lookup &to, const Guid &g) noexcept {
  auto target = detail::rcp_guid_link(to, g);
  if (target.status == Status::unique &&
      detail::rcp_guid_link(from, g).status == Status::ambiguous)
    return {Status::ambiguous};
  return target;
}
void jpeg_dimensions(RcpEmbeddedImage &out) {
  const auto &b = out.bytes;
  require(b.size() >= 4 && b[0] == 0xff && b[1] == 0xd8,
          "invalid RCP JPEG signature");
  auto word = [&](size_t i) { return (unsigned(b[i]) << 8) | b[i + 1]; };
  for (size_t i = 2; i < b.size();) {
    require(b[i] == 0xff, "invalid RCP JPEG marker");
    while (i < b.size() && b[i] == 0xff)
      ++i;
    require(i < b.size(), "truncated RCP JPEG marker");
    unsigned marker = b[i++];
    if (marker == 0xda || marker == 0xd9)
      break;
    if (marker == 1 || (marker >= 0xd0 && marker <= 0xd7))
      continue;
    require(marker != 0 && marker != 0xd8 && b.size() - i >= 2,
            "invalid RCP JPEG segment");
    auto len = word(i);
    require(len >= 2 && len <= b.size() - i, "invalid RCP JPEG length");
    if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 &&
        marker != 0xcc) {
      require(len >= 11 && len == 8u + 3u * b[i + 7], "invalid RCP JPEG frame");
      out.height = word(i + 3);
      out.width = word(i + 5);
      require(out.width && out.height, "invalid RCP JPEG dimensions");
      return;
    }
    i += len;
  }
  throw Error("missing RCP JPEG frame");
}
void bitmap_dimensions(RcpEmbeddedImage &out) {
  const auto &b = out.bytes;
  require(b.size() >= 26 && b[0] == 'B' && b[1] == 'M',
          "invalid RCP bitmap header");
  auto read = [&]<class T>(size_t offset, T &v) {
    std::memcpy(&v, b.data() + offset, sizeof(T));
  };
  uint32_t size, offset;
  read(10, offset);
  read(14, size);
  require(size <= b.size() - 14 && offset >= 14ull + size && offset < b.size(),
          "invalid RCP bitmap offsets");
  if (size == 12) {
    uint16_t x, y;
    read(18, x);
    read(20, y);
    out.width = x;
    out.height = y;
  } else {
    require(size >= 40, "unknown RCP bitmap header");
    int32_t x, y;
    read(18, x);
    read(22, y);
    require(x > 0 && y != INT32_MIN, "invalid RCP bitmap dimensions");
    out.width = static_cast<uint32_t>(x);
    out.height = static_cast<uint32_t>(std::abs(y));
  }
  require(out.width && out.height, "empty RCP bitmap");
}
bool jpg(std::string_view name) {
  if (name.size() < 4)
    return false;
  auto x = name.substr(name.size() - 4);
  return x[0] == '.' && (x[1] == 'j' || x[1] == 'J') &&
         (x[2] == 'p' || x[2] == 'P') && (x[3] == 'g' || x[3] == 'G');
}
} // namespace

struct RcpResourceIndex::Impl : detail::RcpFields {
  RcpProjectReader reader;
  RcpProjectMetadata metadata;
  std::vector<RcpPublishInfo> publications;
  std::vector<RcpVirtualScan> virtuals;
  std::vector<RcpAttachment> attachments;
  std::vector<Link> navigator;
  std::vector<RcpAsset> assets;
  Lookup virtual_ids, attachment_ids, asset_ids;
  RcpImageMember preview, screenshot;
  RcpAnnotationRef identity(Id i, Key key, Lookup &ids, Id index) {
    RcpAnnotationRef r{i, field(i, key), {}};
    if (r.value)
      r.guid = detail::read_scan_guid(*r.value);
    if (!r.guid || *r.guid == Guid{}) {
      r.guid.reset();
      issue(i, "invalid or missing resource ID " + std::string(key));
      return r;
    }
    auto [it, added] = ids.emplace(*r.guid, index);
    if (!added) {
      it->second = none;
      issue(i, "duplicate resource ID " + std::string(key));
    }
    return r;
  }
  void info(Id root) {
    auto &m = metadata;
    m.file_version = field(root, "Version");
    m.show_mirror_ball = integer(child(root, "ShowMirrorBall"), "Value");
    m.scans_isolated =
        integer(child(child(root, "ProjectNavigator"), "Scans"), "Isolated");
    Id i = m.xml_node = child(root, "ProjectMetaData");
    m.version = {integer(i, "MajorVersion"), integer(i, "MinorVersion"),
                 integer(i, "PatchVersion")};
    m.oldest_reader = {integer(i, "OldestCompatibleReaderMajorVersion"),
                       integer(i, "OldestCompatibleReaderMinorVersion"),
                       integer(i, "OldestCompatibleReaderPatchVersion")};
    each(i, "SaveInformation", [&](Id j) {
      take();
      m.saves.push_back({j, field(j, "Application"),
                         field(j, "ApplicationVersion"), field(j, "Timestamp"),
                         field(j, "UserId"), integer(j, "Count")});
    });
  }
  void publish(Id i) {
    take();
    publications.push_back(
        {i, field(i, "projectFileId"), field(i, "parentFolderId"),
         field(i, "cloudFilePath"), field(i, "cloudFolderPath"),
         field(i, "userId"), field(i, "lastModifiedDate"), flag(i, "success")});
  }
  void attachment(Id i) {
    using Type = RcpAttachment::Type;
    take();
    auto index = static_cast<Id>(attachments.size());
    auto &a = attachments.emplace_back();
    a.xml_node = i;
    a.uuid = identity(i, "UUID", attachment_ids, index);
    a.saved_type = field(i, "type");
    if (a.saved_type == "ATTACHMENT_TYPE_IMAGE")
      a.type = Type::image;
    else if (a.saved_type == "ATTACHMENT_TYPE_PDF")
      a.type = Type::pdf;
    else if (a.saved_type == "ATTACHMENT_TYPE_BINARY")
      a.type = Type::binary;
    a.source_path = field(i, "sourcePath");
    a.project_path = field(i, "projectPath");
    a.project_relative_path = field(i, "projectRelativePath");
    a.cloud_id = field(i, "attachment360Id");
    a.cloud_version = field(i, "attachment360Ver");
  }
  std::optional<RcpSelectionPoint> point(Id node, bool required, Key x, Key y,
                                         Key z) {
    if (!required && !field(node, x) && !field(node, y) && !field(node, z))
      return {};
    auto a = number(node, x), b = number(node, y), c = number(node, z);
    if (!a || !b || !c) {
      issue(node, "incomplete RCP resource vector " + std::string(x));
      return {};
    }
    return RcpSelectionPoint{*a, *b, *c};
  }
  RcpAssetFrame frame(Id i, Key key) {
    RcpAssetFrame f;
    f.xml_node = child(i, key);
    if (f.xml_node == none)
      return f;
    auto before = issues.size();
    f.transform = transform(f.xml_node);
    if (issues.size() != before)
      return f;
    try {
      f.matrix =
          rcp_placement_matrix(f.transform.value_or(RcpSavedTransform{}));
    } catch (const Error &e) {
      issue(f.xml_node, e.what());
    }
    return f;
  }
  void asset(Id i, Id owner) {
    take();
    auto id = static_cast<Id>(assets.size());
    auto &a = assets.emplace_back();
    a.xml_node = i;
    a.collection_node = owner;
    a.id = identity(i, "AssetId", asset_ids, id);
    a.name = field(i, "AssetName");
    a.bounding_box = frame(i, "AssetBoundingBox");
    if (a.bounding_box.xml_node != none)
      a.size = point(a.bounding_box.xml_node, true, "sizeX", "sizeY", "sizeZ");
    a.landing_plane = frame(i, "AssetLandingPlane");
    each(i, "AssetAttachmentPoints", [&](Id container) {
      each(container, "T", [&](Id n) {
        take();
        a.attachment_points.push_back({n, point(n, true, "x", "y", "z")});
      });
    });
  }
  void panorama(Id i) {
    take();
    auto index = static_cast<Id>(virtuals.size());
    auto &v = virtuals.emplace_back();
    v.xml_node = i;
    v.id = identity(i, "id", virtual_ids, index);
    v.name = field(i, "name");
    v.cloud_id = field(i, "virtualScan360GUID");
    v.cloud_version = field(i, "virtualScan360GUIDver");
    Id node = v.camera_node = child(i, "camera");
    v.center =
        point(node, false, "cameraCenterX", "cameraCenterY", "cameraCenterZ");
    v.up = point(node, false, "cameraUpX", "cameraUpY", "cameraUpZ");
    v.eye = point(node, false, "cameraEyeX", "cameraEyeY", "cameraEyeZ");
  }
  void connect() {
    Lookup ids;
    auto scans = doc.scans();
    require(scans.size() <= remaining, "RCP resource record limit");
    remaining -= scans.size();
    navigator.resize(scans.size());
    for (Id i = 0; i < scans.size(); ++i) {
      auto &scan = scans[i];
      if (!flag(scan.xml_node, "VirtualScan").value_or(false))
        continue;
      identity(scan.xml_node, "ID", ids, i);
    }
    for (Id i = 0; i < scans.size(); ++i) {
      auto &scan = scans[i];
      if (!scan.virtual_scan ||
          !detail::rcp_integer(*scan.virtual_scan).value_or(0))
        continue;
      if (auto g = detail::read_scan_guid(scan.id.value_or("")))
        navigator[i] = pair_link(ids, virtual_ids, *g);
    }
    for (auto &v : virtuals)
      if (v.id.guid)
        v.navigator = pair_link(virtual_ids, ids, *v.id.guid);
  }
  void images(Id root) {
    auto entries = reader.archive().entries();
    Id p = preview.xml_node = child(root, "PreviewImage");
    preview.declared_size = integer(p, "ImageSize");
    if (p != none) {
      if (!preview.declared_size || *preview.declared_size < 0)
        preview.status = ImageStatus::invalid;
      else if (*preview.declared_size > 0)
        preview.status = ImageStatus::missing;
    }
    auto add = [](RcpImageMember &m, Id i) {
      if (m.entry != none || m.status == ImageStatus::ambiguous) {
        m.status = ImageStatus::ambiguous;
        m.entry = none;
      } else {
        m.status = ImageStatus::unique;
        m.entry = i;
      }
    };
    bool candidate = false;
    for (Id j = 0; j < entries.size(); ++j) {
      auto &e = entries[j];
      if (e.directory)
        continue;
      Key name = e.name;
      auto slash = name.find_last_of("/\\");
      if (slash != Key::npos)
        name.remove_prefix(slash + 1);
      if (name == "rs_screenshot__.bmp")
        add(screenshot, j);
      if (!preview.declared_size || *preview.declared_size <= 0 || !jpg(name))
        continue;
      candidate = true;
      if (e.uncompressed_size == static_cast<uint64_t>(*preview.declared_size))
        add(preview, j);
    }
    if (candidate && preview.status == ImageStatus::missing)
      preview.status = ImageStatus::size_mismatch;
  }
  Impl(const RcpProjectReader &source, uint64_t limit)
      : RcpFields(source.project(), limit, "RCP resource record limit"),
        reader(source) {
    auto root = xml.root();
    info(root);
    each(root, "AssetCollection", [&](Id owner) {
      each(owner, "AssetInfo", [&](Id n) { asset(n, owner); });
    });
    images(root);
    auto project = child(root, "Project");
    each(project, "PublishInfo", [&](Id i) { publish(i); });
    each(project, "Attachment", [&](Id i) { attachment(i); });
    each(project, "VirtualScan", [&](Id i) { panorama(i); });
    connect();
  }
};
RcpResourceIndex::RcpResourceIndex(const RcpProjectReader &source,
                                   uint64_t limit)
    : impl_(std::make_shared<Impl>(source, limit)) {}
const RcpProjectReader &RcpResourceIndex::project() const noexcept {
  return impl_->reader;
}
const RcpProjectMetadata &RcpResourceIndex::metadata() const noexcept {
  return impl_->metadata;
}
std::span<const RcpPublishInfo>
RcpResourceIndex::publications() const noexcept {
  return impl_->publications;
}
std::span<const RcpVirtualScan>
RcpResourceIndex::virtual_scans() const noexcept {
  return impl_->virtuals;
}
std::span<const RcpAttachment> RcpResourceIndex::attachments() const noexcept {
  return impl_->attachments;
}
std::span<const RcpAsset> RcpResourceIndex::assets() const noexcept {
  return impl_->assets;
}
RcpAnnotationLink RcpResourceIndex::find_asset(const Guid &g) const noexcept {
  return detail::rcp_guid_link(impl_->asset_ids, g);
}
RcpAnnotationLink
RcpResourceIndex::find_attachment(const Guid &g) const noexcept {
  return detail::rcp_guid_link(impl_->attachment_ids, g);
}
RcpAnnotationLink
RcpResourceIndex::find_virtual_scan(const Guid &g) const noexcept {
  return detail::rcp_guid_link(impl_->virtual_ids, g);
}
RcpAnnotationLink RcpResourceIndex::navigator_virtual_scan(Id i) const {
  require(i < impl_->navigator.size(), "invalid RCP navigator scan index");
  return impl_->navigator[i];
}
const RcpImageMember &RcpResourceIndex::image(RcpImageRole role) const {
  if (role == RcpImageRole::preview)
    return impl_->preview;
  require(role == RcpImageRole::screenshot, "invalid RCP image role");
  return impl_->screenshot;
}
RcpEmbeddedImage RcpResourceIndex::read_image(RcpImageRole role,
                                              uint64_t limit) const {
  auto &m = image(role);
  require(m.status == ImageStatus::unique, "no unique RCP image");
  const auto &a = impl_->reader.archive();
  require(a.entries()[m.entry].uncompressed_size <= limit,
          "RCP image byte limit");
  RcpEmbeddedImage out;
  out.entry = m.entry;
  out.bytes = a.read_entry(m.entry);
  if (role == RcpImageRole::preview)
    jpeg_dimensions(out);
  else
    bitmap_dimensions(out);
  return out;
}
std::span<const RcpViewIssue> RcpResourceIndex::issues() const noexcept {
  return impl_->issues;
}
} // namespace nwd
