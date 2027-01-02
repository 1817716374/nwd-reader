#include <nwd/ies.hpp>
#include <charconv>
#include <cmath>

namespace nwd {
namespace {
constexpr std::string_view whitespace = " \t\r\n\v\f";
std::string_view trim(std::string_view s) {
  auto start = s.find_first_not_of(whitespace);
  return start == s.npos
             ? std::string_view{}
             : s.substr(start, s.find_last_not_of(whitespace) + 1 - start);
}
struct IesInput {
  std::string_view text;
  uint64_t budget;
  IesInput(std::span<const uint8_t> data, uint64_t limit) : budget(limit) {
    if (data.empty())
      throw Error("empty IES input");
    text = {reinterpret_cast<const char *>(data.data()), data.size()};
    if (text.starts_with("\xef\xbb\xbf"))
      text.remove_prefix(3);
    if (text.find('\0') != text.npos)
      throw Error("binary IES input");
  }
  std::string_view line() {
    if (text.empty())
      throw Error("missing IES TILT directive");
    auto end = text.find_first_of("\r\n");
    auto s = text.substr(0, end);
    if (end == text.npos)
      text = {};
    else {
      bool pair = text[end] == '\r' && text.substr(end + 1).starts_with('\n');
      text.remove_prefix(end + 1 + pair);
    }
    return s;
  }
  void debit() {
    if (!budget)
      throw Error("IES record limit");
    --budget;
  }
  void skip() {
    auto n = text.find_first_not_of(" \t\r\n\v\f,");
    text.remove_prefix(n == text.npos ? text.size() : n);
  }
  void finish() {
    skip();
    if (!text.empty())
      throw Error("extra IES data");
  }
  std::string_view token() {
    debit();
    skip();
    auto value = text.substr(0, text.find_first_of(" \t\r\n\v\f,"));
    text.remove_prefix(value.size());
    if (value.starts_with('+')) {
      value.remove_prefix(1);
      if (value.starts_with('-'))
        throw Error("invalid IES sign");
    }
    if (value.empty())
      throw Error("missing IES number");
    return value;
  }
  template <class T> T number() {
    auto s = token();
    T x{};
    auto end = s.data() + s.size();
    auto r = std::from_chars(s.data(), end, x);
    if (r.ec != std::errc{} || r.ptr != end || !std::isfinite(x))
      throw Error("invalid IES number");
    return x;
  }
  uint32_t count(uint32_t upper = UINT32_MAX) {
    auto n = number<uint32_t>();
    if (!n || n > upper)
      throw Error("invalid IES count or code");
    return n;
  }
  void check(uint64_t n) const {
    if (n > budget || n > text.size() || n > std::vector<double>().max_size())
      throw Error("IES table too large or truncated");
  }
  std::vector<double> values(uint64_t n, bool angles = false) {
    check(n);
    std::vector<double> v;
    v.reserve(static_cast<size_t>(n));
    for (uint64_t i = 0; i < n; ++i) {
      auto x = number<double>();
      if (angles && i && x <= v.back())
        throw Error("unordered IES angles");
      v.push_back(x);
    }
    return v;
  }
  IesTilt tilt() {
    auto geometry = count(3);
    auto n = count();
    check(uint64_t(n) * 2);
    return {geometry, values(n, true), values(n)};
  }
};
} // namespace
IesTilt decode_ies_tilt(std::span<const uint8_t> data, uint64_t limit) {
  IesInput reader(data, limit);
  auto out = reader.tilt();
  reader.finish();
  return out;
}
IesProfile decode_ies(std::span<const uint8_t> data, uint64_t limit) {
  IesInput r(data, limit);
  IesProfile out;
  auto raw = r.line();
  auto header = trim(raw);
  if (header == "IESNA91" || header == "IESNA:LM-63-1995" ||
      header == "IESNA:LM-63-2002" || header == "IES:LM-63-2019") {
    out.version = header;
    raw = r.line();
  } else if (header.starts_with("IESNA:") || header.starts_with("IES:LM-63-"))
    throw Error("unsupported IES version");
  while (!trim(raw).starts_with("TILT=")) {
    r.debit();
    out.labels.emplace_back(raw);
    raw = r.line();
  }
  auto directive = trim(trim(raw).substr(5));
  if (directive.empty())
    throw Error("empty IES TILT directive");
  if (directive == "INCLUDE")
    out.tilt = r.tilt();
  else if (directive != "NONE")
    out.tilt_file = directive;
  out.lamps = r.count();
  out.lumens_per_lamp = r.number<double>();
  out.candela_multiplier = r.number<double>();
  auto v = r.count(), h = r.count();
  out.photometric_type = r.count(3);
  out.units = r.count(2);
  out.width = r.number<double>();
  out.length = r.number<double>();
  out.height = r.number<double>();
  out.ballast_factor = r.number<double>();
  out.auxiliary = r.number<double>();
  out.watts = r.number<double>();
  uint64_t samples = uint64_t(v) * h;
  r.check(samples + v + h);
  out.vertical = r.values(v, true);
  out.horizontal = r.values(h, true);
  out.candela = r.values(samples);
  r.finish();
  return out;
}
std::span<const double> IesProfile::plane(size_t i) const {
  if (i >= horizontal.size() || vertical.empty() ||
      i >= candela.size() / vertical.size())
    throw Error("IES plane out of range");
  return std::span(candela).subspan(i * vertical.size(), vertical.size());
}
} // namespace nwd
