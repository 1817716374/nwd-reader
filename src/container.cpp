#include "internal.hpp"
#include "nwd/geometry_store.hpp"
#include "fragment_bounds.hpp"
#include "geometry_stream.hpp"
#include "blowfish.hpp"
#include <fstream>
#include <string_view>
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace nwd::detail {
Inflated inflate_one(std::span<const uint8_t> input, uint64_t limit,
                     size_t hint) {
  require(input.size() <= UINT32_MAX,
          "compressed stream exceeds zlib input limit");
  require(limit > 0, "zero decoded limit");
  z_stream z{};
  require(inflateInit(&z) == Z_OK, "inflateInit failed");
  struct End {
    z_stream *z;
    ~End() { inflateEnd(z); }
  } end{&z};
  z.next_in = const_cast<Bytef *>(input.data());
  z.avail_in = static_cast<uInt>(input.size());
  Inflated out;
  out.bytes.resize(static_cast<size_t>(
      std::min<uint64_t>(limit, std::max<size_t>(hint, 256))));
  for (;;) {
    size_t used = z.total_out;
    if (used == out.bytes.size()) {
      require(used < limit, "decoded chunk limit exceeded");
      out.bytes.resize(
          static_cast<size_t>(std::min<uint64_t>(limit, used * 2)));
    }
    z.next_out = out.bytes.data() + used;
    z.avail_out = static_cast<uInt>(
        std::min<size_t>(UINT32_MAX, out.bytes.size() - used));
    int rc = inflate(&z, Z_NO_FLUSH);
    if (rc == Z_STREAM_END)
      break;
    require(rc == Z_OK,
            "zlib integrity/decompression error " + std::to_string(rc));
    require(z.avail_in || z.avail_out == 0, "truncated zlib stream");
  }
  out.consumed = z.total_in;
  out.bytes.resize(z.total_out);
  return out;
}
std::vector<Bytes> chunk_blocks(std::span<const uint8_t> file, const Chunk &c,
                                const Options &o) {
  require(c.flags == 1, "unsupported chunk flags: " + c.name);
  require(c.prefix_bytes <= c.size, "invalid chunk prefix");
  auto data = file.subspan(static_cast<size_t>(c.offset + c.prefix_bytes),
                           static_cast<size_t>(c.size - c.prefix_bytes));
  std::vector<Bytes> blocks;
  uint64_t total = 0;
  // The remaining input can include thousands of small streams. Retained
  // block capacities must not scale with the entire remaining chunk.
  size_t hint = c.index_bytes
                    ? 65536
                    : std::clamp<size_t>(data.size() * 4, 65536, 64 << 20);
  while (!data.empty()) {
    auto x = inflate_one(data, o.max_decoded_chunk - total, hint);
    hint = std::clamp<size_t>(x.bytes.size(), 256, 1 << 20);
    if (x.bytes.capacity() > 2 * x.bytes.size())
      Bytes(x.bytes).swap(x.bytes);
    total += x.bytes.size();
    require(x.consumed != 0, "empty compressed stream");
    data = data.subspan(x.consumed);
    blocks.emplace_back(std::move(x.bytes));
  }
  return blocks;
}
} // namespace nwd::detail
namespace nwd {
namespace {
bool native_fragment_is_sensible(const std::array<double, 6> &b) {
  if (b[0] > b[3])
    return true;
  for (double x : b)
    if (!std::isfinite(x))
      return false;
  return b[1] <= b[4] && b[2] <= b[5] && b[0] > -1e20 &&
         b[1] > -1e20 && b[2] > -1e20 && b[3] < 1e20 && b[4] < 1e20 &&
         b[5] < 1e20;
}

std::optional<std::array<double, 6>> native_fragment_bounds(
    const Model &model, const Instance &instance,
    std::vector<std::optional<detail::FragmentAffine>> *affines,
    std::string &diagnostic) {
  if (instance.geometry_reference >= model.geometry_references.size()) {
    diagnostic = "instance references a missing GeometryReference";
    return std::nullopt;
  }
  // CalcBoundingBox dispatches through the main run transform only.
  // The separate internal transform never supplies an additional placement.
  if (instance.auxiliary_transform != none &&
      instance.auxiliary_transform >= model.auxiliary_transforms.size()) {
    diagnostic = "instance references a missing auxiliary transform";
    return std::nullopt;
  }
  const auto &reference = model.geometry_references[instance.geometry_reference];
  std::array<double, 6> bounds{};
  for (unsigned i = 0; i < bounds.size(); ++i)
    bounds[i] = reference.bounds[i];
  if (instance.transform == none) {
    if (fragment_flags(model, instance).origin_fallback())
      for (unsigned i = 0; i < 3; ++i) {
        bounds[i] += reference.origin[i];
        bounds[i + 3] += reference.origin[i];
      }
    return bounds;
  }
  if (instance.transform >= model.transforms.size()) {
    diagnostic = "instance references a missing RunTransform";
    return std::nullopt;
  }
  const auto transform_id = instance.transform;
  detail::FragmentAffine uncached_affine;
  const detail::FragmentAffine *affine_ptr = nullptr;
  if (affines) {
    auto &cached = (*affines)[transform_id];
    if (!cached) {
      detail::FragmentAffine affine;
      if (!detail::make_fragment_affine(model.transforms[transform_id], affine,
                                        diagnostic))
        return std::nullopt;
      cached = affine;
    }
    affine_ptr = &*cached;
  } else {
    if (!detail::make_fragment_affine(model.transforms[transform_id],
                                      uncached_affine, diagnostic))
      return std::nullopt;
    affine_ptr = &uncached_affine;
  }
  const auto &affine = *affine_ptr;
  if (bounds[0] > bounds[3]) {
    const auto type = model.transforms[transform_id].type;
    if (type == 14) {
      for (unsigned i = 0; i < 3; ++i) {
        bounds[i] += affine.translation[i];
        bounds[i + 3] += affine.translation[i];
      }
    } else {
      return bounds;
    }
    return bounds;
  }
  for (double x : bounds)
    if (!std::isfinite(x)) {
      diagnostic = "non-finite source fragment bounds";
      return std::nullopt;
    }
  if (bounds[1] > bounds[4] || bounds[2] > bounds[5]) {
    diagnostic = "inverted Y/Z bounds with a RunTransform are unresolved";
    return std::nullopt;
  }
  std::array<double, 6> transformed{};
  for (unsigned row = 0; row < 3; ++row) {
    double lo = affine.translation[row], hi = affine.translation[row];
    for (unsigned col = 0; col < 3; ++col) {
      const double a = affine.linear[row][col] * bounds[col];
      const double b = affine.linear[row][col] * bounds[col + 3];
      lo += std::min(a, b);
      hi += std::max(a, b);
    }
    transformed[row] = lo;
    transformed[row + 3] = hi;
  }
  return transformed;
}

} // namespace

bool detail::bind_native_fragment_slots(const Model &model, uint32_t version,
                                        SpatialHierarchy &tree) {
  tree.fragment_instances.clear();
  tree.fragment_slots_verified = false;
  if (version < 28 || version > 455 || model.inline_projection ||
      (version == 28 && (!model.legacy_fragments ||
                         !model.legacy_fragments->compact_frags_once_word.has_value()))) {
    tree.fragment_mapping_diagnostic =
        "spatial mapping requires a supported separate fragment table";
    return false;
  }
  constexpr size_t max_cached_transforms = 1'000'000;
  std::vector<std::optional<detail::FragmentAffine>> affine_cache;
  if (model.transforms.size() <= max_cached_transforms)
    affine_cache.resize(model.transforms.size());
  auto *affines = affine_cache.empty() ? nullptr : &affine_cache;
  tree.fragment_instances.reserve(model.instances.size());
  for (size_t i = 0; i < model.instances.size(); ++i) {
    std::string diagnostic;
    auto bounds = native_fragment_bounds(model, model.instances[i], affines,
                                         diagnostic);
    if (!bounds) {
      tree.fragment_instances.clear();
      tree.fragment_mapping_diagnostic = std::move(diagnostic);
      return false;
    }
    // Older readers append every valid shape. The newer readers set the
    // partition's skip-spatial flag on *any* rejected box. Never shift
    // saved slot numbers to account for a discarded instance.
    if (!native_fragment_is_sensible(*bounds)) {
      tree.fragment_instances.clear();
      tree.fragment_mapping_diagnostic =
          "spatial hierarchy skipped after invalid fragment bounds at instance " +
          std::to_string(i);
      return false;
    }
    tree.fragment_instances.push_back(static_cast<Id>(i));
  }
  for (const auto &node : tree.nodes)
    if (auto slot = node.partition_fragment_slot();
        slot && *slot >= tree.fragment_instances.size()) {
      tree.fragment_instances.clear();
      tree.fragment_mapping_diagnostic =
          "spatial hierarchy references a slot outside the accepted fragment table";
      return false;
    }
  tree.fragment_slots_verified = true;
  tree.fragment_mapping_diagnostic.clear();
  return true;
}

struct Document::Impl {
  void parse();
  std::shared_ptr<const std::vector<uint8_t>> storage;
  Options options;
  std::span<const uint8_t> file;
  std::string header;
  uint32_t version = 0;
  bool lizlib_mesh = false;
  std::vector<Chunk> chunks;
  double container_ms = 0;
#ifdef _WIN32
  HANDLE handle = INVALID_HANDLE_VALUE, mapping = nullptr;
  ~Impl() {
    if (!storage && file.data())
      UnmapViewOfFile(file.data());
    if (mapping)
      CloseHandle(mapping);
    if (handle != INVALID_HANDLE_VALUE)
      CloseHandle(handle);
  }
#else
  int fd = -1;
  ~Impl() {
    if (!storage && file.data())
      munmap(const_cast<uint8_t *>(file.data()), file.size());
    if (fd >= 0)
      close(fd);
  }
#endif
};
Document::Document(const std::filesystem::path &path, Options options)
    : impl_(std::make_shared<Impl>()) {
  using namespace detail;
  auto start = std::chrono::steady_clock::now();
  auto &d = *impl_;
  d.options = options;
#ifdef _WIN32
  d.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  require(d.handle != INVALID_HANDLE_VALUE, "cannot open input");
  LARGE_INTEGER size{};
  require(GetFileSizeEx(d.handle, &size) && size.QuadPart > 64,
          "input too small");
  d.mapping =
      CreateFileMappingW(d.handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
  require(d.mapping != nullptr, "file mapping failed");
  auto p = static_cast<const uint8_t *>(
      MapViewOfFile(d.mapping, FILE_MAP_READ, 0, 0, 0));
  require(p != nullptr, "mapping view failed");
  d.file = {p, static_cast<size_t>(size.QuadPart)};
#else
  d.fd = open(path.c_str(), O_RDONLY);
  require(d.fd >= 0, "cannot open input");
  struct stat st{};
  require(fstat(d.fd, &st) == 0 && st.st_size > 64, "input too small");
  void *p = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, d.fd, 0);
  require(p != MAP_FAILED, "mmap failed");
  d.file = {static_cast<const uint8_t *>(p), static_cast<size_t>(st.st_size)};
#endif
  d.parse();
  d.container_ms = detail::elapsed(start);
}
Document Document::from_bytes(std::shared_ptr<const std::vector<uint8_t>> bytes,
                              Options options) {
  const auto start = std::chrono::steady_clock::now();
  detail::require(bytes && bytes->size() > 64, "input too small");
  Document result;
  result.impl_ = std::make_shared<Impl>();
  auto &d = *result.impl_;
  d.options = options;
  d.storage = std::move(bytes);
  d.file = *d.storage;
  d.parse();
  d.container_ms = detail::elapsed(start);
  return result;
}
void Document::Impl::parse() {
  using namespace detail;
  auto &d = *this;
  std::string_view text(reinterpret_cast<const char *>(d.file.data()),
                        d.file.size());
  require(text.starts_with("#LcUStream-V1.1"),
          "not a supported LcUStream container");
  if (text.substr(0, 52).find("lichunk-007") != std::string_view::npos) {
    uint64_t directory_end;
    std::memcpy(&directory_end, d.file.data() + 52, 8);
    require(directory_end > 132 && directory_end < d.file.size() - 8,
            "legacy directory extent");
    size_t line = text.find('\n', 60);
    require(line != std::string_view::npos && line < 316,
            "legacy directory header");
    d.header = std::string(text.substr(60, line - 60));
    size_t v = d.header.find("navisworks:");
    require(v != std::string::npos, "missing legacy version");
    d.version = std::stoul(d.header.substr(v + 11));
    size_t z = (line + 4) & ~size_t(3);
    while (
        z < line + 32 && z + 1 < directory_end &&
        !((d.file[z] & 15) == 8 && (d.file[z] * 256 + d.file[z + 1]) % 31 == 0))
      ++z;
    require(z < directory_end && z < line + 32, "missing legacy zlib header");
    auto decoded = inflate_one(d.file.subspan(z, directory_end - z), 64 << 20);
    require(z + decoded.consumed == directory_end,
            "legacy directory compressed boundary");
    Cursor r(decoded.bytes, "legacy directory");
    require(r.u32() == UINT32_MAX, "legacy directory marker");
    auto count = r.u32();
    require(count > 0 && count < 1000000, "legacy directory count");
    for (uint32_t i = 0; i < count; ++i) {
      Chunk c;
      c.name = r.string();
      c.flags = r.u32();
      d.chunks.push_back(std::move(c));
    }
    r.exact();
    require(directory_end + 8 + uint64_t(count) * 16 + 8 <= d.file.size(),
            "legacy extent table overflow");
    for (uint32_t i = 0; i < count; ++i) {
      auto p = d.file.data() + directory_end + 8 + size_t(i) * 16;
      auto &c = d.chunks[i];
      std::memcpy(&c.offset, p, 8);
      std::memcpy(&c.prefix_bytes, p + 8, 4);
      std::memcpy(&c.index_bytes, p + 12, 4);
      uint64_t next;
      std::memcpy(&next, p + 16, 8);
      require(next >= c.offset && next <= d.file.size(), "legacy chunk extent");
      c.size = next - c.offset;
      require(c.prefix_bytes <= c.size &&
                  c.index_bytes <= c.size - c.prefix_bytes,
              "legacy chunk prefix/index extent");
    }
    require(d.chunks.front().offset ==
                    directory_end + 8 + uint64_t(count) * 16 + 8 &&
                d.chunks.back().offset + d.chunks.back().size == d.file.size(),
            "legacy extent table coverage");
    return;
  }
  require(text.substr(0, 52).find("lichunk-008") != std::string_view::npos,
          "unsupported container revision");
  size_t footer = text.rfind("#LcUStream");
  require(footer != std::string_view::npos && footer >= 16 &&
              footer + 52 == d.file.size() &&
              text.substr(footer, 52) == text.substr(0, 52),
          "missing directory footer");
  uint64_t at;
  std::memcpy(&at, d.file.data() + footer - 8, 8);
  bool lizlib_directory = false;
  if (!at) {
    // Innerscene's lizlib writer leaves the footer directory pointer empty and
    // places a second stream header immediately before the compressed
    // directory. Accept only that explicit writer header; never scan arbitrary
    // payload bytes for a plausible directory.
    auto candidate = text.rfind("#LcUStream", footer - 1);
    if (candidate != std::string_view::npos && candidate >= 52) {
      auto line = text.find('\n', candidate);
      if (line != std::string_view::npos && line < candidate + 256) {
        auto header = text.substr(candidate, line - candidate);
        if (header.starts_with(
                "#LcUStream-V1.1 binary double release utf8 ") &&
            header.find("navisworks:") != std::string_view::npos &&
            header.ends_with(" lizlib")) {
          at = candidate;
          lizlib_directory = true;
        }
      }
    }
  }
  require(at >= 52 && at < footer - 16, "directory pointer outside file");
  size_t line = text.find('\n', static_cast<size_t>(at));
  require(line != std::string_view::npos && line < at + 256 &&
              line < footer - 16,
          "invalid directory header");
  d.header = std::string(text.substr(at, line - at));
  size_t v = d.header.find("navisworks:");
  require(v != std::string::npos, "missing Navisworks version");
  d.version = static_cast<uint32_t>(std::stoul(d.header.substr(v + 11)));
  size_t z = line + 1;
  for (; z + 1 < std::min<size_t>(line + 32, footer - 8); ++z)
    if ((d.file[z] & 15) == 8 && ((d.file[z] * 256 + d.file[z + 1]) % 31) == 0)
      break;
  require(z + 1 < std::min<size_t>(line + 32, footer - 8),
          "missing directory zlib header");
  auto inflated = inflate_one(d.file.subspan(z, footer - 8 - z), 64 << 20);
  const uint64_t directory_end = lizlib_directory ? footer - 8 : footer - 16;
  require(z + inflated.consumed == directory_end,
          "directory trailer must be 8 bytes (opaque, not validated)");
  Cursor r(inflated.bytes, "directory");
  require(r.u32() == UINT32_MAX, "directory marker");
  uint32_t count = r.u32();
  require(count < 1000000, "unreasonable directory size");
  uint64_t previous = 52;
  for (uint32_t i = 0; i < count; ++i) {
    Chunk c;
    c.name = r.string();
    c.flags = r.u32();
    c.offset = r.u64();
    const bool compact_final_size =
        lizlib_directory && i + 1 == count && r.data.size() - r.pos == 2;
    if (compact_final_size) {
      c.size = r.read<uint16_t>();
      require(c.offset <= at && c.size == at - c.offset,
              "lizlib final chunk size mismatch");
    } else {
      c.size = r.u64();
      c.prefix_bytes = r.u32();
      if (c.prefix_bytes)
        c.index_bytes = r.u32();
      r.align(8);
    }
    require(c.offset == previous && c.offset <= at && c.size <= at - c.offset,
            "directory chunk extent mismatch");
    require(c.prefix_bytes <= c.size &&
                c.index_bytes <= c.size - c.prefix_bytes,
            "chunk prefix/index extent");
    previous = c.offset + c.size;
    d.chunks.push_back(std::move(c));
  }
  require(previous == at, "directory gap at end");
  r.exact();
  // This v448 cache writer omits LcOpNwdGeometryCompress. Bind its
  // implicit encoding only to the observed zero-pointer, three-chunk layout.
  if (lizlib_directory && d.chunks.size() == 3 &&
      d.header == "#LcUStream-V1.1 binary double release utf8 navisworks:448 lizlib") {
    const auto &cache = d.chunks[0], &mesh = d.chunks[1], &fragments = d.chunks[2];
    d.lizlib_mesh =
        cache.name == "LcOpDBCache" && cache.flags == 1 && !cache.prefix_bytes &&
        mesh.name == "cache\\LcOpNwdGeometry" && mesh.flags == 1 &&
        mesh.prefix_bytes == 4 && mesh.index_bytes &&
        fragments.name == "cache\\LcOpNwdFragments" && fragments.flags == 1 &&
        !fragments.prefix_bytes && Cursor(d.file.subspan(mesh.offset, 4)).u32() == 65536;
  }
}
uint32_t Document::version() const { return impl_->version; }
const Options &Document::options() const { return impl_->options; }
const std::string &Document::header() const { return impl_->header; }
const std::vector<Chunk> &Document::chunks() const { return impl_->chunks; }
namespace {
detail::Bytes decode_chunk(std::span<const uint8_t> file, const Chunk &c,
                           const Options &options) {
  using namespace detail;
  if (c.flags != 1)
    return Bytes(file.begin() + c.offset, file.begin() + c.offset + c.size);
  auto blocks = chunk_blocks(file, c, options);
  if (blocks.size() == 1)
    return std::move(blocks.front());
  Bytes out;
  size_t total = 0;
  for (auto &b : blocks)
    total += b.size();
  out.reserve(total);
  for (auto &b : blocks)
    out.insert(out.end(), b.begin(), b.end());
  return out;
}
} // namespace
std::vector<uint8_t> Document::read_chunk(size_t index) const {
  detail::require(index < impl_->chunks.size(), "chunk index outside directory");
  return decode_chunk(impl_->file, impl_->chunks[index], impl_->options);
}
std::vector<uint8_t> Document::read_product_payload(size_t index) const {
  using namespace detail;
  const auto &c = chunks().at(index);
  if (c.flags == 3 && (c.name.ends_with("LcOpNwdSerial") ||
                       c.name.ends_with("LcOpNwdGeometryCompress"))) {
    require(!c.prefix_bytes && !c.index_bytes, "cipher chunk envelope");
    auto compressed = decode_chunk_cipher(impl_->file.subspan(c.offset, c.size),
                                          options().max_decoded_chunk);
    auto decoded = inflate_one(compressed, options().max_decoded_chunk);
    require(decoded.consumed == compressed.size(), "cipher compressed extent");
    return std::move(decoded.bytes);
  }
  if (!c.name.ends_with("LcOpFileDatabaseElementNWD"))
    return read_chunk(index);
  require(c.flags == 1 && c.prefix_bytes == 8 && c.index_bytes > 0,
          "unsupported database page envelope");
  Cursor prefix(impl_->file.subspan(c.offset, 8));
  auto segment_size = prefix.u32(), size = prefix.u32();
  require(segment_size > 0 && size > 0 && size <= options().max_decoded_chunk,
          "database page sizes/resource limit");
  auto idx = inflate_one(
      impl_->file.subspan(c.offset + c.size - c.index_bytes, c.index_bytes),
      options().max_decoded_chunk);
  require(idx.consumed == c.index_bytes, "database index compressed extent");
  Cursor r(idx.bytes);
  auto n = r.u32();
  require(n == (uint64_t(size) + segment_size - 1) / segment_size &&
              n <= options().max_objects,
          "database segment count");
  std::vector<uint32_t> sizes;
  std::vector<uint64_t> offsets{c.offset + c.prefix_bytes};
  for (uint32_t j = 0; j < n; ++j) {
    sizes.push_back(r.u32());
    offsets.push_back(offsets.back() + sizes.back());
    require(offsets.back() <= c.offset + c.size - c.index_bytes,
            "database segment extent");
  }
  r.exact();
  require(offsets.back() == c.offset + c.size - c.index_bytes,
          "database indexed compressed lengths");
  Bytes out(size);
  parallel_for(n, options().threads, [&](size_t j) {
    const auto expected =
        std::min<uint64_t>(segment_size, size - j * uint64_t(segment_size));
    auto block =
        inflate_one(impl_->file.subspan(offsets[j], sizes[j]), expected);
    require(block.consumed == sizes[j] && block.bytes.size() == expected,
            "database decoded segment extent");
    std::copy(block.bytes.begin(), block.bytes.end(),
              out.begin() + j * uint64_t(segment_size));
  });
  return out;
}
std::span<const uint8_t> GeometryStore::mapped(const Document &doc, bool &mesh) {
  mesh = doc.impl_->lizlib_mesh;
  return doc.impl_->file;
}
Scene Document::read_scene() const { return read_scene_impl({}); }
Scene Document::read_scene_sheet(std::string_view id) const {
  return read_scene_impl(id);
}
Scene Document::read_scene_impl(std::optional<std::string_view> selected) const {
  using namespace detail;
  auto start = std::chrono::steady_clock::now();
  Scene out;
  out.version = impl_->version;
  out.header = impl_->header;
  out.chunks = impl_->chunks;
  out.parsed_chunks.resize(out.chunks.size(), false);
  out.timing.container_ms = impl_->container_ms;
  bool schemas_seen = false;
  std::unordered_map<std::string_view, size_t> compression_blocks;
  for (size_t i = 0; i < out.chunks.size(); ++i) {
    const auto &name = out.chunks[i].name;
    if (name == "LcOpNwdGeometryCompress" ||
        name.ends_with("\\LcOpNwdGeometryCompress")) {
      auto [it, inserted] = compression_blocks.emplace(name, i);
      if (!inserted)
        it->second = SIZE_MAX;
    }
  }
  for (size_t i = 0; i < out.chunks.size(); ++i)
    if (out.chunks[i].name == "LcOpCommonSchemas") {
      require(!schemas_seen, "duplicate common schema table");
      schemas_seen = true;
      out.schemas = decode_schemas(read_chunk(i), version());
      out.parsed_chunks[i] = true;
    }
  const bool inline_model = version() < 28;
  const std::string_view anchor =
      inline_model ? "LcOpNwdPartition" : "LcOpNwdGeometry";
  const auto scoped_anchor = "\\" + std::string(anchor);
  for (auto &c : out.chunks)
    if (c.name == anchor || c.name.ends_with(scoped_anchor)) {
      Model m;
      m.name = c.name == anchor ? "" : c.name.substr(0, c.name.rfind('\\'));
      if (selected && m.name != *selected)
        continue;
      require(!selected || out.models.empty(), "ambiguous scene sheet namespace");
      auto phase = std::chrono::steady_clock::now();
      std::optional<GeometryStreamContext> geometry_context;
      const std::string compression_name =
          m.name.empty() ? "LcOpNwdGeometryCompress"
                         : m.name + "\\LcOpNwdGeometryCompress";
      if (auto found = compression_blocks.find(compression_name);
          found != compression_blocks.end()) {
        require(found->second != SIZE_MAX,
                "duplicate model geometry compression block");
        auto bytes = read_product_payload(found->second);
        Cursor fields(bytes, compression_name);
        geometry_context = GeometryStreamContext{
            version(), read_geometry_compression(fields, version()),
            true,      {},
            false,     {}};
        m.geometry_compression = geometry_context->compression;
        fields.exact();
        out.parsed_chunks[found->second] = true;
      }
      std::optional<size_t> shared_page;
      if (inline_model) {
        const auto prefix = m.name.empty() ? "" : m.name + "\\";
        auto find_optional =
            [&](std::string_view suffix) -> std::optional<size_t> {
          std::optional<size_t> result;
          const auto name = prefix + std::string(suffix);
          for (size_t i = 0; i < out.chunks.size(); ++i)
            if (out.chunks[i].name == name) {
              require(!result, "duplicate inline model block");
              result = i;
            }
          return result;
        };
        (void)find_optional(
            "LcOpNwdPartition"); // reject duplicate model anchors
        if (!geometry_context)
          geometry_context.emplace();
        auto &context = *geometry_context;
        context.version = version();
        context.schemas = out.schemas;
        const auto geometry = find_optional("LcOpNwdGeometry");
        const auto shared = find_optional("LcOpNwdSharedNodes");
        context.paged = geometry.has_value();
        if (impl_->options.normal_bits) {
          require(impl_->options.normal_bits <= 32,
                  "normal precision override outside supported range");
          context.compression.normal_precision =
              static_cast<uint8_t>(impl_->options.normal_bits);
        }
        if (geometry) {
          auto page_context = context;
          page_context.use_shared_nodes = shared.has_value();
          read_geometry(m, impl_->file, out.chunks[*geometry], impl_->options,
                        &page_context);
          context.geometry_record_count =
              static_cast<uint32_t>(m.geometries.size());
          out.parsed_chunks[*geometry] = true;
        }
        require(c.flags == 0 || c.flags == 1,
                "unsupported inline partition encoding");
        read_partition(m,
                       read_chunk(static_cast<size_t>(&c - out.chunks.data())),
                       version(), impl_->options, &context);
        if (shared) {
          read_shared_nodes(m, read_chunk(*shared), version(), impl_->options,
                            &context);
          out.parsed_chunks[*shared] = true;
        }
        project_inline_model(m, version(), impl_->options);
        m.raw_coordinates = !(context.compression.flags & 1);
        m.normal_bits = context.compression.normal_precision;
        const auto unresolved =
            std::count_if(m.inline_projection->instances.begin(),
                          m.inline_projection->instances.end(),
                          [](const auto &v) { return v.value == none; });
        if (unresolved)
          out.warnings.push_back(
              m.name + ": " + std::to_string(unresolved) +
              " inline shapes have no read-time path binding; raw records and "
              "binding status retained");
        if (!m.inline_projection->legacy_appearance_fields.empty())
          out.warnings.push_back(m.name +
                                 ": legacy appearance extra fields retained in "
                                 "source arena; only base material projected");
      } else {
        const auto prefix = m.name.empty() ? std::string{} : m.name + "\\";
        const auto legacy_shared = prefix + "LcOpNwdSharedNodes";
        const auto shared = prefix + "LcOpSharedNodes";
        for (size_t i = 0; i < out.chunks.size(); ++i)
          if (out.chunks[i].name == legacy_shared ||
              (version() >= 452 && version() <= 455 &&
               out.chunks[i].name == shared)) {
            require(!shared_page, "duplicate shared-nodes chunk");
            shared_page = i;
          }
        const bool use_shared = shared_page.has_value();
        if (!geometry_context)
          geometry_context.emplace();
        auto &context = *geometry_context;
        context.version = version();
        context.paged = true;
        context.schemas = out.schemas;
        context.use_shared_nodes = use_shared;
        if (impl_->lizlib_mesh)
          // Palette coordinates, packed lengths and index commands. Leave
          // saved_compression empty: no settings were serialized.
          context.compression.flags = 0x01 | 0x10 | 0x20;
        read_geometry(m, impl_->file, c, impl_->options, &context, version(),
                      use_shared);
        context.geometry_record_count = static_cast<Id>(m.geometries.size());
      }
      size_t external_count = 0, invalid_attributes = 0;
      size_t invalid_quantized_coordinates = 0;
      auto inspect_graph = [&](const ObjectGraph &graph) {
        if (!graph.geometry_arena)
          return;
        const auto &arena = *graph.geometry_arena;
        for (const auto &item : arena.special)
          external_count += bool(item.data.external);
        for (const auto &a : arena.attributes)
          invalid_attributes += !a.data.finite;
        for (const auto &c : arena.coordinates)
          if (c.quantization && !c.quantization->finite)
            ++invalid_quantized_coordinates;
      };
      for (auto &g : m.geometries) {
        if (const auto *graph = page_graph(g))
          inspect_graph(*graph);
        if (g.coordinate_quantization && !g.coordinate_quantization->finite)
          ++invalid_quantized_coordinates;
        for (const auto &a : g.attributes)
          if (!a.finite)
            ++invalid_attributes;
        if (g.external) {
          ++external_count;
          if (g.external->payload_decoded)
            continue;
          auto e = std::make_shared<ExternalGeometry>(*g.external);
          decode_external_payload(*e, out.schemas, version());
          g.external = std::move(e);
        }
      }
      out.parsed_chunks[static_cast<size_t>(&c - out.chunks.data())] = true;
      auto report_geometry = [&] {
        if (external_count)
          out.warnings.push_back(
              m.name + ": " + std::to_string(external_count) +
              " external geometry descriptors retained; point/mesh coordinates "
              "not decoded from external descriptors; schema properties and "
              "bounds decoded");
        if (invalid_attributes)
          out.warnings.push_back(m.name + ": " +
                                 std::to_string(invalid_attributes) +
                                 " vertex attribute arrays contain non-finite "
                                 "source values or decoded results; values "
                                 "retained and flagged");
        if (invalid_quantized_coordinates)
          out.warnings.push_back(
              m.name + ": " + std::to_string(invalid_quantized_coordinates) +
              " quantized coordinate arrays contain non-finite fields or "
              "results; values retained and flagged");
      };
      out.timing.geometry_ms += elapsed(phase);
      if (inline_model) {
        // Graph 0 is already projected into the geometry table above.
        inspect_graph(m.shared_nodes);
        report_geometry();
        out.models.emplace_back(std::move(m));
        continue;
      }
      std::string prefix = m.name.empty() ? "" : m.name + "\\";
      auto find = [&](std::string_view suffix) -> size_t {
        for (size_t i = 0; i < out.chunks.size(); ++i)
          if (out.chunks[i].name == prefix + std::string(suffix)) {
            out.parsed_chunks[i] = true;
            return i;
          }
        throw Error("missing chunk " + std::string(suffix));
      };
      phase = std::chrono::steady_clock::now();
      auto raw = read_chunk(find("LcOpNwdFragments"));
      auto legacy = read_instances(m, raw, version(), impl_->options);
      m.legacy_fragments = legacy;
      raw.clear();
      raw.shrink_to_fit();
      out.timing.instances_ms += elapsed(phase);
      const auto has_chunk = [&](std::string_view suffix) {
        return std::any_of(out.chunks.begin(), out.chunks.end(),
                           [&](const Chunk &chunk) {
                             return chunk.name == prefix + std::string(suffix);
                           });
      };
      const bool has_partition = has_chunk("LcOpNwdPartition");
      const bool has_hierarchy = has_chunk("LcOpNwdLogicalHierarchy");
      if (impl_->options.metadata) {
        phase = std::chrono::steady_clock::now();
        // The shared table is independent of partition and hierarchy chunks.
        // Decode its own links locally before reading graphs that index it.
        if (shared_page) {
          require(out.chunks[*shared_page].flags == 1, "shared-nodes encoding");
          read_shared_nodes(m, read_chunk(*shared_page), version(),
                            impl_->options, &*geometry_context);
          out.parsed_chunks[*shared_page] = true;
        }
        if (has_hierarchy) {
          try {
            read_metadata(m, impl_->file, out.chunks, version(), impl_->options,
                          out.parsed_chunks, &*geometry_context, out.schemas,
                          legacy.get(), !has_partition);
          } catch (const Error &error) {
            if (has_partition)
              throw;
            // Keep geometry and the raw fragment ordinals when the independent
            // hierarchy cannot be verified. No chunk has been committed yet.
            m.graphs.clear();
            m.paths.clear();
            m.property_attribute_count = 0;
            m.hierarchy_root_alias = none;
            if (legacy) {
              legacy->node_offsets.clear();
              legacy->nodes.clear();
              legacy->ordinals.clear();
              legacy->path_candidates.clear();
              legacy->run_paths_present = false;
            }
            out.warnings.push_back(
                m.name + ": missing LcOpNwdPartition, hierarchy unavailable: " +
                error.what());
          }
          if (m.missing_partition())
            out.warnings.push_back(m.name +
                                   ": missing LcOpNwdPartition, hierarchy "
                                   "loaded without partition fields or units");
          if (m.paged_metadata && !m.paged_metadata->properties_complete())
            out.warnings.push_back(
                m.name +
                ": incomplete LcOaPartitionProps, unavailable slots: " +
                std::to_string(m.paged_metadata->unavailable_slots));
          for (Id schema : m.schema_references)
            require(schema == none || schema < out.schemas.size(),
                    "partition schema reference outside global table");
        } else {
          // The partition has its own object table. Keep usable geometry
          // even if this independently recoverable block is malformed.
          bool recovered = false;
          if (has_partition) {
            try {
              const auto name = prefix + "LcOpNwdPartition";
              size_t index = SIZE_MAX;
              for (size_t i = 0; i < out.chunks.size(); ++i)
                if (out.chunks[i].name == name) {
                  require(index == SIZE_MAX, "ambiguous partition block");
                  index = i;
                }
              require(index != SIZE_MAX && out.chunks[index].flags == 1,
                      "unsupported partition encoding");
              Model part;
              read_partition(part, read_chunk(index), version(), impl_->options,
                             &*geometry_context, out.schemas);
              for (Id schema : part.schema_references)
                require(schema == none || schema < out.schemas.size(),
                        "partition schema reference outside global table");
              m.graphs = std::move(part.graphs);
              m.schema_references = std::move(part.schema_references);
              m.linear_units = part.linear_units;
              m.meters_per_unit = part.meters_per_unit;
              out.parsed_chunks[index] = true;
              recovered = true;
            } catch (const Error &error) {
              out.warnings.push_back(m.name + ": partition unavailable: " +
                                     error.what());
            }
          }
          std::string missing;
          if (!has_partition)
            missing = "LcOpNwdPartition";
          if (!has_hierarchy) {
            if (!missing.empty())
              missing += " and ";
            missing += "LcOpNwdLogicalHierarchy";
          }
          out.warnings.push_back(
              m.name + (recovered ? ": partition loaded separately; missing "
                                  : ": metadata graph unavailable; missing ") +
              missing +
              "; raw instance path IDs are retained without hierarchy "
              "association");
        }
        out.timing.metadata_ms += elapsed(phase);
      }
      for (const auto &graph : m.graphs)
        inspect_graph(graph);
      inspect_graph(m.shared_nodes);
      report_geometry();
      out.models.emplace_back(std::move(m));
    }
  require(!selected || !out.models.empty(), "scene sheet namespace not found");
  require(!out.models.empty(),
          "no embedded scene geometry; external references may be required");
  if (impl_->options.viewpoints) {
    auto phase = std::chrono::steady_clock::now();
    for (size_t i = 0; i < out.chunks.size(); ++i) {
      const auto &name = out.chunks[i].name;
      if (selected && outside_sheet(name, *selected))
        continue;
      if (name == "LcOpCurrentViewElement" ||
          name.ends_with("\\LcOpCurrentViewElement")) {
        auto v = decode_current_view(read_chunk(i), version());
        v.chunk_name = name;
        out.current_views.push_back(std::move(v));
        out.parsed_chunks[i] = true;
      }
    }
    out.timing.viewpoints_ms = elapsed(phase);
  }
  if (impl_->options.resources) {
    auto phase = std::chrono::steady_clock::now();
    for (size_t i = 0; i < out.chunks.size(); ++i)
      if (out.chunks[i].name.starts_with("nwd:")) {
        out.resources.push_back(read_resource(i));
        out.parsed_chunks[i] = true;
      }
    out.timing.resources_ms = elapsed(phase);
  }
  if (impl_->options.products) {
    auto products = std::make_shared<ProductData>(
        read_products_impl(ProductFilter::all, selected));
    for (size_t i = 0; i < products->blocks.size(); ++i) {
      auto &b = products->blocks[i];
      bind_product_paths(b, out.chunks[i].name, out.models);
      auto *tree = std::get_if<SpatialHierarchy>(&b.value);
      if (!tree || b.status != ProductStatus::decoded)
        continue;
      for (size_t m = 0; m < out.models.size(); ++m) {
        const auto &model = out.models[m];
        const auto chunk_name = (model.name.empty() ? "" : model.name + "\\") +
                                "LcOpNwdSpatialHierarchy";
        if (out.chunks[i].name != chunk_name)
          continue;
        require(tree->model == none, "ambiguous spatial model namespace");
        tree->model = static_cast<Id>(m);
        // Only expose the slot mapping when the full input sequence
        // survives the native bounds checks and every slot is in range.
        tree->associations_verified = true;
        detail::bind_native_fragment_slots(model, version(), *tree);
      }
      if (!tree->associations_verified) {
        b.status = ProductStatus::partial;
        b.diagnostic = "spatial hierarchy source model association missing";
        tree->fragment_mapping_diagnostic = b.diagnostic;
      }
    }
    out.products = std::move(products);
    for (size_t i = 0; i < out.chunks.size(); ++i)
      if (out.products->blocks[i].status == ProductStatus::decoded)
        out.parsed_chunks[i] = true;
  }
  out.timing.total_ms = elapsed(start) + out.timing.container_ms;
  return out;
}
EmbeddedResource Document::read_resource(size_t index) const {
  return read_resource_limited(index, UINT64_MAX);
}
EmbeddedResource Document::read_resource_limited(
    size_t index, uint64_t max_payload_bytes) const {
  using namespace detail;
  require(index < impl_->chunks.size() &&
              impl_->chunks[index].name.starts_with("nwd:"),
          "not an embedded resource chunk");
  const auto &chunk = impl_->chunks[index];
  auto limits = impl_->options;
  // Up to seven zero bytes can follow the 12-byte header and payload.
  // Bound inflation first, then check the exact declared payload length.
  if (max_payload_bytes <= UINT64_MAX - 19)
    limits.max_decoded_chunk =
        std::min(limits.max_decoded_chunk, max_payload_bytes + 19);
  require(chunk.flags == 1 || chunk.size <= limits.max_decoded_chunk,
          "embedded resource size limit");
  auto data = decode_chunk(impl_->file, chunk, limits);
  Cursor r(data, "embedded resource");
  EmbeddedResource resource;
  resource.name = impl_->chunks[index].name;
  auto size = r.u64();
  resource.block_size_hint = r.u32();
  require(size <= max_payload_bytes && size <= data.size() - 12,
          "embedded resource payload length");
  r.raw(static_cast<size_t>(size));
  r.exact();
  data.resize(static_cast<size_t>(size) + 12);
  data.erase(data.begin(), data.begin() + 12);
  resource.bytes = std::move(data);
  return resource;
}
} // namespace nwd
