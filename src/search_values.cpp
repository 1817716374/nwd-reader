#include "internal.hpp"
#include "grid_project.hpp"
#include "search_name_value.hpp"
#include <cmath>
#include <charconv>
#include <algorithm>
#include <limits>
#include <nwd/attributes.hpp>
#include <bit>
namespace nwd {
namespace {
bool floating(uint32_t tag) { return tag <= 11 && ((0xcc2u >> tag) & 1); }
using Status = SearchValueStatus;
bool valid_value(const Value &v, SearchValueProfile profile) {
  if (v.tag != 3)
    return v.tag <= 16;
  if (profile == SearchValueProfile::portable)
    return v.integer == 0 || v.integer == 1;
  return v.integer >= INT32_MIN && v.integer <= INT32_MAX;
}
Status result(bool match) { return match ? Status::match : Status::no_match; }
std::optional<std::string_view> source_string(const ObjectGraph &g, Id id) {
  if (id == none)
    return {};
  auto text = resolve_string(g, id);
  return text.substr(0, text.find('\0'));
}
std::optional<std::u16string> utf16(std::string_view s, uint64_t limit) {
  std::u16string out;
  out.reserve(static_cast<size_t>(std::min<uint64_t>(s.size(), limit)));
  for (size_t i = 0; i < s.size();) {
    uint32_t c = static_cast<uint8_t>(s[i++]);
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (c >= 0xc2 && c <= 0xdf) {
      extra = 1;
      minimum = 0x80;
      c &= 0x1f;
    } else if (c >= 0xe0 && c <= 0xef) {
      extra = 2;
      minimum = 0x800;
      c &= 0xf;
    } else if (c >= 0xf0 && c <= 0xf4) {
      extra = 3;
      minimum = 0x10000;
      c &= 7;
    } else if (c >= 0x80)
      return {};
    if (extra > s.size() - i)
      return {};
    for (unsigned n = 0; n < extra; ++n) {
      auto next = static_cast<uint8_t>(s[i++]);
      if ((next & 0xc0) != 0x80)
        return {};
      c = (c << 6) | (next & 0x3f);
    }
    if (c < minimum || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
      return {};
    auto units = c > 0xffff ? 2u : 1u;
    detail::require(out.size() <= limit && units <= limit - out.size(),
                    "search text resource limit");
    if (units == 2) {
      c -= 0x10000;
      out.push_back(static_cast<char16_t>(0xd800 + (c >> 10)));
      out.push_back(static_cast<char16_t>(0xdc00 + (c & 0x3ff)));
    } else
      out.push_back(static_cast<char16_t>(c));
  }
  return out;
}
std::optional<bool> name_equal(SearchValueView a, SearchValueView b,
                               uint64_t max_text_units) {
  auto ar = a.value.reference, br = b.value.reference;
  if (ar.object == none || br.object == none)
    return ar.object == br.object;
  if (a.graphs.empty() || b.graphs.empty())
    return {};
  detail::require(ar.graph < a.graphs.size() && br.graph < b.graphs.size(),
                  "search name graph outside source");
  const auto &ag = a.graphs[ar.graph], &bg = b.graphs[br.graph];
  detail::require(ar.object < ag.objects.size() &&
                      br.object < bg.objects.size(),
                  "search name outside graph");
  const auto &an = ag.objects[ar.object], &bn = bg.objects[br.object];
  if ((an.type != 52 && an.type != 82) || (bn.type != 52 && bn.type != 82) ||
      an.strings.size() != 2 || bn.strings.size() != 2)
    return {};
  auto avalue = metadata_name(ag, ar.object);
  auto bvalue = metadata_name(bg, br.object);
  auto ai = avalue.internal, bi = bvalue.internal;
  // Keep invalid, unconverted keys out of Unicode comparisons.
  if ((ai && !utf16(*ai, max_text_units)) ||
      (bi && !utf16(*bi, max_text_units)))
    return {};
  if (ai != bi)
    return false;
  auto ad = avalue.display, bd = bvalue.display;
  if (!ad || !bd)
    return ad.has_value() == bd.has_value();
  auto av = utf16(*ad, max_text_units), bv = utf16(*bd, max_text_units);
  if (!av || !bv)
    return {};
  return *av == *bv;
}
template <class T> bool ordered(SearchOperator op, T a, T b) {
  switch (op) {
  case SearchOperator::less_than:
    return a < b;
  case SearchOperator::less_equal:
    return a <= b;
  case SearchOperator::greater_equal:
    return a >= b;
  case SearchOperator::greater_than:
    return a > b;
  default:
    return false;
  }
}
void step(uint64_t &budget) {
  detail::require(budget > 0, "search matching resource limit");
  --budget;
}
bool contains(std::u16string_view s, std::u16string_view p, uint64_t budget) {
  // Native Find rejects both empty operands, including an empty needle.
  if (s.empty() || p.empty() || p.size() > s.size())
    return false;
  std::vector<size_t> failure(p.size());
  for (size_t i = 1, matched = 0; i < p.size(); ++i) {
    step(budget);
    while (matched && p[i] != p[matched]) {
      step(budget);
      matched = failure[matched - 1];
    }
    if (p[i] == p[matched])
      ++matched;
    failure[i] = matched;
  }
  for (size_t i = 0, matched = 0; i < s.size(); ++i) {
    step(budget);
    while (matched && s[i] != p[matched]) {
      step(budget);
      matched = failure[matched - 1];
    }
    if (s[i] == p[matched])
      ++matched;
    if (matched == p.size())
      return true;
  }
  return false;
}
bool wildcard(std::u16string_view s, std::u16string_view p, char16_t any,
              char16_t star, uint64_t budget) {
  size_t i = 0, j = 0, retry = 0, after_star = std::u16string_view::npos;
  while (i < s.size()) {
    step(budget);
    if (j < p.size() && p[j] == star) {
      after_star = ++j;
      retry = i;
    } else if (j < p.size() && (p[j] == any || p[j] == s[i])) {
      ++i;
      ++j;
    } else if (after_star != std::u16string_view::npos) {
      j = after_star;
      i = ++retry;
    } else
      return false;
  }
  while (j < p.size() && p[j] == star) {
    step(budget);
    ++j;
  }
  return j == p.size();
}
Status text_match(SearchOperator op, std::optional<std::string_view> as,
                  std::optional<std::string_view> bs,
                  const SearchValueOptions &options) {
  if (as)
    *as = as->substr(0, as->find('\0'));
  if (bs)
    *bs = bs->substr(0, bs->find('\0'));
  bool equality =
      op == SearchOperator::equals || op == SearchOperator::not_equals;
  if (!equality && op != SearchOperator::contains &&
      op != SearchOperator::wildcard)
    return Status::no_match;
  const auto &flags = options.text;
  bool normalize =
      flags.ignore_case || flags.ignore_accents || flags.ignore_widths;
  if (equality && !normalize && (!as || !bs))
    return result((as.has_value() == bs.has_value()) ==
                  (op == SearchOperator::equals));
  auto av = utf16(as.value_or(""), options.max_text_units);
  auto bv = utf16(bs.value_or(""), options.max_text_units);
  if (!av || !bv)
    return Status::unsupported_value;
  if (normalize) {
    if (!options.transform || !as || !bs)
      return Status::text_context_required;
    av = options.transform(*av, flags);
    bv = options.transform(*bv, flags);
    if (!av || !bv)
      return Status::text_context_required;
    detail::require(av->size() <= options.max_text_units &&
                        bv->size() <= options.max_text_units,
                    "search transformed text resource limit");
  }
  auto trim = [](const std::u16string &s) {
    return std::u16string_view(s).substr(0, s.find(u'\0'));
  };
  auto left = trim(*av), right = trim(*bv);
  if (equality)
    return result((left == right) == (op == SearchOperator::equals));
  if (op == SearchOperator::contains)
    return result(contains(left, right, options.max_match_steps));
  return result(wildcard(left, right, flags.ignore_widths ? u'\uff1f' : u'?',
                         flags.ignore_widths ? u'\uff0a' : u'*',
                         options.max_match_steps));
}
} // namespace
std::optional<std::u16string> detail::search_utf16(std::string_view text,
                                                   uint64_t max_units) {
  return utf16(text, max_units);
}
bool search_storage_type_equal(const Value &a, const Value &b) noexcept {
  return a.tag <= 16 && b.tag <= 16 &&
         (a.tag == b.tag || (floating(a.tag) && floating(b.tag)));
}
namespace {
double linear_ratio(uint32_t from, uint32_t to) {
  // Divide exact counts of 1e-10 m to avoid rounding the two unit lengths
  // before taking their ratio. All supported counts fit in 53 bits.
  auto count = [](uint32_t unit) {
    return std::round(detail::grid_unit_meters(unit) * 1e10);
  };
  double scale = count(from) / count(to);
  // Three conversion pairs use the adjacent higher double at the boundary.
  if ((from == 1 && (to == 5 || to == 10)) ||
      (from == 3 && to == 6))
    scale = std::nextafter(scale, std::numeric_limits<double>::infinity());
  return scale;
}
using Style = PropertyLinearStyle;
constexpr uint32_t style_units[] = {none, 3, 3, 4, 5, 7, 3};
bool valid_settings(const PropertyDecimalOptions &o) {
  const auto style = static_cast<uint32_t>(o.linear_style);
  return o.decimal_places <= 17 && o.fractional_precision <= 7 &&
         (o.decimal_separator == '.' || o.decimal_separator == ',') &&
         o.world_units <= 10 && o.display_units <= 10 && o.world_angles < 2 &&
         o.display_angles < 2 && (!o.degrees_minutes_seconds || !o.display_angles) &&
         style < std::size(style_units) &&
         (!style || style_units[style] == o.display_units);
}
} // namespace
PropertyDecimalOptions PropertyDecimalOptions::from_display_units(
    uint32_t world, uint32_t angles, uint32_t linear_format,
    uint32_t angular_format, uint32_t places, uint32_t precision, char separator) {
  struct Format {
    uint32_t unit;
    Style style = Style::decimal;
  };
  static constexpr Format formats[] = {
      {6}, {0}, {1}, {2}, {8}, {7}, {7, Style::miles_yards_feet_inches},
      {5}, {5, Style::yards_feet_inches}, {3}, {3, Style::feet_inches},
      {3, Style::feet_fractional_inches}, {4}, {4, Style::fractional_inches},
      {9}, {10}, {3, Style::architectural}};
  detail::require(linear_format < std::size(formats) && angular_format <= 2,
                  "unknown property display format");
  const auto &f = formats[linear_format];
  PropertyDecimalOptions o{world, f.unit, places, angles, angular_format == 2,
                           separator, f.style, angular_format == 1, precision};
  detail::require(valid_settings(o), "invalid property display settings");
  return o;
}
PropertyDecimalFormat::PropertyDecimalFormat(PropertyDecimalOptions o,
                                             const NameResources *names)
    : places_(o.decimal_places), separator_(o.decimal_separator),
      style_(o.linear_style), dms_(o.degrees_minutes_seconds) {
  detail::require(valid_settings(o), "invalid property display settings");
  denominator_ = 2u << o.fractional_precision;
  const double scale = linear_ratio(o.world_units, o.display_units);
  for (size_t i = 0; i < scales_.size(); ++i)
    scales_[i] = std::pow(scale, static_cast<double>(i));
  angle_scale_ = o.world_angles == o.display_angles ? 1.0
                 : o.display_angles == 0 ? 57.29577951308232
                                         : 0.017453292519943295;
  auto suffix = [&](std::string_view key, std::string_view fallback)
      -> std::optional<std::string> {
    if (names && names->raw(key)) {
      if (auto value = names->display(key))
        return std::string(*value);
      return {};
    }
    return std::string(fallback);
  };
  static constexpr std::string_view keys[] = {
      "LcOaUnitMetresAbbrev",      "LcOaUnitCentimetresAbbrev",
      "LcOaUnitMillimetresAbbrev", "LcOaUnitFeetAbbrev",
      "LcOaUnitInchesAbbrev",      "LcOaUnitYardsAbbrev",
      "LcOaUnitKilometresAbbrev",  "LcOaUnitMilesAbbrev",
      "LcOaUnitMicrometresAbbrev", "LcOaUnitMilsAbbrev",
      "LcOaUnitMicroInchesAbbrev"};
  static constexpr std::string_view units[] = {
      "m", "cm", "mm", "ft", "in", "yd", "km", "mi", "um", "mil", "ui"};
  linear_ = suffix(keys[o.display_units], units[o.display_units]);
  if (style_ != Style::decimal && style_ != Style::architectural) {
    constexpr unsigned ids[] = {7, 5, 3, 4};
    for (size_t i = 0; i < parts_.size(); ++i)
      parts_[i] = suffix(keys[ids[i]], units[ids[i]]);
  }
  angular_ = o.display_angles ? suffix("LcOaUnitRadiansAbbrev", "rad")
                              : suffix("LcOaUnitDegreesAbbrev", "\xc2\xb0");
  if (o.display_angles && angular_)
    angular_->insert(0, " ");
}
bool PropertyDecimalFormat::append_decimal(std::string &text, double x,
                                           bool adaptive) const {
  // The decimal printer extends small nonzero magnitudes, then trims at
  // most the original number of places.
  unsigned precision = places_;
  bool extended = false;
  const double magnitude = std::abs(x);
  if (adaptive && magnitude > 1e-14 && places_ < 10) {
    double limit = 1;
    for (unsigned j = 0; j < places_; ++j)
      limit *= 0.1;
    while (precision < 20 - places_ && limit > magnitude) {
      extended = true;
      limit *= 0.1;
      ++precision;
    }
    if (extended)
      precision = precision - 1 + places_;
  }
  char buf[352];
  auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), x,
                                 std::chars_format::fixed, int(precision));
  if (ec != std::errc{})
    return false;
  if (extended)
    for (unsigned j = 0; j < places_ && end > buf && end[-1] == '0'; ++j)
      --end;
  if (separator_ != '.')
    std::replace(buf, end, '.', separator_);
  text.append(buf, end);
  return true;
}
bool PropertyDecimalFormat::append_compound(std::string &text,
                                            double value) const {
  // The first component is truncated toward zero. Remainders are absolute.
  const double whole = std::trunc(value);
  if (whole < INT32_MIN || whole > INT32_MAX)
    return false;
  auto first = static_cast<int32_t>(whole);
  double remainder = std::abs(value - whole);
  if (style_ == Style::feet_inches || style_ == Style::architectural) {
    const bool symbols = style_ == Style::architectural;
    if (!symbols && !parts_[2])
      return false;
    if (!first && value < 0)
      text += '-';
    text += std::to_string(first);
    if (symbols)
      text += "' - ";
    else {
      text += *parts_[2];
      text += ' ';
    }
    if (!append_decimal(text, remainder * 12, symbols || !first))
      return false;
    if (symbols)
      text += '"';
    return true;
  }

  // Miles, yards and feet are retained even when zero. A rounded fraction
  // carries into the inch component only. Keep the native printed components
  // separate from the exact magnitude in the source record.
  unsigned start = style_ == Style::miles_yards_feet_inches ? 0
                   : style_ == Style::yards_feet_inches ? 1
                   : style_ == Style::feet_fractional_inches ? 2 : 3;
  static constexpr double bases[] = {1760, 3, 12};
  int32_t parts[4]{};
  parts[start] = first;
  for (unsigned j = start; j < 3; ++j) {
    remainder *= bases[j];
    parts[j + 1] = static_cast<int32_t>(remainder);
    remainder -= parts[j + 1];
  }
  auto denominator = denominator_;
  auto numerator = static_cast<uint32_t>(std::floor(remainder * denominator + 0.5));
  if (numerator == denominator) {
    if (parts[3] == INT32_MAX)
      return false;
    // Fractional inches use the positive magnitude even for negative input.
    ++parts[3];
    numerator = 0;
  }
  if (!parts[start] && value < 0)
    text += '-';
  for (unsigned j = start; j < 4; ++j) {
    if (!parts_[j])
      return false;
    if (j != start)
      text += ' ';
    text += std::to_string(parts[j]);
    text += *parts_[j];
  }
  if (numerator) {
    while (!(numerator & 1)) {
      numerator /= 2;
      denominator /= 2;
    }
    text += ' ';
    text += std::to_string(numerator);
    text += '/';
    text += std::to_string(denominator);
  }
  return true;
}
bool PropertyDecimalFormat::append_dms(std::string &text, double x) const {
  const double whole = std::trunc(x);
  if (whole < INT32_MIN || whole > INT32_MAX)
    return false;
  const auto degrees = static_cast<int32_t>(whole);
  const double rest = (x - whole) * 60;
  const auto minutes = static_cast<int32_t>(rest);
  // The display uses signed minutes and absolute seconds. In particular
  // the sign of a negative sub-degree value also prefixes the zero degrees.
  if (!degrees && x < 0)
    text += '-';
  text += std::to_string(degrees);
  text += "\xc2\xb0";
  text += std::to_string(minutes);
  text += '\'';
  return append_decimal(text, std::abs((rest - minutes) * 60),
                        !degrees && !minutes);
}
std::optional<std::string> PropertyDecimalFormat::label(const Value &v) const {
  if (!floating(v.tag) && v.tag != 12)
    return {};
  const bool angle = v.tag == 7, point = v.tag == 12;
  const unsigned power = v.tag == 10 ? 2 : v.tag == 11 ? 3 :
                         v.tag == 6 || point ? 1 : 0;
  if ((angle && !dms_ && !angular_) ||
      (power && (power > 1 || style_ == Style::decimal) && !linear_))
    return {};
  const double scale = angle ? angle_scale_ : scales_[power];
  std::string text;
  if (point)
    text += '(';
  for (unsigned i = 0; i < (point ? 3u : 1u); ++i) {
    double x = v.number[i] * scale;
    if (!std::isfinite(x))
      return {};
    if (v.tag == 1 && std::abs(x) <= 1e-10)
      x = 0;
    if (i)
      text += ", ";
    if (angle && dms_) {
      if (!append_dms(text, x))
        return {};
      continue;
    }
    if (power == 1 && style_ != Style::decimal) {
      if (!append_compound(text, x))
        return {};
      continue;
    }
    if (!append_decimal(text, x, !angle))
      return {};
    if (power) {
      text += ' ';
      text += *linear_;
      if (power == 2)
        text += "\xc2\xb2";
      else if (power == 3)
        text += "\xc2\xb3";
    } else if (angle) {
      text += *angular_;
    }
  }
  if (point)
    text += ')';
  return text;
}
SearchNumericContext::SearchNumericContext(uint32_t world_units,
                                           uint32_t display_units,
                                           int32_t decimal_places) {
  const double scale = linear_ratio(display_units, world_units);
  const double base = 0.5 / std::pow(10.0, static_cast<double>(decimal_places));
  for (size_t i = 0; i < tolerances_.size(); ++i) {
    double t = base * std::pow(scale, static_cast<double>(i));
    detail::require(t > 0 && std::isfinite(t),
                    "unrepresentable numeric search tolerance");
    tolerances_[i] = t;
  }
}
double SearchNumericContext::tolerance(uint32_t tag) const noexcept {
  switch (tag) {
  case 1:
  case 7:
    return tolerances_[0];
  case 6:
    return tolerances_[1];
  case 10:
    return tolerances_[2];
  case 11:
    return tolerances_[3];
  default:
    return 0;
  }
}
std::optional<int> SearchNumericContext::compare(const Value &a,
                                                 const Value &b) const noexcept {
  if (!search_storage_type_equal(a, b))
    return {};
  if (floating(a.tag)) {
    const double x = a.number[0], y = b.number[0], t = tolerance(a.tag);
    // The threshold check is directional, even for negative candidates.
    if (x < t ? x == y : std::abs(x - y) <= t)
      return 0;
    return x < y ? -1 : 1;
  }
  if (a.tag == 14 || a.tag == 16)
    return (a.unsigned_integer() > b.unsigned_integer()) -
           (a.unsigned_integer() < b.unsigned_integer());
  if (a.tag == 2 || a.tag == 15)
    return (a.integer > b.integer) - (a.integer < b.integer);
  return {};
}
SearchValueStatus search_value_match(SearchOperator op, SearchValueView a,
                                     SearchValueView b,
                                     const SearchValueOptions &options) {
  if (op < SearchOperator::same_type || op > SearchOperator::within_week)
    return Status::unsupported_operation;
  if (!valid_value(a.value, options.profile) ||
      !valid_value(b.value, options.profile))
    return Status::unsupported_value;
  if (!search_storage_type_equal(a.value, b.value))
    return Status::no_match;
  if (op == SearchOperator::same_type)
    return Status::match;
  auto tag = b.value.tag;
  if (tag == 4)
    return text_match(op, source_string(a.strings, a.value.string),
                      source_string(b.strings, b.value.string), options);
  if (op == SearchOperator::equals || op == SearchOperator::not_equals) {
    if (options.profile == SearchValueProfile::modern_2026) {
      // Collate returns zero directly for these two same-tag cases. This
      // affects saved predicates only, never the stored data or index keys.
      if (tag == 9 || tag == 13)
        return result(op == SearchOperator::equals);
      if (tag == 3)
        return result(((a.value.integer != 0) == (b.value.integer != 0)) ==
                      (op == SearchOperator::equals));
      if (tag == 8) {
        const auto limit = options.max_text_units;
        auto hit = detail::match_name_labels(
            op, detail::search_name_label(a, limit, nullptr),
            detail::search_name_label(b, limit, nullptr));
        if (hit == NodeMatch::unsupported_value)
          return Status::unsupported_value;
        return result(hit == NodeMatch::match);
      }
    }
    bool equal = false;
    if (floating(tag) && options.modern_numeric)
      equal = options.modern_numeric->compare(a.value, b.value) == 0;
    else if (floating(tag))
      equal = a.value.number[0] == b.value.number[0];
    else if (tag == 0)
      equal = true;
    else if (tag == 2 || tag == 3 || tag == 5 || tag >= 14)
      equal = a.value.integer == b.value.integer;
    else if (tag == 9)
      equal = source_string(a.strings, a.value.string) ==
              source_string(b.strings, b.value.string);
    else if (tag == 8) {
      auto same = name_equal(a, b, options.max_text_units);
      if (!same)
        return Status::unsupported_value;
      equal = *same;
    } else {
      equal = true;
      for (unsigned i = 0, count = tag == 12 ? 3 : 2; i < count; ++i)
        equal = equal && a.value.number[i] == b.value.number[i];
    }
    return result(equal == (op == SearchOperator::equals));
  }
  if (floating(tag) || tag == 2 || tag >= 14) {
    if (op < SearchOperator::less_than || op > SearchOperator::greater_than)
      return Status::no_match;
    if (options.compare_numeric || options.modern_numeric) {
      auto compared = options.compare_numeric
                          ? options.compare_numeric(a, b)
                          : options.modern_numeric->compare(a.value, b.value);
      return compared ? result(ordered(op, *compared, 0))
                      : Status::numeric_context_required;
    }
    if (!options.exact_numeric_order)
      return Status::numeric_context_required;
    if (floating(tag))
      return result(ordered(op, a.value.number[0], b.value.number[0]));
    if (tag == 14 || tag == 16)
      return result(
          ordered(op, a.value.unsigned_integer(), b.value.unsigned_integer()));
    return result(ordered(op, a.value.integer, b.value.integer));
  }
  if (tag == 5) {
    if (op == SearchOperator::within_day || op == SearchOperator::within_week) {
      uint64_t width = op == SearchOperator::within_day ? 86400 : 604800;
      auto lower = std::bit_cast<int64_t>(
          static_cast<uint64_t>(b.value.integer) - width);
      return result(a.value.integer <= b.value.integer &&
                    a.value.integer > lower);
    }
    return result(ordered(op, a.value.integer, b.value.integer));
  }
  return Status::no_match;
}
SearchValueStatus detail::search_string_value_match(
    SearchOperator op, std::optional<std::string_view> candidate,
    SearchValueView target, const SearchValueOptions &options) {
  if (op < SearchOperator::same_type || op > SearchOperator::within_week)
    return Status::unsupported_operation;
  const auto &v = target.value;
  if (!valid_value(v, options.profile))
    return Status::unsupported_value;
  if (v.tag != 4)
    return Status::no_match;
  if (op == SearchOperator::same_type)
    return Status::match;
  return text_match(op, candidate, source_string(target.strings, v.string),
                    options);
}
} // namespace nwd
