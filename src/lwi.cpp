#include "internal.hpp"
#include <nwd/lwi.hpp>
#include <nwd/fbx.hpp>
#include <map>

namespace nwd {
namespace {
using detail::require;
constexpr std::string_view signature =
    "Copyright_lightWork_Design_Limited:LightWorkImage";
uint32_t big(std::span<const uint8_t> bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 |
         uint32_t(bytes[2]) << 8 | bytes[3];
}
} // namespace

bool is_lwi(std::span<const uint8_t> b) noexcept {
  return b.size() >= signature.size() + 6 &&
         b[0] == static_cast<uint8_t>(LwiTag::signature) &&
         b[1] == signature.size() &&
         std::memcmp(b.data() + 2, signature.data(), signature.size()) == 0;
}

int32_t LwiRecord::integer(size_t i) const {
  require(i < word_count && i < words.size(), "LWI operand index");
  return std::bit_cast<int32_t>(words[i]);
}
float LwiRecord::real(size_t i) const {
  require(i < word_count && i < words.size(), "LWI operand index");
  return std::bit_cast<float>(words[i]);
}
LwiPoint LwiRecord::point(size_t i) const {
  const bool colour = tag == LwiTag::coloured_points;
  const size_t stride = colour ? 11 : 8;
  require(i < point_count && i < point_data.size() / stride, "LWI point index");
  auto b = point_data.subspan(i * stride, stride);
  LwiPoint p;
  p.x = std::bit_cast<int32_t>(big(b));
  p.y = std::bit_cast<int32_t>(big(b.subspan(4)));
  if (colour)
    p.rgb = {{b[8], b[9], b[10]}};
  return p;
}
std::span<const uint8_t> LwiRaster::encoded_row(uint32_t row) const {
  require(row < height(), "LWI scanline index");
  return runs_.subspan(rows_[row], rows_[row + 1] - rows_[row]);
}
void LwiRaster::decode_row(uint32_t row, std::span<uint8_t> rgb) const {
  const auto data = encoded_row(row);
  require(rgb.size() == size_t(width_) * 3, "LWI scanline output length");
  auto dst = rgb.data();
  for (size_t i = 0; i < data.size(); i += 4) {
    const unsigned repeat = data[i];
    require(repeat <= rgb.size() / 3, "LWI changed scanline length");
    for (unsigned n = 0; n < repeat; ++n) {
      std::memcpy(dst, data.data() + i + 1, 3);
      dst += 3;
    }
    rgb = rgb.subspan(repeat * 3);
  }
  require(rgb.empty(), "LWI incomplete scanline");
}
LightWorksImage LwiRaster::decode(uint64_t max_bytes) const {
  const size_t stride = size_t(width_) * 3;
  require(stride && height() && height() <= max_bytes / stride,
          "LWI image size limit");
  LightWorksImage out{width_, height(), 24, {}};
  out.pixels.resize(stride * height());
  auto pixels = std::span(out.pixels);
  for (uint32_t row = 0; row < height(); ++row)
    decode_row(row, pixels.subspan(row * stride, stride));
  return out;
}

LwiDocument::LwiDocument(std::span<const uint8_t> bytes, LwiLimits limits) {
  require(is_lwi(bytes), "LWI signature missing or truncated");
  detail::Cursor c(bytes, "LightWorkImage");
  auto byte = [&] { return c.raw(1)[0]; };
  auto text = [&](size_t n) {
    auto s = c.raw(n);
    return std::string_view(reinterpret_cast<const char *>(s.data()), n);
  };
  auto stop = [&](size_t at, std::string_view why) {
    diagnostic_ = "LWI @ " + std::to_string(at) + ": " + std::string(why);
    tail_ = bytes.subspan(at);
  };
  while (c.pos < bytes.size()) {
    if (records_.size() >= limits.max_records)
      c.fail("record limit");
    LwiRecord r;
    r.offset = c.pos;
    r.tag = static_cast<LwiTag>(byte());
    auto word = [&] {
      const auto v = big(c.raw(4));
      r.words[r.word_count++] = v;
      return v;
    };
    auto words = [&](unsigned n) {
      while (n--)
        word();
    };
    auto colour = [&] {
      auto p = c.raw(3);
      r.rgb = {{p[0], p[1], p[2]}};
    };
    auto points = [&](uint32_t count) {
      if (count > limits.max_points)
        c.fail("point limit");
      limits.max_points -= count;
      r.point_count = count;
      r.point_data =
          c.raw(size_t(count) * (r.tag == LwiTag::coloured_points ? 11 : 8));
    };
    switch (r.tag) {
    case LwiTag::signature:
      if (r.offset) {
        stop(r.offset, "additional signature");
        return;
      }
      r.text = text(byte());
      version_ = word();
      if (version_ != 1) {
        stop(r.offset, "unsupported version " + std::to_string(version_));
        return;
      }
      break;
    case LwiTag::comment: {
      auto rest = bytes.subspan(c.pos);
      auto end = std::find(rest.begin(), rest.end(), '\n');
      if (end == rest.end())
        c.fail("unterminated comment");
      r.text = text(static_cast<size_t>(end - rest.begin()));
      byte();
      break;
    }
    case LwiTag::producer:
    case LwiTag::source:
    case LwiTag::user:
    case LwiTag::timestamp:
    case LwiTag::text26:
    case LwiTag::text27:
      r.text = text(byte());
      break;
    case LwiTag::dimensions: {
      const auto w = word();
      const auto h = word();
      if (!w || w > INT32_MAX || !h || h > INT32_MAX)
        c.fail("invalid dimensions");
      if (width_ && (width_ != w || height_ != h)) {
        stop(r.offset, "conflicting dimensions");
        return;
      }
      width_ = w;
      height_ = h;
      break;
    }
    case LwiTag::pair2:
    case LwiTag::pair3:
    case LwiTag::real_pair:
      words(2);
      break;
    case LwiTag::scalar:
    case LwiTag::control:
    case LwiTag::real:
      word();
      break;
    case LwiTag::marker:
    case LwiTag::marker28:
      break;
    case LwiTag::colour:
    case LwiTag::background:
      colour();
      break;
    case LwiTag::clear:
      if (!rasters_.empty())
        drawing_ = true;
      break;
    case LwiTag::coloured_pair:
    case LwiTag::coloured_quad:
      words(r.tag == LwiTag::coloured_pair ? 2 : 4);
      colour();
      drawing_ = true;
      break;
    case LwiTag::line:
    case LwiTag::real_quad:
      words(4);
      drawing_ = true;
      break;
    case LwiTag::points13:
    case LwiTag::points14:
    case LwiTag::points15:
    case LwiTag::coloured_points:
      points(word());
      drawing_ = true;
      break;
    case LwiTag::primitive: {
      const auto flags = word();
      const auto count = word();
      switch (flags & 0xee00) {
      case 0x400:
      case 0x600:
        points(count);
        break;
      case 0x200:
      case 0x2000:
      case 0x2200:
        words(3);
        break;
      case 0x4000:
      case 0x4200:
        words(4);
        break;
      case 0x8000:
        words(6);
        break;
      default:
        stop(r.offset, "unsupported primitive " + std::to_string(flags));
        return;
      }
      drawing_ = true;
      break;
    }
    case LwiTag::raster: {
      LwiRaster scan;
      scan.x_ = word();
      scan.y_ = word();
      scan.width_ = word();
      if (!scan.width_ || scan.x_ >= width_ || scan.width_ > width_ - scan.x_ ||
          scan.y_ >= height_)
        c.fail("raster outside image");
      const auto start = c.pos;
      uint32_t x = 0;
      scan.rows_.push_back(0);
      for (;;) {
        auto run = c.raw(4);
        if (!run[0])
          break;
        if (run[0] > scan.width_ - x)
          c.fail("run crosses scanline");
        x += run[0];
        if (x == scan.width_) {
          if (!limits.max_rows || scan.height() >= height_ - scan.y_)
            c.fail("scanline limit or raster outside image");
          --limits.max_rows;
          scan.rows_.push_back(c.pos - start);
          x = 0;
        }
      }
      if (x || !scan.height())
        c.fail("empty or unfinished raster");
      scan.runs_ = bytes.subspan(start, c.pos - start - 4);
      require(rasters_.size() < none, "LWI raster limit");
      r.raster = static_cast<Id>(rasters_.size());
      rasters_.push_back(std::move(scan));
      break;
    }
    case LwiTag::end:
      explicit_end_ = true;
      break;
    default:
      stop(r.offset,
           "unsupported opcode " + std::to_string(static_cast<uint8_t>(r.tag)));
      return;
    }
    r.size = c.pos - r.offset;
    records_.push_back(r);
    if (explicit_end_) {
      if (c.pos != bytes.size()) {
        stop(c.pos, "bytes after end marker");
        return;
      }
      break;
    }
  }
  if (!width_)
    c.fail("missing dimensions");
  // Old ppmtolwi files finish at a control word, newer drivers emit end.
  if (!explicit_end_ && records_.back().tag != LwiTag::control)
    stop(c.pos, "missing final control or end marker");
}
const LwiRaster *LwiDocument::single_raster() const noexcept {
  if (!complete() || drawing_ || rasters_.size() != 1)
    return nullptr;
  const auto &scan = rasters_.front();
  return !scan.x() && !scan.y() && scan.width() == width_ &&
                 scan.height() == height_
             ? &scan
             : nullptr;
}

std::vector<LwiAsset> lwi_assets(const Project &project, uint64_t max_uses) {
  std::vector<LwiAsset> result;
  std::map<std::pair<uintptr_t, size_t>, size_t> seen;
  auto add = [&](std::span<const uint8_t> data, LwiUse use) {
    if (!is_lwi(data))
      return;
    require(max_uses, "LWI project use limit");
    --max_uses;
    auto [it, fresh] = seen.try_emplace(
        std::pair{reinterpret_cast<uintptr_t>(data.data()), data.size()},
        result.size());
    if (fresh)
      result.push_back({data, {}});
    auto &asset = result[it->second];
    asset.uses.push_back(use);
  };
  auto visit = [](const auto &entries, auto each) {
    require(entries.size() < none, "LWI project index limit");
    for (Id i = 0; i < entries.size(); ++i)
      each(i, entries[i]);
  };
  visit(project.presenter_resources, [&](Id i, const auto &r) {
    if (r.bytes)
      add(*r.bytes, {LwiOrigin::presenter, r.source, i});
  });
  visit(project.inline_presenter_resources, [&](Id i, const auto &r) {
    if (r.bytes)
      add(*r.bytes, {LwiOrigin::inline_presenter, r.source, i});
  });
  visit(project.textures, [&](Id i, const auto &r) {
    if (r.bytes)
      add(*r.bytes, {LwiOrigin::texture, r.source, i});
  });
  visit(project.plot_resources, [&](Id i, const auto &r) {
    if (r.kind == PlotResourceFile::Kind::image && r.bytes)
      add(*r.bytes, {LwiOrigin::plot, r.source, i});
  });
  visit(project.sources, [&](Id sid, const auto &source) {
    if (auto scene = source.scene; scene && !scene->resources.empty()) {
      size_t next = 0;
      visit(scene->chunks, [&](Id block, const auto &chunk) {
        if (!chunk.name.starts_with("nwd:"))
          return;
        require(next < scene->resources.size() &&
                    scene->resources[next].name == chunk.name,
                "LWI scene resource directory");
        add(scene->resources[next].bytes,
            {LwiOrigin::resource, sid, static_cast<Id>(next), block});
        ++next;
      });
      require(next == scene->resources.size(), "LWI extra scene resources");
    }
    if (auto fbx = source.fbx) {
      visit(fbx->textures, [&](Id i, const auto &t) {
        add(t.image_bytes(), {LwiOrigin::fbx_texture, sid, i});
      });
      visit(fbx->videos, [&](Id i, const auto &v) {
        add(v.content, {LwiOrigin::fbx_video, sid, i});
      });
    }
  });
  return result;
}
} // namespace nwd
