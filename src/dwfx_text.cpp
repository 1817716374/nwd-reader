#include "nwd/dwfx.hpp"
#include "internal.hpp"
#include <charconv>
#include <map>

namespace nwd {
namespace {
using detail::require;
using Data = std::span<const uint8_t>;
using FontStatus = DwfxFontMetrics::Status;
using RunStatus = DwfxTextRun::Status;

Data slice(Data b, size_t i, size_t n) {
  require(i <= b.size() && n <= b.size() - i, "invalid font table range");
  return b.subspan(i, n);
}
uint16_t u16(Data b, size_t i) {
  auto p = slice(b, i, 2);
  return uint16_t(p[0]) << 8 | p[1];
}
int16_t s16(Data b, size_t i) { return std::bit_cast<int16_t>(u16(b, i)); }
uint32_t u32(Data b, size_t i) {
  return uint32_t(u16(b, i)) << 16 | u16(b, i + 2);
}

// Read SFNT metrics and Unicode mapping. No outline reconstruction,
// font instructions or platform font services are needed for these records.
class FontReader {
  Data cmap_, metrics_, vertical_;
  uint16_t vertical_count_ = 0;
  int sideways_default_ = 0;
  uint16_t glyphs_ = 0, long_count_ = 0;
  size_t groups_ = 0;
  bool full_ = false;
  Data loca_, glyf_, kern_;
  bool long_offsets_ = false;
  uint32_t offset(size_t i) const {
    return long_offsets_ ? u32(loca_, 4 * i) : 2u * u16(loca_, 2 * i);
  }
  void outlines(Data head, Data loca, Data glyf, DwfxFontMetrics &out) {
    auto format = s16(head, 50);
    require(format == 0 || format == 1, "invalid glyph location format");
    long_offsets_ = format == 1;
    loca_ = slice(loca, 0, (glyphs_ + 1ull) * (long_offsets_ ? 4 : 2));
    glyf_ = glyf;
    require(offset(glyphs_) <= glyf_.size(), "invalid final glyph offset");
    out.glyph_boxes = true;
  }
  void kerning(Data table, DwfxFontMetrics &out) {
    using K = DwfxFontMetrics::Kerning;
    out.kerning = K::unsupported;
    if (u16(table, 0) != 0 || u16(table, 2) != 1 || u16(table, 4) != 0 ||
        u16(table, 8) != 1)
      return;
    auto sub = slice(table, 4, u16(table, 6));
    auto count = u16(sub, 6);
    kern_ = slice(sub, 14, 6ull * count);
    uint32_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
      auto pair = u32(kern_, 6 * i);
      require((!i || pair > previous) && (pair >> 16) < glyphs_ &&
                  (pair & 65535) < glyphs_,
              "invalid kerning pair");
      previous = pair;
    }
    out.kerning = K::horizontal;
  }
  int16_t adjustment(uint16_t left, uint16_t right) const {
    auto key = (uint32_t(left) << 16) | right;
    size_t lo = 0, hi = kern_.size() / 6;
    while (lo < hi) {
      auto m = lo + (hi - lo) / 2;
      auto pair = u32(kern_, 6 * m);
      if (pair == key)
        return s16(kern_, 6 * m + 4);
      if (pair < key)
        lo = m + 1;
      else
        hi = m;
    }
    return 0;
  }
  void select_cmap(Data table) {
    require(!u16(table, 0), "invalid cmap version");
    auto n = u16(table, 2);
    slice(table, 4, 8ull * n);
    unsigned rank = 0;
    for (size_t i = 0; i < n; ++i) {
      size_t at = 4 + 8 * i;
      auto platform = u16(table, at), encoding = u16(table, at + 2);
      if (platform != 0 &&
          !(platform == 3 && (encoding == 1 || encoding == 10)))
        continue;
      size_t offset = u32(table, at + 4);
      auto format = u16(table, offset);
      if (format != 4 && format != 12)
        continue;
      unsigned score = (format == 12 ? 4u : 2u) + (platform == 3);
      if (score <= rank)
        continue;
      rank = score;
      full_ = format == 12;
      cmap_ = slice(table, offset,
                    full_ ? u32(table, offset + 4) : u16(table, offset + 2));
    }
    if (!rank)
      return;
    if (full_) {
      groups_ = u32(cmap_, 12);
      require(groups_ > 0 && groups_ <= 0x110000, "invalid cmap groups");
      slice(cmap_, 16, 12 * groups_);
    } else {
      auto two = u16(cmap_, 6);
      require(two && !(two & 1), "invalid cmap segment count");
      groups_ = two / 2;
      slice(cmap_, 16, 8 * groups_);
    }
    uint32_t previous = 0;
    for (size_t i = 0; i < groups_; ++i) {
      auto lo = start(i), hi = end(i);
      require(lo <= hi && hi <= 0x10ffff && (!i || lo > previous),
              "unordered cmap");
      previous = hi;
      if (full_) {
        auto first = u32(cmap_, 24 + i * 12);
        require(first < glyphs_ && hi - lo < glyphs_ - first,
                "invalid cmap glyph range");
      } else {
        auto at = 16 + 6 * groups_ + 2 * i;
        auto delta = u16(cmap_, at);
        if (delta) {
          require(!(delta & 1) && at + delta >= 16 + 8 * groups_,
                  "invalid cmap range offset");
          slice(cmap_, at + delta, 2ull * (hi - lo + 1));
        }
      }
    }
  }
  uint32_t start(size_t i) const {
    return full_ ? u32(cmap_, 16 + i * 12)
                 : u16(cmap_, 16 + 2 * groups_ + 2 * i);
  }
  uint32_t end(size_t i) const {
    return full_ ? u32(cmap_, 20 + i * 12) : u16(cmap_, 14 + 2 * i);
  }
  uint16_t lookup(uint32_t cp) const {
    size_t i = 0, hi = groups_;
    while (i < hi) {
      auto mid = i + (hi - i) / 2;
      if (end(mid) < cp)
        i = mid + 1;
      else
        hi = mid;
    }
    if (i == groups_ || cp < start(i))
      return 0;
    if (full_)
      return static_cast<uint16_t>(u32(cmap_, 24 + 12 * i) + cp - start(i));
    auto delta = u16(cmap_, 16 + 4 * groups_ + 2 * i);
    auto at = 16 + 6 * groups_ + 2 * i;
    auto offset = u16(cmap_, at);
    if (!offset)
      return static_cast<uint16_t>(cp + delta);
    auto g = u16(cmap_, at + offset + 2 * (cp - start(i)));
    return g ? static_cast<uint16_t>(g + delta) : 0;
  }

public:
  void parse(Data data, DwfxFontMetrics &out) {
    auto signature = u32(data, 0);
    if (signature != 0x10000 && signature != 0x4f54544f &&
        signature != 0x74727565)
      return;
    std::map<std::string_view, Data> tables;
    auto count = u16(data, 4);
    slice(data, 12, 16ull * count);
    for (size_t i = 0; i < count; ++i) {
      size_t at = 12 + i * 16;
      std::string_view tag(reinterpret_cast<const char *>(data.data() + at), 4);
      if (tag != "head" && tag != "hhea" && tag != "hmtx" && tag != "maxp" &&
          tag != "cmap" && tag != "kern" && tag != "loca" && tag != "glyf" &&
          tag != "vhea" && tag != "vmtx" && tag != "OS/2")
        continue;
      auto table = slice(data, u32(data, at + 8), u32(data, at + 12));
      require(tables.emplace(tag, table).second, "duplicate font table");
    }
    for (auto key : {"head", "maxp", "hhea", "hmtx"})
      require(tables.contains(key), "missing font table");
    auto head = tables.at("head"), hh = tables.at("hhea");
    require(u32(head, 12) == 0x5f0f3cf5, "invalid font header");
    auto em = u16(head, 18);
    glyphs_ = u16(tables.at("maxp"), 4);
    long_count_ = u16(hh, 34);
    require(em >= 16 && em <= 16384 && long_count_ && long_count_ <= glyphs_,
            "invalid font metrics");
    metrics_ = slice(tables.at("hmtx"), 0, 2ull * (glyphs_ + long_count_));
    if (tables.contains("cmap"))
      select_cmap(tables.at("cmap"));
    out.units_per_em = em;
    out.glyph_count = glyphs_;
    out.ascent = s16(hh, 4);
    out.descent = s16(hh, 6);
    out.line_gap = s16(hh, 8);
    sideways_default_ = out.ascent + std::abs(int(out.descent));
    if (tables.contains("vmtx")) {
      require(tables.contains("vhea"), "missing vertical font header");
      vertical_count_ = u16(tables.at("vhea"), 34);
      require(vertical_count_ && vertical_count_ <= glyphs_,
              "invalid vertical metrics count");
      vertical_ =
          slice(tables.at("vmtx"), 0, 2ull * (glyphs_ + vertical_count_));
    } else if (tables.contains("OS/2") && tables.at("OS/2").size() >= 78) {
      auto os = tables.at("OS/2");
      sideways_default_ = s16(os, 68) + std::abs(int(s16(os, 70)));
    }
    if (tables.contains("loca") && tables.contains("glyf"))
      outlines(head, tables.at("loca"), tables.at("glyf"), out);
    if (tables.contains("kern"))
      kerning(tables.at("kern"), out);
    out.status = FontStatus::ready;
  }
  bool has_cmap() const { return groups_ != 0; }
  int vertical_advance(uint16_t glyph) const {
    if (vertical_.empty())
      return sideways_default_;
    return u16(vertical_,
               4ull * std::min<unsigned>(glyph, vertical_count_ - 1));
  }
  DwfxGlyphMetric metric(const DwfxGlyphMapping &map,
                         const DwfxGlyphMetric *prev) const {
    auto cp = map.codepoint;
    auto g = map.glyph == none ? lookup(cp) : static_cast<uint16_t>(map.glyph);
    require(g < glyphs_, "invalid glyph index");
    auto at = 4ull * std::min<unsigned>(g, long_count_ - 1);
    auto bearing = g < long_count_ ? at + 2 : 2ull * (g + long_count_);
    DwfxGlyphMetric m;
    m.codepoint = cp;
    m.glyph = g;
    m.advance = u16(metrics_, at);
    m.left_bearing = s16(metrics_, bearing);
    if (prev)
      m.kern_before = adjustment(prev->glyph, g);
    if (!loca_.empty()) {
      auto a = offset(g), b = offset(g + 1);
      require(b >= a && b <= glyf_.size(), "invalid glyph location");
      if (a != b) {
        auto header = slice(glyf_, a, b - a);
        std::array<int16_t, 4> box{s16(header, 2), s16(header, 4),
                                   s16(header, 6), s16(header, 8)};
        require(box[0] <= box[2] && box[1] <= box[3], "invalid glyph box");
        if (s16(header, 0) != 0)
          m.box = box;
      }
    }
    return m;
  }
};

using View = std::string_view;
View trim(View x) {
  constexpr View ws = " \t\r\n";
  auto i = x.find_first_not_of(ws);
  return i == View::npos ? View{} : x.substr(i, x.find_last_not_of(ws) - i + 1);
}
bool integer(View x, uint32_t &value) {
  if (x.empty())
    return false;
  auto end = x.data() + x.size();
  auto [p, ec] = std::from_chars(x.data(), end, value);
  return ec == std::errc{} && p == end;
}
bool real(View x, std::optional<double> &result, bool signed_value) {
  if (x.empty())
    return true;
  if (x.front() == '+') {
    x.remove_prefix(1);
    if (x.empty() || x.front() == '-')
      return false;
  } else if (!signed_value && x.front() == '-')
    return false;
  double value;
  auto end = x.data() + x.size();
  auto [p, ec] = std::from_chars(x.data(), end, value);
  if (ec != std::errc{} || p != end || !std::isfinite(value))
    return false;
  result = value;
  return true;
}

bool instruction(View x, DwfxGlyphMapping &m, bool needs_id) {
  auto i = x.find(',');
  auto id = trim(x.substr(0, i));
  if (id.empty()) {
    if (needs_id)
      return false;
  } else if (!integer(id, m.glyph) || m.glyph > 65535)
    return false;
  for (auto field : {&m.advance, &m.u_offset, &m.v_offset}) {
    if (i == View::npos)
      return true;
    x.remove_prefix(i + 1);
    i = x.find(',');
    if (!real(trim(x.substr(0, i)), *field, field != &m.advance))
      return false;
  }
  return i == View::npos;
}

bool read_mappings(const auto &attr, DwfxTextRun &run,
                   std::vector<DwfxGlyphMapping> &out, uint64_t &remaining) {
  auto bidi = trim(attr("BidiLevel")), side = trim(attr("IsSideways"));
  if (!bidi.empty() && !integer(bidi, run.bidi_level))
    return false;
  run.sideways = side == "true" || side == "1";
  if (run.sideways ? (run.bidi_level & 1)
                   : (!side.empty() && side != "false" && side != "0"))
    return false;
  auto style = trim(attr("StyleSimulations"));
  using S = DwfxTextRun::Style;
  if (style == "BoldSimulation")
    run.style = S::bold;
  else if (style == "ItalicSimulation")
    run.style = S::italic;
  else if (style == "BoldItalicSimulation")
    run.style = S::bold_italic;
  else if (!style.empty() && style != "None")
    return false;
  auto text = attr("UnicodeString"), indices = trim(attr("Indices"));
  if (text.starts_with("{}"))
    text.remove_prefix(2);
  run.indexed = !indices.empty();
  if (text.empty() && !run.indexed)
    return false;
  // A single ligature may consume many UTF-16 units. Budget emitted
  // glyphs separately from the bounded input attribute.
  auto storage =
      detail::search_utf16(text, std::min<size_t>(text.size(), none - 1));
  if (!storage)
    return false;
  std::u16string_view u = *storage;
  size_t at = 0;
  bool listed = run.indexed;
  while (listed || at < u.size()) {
    DwfxGlyphMapping cluster;
    cluster.first_glyph = static_cast<Id>(out.size() - run.first_mapping);
    bool declared = listed && indices.starts_with('(');
    if (declared) {
      auto end = indices.find(')');
      if (end == View::npos)
        return false;
      auto spec = indices.substr(1, end - 1);
      indices.remove_prefix(end + 1);
      auto sep = spec.find(':');
      if (!integer(spec.substr(0, sep), cluster.unit_count) ||
          !cluster.unit_count ||
          (sep != View::npos &&
           (!integer(spec.substr(sep + 1), cluster.glyph_count) ||
            !cluster.glyph_count)))
        return false;
    }
    if (!u.empty()) {
      if (at >= u.size())
        return false;
      cluster.first_unit = static_cast<Id>(at);
      uint32_t cp = u[at];
      bool pair = cp >= 0xd800 && cp < 0xdc00;
      // Preserve implicit scalar lookups even without a declared cluster.
      if (!listed && pair)
        cluster.unit_count = 2;
      if (cluster.unit_count > u.size() - at)
        return false;
      at += cluster.unit_count;
      if (at < u.size() && u[at] >= 0xdc00 && u[at] < 0xe000)
        return false;
      if (cluster.unit_count == (pair ? 2u : 1u)) {
        if (pair)
          cp = 0x10000 + ((cp - 0xd800) << 10) + (u[at - 1] - 0xdc00);
        cluster.codepoint = cp;
      }
    }
    for (Id k = 0; k < cluster.glyph_count; ++k) {
      if (k && !listed)
        return false;
      auto m = cluster;
      if (listed) {
        auto sep = indices.find(';');
        if (!instruction(indices.substr(0, sep), m,
                         u.empty() || m.unit_count != 1 || m.glyph_count != 1))
          return false;
        listed = sep != View::npos;
        if (listed)
          indices = trim(indices.substr(sep + 1));
      }
      require(remaining > 0, "DWFX glyph limit");
      --remaining;
      out.push_back(m);
    }
  }
  run.mapping_count = static_cast<Id>(out.size() - run.first_mapping);
  return true;
}

DwfxTextRun::Align alignment(const DwfxSheet &s, Id i) {
  using A = DwfxTextRun::Align;
  if (!s.extension || i >= s.renditions.size())
    return A::unknown;
  auto node = s.renditions[i].text_align;
  if (node >= s.extension->nodes().size())
    return A::unknown;
  auto a = s.extension->attribute(node, "Value");
  if (a == "Left")
    return A::left;
  if (a == "Center")
    return A::center;
  if (a == "Right")
    return A::right;
  return A::unknown;
}

struct FontCache {
  Id index = none;
  std::vector<uint8_t> bytes;
  FontReader reader;
};
void anchor(const DwfxSheet &s, const DwfxGlyphs &g, const DwfxFontMetrics &f,
            DwfxTextRun &run) {
  using Align = DwfxTextRun::Align;
  if (run.align == Align::unknown)
    return;
  double fraction = run.align == Align::center  ? .5
                    : run.align == Align::right ? 1.
                                                : 0.;
  auto p = g.origin;
  p[0] += fraction * double(run.alignment_width) * g.em_size / f.units_per_em;
  run.anchor = s.centered_paper_point(g.visual, p);
}
} // namespace

DwfxText dwfx_text(const DwfxSheet &s, uint64_t max_glyphs,
                   uint64_t max_font_bytes) {
  DwfxText out;
  if (s.glyphs.empty())
    return out;
  const uint64_t limit = std::min<uint64_t>(max_glyphs, none - 1);
  require(s.glyphs.size() <= limit && s.annotations.size() < none &&
              s.resources.size() < none,
          "DWFX text run limit");
  std::map<Id, Id> annotations, resources;
  for (Id i = 0; i < s.annotations.size(); ++i) {
    auto &a = s.annotations[i];
    if (a.kind != DwfxAnnotation::Kind::text || a.visual == none)
      continue;
    auto [it, added] = annotations.emplace(a.visual, i);
    if (!added)
      it->second = none;
  }
  for (Id i = 0; i < s.resources.size(); ++i) {
    auto &r = s.resources[i];
    if (r.role != "font" || r.entry == none)
      continue;
    auto [it, added] = resources.emplace(r.entry, i);
    if (!added)
      it->second = none;
  }
  std::map<Id, FontCache> cache;
  out.runs.reserve(s.glyphs.size());
  uint64_t remaining = limit;
  for (auto &g : s.glyphs) {
    auto &r = out.runs.emplace_back();
    r.visual = g.visual;
    r.first = static_cast<Id>(out.glyphs.size());
    if (auto it = annotations.find(g.visual); it != annotations.end())
      r.annotation = it->second;
    r.align = alignment(s, g.visual);
    if (g.metrics_known)
      r.origin = s.centered_paper_point(g.visual, g.origin);
    if (!s.page || g.visual >= s.visuals.size())
      continue;
    auto &v = s.visuals[g.visual];
    r.first_mapping = static_cast<Id>(out.mappings.size());
    if (v.node >= s.page->nodes().size()) {
      r.status = RunStatus::invalid_run;
      continue;
    }
    auto value = [&](std::string_view key) {
      return s.page->attribute(v.node, key).value_or(std::string_view{});
    };
    if (!read_mappings(value, r, out.mappings, remaining)) {
      out.mappings.resize(r.first_mapping);
      r.status = RunStatus::invalid_run;
      continue;
    }
    if (!s.archive || v.font_entry >= s.archive->entries().size())
      continue;
    auto [it, added] = cache.try_emplace(v.font_entry);
    auto &cached = it->second;
    if (added) {
      auto size = s.archive->entries()[v.font_entry].uncompressed_size;
      require(size <= max_font_bytes, "DWFX font byte limit");
      max_font_bytes -= size;
      cached.index = static_cast<Id>(out.fonts.size());
      auto &f = out.fonts.emplace_back();
      f.entry = v.font_entry;
      if (auto res = resources.find(f.entry); res != resources.end())
        f.resource = res->second;
      cached.bytes = s.archive->read_entry(f.entry);
      try {
        cached.reader.parse(cached.bytes, f);
      } catch (const Error &) {
        f.status = FontStatus::invalid;
      }
    }
    r.font = cached.index;
    auto &f = out.fonts[r.font];
    if (f.status != FontStatus::ready) {
      r.status = f.status == FontStatus::invalid ? RunStatus::invalid_font
                                                 : RunStatus::unsupported_font;
      continue;
    }
    if (!g.metrics_known) {
      r.status = RunStatus::unsupported_run;
      continue;
    }
    const auto mappings =
        std::span(out.mappings).subspan(r.first_mapping, r.mapping_count);
    const bool rtl = r.bidi_level & 1;
    // ePlot alignment and unstyled design bounds use raw font metrics.
    // XPS placement below accounts for simulated bold separately.
    const bool simple = !r.indexed && !rtl && !r.sideways;
    const bool bold = r.style == DwfxTextRun::Style::bold ||
                      r.style == DwfxTextRun::Style::bold_italic;
    const double sign = rtl ? -1. : 1.;
    const double em = g.em_size;
    r.status = RunStatus::ready;
    try {
      for (const auto &map : mappings) {
        if (map.glyph == none && !cached.reader.has_cmap()) {
          r.status = RunStatus::unsupported_font;
          break;
        }
        if (map.glyph != none && map.glyph >= f.glyph_count) {
          r.status = RunStatus::invalid_run;
          break;
        }
        auto m = cached.reader.metric(
            map, simple && r.count ? &out.glyphs.back() : nullptr);
        auto width = r.sideways ? cached.reader.vertical_advance(m.glyph)
                                : int(m.advance);
        m.local_advance = em * (map.advance ? *map.advance / 100.
                                            : double(width) / f.units_per_em +
                                                  (bold ? .02 : 0.));
        m.local_origin = {
            g.origin[0] + sign * (r.local_advance +
                                  em * (map.u_offset.value_or(0.) / 100.)),
            g.origin[1] - em * (map.v_offset.value_or(0.) / 100.)};
        r.local_advance += m.local_advance;
        if (!std::isfinite(r.local_advance) || m.local_advance < 0 ||
            !std::isfinite(m.local_origin[0]) ||
            !std::isfinite(m.local_origin[1])) {
          r.status = RunStatus::invalid_run;
          break;
        }
        r.kerned_advance += m.kern_before;
        if (simple && m.box) {
          auto &b = *m.box;
          std::array<int64_t, 4> box{r.kerned_advance + b[0], b[1],
                                     r.kerned_advance + b[2], b[3]};
          if (!r.design_bounds)
            r.design_bounds = box;
          else {
            auto &e = *r.design_bounds;
            for (unsigned k = 0; k < 2; ++k) {
              e[k] = std::min(e[k], box[k]);
              e[k + 2] = std::max(e[k + 2], box[k + 2]);
            }
          }
        }
        r.kerned_advance += m.advance;
        r.advance += m.advance;
        r.alignment_width += int(m.advance) + m.left_bearing;
        r.missing += m.glyph == 0;
        out.glyphs.push_back(m);
        ++r.count;
      }
    } catch (const Error &) {
      r.status = RunStatus::invalid_font;
    }
    if (r.status != RunStatus::ready) {
      r.local_advance = 0;
      out.glyphs.resize(r.first);
      r.advance = r.alignment_width = r.kerned_advance = 0;
      r.design_bounds.reset();
      r.missing = r.count = 0;
      continue;
    }
    if (r.missing)
      r.design_bounds.reset();
    if (simple)
      anchor(s, g, f, r);
  }
  return out;
}
} // namespace nwd
