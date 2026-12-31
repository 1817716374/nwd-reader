#include "nwd/reader.hpp"
#include "guid_text.hpp"
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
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

namespace nwd {
namespace {
constexpr uint64_t header_bytes = 0x1812d;
constexpr uint64_t chunk_count_offset = 0x129;
constexpr uint64_t chunk_table_offset = 0x12d;
constexpr uint64_t chunk_entry_bytes = 24;
constexpr uint64_t voxel_count_bytes = 8;
constexpr uint64_t umbrella_octree_header_bytes = 0x80;
constexpr uint64_t voxel_record_bytes = RcsVoxelDescriptor::wire_size;
constexpr uint64_t umbrella_octree_record_bytes =
    RcsFileIndex::umbrella_octree_record_size;
constexpr uint64_t other_data_record_header_bytes = 8;
constexpr uint32_t point_record_bytes = 16;
constexpr uint32_t normal_grid_width = 52;
constexpr uint32_t normal_face_entries = normal_grid_width * normal_grid_width;
constexpr uint32_t normal_entry_count = 6 * normal_face_entries;

void range(std::span<const uint8_t> bytes, uint64_t offset, uint64_t size,
           const char *what) {
  if (offset > bytes.size() || size > bytes.size() - offset)
    throw Error(std::string("RCS ") + what + " outside file");
}

uint32_t u32(std::span<const uint8_t> bytes, uint64_t offset) {
  range(bytes, offset, 4, "u32");
  return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8) |
         (uint32_t(bytes[offset + 2]) << 16) |
         (uint32_t(bytes[offset + 3]) << 24);
}

uint64_t u64(std::span<const uint8_t> bytes, uint64_t offset) {
  return uint64_t(u32(bytes, offset)) | (uint64_t(u32(bytes, offset + 4)) << 32);
}

double f64(std::span<const uint8_t> bytes, uint64_t offset) {
  return std::bit_cast<double>(u64(bytes, offset));
}

uint16_t view_u16(
    std::span<const uint8_t, RcsUmbrellaOctreeRecordView::wire_size> bytes,
    size_t offset) noexcept {
  return uint16_t(bytes[offset]) | (uint16_t(bytes[offset + 1]) << 8);
}

uint32_t view_u32(
    std::span<const uint8_t, RcsUmbrellaOctreeRecordView::wire_size> bytes,
    size_t offset) noexcept {
  return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8) |
         (uint32_t(bytes[offset + 2]) << 16) |
         (uint32_t(bytes[offset + 3]) << 24);
}

uint64_t view_u64(
    std::span<const uint8_t, RcsUmbrellaOctreeRecordView::wire_size> bytes,
    size_t offset) noexcept {
  return uint64_t(view_u32(bytes, offset)) |
         (uint64_t(view_u32(bytes, offset + 4)) << 32);
}

const std::array<std::array<float, 3>, normal_entry_count> &rcs_normal_table() {
  static const auto table = [] {
    std::array<std::array<float, 3>, normal_entry_count> result{};
    std::array<float, 26> tangent{};
    constexpr float pi = 3.1415927410125732421875f;
    for (uint32_t i = 0; i < tangent.size(); ++i) {
      const float half_degree_sample = static_cast<float>(i) + 0.5f;
      tangent[i] = std::tan(half_degree_sample * pi / 104.0f);
    }

    for (uint32_t face = 0; face < 6; ++face) {
      for (uint32_t row = 0; row < normal_grid_width; ++row) {
        const bool row_positive = row >= 26;
        const uint32_t row_magnitude = row_positive ? row - 26 : 25 - row;
        const float outer = tangent[row_magnitude];
        for (uint32_t column = 0; column < normal_grid_width; ++column) {
          const bool column_positive = column >= 26;
          const uint32_t column_magnitude =
              column_positive ? column - 26 : 25 - column;
          const float inner = tangent[column_magnitude];
          const float norm = std::sqrt(outer * outer + inner * inner + 1.0f);
          const float axis = 1.0f / norm;
          float row_component = outer / norm;
          float column_component = inner / norm;
          if (!row_positive)
            row_component = -row_component;
          if (!column_positive)
            column_component = -column_component;

          std::array<float, 3> normal{};
          switch (face) {
          case 0: normal = {axis, column_component, row_component}; break;
          case 1: normal = {-axis, column_component, row_component}; break;
          case 2: normal = {column_component, axis, row_component}; break;
          case 3: normal = {column_component, -axis, row_component}; break;
          case 4: normal = {column_component, row_component, axis}; break;
          default: normal = {column_component, row_component, -axis}; break;
          }
          result[face * normal_face_entries + row * normal_grid_width +
                 column] = normal;
        }
      }
    }
    return result;
  }();
  return table;
}

uint64_t sum_words(std::span<const uint8_t> file, uint64_t offset,
                   uint64_t count) {
  uint64_t sum = 0;
  for (uint64_t i = 0; i < count; ++i) {
    uint64_t value = u32(file, offset + i * 4);
    if (value > std::numeric_limits<uint64_t>::max() - sum)
      throw Error("RCS descriptor count overflow");
    sum += value;
  }
  return sum;
}

const RcsChunk *first_chunk(const RcsFileIndex &index, uint32_t id) {
  for (const auto &chunk : index.chunks)
    if (chunk.id == id)
      return &chunk;
  return nullptr;
}

struct RcsOtherDataNativeLayout {
  RcsOtherDataSemantic semantic = RcsOtherDataSemantic::unknown;
  RcsOtherDataValueKind kind = RcsOtherDataValueKind::opaque;
  uint32_t value_size = 0;
  uint32_t object_offset = 0;
};

RcsOtherDataNativeLayout other_data_value_layout(int32_t code) {
  switch (code) {
  case 100:
    return {RcsOtherDataSemantic::normalize_intensity,
            RcsOtherDataValueKind::boolean, 1, 0x570};
  case 301:
    return {RcsOtherDataSemantic::has_classification_list_in_terrestrial_scan,
            RcsOtherDataValueKind::boolean, 1, 0x584};
  case 101:
    return {RcsOtherDataSemantic::max_intensity,
            RcsOtherDataValueKind::float32, 4, 0x574};
  case 102:
    return {RcsOtherDataSemantic::min_intensity,
            RcsOtherDataValueKind::float32, 4, 0x578};
  case 201:
    return {RcsOtherDataSemantic::range_image_width,
            RcsOtherDataValueKind::int32, 4, 0x580};
  case 202:
    return {RcsOtherDataSemantic::range_image_height,
            RcsOtherDataValueKind::int32, 4, 0x57c};
  case 302:
    return {RcsOtherDataSemantic::lidar_classification_type_bitmap,
            RcsOtherDataValueKind::boolean_array_256, 256, 0x585};
  case 203:
    return {RcsOtherDataSemantic::range_image_horizontal_start_angle,
            RcsOtherDataValueKind::float64, 8, 0x698};
  case 204:
    return {RcsOtherDataSemantic::range_image_horizontal_end_angle,
            RcsOtherDataValueKind::float64, 8, 0x6a0};
  case 205:
    return {RcsOtherDataSemantic::range_image_vertical_start_angle,
            RcsOtherDataValueKind::float64, 8, 0x6a8};
  case 206:
    return {RcsOtherDataSemantic::range_image_vertical_end_angle,
            RcsOtherDataValueKind::float64, 8, 0x6b0};
  default:
    return {};
  }
}
} // namespace

std::array<uint8_t, 4> RcsUmbrellaOctreeRecordView::vector4_u8() const noexcept {
  return {bytes[0], bytes[1], bytes[2], bytes[3]};
}

uint16_t RcsUmbrellaOctreeRecordView::opaque_word_04() const noexcept {
  return view_u16(bytes, 4);
}

uint16_t RcsUmbrellaOctreeRecordView::native_flags_06() const noexcept {
  return view_u16(bytes, 6);
}

uint8_t RcsUmbrellaOctreeRecordView::child_presence_mask() const noexcept {
  return bytes[6];
}

std::array<double, 6> RcsUmbrellaOctreeRecordView::box_min_max() const noexcept {
  std::array<double, 6> result{};
  for (size_t i = 0; i < result.size(); ++i)
    result[i] = std::bit_cast<double>(view_u64(bytes, 8 + i * 8));
  return result;
}

int32_t RcsUmbrellaOctreeRecordView::opaque_word_38() const noexcept {
  return std::bit_cast<int32_t>(view_u32(bytes, 0x38));
}

int32_t RcsUmbrellaOctreeRecordView::native_intersection_index() const noexcept {
  return std::bit_cast<int32_t>(view_u32(bytes, 0x3c));
}

int32_t RcsUmbrellaOctreeRecordView::native_tree_index() const noexcept {
  return std::bit_cast<int32_t>(view_u32(bytes, 0x40));
}

std::array<std::optional<RcsUmbrellaChildCandidate>, 8>
RcsUmbrellaOctreeRecordView::native_child_candidates() const noexcept {
  std::array<std::optional<RcsUmbrellaChildCandidate>, 8> result{};
  if (native_intersection_index() != -1)
    return result;

  const uint8_t mask = child_presence_mask();
  const uint32_t base_bits = std::bit_cast<uint32_t>(native_tree_index());
  uint8_t ordinal = 0;
  for (uint8_t bit = 0; bit < result.size(); ++bit) {
    if ((mask & (uint8_t(1) << bit)) == 0)
      continue;
    const int32_t child_base =
        std::bit_cast<int32_t>(base_bits + static_cast<uint32_t>(ordinal));
    result[bit] = RcsUmbrellaChildCandidate{
        bit, ordinal, child_base, 1 + int64_t(9) * child_base};
    ++ordinal;
  }
  return result;
}

std::array<uint8_t, 4>
RcsUmbrellaOctreeRecordView::trailing_raw_44() const noexcept {
  return {bytes[0x44], bytes[0x45], bytes[0x46], bytes[0x47]};
}

bool RcsUmbrellaOctreeRecordView::has_default_empty_box() const noexcept {
  const uint64_t max_value =
      std::bit_cast<uint64_t>(std::numeric_limits<double>::max());
  const uint64_t negative_max_value =
      std::bit_cast<uint64_t>(-std::numeric_limits<double>::max());
  for (size_t i = 0; i < 3; ++i) {
    if (view_u64(bytes, 8 + i * 8) != max_value ||
        view_u64(bytes, 0x20 + i * 8) != negative_max_value)
      return false;
  }
  return true;
}

VxlBinding resolve_vxl(const ExternalGeometry &e,
                       std::span<const SchemaDefinition> schemas,
                       std::span<const RcsScanView> scans) {
  VxlBinding out;
  if (e.loader != "lcldrc" || e.format != "VXL")
    return out;
  out.status = VxlStatus::invalid_schema;
  if (!e.payload_decoded || e.schema >= schemas.size())
    return out;
  const auto &schema = schemas[e.schema];
  const auto &fields = schema.root.children;
  const auto &values = e.properties.children;
  if (schema.names.size() != 1 || schema.names.front() != "v1" ||
      schema.root.type != 20 || e.properties.type != 20 ||
      fields.size() != 3 || values.size() != 3)
    return out;
  constexpr std::string_view names[] = {"scan", "guid", "index"};
  constexpr uint32_t types[] = {2, 1, 2};
  for (size_t i = 0; i < 3; ++i)
    if (fields[i].name_is_null || fields[i].name != names[i] ||
        fields[i].type != types[i] || values[i].type != types[i] ||
        !fields[i].children.empty() || !values[i].children.empty())
      return out;
  out.saved_scan = values[0].integer;
  out.saved_guid = values[1].guid;
  out.saved_voxel = values[2].integer;
  if (out.saved_scan < 0) {
    out.status = VxlStatus::negative_scan;
    return out;
  }
  if (scans.size() >= none)
    throw Error("VXL scan count limit");
  const Id pos = static_cast<Id>(out.saved_scan);
  auto matches = [&](Id i) {
    return scans[i].guid && *scans[i].guid == out.saved_guid;
  };
  if (pos < scans.size() && matches(pos))
    out.scan = pos;
  else if (out.saved_guid != std::array<uint8_t, 16>{}) {
    for (Id i = 0; i < scans.size(); ++i)
      if (matches(i)) {
        out.scan = i;
        out.guid_fallback = true;
        break;
      }
  }
  if (out.scan == none) {
    const bool missing = scans.empty() ||
                         std::any_of(scans.begin(), scans.end(),
                                     [](const auto &s) { return !s.guid; });
    out.status = missing ? VxlStatus::scan_unavailable : VxlStatus::guid_mismatch;
    return out;
  }
  if (out.saved_voxel < 0 ||
      uint64_t(out.saved_voxel) >= scans[out.scan].voxel_count) {
    out.status = VxlStatus::invalid_voxel;
    return out;
  }
  out.voxel = static_cast<Id>(out.saved_voxel);
  out.status = VxlStatus::resolved;
  return out;
}

std::optional<std::string_view>
RcsScanHeader::coordinate_system() const noexcept {
  size_t n = 0;
  for (uint8_t c : coordinate_system_bytes) {
    if (!c)
      break;
    if (c < 0x20 || c > 0x7e)
      return std::nullopt;
    ++n;
  }
  if (!n)
    return std::nullopt;
  return std::string_view(
      reinterpret_cast<const char *>(coordinate_system_bytes.data()), n);
}

RcsFileIndex read_rcs_index(std::span<const uint8_t> file,
                            uint64_t max_voxels,
                            uint64_t max_other_data_fields) {
  range(file, 0, header_bytes, "fixed header");
  if (std::memcmp(file.data(), "ADOCT", 5) != 0)
    throw Error("RCS magic is not ADOCT");

  RcsFileIndex result;
  result.version_major = u32(file, 8);
  result.version_minor = u32(file, 12);
  if (!((result.version_major == 3 && result.version_minor >= 1) ||
        (result.version_major == 4 && result.version_minor == 0)))
    throw Error("unsupported RCS file version");

  auto &header = result.header;
  auto read_vector = [&](uint64_t offset, auto &values) {
    for (size_t i = 0; i < values.size(); ++i)
      values[i] = f64(file, offset + i * 8);
  };
  read_vector(0x10, header.translation);
  read_vector(0x28, header.rotation);
  read_vector(0x40, header.scale);
  read_vector(0x58, header.vector_58);
  read_vector(0x70, header.svo_bounds);
  read_vector(0xa0, header.secondary_bounds);
  header.octree_flags = u32(file, 0xd0);
  header.scan_provider = u32(file, 0xd4);
  header.declared_points = u64(file, 0xd8);
  header.has_rgb = file[0xe0];
  header.has_normals = file[0xe1];
  header.has_intensity = file[0xe2];
  std::memcpy(header.coordinate_system_bytes.data(), file.data() + 0x109,
              header.coordinate_system_bytes.size());
  std::memcpy(result.scan_id.data(), file.data() + 0xe3, result.scan_id.size());
  std::string_view id(result.scan_id.data(), result.scan_id.size());
  result.scan_guid = detail::read_scan_guid(id.substr(0, id.find(char(0))));

  uint32_t chunk_count = u32(file, chunk_count_offset);
  if (chunk_count > 0x1000)
    throw Error("RCS chunk count exceeds native limit");
  uint64_t table_size = uint64_t(chunk_count) * chunk_entry_bytes;
  range(file.first(static_cast<size_t>(header_bytes)), chunk_table_offset,
        table_size, "chunk table");
  result.chunks.reserve(chunk_count);
  for (uint32_t i = 0; i < chunk_count; ++i) {
    uint64_t at = chunk_table_offset + uint64_t(i) * chunk_entry_bytes;
    RcsChunk chunk{u32(file, at), u32(file, at + 4), u64(file, at + 8),
                   u64(file, at + 16)};
    range(file, chunk.offset, chunk.size, "chunk");
    result.chunks.push_back(chunk);
  }

  if (const RcsChunk *other_data_chunk = first_chunk(result, 11)) {
    if (other_data_chunk->size < 4)
      throw Error("RCS other-data chunk has no field count");
    result.has_other_data_chunk = true;
    result.other_data_count =
        std::bit_cast<int32_t>(u32(file, other_data_chunk->offset));
    uint64_t cursor = other_data_chunk->offset + 4;
    const int32_t native_count = result.other_data_count;
    if (native_count > 0) {
      const uint64_t count = static_cast<uint32_t>(native_count);
      if (count > max_other_data_fields ||
          count > std::numeric_limits<size_t>::max())
        throw Error("RCS other-data field count exceeds configured limit");
      result.other_data_fields.reserve(static_cast<size_t>(count));
      const uint64_t chunk_end =
          other_data_chunk->offset + other_data_chunk->size;
      for (uint64_t i = 0; i < count; ++i) {
        if (cursor > chunk_end ||
            other_data_record_header_bytes > chunk_end - cursor)
          throw Error("RCS other-data record header exceeds its chunk");
        const uint64_t record_offset = cursor;
        const int32_t code = std::bit_cast<int32_t>(u32(file, cursor));
        const uint32_t payload_size = u32(file, cursor + 4);
        cursor += other_data_record_header_bytes;
        if (payload_size > chunk_end - cursor)
          throw Error("RCS other-data payload exceeds its chunk");
        const auto native = other_data_value_layout(code);
        result.other_data_fields.push_back(
            {code, payload_size, record_offset, cursor, native.semantic,
             native.kind, native.value_size, native.object_offset,
             native.value_size != 0 && payload_size == native.value_size});
        cursor += payload_size;
      }
    }
    result.other_data_records_end_offset = cursor;
  }

  if (const RcsChunk *umbrella_chunk = first_chunk(result, 3)) {
    if (umbrella_chunk->size < umbrella_octree_header_bytes)
      throw Error("RCS umbrella octree chunk has no level count table");
    uint64_t record_count = 0;
    for (uint32_t level = 0;
         level < result.umbrella_octree_counts.size(); ++level) {
      const uint32_t count = u32(file, umbrella_chunk->offset + level * 4);
      result.umbrella_octree_counts[level] = count;
      if (count > std::numeric_limits<uint64_t>::max() - record_count)
        throw Error("RCS umbrella octree record count overflow");
      record_count += count;
    }
    if (record_count >
        (std::numeric_limits<uint64_t>::max() - umbrella_octree_header_bytes) /
            umbrella_octree_record_bytes)
      throw Error("RCS umbrella octree data size overflow");
    const uint64_t records_bytes =
        record_count * umbrella_octree_record_bytes;
    if (records_bytes > umbrella_chunk->size - umbrella_octree_header_bytes)
      throw Error("RCS umbrella octree records exceed their chunk");
    result.umbrella_octree_records_offset =
        umbrella_chunk->offset + umbrella_octree_header_bytes;
    result.umbrella_octree_record_count = record_count;
  }

  const RcsChunk *voxel_chunk = first_chunk(result, 2);
  const RcsChunk *point_chunk = first_chunk(result, 1);
  if (!voxel_chunk || !point_chunk)
    throw Error("RCS voxel or point-data chunk is missing");
  if (voxel_chunk->size < voxel_count_bytes)
    throw Error("RCS voxel chunk has no descriptor count");
  uint64_t count = u64(file, voxel_chunk->offset);
  if (count > max_voxels || count > std::numeric_limits<size_t>::max())
    throw Error("RCS voxel descriptor count exceeds configured limit");
  if (count > (std::numeric_limits<uint64_t>::max() - voxel_count_bytes) /
                  voxel_record_bytes)
    throw Error("RCS voxel descriptor table size overflow");
  uint64_t descriptor_bytes = voxel_count_bytes + count * voxel_record_bytes;
  if (descriptor_bytes > voxel_chunk->size)
    throw Error("RCS voxel descriptor table exceeds its chunk");

  result.voxels.reserve(static_cast<size_t>(count));
  uint64_t segment_offset = 0;
  for (uint64_t i = 0; i < count; ++i) {
    const uint64_t at = voxel_chunk->offset + voxel_count_bytes +
                        i * voxel_record_bytes;
    RcsVoxelDescriptor voxel;
    voxel.record_offset = at;
    for (uint64_t j = 0; j < 6; ++j) {
      voxel.primary_bounds[j] = f64(file, at + j * 8);
      voxel.secondary_bounds[j] = f64(file, at + 0x30 + j * 8);
    }
    voxel.unknown_word_60 = u32(file, at + 0x60);
    voxel.point_count = u32(file, at + 0x64);
    voxel.data_span_bytes = u32(file, at + 0x68);
    for (uint64_t j = 0; j < voxel.auxiliary_counts.size(); ++j)
      voxel.auxiliary_counts[j] = u32(file, at + 0x6c + j * 4);
    for (uint64_t j = 0; j < voxel.lod_point_counts.size(); ++j)
      voxel.lod_point_counts[j] = u32(file, at + 0xcc + j * 4);
    for (uint64_t j = 0; j < voxel.unknown_tail.size(); ++j)
      voxel.unknown_tail[j] = u32(file, at + 0x14c + j * 4);

    uint64_t aux_count = sum_words(file, at + 0x6c, 24);
    uint64_t lod_count = sum_words(file, at + 0xcc, 32);
    if (lod_count != voxel.point_count)
      throw Error("RCS voxel LOD counts do not match descriptor point count");
    uint64_t prefix_items = aux_count + lod_count;
    if (prefix_items > (std::numeric_limits<uint64_t>::max() -
                        uint64_t(lod_count) * point_record_bytes) /
                           4)
      throw Error("RCS voxel point span overflow");
    uint64_t derived_span = prefix_items * 4 + lod_count * point_record_bytes;
    if (derived_span != voxel.data_span_bytes)
      throw Error("RCS voxel data span does not match count tables");
    if (segment_offset > point_chunk->size ||
        derived_span > point_chunk->size - segment_offset)
      throw Error("RCS voxel data segments exceed point-data chunk");
    if (point_chunk->offset > std::numeric_limits<uint64_t>::max() -
                                  segment_offset - prefix_items * 4)
      throw Error("RCS point-data file offset overflow");
    voxel.point_data_offset =
        point_chunk->offset + segment_offset + prefix_items * 4;
    uint64_t point_bytes = lod_count * point_record_bytes;
    range(file, voxel.point_data_offset, point_bytes, "voxel point records");
    segment_offset += derived_span;
    if (voxel.point_count >
        std::numeric_limits<uint64_t>::max() - header.indexed_points)
      throw Error("RCS voxel point count overflow");
    header.indexed_points += voxel.point_count;
    result.voxels.push_back(std::move(voxel));
  }

  if (const RcsChunk *timestamp_chunk = first_chunk(result, 13)) {
    if (timestamp_chunk->size < 4)
      throw Error("RCS timestamp chunk has no point count");
    result.has_timestamp_chunk = true;
    result.timestamp_count = u32(file, timestamp_chunk->offset);
    const auto point_total = header.indexed_points;
    result.timestamp_count_matches_points = result.timestamp_count == point_total;
    if (point_total >
        (std::numeric_limits<uint64_t>::max() - 4) / sizeof(double))
      throw Error("RCS timestamp data size overflow");
    result.timestamp_expected_bytes = point_total * sizeof(double);
    result.timestamp_payload_bytes = timestamp_chunk->size - 4;
    result.timestamp_values_complete =
        result.timestamp_payload_bytes >= result.timestamp_expected_bytes;
    result.timestamp_native_values_available =
        result.timestamp_values_complete;
    const uint64_t timestamp_data_start = timestamp_chunk->offset + 4;
    if (!result.timestamp_values_complete) {
      const uint64_t missing_bytes =
          result.timestamp_expected_bytes - result.timestamp_payload_bytes;
      const uint64_t chunk_end =
          timestamp_chunk->offset + timestamp_chunk->size;
      const bool no_overflow =
          timestamp_chunk->offset <=
          std::numeric_limits<uint64_t>::max() - 4 -
              result.timestamp_expected_bytes;
      if (no_overflow) {
        const uint64_t native_end =
            timestamp_data_start + result.timestamp_expected_bytes;
        bool overlaps_native_tail = false;
        uint64_t next_chunk_offset = std::numeric_limits<uint64_t>::max();
        for (const auto &chunk : result.chunks) {
          if (&chunk == timestamp_chunk)
            continue;
          const uint64_t chunk_end_candidate = chunk.offset + chunk.size;
          if (chunk.offset >= chunk_end)
            next_chunk_offset = std::min(next_chunk_offset, chunk.offset);
          else if (chunk_end_candidate > chunk_end &&
                   chunk.offset < native_end)
            overlaps_native_tail = true;
        }
        if (!overlaps_native_tail && next_chunk_offset == native_end &&
            native_end <= file.size()) {
          range(file, timestamp_data_start, result.timestamp_expected_bytes,
                "native timestamp values");
          result.timestamp_native_values_available = true;
          result.timestamp_native_bytes_outside_chunk = missing_bytes;
        }
      }
    }
    if (result.timestamp_native_values_available) {
      uint64_t native_timestamp_offset = timestamp_data_start;
      uint64_t timestamp_offset = timestamp_data_start;
      for (auto &voxel : result.voxels) {
        voxel.native_timestamp_data_offset = native_timestamp_offset;
        if (result.timestamp_values_complete)
          voxel.timestamp_data_offset = timestamp_offset;
        const uint64_t voxel_bytes =
            uint64_t(voxel.point_count) * sizeof(double);
        native_timestamp_offset += voxel_bytes;
        timestamp_offset += voxel_bytes;
      }
    }
  }
  return result;
}

std::array<float, 3> decode_rcs_normal(uint16_t normal_index) {
  if (normal_index >= normal_entry_count)
    return {};
  return rcs_normal_table()[normal_index];
}

RcsRawPoint decode_rcs_point(std::span<const uint8_t> file,
                             const RcsVoxelDescriptor &voxel,
                             uint32_t point_index) {
  if (point_index >= voxel.point_count)
    throw Error("RCS point index outside voxel");
  const uint64_t delta = uint64_t(point_index) * point_record_bytes;
  if (voxel.point_data_offset > std::numeric_limits<uint64_t>::max() - delta)
    throw Error("RCS point offset overflow");
  uint64_t offset = voxel.point_data_offset + delta;
  range(file, offset, point_record_bytes, "raw point");
  RcsRawPoint point;
  point.raw_position_word = u64(file, offset);
  point.raw_attribute_word = u64(file, offset + 8);
  const uint64_t packed = point.raw_position_word;
  const std::array<uint32_t, 3> quantized{
      static_cast<uint32_t>(packed & 0x3ffff),
      static_cast<uint32_t>((packed >> 18) & 0x3ffff),
      static_cast<uint32_t>((packed >> 36) & 0x3ffff)};
  for (size_t axis = 0; axis < 3; ++axis)
    point.position[axis] =
        voxel.primary_bounds[axis] +
        static_cast<double>(static_cast<float>(quantized[axis])) * 0.001;
  point.lidar_classification = static_cast<uint8_t>((packed >> 54) & 0xff);
  point.deleted = (packed >> 63) != 0;
  for (size_t i = 0; i < point.rgba.size(); ++i)
    point.rgba[i] = file[offset + 8 + i];
  point.normal = static_cast<uint16_t>((point.raw_attribute_word >> 32) & 0x3fff);
  point.primitive_classification =
      static_cast<uint8_t>((point.raw_attribute_word >> 46) & 0x0f);
  return point;
}

struct RcsReader::Impl {
  const uint8_t *data = nullptr;
  size_t size = 0;
  RcsFileIndex index;
#ifdef _WIN32
  HANDLE file = INVALID_HANDLE_VALUE;
  HANDLE mapping = nullptr;
#else
  int file = -1;
#endif

  ~Impl() {
#ifdef _WIN32
    if (data)
      UnmapViewOfFile(data);
    if (mapping)
      CloseHandle(mapping);
    if (file != INVALID_HANDLE_VALUE)
      CloseHandle(file);
#else
    if (data)
      munmap(const_cast<uint8_t *>(data), size);
    if (file >= 0)
      close(file);
#endif
  }

  void open(const std::filesystem::path &path) {
#ifdef _WIN32
    file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
      throw Error("cannot open RCS file");
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 ||
        static_cast<uint64_t>(length.QuadPart) >
            std::numeric_limits<size_t>::max())
      throw Error("invalid RCS file size");
    size = static_cast<size_t>(length.QuadPart);
    mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping)
      throw Error("cannot map RCS file");
    data = static_cast<const uint8_t *>(
        MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    if (!data)
      throw Error("cannot map RCS file view");
#else
    file = ::open(path.c_str(), O_RDONLY);
    if (file < 0)
      throw Error("cannot open RCS file");
    struct stat info {};
    if (fstat(file, &info) != 0 || info.st_size <= 0 ||
        static_cast<uint64_t>(info.st_size) >
            std::numeric_limits<size_t>::max())
      throw Error("invalid RCS file size");
    size = static_cast<size_t>(info.st_size);
    void *view = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, file, 0);
    if (view == MAP_FAILED)
      throw Error("cannot map RCS file");
    data = static_cast<const uint8_t *>(view);
#endif
  }
};

RcsReader::RcsReader(const std::filesystem::path &path, uint64_t max_voxels,
                     uint64_t max_other_data_fields) {
  auto impl = std::make_shared<Impl>();
  impl->open(path);
  impl->index = read_rcs_index({impl->data, impl->size}, max_voxels,
                               max_other_data_fields);
  impl_ = std::move(impl);
}

const RcsFileIndex &RcsReader::index() const noexcept { return impl_->index; }

std::span<const uint8_t> RcsReader::raw_chunk(uint32_t chunk_index) const {
  if (chunk_index >= impl_->index.chunks.size())
    throw Error("RCS chunk-table index outside chunk table");
  const auto &chunk = impl_->index.chunks[chunk_index];
  range({impl_->data, impl_->size}, chunk.offset, chunk.size, "chunk bytes");
  return {impl_->data + chunk.offset, static_cast<size_t>(chunk.size)};
}

std::span<const uint8_t> RcsReader::raw_points(uint32_t voxel_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  const auto &voxel = impl_->index.voxels[voxel_index];
  uint64_t size = uint64_t(voxel.point_count) * point_record_bytes;
  range({impl_->data, impl_->size}, voxel.point_data_offset, size,
        "voxel point records");
  return {impl_->data + voxel.point_data_offset, static_cast<size_t>(size)};
}

std::array<std::span<const uint8_t>,
           RcsVoxelDescriptor::auxiliary_table_count>
RcsReader::raw_auxiliary_tables(uint32_t voxel_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");

  const auto &voxel = impl_->index.voxels[voxel_index];
  uint64_t auxiliary_total = 0;
  for (const uint32_t count : voxel.auxiliary_counts)
    auxiliary_total += count;
  const uint64_t prefix_items = auxiliary_total + voxel.point_count;
  if (prefix_items > std::numeric_limits<uint64_t>::max() / 4 ||
      voxel.point_data_offset < prefix_items * 4)
    throw Error("RCS auxiliary table offset underflow");
  uint64_t offset = voxel.point_data_offset - prefix_items * 4;
  std::array<std::span<const uint8_t>,
             RcsVoxelDescriptor::auxiliary_table_count> result{};
  const std::span<const uint8_t> file{impl_->data, impl_->size};
  for (size_t i = 0; i < result.size(); ++i) {
    const uint64_t size = uint64_t(voxel.auxiliary_counts[i]) * 4;
    range(file, offset, size, "auxiliary table");
    result[i] = {impl_->data + offset, static_cast<size_t>(size)};
    offset += size;
  }
  return result;
}

std::array<std::span<const uint8_t>,
           RcsFileIndex::umbrella_octree_level_count>
RcsReader::raw_umbrella_octree_levels() const {
  std::array<std::span<const uint8_t>,
             RcsFileIndex::umbrella_octree_level_count> result{};
  const auto &index = impl_->index;
  if (index.umbrella_octree_record_count == 0)
    return result;

  uint64_t offset = index.umbrella_octree_records_offset;
  const std::span<const uint8_t> file{impl_->data, impl_->size};
  for (size_t level = 0; level < result.size(); ++level) {
    const uint64_t size =
        uint64_t(index.umbrella_octree_counts[level]) *
        RcsFileIndex::umbrella_octree_record_size;
    range(file, offset, size, "umbrella octree level");
    result[level] = {impl_->data + offset, static_cast<size_t>(size)};
    offset += size;
  }
  return result;
}

RcsUmbrellaOctreeRecordView
RcsReader::umbrella_octree_record(uint32_t level,
                                  uint32_t record_index) const {
  const auto &index = impl_->index;
  if (level >= index.umbrella_octree_counts.size())
    throw Error("RCS umbrella octree level index outside table");
  if (record_index >= index.umbrella_octree_counts[level])
    throw Error("RCS umbrella octree record index outside level");
  uint64_t offset = index.umbrella_octree_records_offset;
  for (uint32_t i = 0; i < level; ++i)
    offset += uint64_t(index.umbrella_octree_counts[i]) *
              RcsFileIndex::umbrella_octree_record_size;
  offset += uint64_t(record_index) *
            RcsFileIndex::umbrella_octree_record_size;
  const std::span<const uint8_t> file{impl_->data, impl_->size};
  range(file, offset, RcsUmbrellaOctreeRecordView::wire_size,
        "umbrella octree record");
  return {std::span<const uint8_t, RcsUmbrellaOctreeRecordView::wire_size>(
      impl_->data + offset, RcsUmbrellaOctreeRecordView::wire_size)};
}

std::optional<std::span<const uint8_t>>
RcsReader::umbrella_child_record(uint32_t parent_level,
                                 uint32_t parent_record_index,
                                 uint8_t presence_bit) const {
  if (presence_bit >= 8)
    throw Error("RCS umbrella child bit outside mask");
  const auto &index = impl_->index;
  if (parent_level >= index.umbrella_octree_counts.size())
    throw Error("RCS umbrella octree level index outside table");
  if (parent_record_index >= index.umbrella_octree_counts[parent_level])
    throw Error("RCS umbrella octree record index outside level");

  const size_t record_size = RcsFileIndex::umbrella_octree_record_size;
  uint64_t parent_level_offset = index.umbrella_octree_records_offset;
  for (uint32_t level = 0; level < parent_level; ++level)
    parent_level_offset +=
        uint64_t(index.umbrella_octree_counts[level]) * record_size;
  const uint64_t parent_offset =
      parent_level_offset + uint64_t(parent_record_index) * record_size;
  const std::span<const uint8_t> file{impl_->data, impl_->size};
  range(file, parent_offset, record_size, "umbrella octree parent record");
  const auto parent = file.subspan(parent_offset, record_size);
  const int32_t intersection_index =
      std::bit_cast<int32_t>(u32(parent, 0x3c));
  const uint8_t presence_mask = parent[6];
  const uint8_t bit_mask = uint8_t(1U << presence_bit);
  if (intersection_index != -1 || (presence_mask & bit_mask) == 0)
    return std::nullopt;
  if (parent_level + 1 >= index.umbrella_octree_counts.size())
    throw Error("RCS umbrella child has no following level");

  const uint8_t lower_bits =
      uint8_t(presence_mask & uint8_t(bit_mask - 1));
  const uint32_t ordinal = std::popcount(lower_bits);
  const int32_t base = std::bit_cast<int32_t>(u32(parent, 0x40) + ordinal);
  if (base < 0 || static_cast<uint32_t>(base) >=
                      index.umbrella_octree_counts[parent_level + 1])
    throw Error("RCS umbrella child index outside following level");

  const uint64_t child_level_offset =
      parent_level_offset +
      uint64_t(index.umbrella_octree_counts[parent_level]) * record_size;
  const uint64_t child_offset =
      child_level_offset + uint64_t(base) * record_size;
  range(file, child_offset, record_size, "umbrella octree child record");
  return file.subspan(child_offset, record_size);
}

std::span<const uint8_t>
RcsReader::raw_timestamps(uint32_t voxel_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  if (!impl_->index.has_timestamp_chunk)
    return {};
  if (!impl_->index.timestamp_values_complete)
    throw Error("RCS timestamp values are incomplete; raw chunk is available");
  const auto &voxel = impl_->index.voxels[voxel_index];
  const uint64_t size = uint64_t(voxel.point_count) * sizeof(double);
  range({impl_->data, impl_->size}, voxel.timestamp_data_offset, size,
        "voxel timestamps");
  return {impl_->data + voxel.timestamp_data_offset,
          static_cast<size_t>(size)};
}

double RcsReader::timestamp(uint32_t voxel_index,
                            uint32_t point_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  if (!impl_->index.has_timestamp_chunk)
    throw Error("RCS timestamp chunk is absent");
  if (!impl_->index.timestamp_values_complete)
    throw Error("RCS timestamp values are incomplete; raw chunk is available");
  const auto &voxel = impl_->index.voxels[voxel_index];
  if (point_index >= voxel.point_count)
    throw Error("RCS timestamp point index outside voxel");
  const uint64_t offset = voxel.timestamp_data_offset +
                          uint64_t(point_index) * sizeof(double);
  return f64({impl_->data, impl_->size}, offset);
}

std::span<const uint8_t>
RcsReader::native_raw_timestamps(uint32_t voxel_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  if (!impl_->index.has_timestamp_chunk)
    return {};
  if (!impl_->index.timestamp_native_values_available)
    throw Error("RCS native timestamp span is unavailable");
  const auto &voxel = impl_->index.voxels[voxel_index];
  const uint64_t size = uint64_t(voxel.point_count) * sizeof(double);
  range({impl_->data, impl_->size}, voxel.native_timestamp_data_offset, size,
        "native voxel timestamps");
  return {impl_->data + voxel.native_timestamp_data_offset,
          static_cast<size_t>(size)};
}

double RcsReader::native_timestamp(uint32_t voxel_index,
                                   uint32_t point_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  if (!impl_->index.has_timestamp_chunk)
    throw Error("RCS timestamp chunk is absent");
  if (!impl_->index.timestamp_native_values_available)
    throw Error("RCS native timestamp span is unavailable");
  const auto &voxel = impl_->index.voxels[voxel_index];
  if (point_index >= voxel.point_count)
    throw Error("RCS timestamp point index outside voxel");
  const uint64_t offset = voxel.native_timestamp_data_offset +
                          uint64_t(point_index) * sizeof(double);
  return f64({impl_->data, impl_->size}, offset);
}

std::span<const uint8_t> RcsReader::raw_other_data_chunk() const {
  const RcsChunk *chunk = first_chunk(impl_->index, 11);
  if (!chunk)
    return {};
  range({impl_->data, impl_->size}, chunk->offset, chunk->size,
        "other-data chunk");
  return {impl_->data + chunk->offset, static_cast<size_t>(chunk->size)};
}

std::span<const uint8_t>
RcsReader::raw_other_data_payload(uint32_t field_index) const {
  if (field_index >= impl_->index.other_data_fields.size())
    throw Error("RCS other-data field index outside record table");
  const auto &field = impl_->index.other_data_fields[field_index];
  range({impl_->data, impl_->size}, field.payload_offset, field.payload_size,
        "other-data payload");
  return {impl_->data + field.payload_offset,
          static_cast<size_t>(field.payload_size)};
}

RcsOtherDataValue RcsReader::other_data_value(uint32_t field_index) const {
  if (field_index >= impl_->index.other_data_fields.size())
    throw Error("RCS other-data field index outside record table");
  const auto &field = impl_->index.other_data_fields[field_index];
  if (field.native_value_kind == RcsOtherDataValueKind::opaque)
    throw Error("RCS other-data field has no known native value type");
  if (!field.payload_size_matches_native)
    throw Error("RCS other-data payload width does not match native value");
  const auto payload = raw_other_data_payload(field_index);
  switch (field.native_value_kind) {
  case RcsOtherDataValueKind::boolean:
    return payload[0] != 0;
  case RcsOtherDataValueKind::float32:
    return std::bit_cast<float>(u32({impl_->data, impl_->size},
                                    field.payload_offset));
  case RcsOtherDataValueKind::int32:
    return std::bit_cast<int32_t>(u32({impl_->data, impl_->size},
                                       field.payload_offset));
  case RcsOtherDataValueKind::boolean_array_256:
    return payload;
  case RcsOtherDataValueKind::float64:
    return f64({impl_->data, impl_->size}, field.payload_offset);
  case RcsOtherDataValueKind::opaque: break;
  }
  throw Error("RCS other-data field has no known native value type");
}

RcsRawPoint RcsReader::point(uint32_t voxel_index,
                             uint32_t point_index) const {
  if (voxel_index >= impl_->index.voxels.size())
    throw Error("RCS voxel index outside descriptor table");
  return decode_rcs_point({impl_->data, impl_->size},
                          impl_->index.voxels[voxel_index], point_index);
}
} // namespace nwd
