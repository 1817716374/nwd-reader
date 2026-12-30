#include "dwfx_cache.hpp"
#include "internal.hpp"
#include "matrix4.hpp"
#include <charconv>
#include <map>
#include <type_traits>
#include <limits>

namespace nwd {
namespace {
using detail::require;
using Xml = RcpXmlDocument;
using View = std::string_view;
using Guid = std::array<uint8_t, 16>;
using Affine = std::array<double, 6>;
using Lookup = std::unordered_map<View, Id>;
void insert(Lookup &index, View name, Id id) {
  if (name.empty())
    return;
  auto [it, ok] = index.emplace(name, id);
  if (!ok)
    it->second = none;
}
Id find_id(const Lookup &index, View name) {
  auto it = index.find(name);
  return it == index.end() ? none : it->second;
}
View tag(const Xml &d, Id i) {
  if (i == none || d.nodes()[i].kind != RcpXmlNodeKind::element)
    return {};
  View name = d.nodes()[i].name;
  return name.substr(name.rfind(':') + 1);
}
View attr(const Xml &d, Id i, View key) {
  return d.attribute(i, key).value_or(View{});
}
template <class Fn> void children(const Xml &d, Id parent, View kind, Fn f) {
  for (Id i = d.nodes()[parent].first_child; i != none;
       i = d.nodes()[i].next_sibling)
    if (tag(d, i) == kind)
      f(i);
}
Id child(const Xml &d, Id parent, View kind) {
  Id result = none;
  children(d, parent, kind, [&](Id i) {
    require(result == none, "duplicate DWFX element");
    result = i;
  });
  require(result != none, "missing DWFX element");
  return result;
}
std::optional<Guid> parse_guid(View v) {
  if (v.size() == 38 && v.front() == '{' && v.back() == '}')
    v = v.substr(1, 36);
  if (v.size() != 36)
    return {};
  Guid g{};
  size_t at = 0;
  for (size_t i = 0; i < 16; ++i) {
    if ((i == 4 || i == 6 || i == 8 || i == 10) && v[at++] != '-')
      return {};
    auto begin = v.data() + at;
    auto r = std::from_chars(begin, begin + 2, g[i], 16);
    if (r.ec != std::errc{} || r.ptr != begin + 2)
      return {};
    at += 2;
  }
  if (g == Guid{})
    return {};
  std::reverse(g.begin(), g.begin() + 4);
  std::swap(g[4], g[5]);
  std::swap(g[6], g[7]);
  return g;
}
// DWF stores compact identifiers using '+' and '_' for indices 62/63.
// Reject incomplete input rather than treating a partial decode as a GUID.
std::optional<Guid> compact_id(View v) {
  constexpr View alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+_";
  if (v.size() != 22)
    return {};
  Guid out{};
  size_t dest = 0;
  unsigned bits = 0, acc = 0;
  for (char c : v) {
    auto value = alphabet.find(c);
    if (value == View::npos)
      return {};
    acc = (acc << 6) | static_cast<unsigned>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[dest++] = static_cast<uint8_t>(acc >> bits);
    }
  }
  // The unused low nibble is ignored by the DWF decoder.
  return out;
}
// UUID v5 for DWF object IDs only. The namespace is nil and the name
// consists of little-endian UTF-16 code units, excluding a terminator.
// Stream the SHA-1 input in fixed blocks. No crypto provider is required.
Guid object_uuid(std::u16string_view name) {
  uint32_t state[] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476,
                      0xc3d2e1f0};
  auto compress = [&](const uint8_t *block) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      auto b = block + 4 * i;
      w[i] = (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) |
             (uint32_t(b[2]) << 8) | b[3];
    }
    for (int i = 16; i < 80; ++i)
      w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    auto [a, b, c, d, e] = state;
    for (int i = 0; i < 80; ++i) {
      uint32_t f, k;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5a827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ed9eba1;
      } else if (i < 60) {
        f = (b & c) | (c & d) | (b & d);
        k = 0x8f1bbcdc;
      } else {
        f = b ^ c ^ d;
        k = 0xca62c1d6;
      }
      auto t = std::rotl(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = std::rotl(b, 30);
      b = a;
      a = t;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
  };
  const auto *p = reinterpret_cast<const uint8_t *>(name.data());
  size_t count = name.size() * 2;
  const uint64_t bits = (16 + count) * 8;
  uint8_t tail[64]{};
  size_t prefix = 16;
  if (count >= 48) {
    std::memcpy(tail + 16, p, 48);
    compress(tail);
    p += 48;
    count -= 48;
    prefix = 0;
    while (count >= 64) {
      compress(p);
      p += 64;
      count -= 64;
    }
    std::memset(tail, 0, sizeof tail);
  }
  if (count)
    std::memcpy(tail + prefix, p, count);
  tail[prefix + count] = 0x80;
  if (prefix + count >= 56) {
    compress(tail);
    std::memset(tail, 0, sizeof tail);
  }
  for (unsigned i = 0; i < 8; ++i)
    tail[63 - i] = static_cast<uint8_t>(bits >> (8 * i));
  compress(tail);
  Guid result{};
  for (size_t i = 0; i < result.size(); ++i)
    result[i] = static_cast<uint8_t>(state[i / 4] >> (24 - 8 * (i % 4)));
  result[6] = (result[6] & 15) | 0x50;
  result[8] = (result[8] & 63) | 0x80;
  std::reverse(result.begin(), result.begin() + 4);
  std::swap(result[4], result[5]);
  std::swap(result[6], result[7]);
  return result;
}
void identify(DwfxInstance &instance, View object, bool explicit_guid) {
  using Source = DwfxInstance::Identity;
  if (explicit_guid) {
    if (instance.guid)
      instance.identity = Source::property;
    return;
  }
  if (instance.definition == none || object.empty())
    return;
  auto units = detail::search_utf16(object, object.size());
  if (!units)
    return;
  if (units->size() == 22) {
    auto raw = compact_id(object);
    if (raw && *raw != Guid{}) {
      instance.derived_guid = *raw;
      instance.identity = Source::compact_object;
    }
    return;
  }
  instance.derived_guid = object_uuid(*units);
  instance.identity = Source::object_uuid;
}
bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
void trim(View &v) {
  while (!v.empty() && space(v.front()))
    v.remove_prefix(1);
}
bool number(View &v, double &val, bool comma) {
  trim(v);
  if (comma && !v.empty() && v.front() == ',') {
    v.remove_prefix(1);
    trim(v);
  }
  if (v.empty())
    return false;
  if (v.front() == '+') {
    v.remove_prefix(1);
    if (v.empty() || v.front() == '-')
      return false;
  }
  auto r = std::from_chars(v.data(), v.data() + v.size(), val,
                           std::chars_format::general);
  if (r.ec != std::errc{} || !std::isfinite(val))
    return false;
  v.remove_prefix(size_t(r.ptr - v.data()));
  return true;
}
template <size_t N> bool tuple(View v, std::array<double, N> &a) {
  for (size_t i = 0; i < N; ++i)
    if (!number(v, a[i], i != 0))
      return false;
  trim(v);
  return v.empty();
}
double positive(View v) {
  std::array<double, 1> a;
  require(tuple(v, a) && a[0] > 0, "invalid DWFX page size");
  return a[0];
}
Affine compose(const Affine &a, const Affine &b) {
  return {a[0] * b[0] + a[1] * b[2],        a[0] * b[1] + a[1] * b[3],
          a[2] * b[0] + a[3] * b[2],        a[2] * b[1] + a[3] * b[3],
          a[4] * b[0] + a[5] * b[2] + b[4], a[4] * b[1] + a[5] * b[3] + b[5]};
}
uint8_t arity(char op) {
  switch (op) {
  case 'H':
  case 'V':
    return 1;
  case 'M':
  case 'L':
  case 'T':
    return 2;
  case 'Q':
  case 'S':
    return 4;
  case 'C':
    return 6;
  case 'A':
    return 7;
  default:
    return 0;
  }
}
bool parse_path(View v, DwfxSheet &sheet, DwfxRange &range, uint64_t limit) {
  trim(v);
  if (v.starts_with("F0") || v.starts_with("F1")) {
    range.nonzero_fill = v[1] == '1';
    v.remove_prefix(2);
    trim(v);
  }
  if (v.empty() || (v.front() != 'M' && v.front() != 'm'))
    return false;
  range.first = static_cast<Id>(sheet.commands.size());
  char op = 0;
  while (!v.empty()) {
    char ch = v.front();
    bool implicit = !((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'));
    if (!implicit) {
      op = ch;
      v.remove_prefix(1);
    }
    const char u = op >= 'a' && op <= 'z' ? char(op - 32) : op;
    uint8_t n = arity(u);
    if (!n && u != 'Z')
      return false;
    require(sheet.commands.size() < limit && sheet.values.size() < none - n,
            "DWFX path budget");
    const auto start = static_cast<Id>(sheet.values.size());
    for (unsigned j = 0; j < n; ++j) {
      double x;
      if (!number(v, x, implicit || j != 0))
        return false;
      if (u == 'A' &&
          ((j < 2 && x < 0) || ((j == 3 || j == 4) && x != 0 && x != 1)))
        return false;
      sheet.values.push_back(x);
    }
    sheet.commands.push_back({op, start, n});
    if (u == 'M')
      op = op == 'M' ? 'L' : 'l';
    if (u == 'Z')
      op = 0;
    trim(v);
  }
  range.count = static_cast<Id>(sheet.commands.size() - range.first);
  return true;
}
// Exact internal syntax used by the ePlot exporter. The returned views
// borrow the decoded XML attribute. Never open an address from a drawing.
std::optional<std::pair<View, View>> plot_address(View address) {
  constexpr View prefix = "?doctype=eplot&page='", sep = "'&view='";
  if (!address.starts_with(prefix) || !address.ends_with("'") ||
      address.size() <= prefix.size() + 1)
    return {};
  address.remove_prefix(prefix.size());
  address.remove_suffix(1);
  auto at = address.find(sep);
  auto title = address.substr(0, at);
  if (title.empty() || title.find('\'') != View::npos)
    return {};
  auto view = at == View::npos ? View{} : address.substr(at + sep.size());
  if (view.find('\'') != View::npos)
    return {};
  return std::pair{title, view};
}
// Both DWF transforms use row vectors. The same memory represents the
// transpose in the project's column-major helpers, so reverse the product.
// The adjugate of the viewport matrix and its inverse are equivalent after
// homogeneous division. Preserve the original transform on the coordinate.
std::optional<PlotMeasureSpace>
viewport_measure(const std::array<double, 16> &paper_inverse,
                 const std::array<double, 16> &viewport) {
  using namespace detail::matrix4;
  if (viewport == identity())
    return PlotMeasureSpace{};
  auto m = multiply(inverse(viewport), paper_inverse);
  constexpr size_t index[] = {0, 1, 3, 4, 5, 7, 12, 13, 15};
  PlotMeasureSpace out;
  out.has_matrix = true;
  for (size_t i = 0; i < 9; ++i) {
    out.matrix[i] = m[index[i]];
    if (!std::isfinite(out.matrix[i]))
      return {};
  }
  if (out.matrix[2] == 0 && out.matrix[5] == 0 && out.matrix[8] == 0)
    return {};
  return out;
}

struct Decoder {
  DwfxSheet s;
  Lookup files, roles, visual_names, numbers;
  uint64_t limit, remaining, bytes;
  unsigned threads;
  explicit Decoder(std::shared_ptr<const RcpReader> zip, const Options &opts)
      : limit(std::min<uint64_t>(opts.max_objects, none - 1)), remaining(limit),
        bytes(opts.max_decoded_chunk), threads(opts.threads) {
    s.archive = std::move(zip);
    auto entries = s.archive->entries();
    require(entries.size() <= limit, "DWFX entry count");
    for (Id i = 0; i < entries.size(); ++i) {
      auto &e = entries[i];
      if (!e.directory)
        insert(files, e.name, i);
    }
  }
  void issue(const char *msg, Id node) {
    require(s.issues.size() < limit, "DWFX diagnostic limit");
    s.issues.emplace_back(std::string(msg) + " at XML node " +
                          std::to_string(node));
  }
  struct Member {
    Id entry;
    View root;
    std::optional<Xml> *output;
  };
  void members(std::span<Member> parts) {
    RcpXmlOptions opts;
    uint64_t size = 0;
    for (auto &part : parts) {
      require(part.entry != none, "missing or ambiguous DWFX member");
      auto n = s.archive->entries()[part.entry].uncompressed_size;
      require(n <= bytes && n <= opts.max_bytes, "DWFX XML byte budget");
      bytes -= n;
      size += n;
    }
    opts.max_attributes =
        static_cast<uint32_t>(std::min<uint64_t>(opts.max_attributes, limit));
    // Never multiply a tight caller budget by the worker count.
    auto parse = [&](size_t i) {
      auto &part = parts[i];
      part.output->emplace(s.archive->read_entry(part.entry), opts);
      const auto &xml = **part.output;
      require(tag(xml, xml.root()) == part.root, "unexpected DWFX XML root");
    };
    if (size >= 262144 && parts.size() > 1 &&
        remaining >= parts.size() * uint64_t(opts.max_nodes)) {
      detail::parallel_for(parts.size(), threads, parse);
      for (auto &p : parts)
        remaining -= p.output->value().nodes().size();
    } else
      for (size_t i = 0; i < parts.size(); ++i) {
        opts.max_nodes = static_cast<uint32_t>(
            std::min<uint64_t>(opts.max_nodes, remaining));
        parse(i);
        remaining -= parts[i].output->value().nodes().size();
      }
  }
  Xml read(Id entry, View root) {
    std::optional<Xml> out;
    Member m{entry, root, &out};
    members({&m, 1});
    return *out;
  }
  // URI resolution stays inside the package. No filesystem or network fallback.
  Id part(Id origin, View uri) const {
    uri = uri.substr(0, uri.find_first_of("?#"));
    if (uri.empty() || uri.find_first_of(":\\") != View::npos ||
        uri.starts_with("//"))
      return none;
    if (uri.front() == '/') {
      if (uri.find("/../") != View::npos || uri.find("/./") != View::npos)
        return none;
      return find_id(files, uri.substr(1));
    }
    View base = s.archive->entries()[origin].name;
    base = base.substr(0, base.rfind('/') + 1);
    while (uri.starts_with("../")) {
      if (base.empty())
        return none;
      base.remove_suffix(1);
      base = base.substr(0, base.rfind('/') + 1);
      uri.remove_prefix(3);
    }
    while (uri.starts_with("./"))
      uri.remove_prefix(2);
    if (uri.empty() || uri.front() == '/' || uri.starts_with("../") ||
        uri.find("/../") != View::npos)
      return none;
    return find_id(files, std::string(base) + std::string(uri));
  }
  void directory(View id) {
    require(!id.empty(), "DWFX requires an exact section ID");
    constexpr View relation =
        "http://schemas.autodesk.com/dwfx/2007/relationships/documentsequence";
    auto rel = read(find_id(files, "_rels/.rels"), "Relationships");
    Id seq = none;
    children(rel, rel.root(), "Relationship", [&](Id i) {
      if (attr(rel, i, "Type") != relation)
        return;
      auto mode = attr(rel, i, "TargetMode");
      require(seq == none && (mode.empty() || mode == "Internal"),
              "ambiguous or external DWFX document sequence");
      View target = attr(rel, i, "Target");
      if (target.starts_with('/'))
        target.remove_prefix(1);
      seq = find_id(files, target);
      require(seq != none, "missing DWFX document sequence");
    });
    auto sequence = read(seq, "DWFDocumentSequence");
    std::unordered_map<Id, bool> visited;
    children(sequence, sequence.root(), "ManifestReference", [&](Id ref) {
      auto i = part(seq, attr(sequence, ref, "Source"));
      require(visited.emplace(i, true).second,
              "duplicate DWFX manifest reference");
      auto m = read(i, "Manifest");
      auto sections = child(m, m.root(), "Sections");
      children(m, sections, "Section", [&](Id j) {
        if (attr(m, j, "type") != "com.autodesk.dwf.ePlot" ||
            attr(m, j, "name") != id)
          return;
        require(!s.manifest, "ambiguous DWFX section ID");
        s.manifest = m;
        s.manifest_entry = i;
        s.section = j;
        s.id = id;
        s.title = attr(m, j, "title");
      });
    });
    require(bool(s.manifest), "DWFX section ID not found");
    auto &m = *s.manifest;
    children(m, child(m, s.section, "Toc"), "Resource", [&](Id i) {
      auto role = attr(m, i, "role"), href = attr(m, i, "href");
      auto entry = part(s.manifest_entry, href);
      if (entry == none)
        issue("unresolved manifest resource", i);
      insert(roles, role, static_cast<Id>(s.resources.size()));
      s.resources.push_back({std::string(role), std::string(attr(m, i, "mime")),
                             std::string(href), entry});
    });
    auto required = [&](View role) {
      auto i = find_id(roles, role);
      require(i != none, "missing or ambiguous DWFX resource");
      return s.resources[i].entry;
    };
    s.descriptor_entry = required("descriptor");

    s.page_entry = required("2d streaming graphics");
    std::vector<Member> batch{{s.page_entry, "FixedPage", &s.page},
                              {s.descriptor_entry, "Page", &s.descriptor}};
    auto optional = [&](View role, View root, std::optional<Xml> &dst) {
      if (!roles.contains(role))
        return;
      auto entry = required(role);
      if (entry != none)
        batch.push_back({entry, root, &dst});
    };
    optional("2d graphics extension", "W2X", s.extension);
    optional("object definition", "PageObjectDefinition", s.objects);
    optional("2d graphics dictionary", "ResourceDictionary", s.dictionary);
    members(batch);
    auto &d = *s.descriptor;
    const auto paper = child(d, d.root(), "Paper");
    s.paper_size = {positive(attr(d, paper, "width")),
                    positive(attr(d, paper, "height"))};
    s.paper_units = attr(d, paper, "units");
    if (auto clip = d.attribute(paper, "clip")) {
      std::array<double, 4> a;
      if (tuple(*clip, a))
        s.paper_clip = a;
      else
        issue("invalid paper clip", paper);
    }
    s.page_size = {positive(attr(*s.page, s.page->root(), "Width")),
                   positive(attr(*s.page, s.page->root(), "Height"))};
    const auto resources = child(d, d.root(), "Resources");
    Lookup hrefs;
    for (Id i = 0; i < s.resources.size(); ++i)
      insert(hrefs, s.resources[i].href, i);
    for (Id i = d.nodes()[resources].first_child; i != none;
         i = d.nodes()[i].next_sibling) {
      if (tag(d, i).empty())
        continue;
      auto j = find_id(hrefs, attr(d, i, "href"));
      if (j == none || s.resources[j].role != attr(d, i, "role")) {
        issue("unmatched descriptor resource", i);
        continue;
      }
      auto &r = s.resources[j];
      require(r.descriptor_node == none, "duplicate DWFX descriptor resource");
      r.descriptor_node = i;
      if (r.role == "2d streaming graphics") {
        if (auto t = d.attribute(i, "transform")) {
          std::array<double, 16> a;
          if (tuple(*t, a))
            s.graphic_transform = a;
          else
            issue("invalid graphics matrix", i);
        }
      }
    }
  }

  void visual_tree() {
    const auto &page = *s.page;
    std::vector<Id> parents(page.nodes().size(), none);
    Lookup images;
    Id dictionary = none;
    if (s.dictionary) {
      dictionary = s.resources[find_id(roles, "2d graphics dictionary")].entry;
      auto &d = *s.dictionary;
      children(d, d.root(), "ImageBrush", [&](Id i) {
        insert(images, attr(d, i, "x:Key"),
               part(dictionary, attr(d, i, "ImageSource")));
      });
    }
    auto &page_href = s.resources[find_id(roles, "2d streaming graphics")].href;
    View canvas;
    if (auto q = page_href.find('?'); q != std::string::npos)
      canvas = View(page_href).substr(q + 1);
    Id root = page.root();
    if (!canvas.empty()) {
      root = none;
      children(page, page.root(), "Canvas", [&](Id i) {
        if (attr(page, i, "Name") == canvas) {
          require(root == none, "ambiguous DWFX resource canvas");
          root = i;
        }
      });
      require(root != none, "missing DWFX resource canvas");
    }
    // Dictionary visibility is inherited down the active Canvas tree.
    // An unknown or competing dictionary shadows outer keys conservatively.
    std::vector<bool> visible(page.nodes().size());
    auto inherits = [&](Id i, bool inherited) {
      bool found = false, local = false;
      auto type = tag(page, i);
      auto key =
          type == "FixedPage" ? "FixedPage.Resources" : "Canvas.Resources";
      children(page, i, key, [&](Id resources) {
        if (found) {
          local = false;
          return;
        }
        found = true;
        auto child = page.nodes()[resources].first_child;
        for (; child != none; child = page.nodes()[child].next_sibling) {
          if (tag(page, child).empty())
            continue;
          if (local || tag(page, child) != "ResourceDictionary" ||
              dictionary == none ||
              part(s.page_entry, attr(page, child, "Source")) != dictionary) {
            local = false;
            break;
          }
          local = true;
        }
      });
      return found ? local : inherited;
    };
    if (root != page.root())
      visible[page.root()] = inherits(page.root(), false);
    for (Id i = root; i < page.nodes().size(); ++i) {
      auto p = page.nodes()[i].parent;
      if (i != root && (p == none || p < root))
        break;
      const auto type = tag(page, i);
      auto parent = i == root ? none : parents[p];
      parents[i] = parent;
      visible[i] = p != none && visible[p];
      if (type == "Canvas" || type == "FixedPage")
        visible[i] = inherits(i, visible[i]);
      if (type.empty() || type == "FixedPage" || type == "ResourceDictionary" ||
          type == "Canvas.Resources" || type == "FixedPage.Resources")
        continue;
      DwfxVisual visual;
      if (p != none && i != root && tag(page, p) != "Canvas" &&
          tag(page, p) != "FixedPage") {
        issue("unsupported visual parent", i);
        continue;
      }
      if (type == "Path")
        visual.kind = DwfxVisual::Kind::path;
      else if (type == "Glyphs")
        visual.kind = DwfxVisual::Kind::glyphs;
      else if (type != "Canvas") {
        issue("unprojected FixedPage element", i);
        continue;
      }
      visual.parent = parent;
      visual.node = i;
      if (parent != none) {
        visual.to_page = s.visuals[parent].to_page;
        visual.transform_known = s.visuals[parent].transform_known;
      }
      if (auto t = page.attribute(i, "RenderTransform")) {
        Affine a{};
        if (tuple(*t, a)) {
          visual.to_page = compose(a, visual.to_page);
          for (double x : visual.to_page)
            if (!std::isfinite(x))
              visual.transform_known = false;
        } else
          visual.transform_known = false;
        if (!visual.transform_known)
          issue("unknown visual transform", i);
      }
      auto path = [&](View text, DwfxRange &r) {
        auto c = s.commands.size(), n = s.values.size();
        if (!parse_path(text, s, r, limit)) {
          s.commands.resize(c);
          s.values.resize(n);
          r = {};
          issue("unprojected geometry syntax", i);
        }
      };
      if (auto clip = page.attribute(i, "Clip"))
        path(*clip, visual.clip);
      if (type == "Path")
        path(attr(page, i, "Data"), visual.data);
      if (type == "Glyphs") {
        DwfxGlyphs run;
        run.visual = static_cast<Id>(s.visuals.size());
        auto metric = [&](View key, double &result) {
          std::array<double, 1> val;
          if (!tuple(attr(page, i, key), val))
            return false;
          result = val[0];
          return true;
        };
        run.metrics_known = metric("OriginX", run.origin[0]) &&
                            metric("OriginY", run.origin[1]) &&
                            metric("FontRenderingEmSize", run.em_size) &&
                            run.em_size > 0;
        if (!run.metrics_known)
          issue("invalid glyph metrics", i);
        s.glyphs.push_back(run);
        visual.font_entry = part(s.page_entry, attr(page, i, "FontUri"));
        if (visual.font_entry == none)
          issue("unresolved font", i);
      }
      auto fill = attr(page, i, "Fill");
      if (fill.starts_with("{StaticResource ") && fill.ends_with("}")) {
        if (visible[i])
          visual.image_entry =
              find_id(images, fill.substr(16, fill.size() - 17));
        if (visual.image_entry == none)
          issue("unresolved static fill", i);
      }
      parents[i] = static_cast<Id>(s.visuals.size());
      insert(visual_names, attr(page, i, "Name"), parents[i]);
      s.visuals.push_back(std::move(visual));
    }
  }
  void instances() {
    if (!s.objects)
      return;
    auto &d = *s.objects;
    Lookup defs;
    children(d, child(d, d.root(), "Objects"), "Object",
             [&](Id i) { insert(defs, attr(d, i, "id"), i); });
    children(d, child(d, d.root(), "Instances"), "Instance", [&](Id i) {
      DwfxInstance instance;
      instance.node = i;
      instance.definition = find_id(defs, attr(d, i, "object"));
      if (instance.definition == none)
        issue("unresolved object definition", i);
      auto v = attr(d, i, "nodes");
      trim(v);
      while (!v.empty()) {
        auto n = v.find_first_of(" \t\r\n");
        require(numbers.size() < limit, "DWFX instance node limit");
        insert(numbers, v.substr(0, n), static_cast<Id>(s.instances.size()));
        if (n == View::npos)
          break;
        v.remove_prefix(n);
        trim(v);
      }
      bool guid_seen = false;
      children(d, i, "Properties", [&](Id props) {
        children(d, props, "Property", [&](Id k) {
          instance.properties.push_back(k);
          if (attr(d, k, "name") == "Guid") {
            instance.guid =
                guid_seen ? std::nullopt : parse_guid(attr(d, k, "value"));
            guid_seen = true;
            if (!instance.guid)
              issue("invalid or repeated instance GUID", k);
          }
        });
      });
      identify(instance, attr(d, i, "object"), guid_seen);
      s.instances.push_back(std::move(instance));
    });
  }
  void hyperlinks() {
    if (!s.extension)
      return;
    const auto &d = *s.extension;
    const auto &manifest = *s.manifest;
    Lookup titles, definitions;
    children(manifest, child(manifest, manifest.root(), "Sections"), "Section",
             [&](Id i) {
               if (attr(manifest, i, "type") == "com.autodesk.dwf.ePlot")
                 insert(titles, attr(manifest, i, "title"), i);
             });
    uint64_t lookup_bytes = 0;
    children(d, d.root(), "RenditionSync", [&](Id sync) {
      auto visual = find_id(visual_names, attr(d, sync, "refName"));
      children(d, sync, "URL", [&](Id url) {
        children(d, url, "Item", [&](Id item) {
          auto &link = s.hyperlinks.emplace_back();
          link.visual = visual;
          link.item = item;
          using Status = DwfxHyperlink::Status;
          auto index = attr(d, item, "Index");
          if (auto address = d.attribute(item, "Address")) {
            link.definition = item;
            if (!index.empty()) {
              auto [it, added] = definitions.emplace(index, item);
              if (!added && it->second != none &&
                  attr(d, it->second, "Address") != *address)
                it->second = none;
            }
          } else {
            link.definition = find_id(definitions, index);
            if (link.definition == none) {
              if (definitions.contains(index))
                link.status = Status::ambiguous;
              return;
            }
          }
          auto address = attr(d, link.definition, "Address");
          if (address.empty())
            return;
          require(address.size() <= uint64_t(256) * 1024 * 1024 - lookup_bytes,
                  "DWFX link expansion limit");
          lookup_bytes += address.size();
          if (address.front() != '?') {
            link.status = Status::external;
            return;
          }
          auto target = plot_address(address);
          if (!target)
            return;
          link.section = find_id(titles, target->first);
          if (link.section != none)
            link.status = Status::section;
          else if (titles.contains(target->first))
            link.status = Status::ambiguous;
        });
      });
    });
  }
  void viewport_data() {
    for (const auto &r : s.resources) {
      if (r.role != "Revit Viewport Data" || r.entry == none)
        continue;
      auto size = s.archive->entries()[r.entry].uncompressed_size;
      require(size <= bytes, "DWFX viewport byte budget");
      bytes -= size;
      auto raw = s.archive->read_entry(r.entry);
      if (raw.empty()) {
        issue("empty viewport data", s.section);
        continue;
      }
      View text(reinterpret_cast<const char *>(raw.data()), raw.size());
      if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
      if (text.find('\0') != View::npos) {
        issue("unsupported viewport encoding", s.section);
        continue;
      }
      DwfxViewportData data;
      data.entry = r.entry;
      bool source = false, seen = false;
      unsigned fields = 0;
      bool valid = true;
      while (!text.empty()) {
        auto pos = text.find_first_of("\r\n");
        auto line = text.substr(0, pos);
        text.remove_prefix(pos == View::npos ? text.size() : pos + 1);
        if (line.empty())
          continue;
        if (line.front() == '[') {
          source = line == "[Source]";
          if (source && seen)
            valid = false;
          seen |= source;
          continue;
        }
        if (!source)
          continue;
        auto eq = line.find('=');
        if (eq == View::npos)
          continue;
        auto key = line.substr(0, eq), value = line.substr(eq + 1);
        unsigned bit = key == "File"     ? 1
                       : key == "View"   ? 2
                       : key == "Origin" ? 4
                       : key == "Scale"  ? 8
                                         : 0;
        if (fields & bit) {
          valid = false;
          break;
        }
        fields |= bit;
        if (bit == 1)
          data.file = value;
        if (bit == 2)
          data.view = value;
        if (bit == 4) {
          std::array<double, 3> a;
          if (tuple(value, a))
            data.origin = a;
          else
            valid = false;
        }
        if (bit == 8) {
          std::array<double, 1> a;
          if (tuple(value, a))
            data.scale = a[0];
          else
            valid = false;
        }
      }
      if (!valid || !fields)
        issue("invalid or ambiguous viewport data", s.section);
      else
        s.viewport_data.push_back(std::move(data));
    }
  }
  void annotations() {
    if (!s.extension)
      return;
    const auto &d = *s.extension;
    using Kind = DwfxAnnotation::Kind;
    for (Id i = d.nodes()[d.root()].first_child; i != none;
         i = d.nodes()[i].next_sibling) {
      auto type = tag(d, i);
      if (type.empty() || type == "RenditionSync" || type == "Units")
        continue;
      DwfxAnnotation a;
      a.node = i;
      a.visual = find_id(visual_names, attr(d, i, "refName"));
      bool ok = true;
      auto integer = [&](View key) -> std::optional<uint32_t> {
        auto v = attr(d, i, key);
        if (!v.empty()) {
          uint32_t x;
          auto r = std::from_chars(v.data(), v.data() + v.size(), x);
          if (r.ec == std::errc{} && r.ptr == v.data() + v.size())
            return x;
        }
        ok = false;
        return {};
      };
      auto numbers_at = [&](View key, auto &result) {
        auto &v = result.emplace();
        if (!tuple(attr(d, i, key), v)) {
          result.reset();
          ok = false;
        }
      };
      if (type == "Named_View") {
        a.kind = Kind::named_view;
        numbers_at("Area", a.area);
      } else if (type == "Text") {
        a.kind = Kind::text;
        numbers_at("StartPoint", a.start_point);
      } else if (type == "Outline_Ellipse" || type == "Filled_Ellipse") {
        a.kind = Kind::ellipse;
        std::array<double, 1> x, y;
        if (tuple(attr(d, i, "CenterX"), x) && tuple(attr(d, i, "CenterY"), y))
          a.center = std::array<double, 2>{x[0], y[0]};
        else
          ok = false;
        a.start = integer("Start");
        a.end = integer("End");
      } else if (type == "Polygon")
        a.kind = Kind::polygon;
      else if (type == "Contour_Set") {
        a.kind = Kind::contour_set;
        a.contours = integer("Contours");
        a.count = integer("Count");
      } else if (type == "PNG_Group4_Image") {
        a.kind = Kind::image;
        a.width = integer("Width");
        a.height = integer("Height");
        a.format = integer("Format");
        numbers_at("Area", a.area);
        auto entry = s.resources[find_id(roles, "2d graphics extension")].entry;
        a.entry = part(entry, attr(d, i, "Ref"));
        if (a.entry == none)
          ok = false;
      } else
        issue("unprojected W2X element", i);
      if (!ok)
        issue("incomplete W2X annotation", i);
      if (a.kind != Kind::named_view && a.visual == none)
        issue("unresolved W2X visual", i);
      s.annotations.push_back(a);
    }
  }
  void measurements() {
    if (!s.graphic_transform)
      return;
    std::array<double, 16> inverse;
    try {
      inverse = detail::matrix4::inverse(*s.graphic_transform);
    } catch (const Error &) {
      return;
    }
    for (auto &c : s.coordinates) {
      if (c.kind != DwfxCoordinate::Kind::viewport || !c.transform)
        continue;
      try {
        c.measure = viewport_measure(inverse, *c.transform);
      } catch (const Error &) {
        // A singular viewport must not invalidate other viewports or geometry.
      }
    }
  }
  void rendition_state() {
    s.renditions.resize(s.visuals.size());
    if (!s.extension)
      return;
    const auto &d = *s.extension;
    std::vector<Id> objects(s.visuals.size(), none);
    std::vector<bool> changed(s.visuals.size());
    // links() collects Units first, then Viewports in XML node order.
    auto first_view =
        std::find_if(s.coordinates.begin(), s.coordinates.end(),
                     [](const DwfxCoordinate &c) {
                       return c.kind == DwfxCoordinate::Kind::viewport;
                     });
    bool ordered = true;
    Id previous = none;
    children(d, d.root(), "RenditionSync", [&](Id i) {
      auto v = find_id(visual_names, attr(d, i, "refName"));
      if (v == none || (previous != none && previous > v))
        ordered = false;
      previous = v;
    });
    if (!ordered)
      issue("cannot carry unordered W2X state", d.root());
    for (Id i = 0; i < s.object_links.size(); ++i) {
      const auto &link = s.object_links[i];
      if (link.visual == none)
        continue;
      auto v = link.visual;
      if (changed[v])
        issue("ambiguous object change", link.object_node);
      objects[v] = changed[v] || link.instance == none ? none : i;
      changed[v] = true;
    }

    // W2X style changes are sequential across viewport canvases. Preserve
    // the independent, more restrictive rules for object and viewport links.
    Id font_state = none, layer_change = none, weight_node = none;
    std::optional<int32_t> weight;
    std::map<int32_t, Id> layer_names;
    auto field = [&](Id j, View key, auto &out) {
      if (auto t = d.attribute(j, key)) {
        using T = typename std::decay_t<decltype(out)>::value_type;
        int32_t v{};
        auto r = std::from_chars(t->data(), t->data() + t->size(), v);
        if (r.ec != std::errc{} || r.ptr != t->data() + t->size() ||
            v < std::numeric_limits<T>::lowest() ||
            v > std::numeric_limits<T>::max()) {
          out.reset();
          issue("invalid W2X style value", j);
        } else
          out = static_cast<T>(v);
      }
    };
    auto font_change = [&](Id j) {
      auto f = font_state == none ? DwfxFontState{} : s.font_states[font_state];
      f.node = j;
      field(j, "Height", f.height);
      field(j, "Pitch", f.pitch);
      field(j, "Family", f.family);
      field(j, "Rotation", f.rotation);
      field(j, "Bold", f.bold);
      field(j, "Italic", f.italic);
      field(j, "Underline", f.underline);
      font_state = static_cast<Id>(s.font_states.size());
      s.font_states.push_back(f);
    };
    auto layer_update = [&](Id j) {
      layer_change = none;
      std::optional<int32_t> n;
      field(j, "Number", n);
      if (!n)
        return;
      DwfxLayer l;
      l.node = j;
      l.number = *n;
      auto name = attr(d, j, "Name");
      if (!name.empty() && ordered) {
        auto [it, added] = layer_names.emplace(*n, j);
        if (!added && it->second != none && attr(d, it->second, "Name") != name)
          it->second = none;
      }
      if (auto it = layer_names.find(*n); it != layer_names.end()) {
        l.definition = it->second;
        l.status = l.definition == none ? DwfxLayer::Status::conflict
                                        : DwfxLayer::Status::named;
      } else if (!name.empty()) {
        l.definition = j;
        l.status = DwfxLayer::Status::named;
      }
      layer_change = static_cast<Id>(s.layers.size());
      s.layers.push_back(l);
    };

    for (Id i = 0; i < s.visuals.size(); ++i) {
      const auto &visual = s.visuals[i];
      if (!ordered) {
        font_state = layer_change = weight_node = none;
        weight.reset();
      }
      auto &state = s.renditions[i];
      // Start each canvas with its parent's style and no active object.
      // Do not propagate through an intervening subtree or unparsed visual.
      if (ordered && visual.parent != none) {
        state = s.renditions[visual.parent];
        state.object_link = none;
        if (i && s.visuals[i - 1].parent == visual.parent &&
            s.visuals[i - 1].kind != DwfxVisual::Kind::canvas) {
          auto next = s.page->nodes()[s.visuals[i - 1].node].next_sibling;
          while (next != none && tag(*s.page, next).empty())
            next = s.page->nodes()[next].next_sibling;
          if (next == visual.node)
            state = s.renditions[i - 1];
        }
      }
      if (visual.kind == DwfxVisual::Kind::canvas)
        state.object_link = none;
      for (Id sync : visual.sync) {
        for (Id j = d.nodes()[sync].first_child; j != none;
             j = d.nodes()[j].next_sibling) {
          auto name = tag(d, j);
          if (name == "Viewport") {
            state.viewport = j;
            auto it = std::lower_bound(
                first_view, s.coordinates.end(), j,
                [](const DwfxCoordinate &c, Id node) { return c.node < node; });
            state.viewport_coordinate =
                it != s.coordinates.end() && it->node == j
                    ? static_cast<Id>(it - s.coordinates.begin())
                    : none;
            state.object_link = none;
          } else if (name == "Layer") {
            state.layer = j;
            layer_update(j);
            state.object_link = none;
          } else if (name == "Font") {
            state.font = j;
            font_change(j);
          } else if (name == "Line_Weight") {
            state.line_weight = weight_node = j;
            weight.reset();
            field(j, "Weight", weight);
          } else if (name == "Line_Style")
            state.line_style = j;
          else if (name == "Text_HAlign")
            state.text_align = j;
          else if (name == "URL")
            state.url = j;
          else if (!name.empty() && name != "Object_Node") {
            issue("unprojected rendition change", j);
            state.object_link = none;
          }
        }
      }
      state.font_state = font_state;
      state.layer_change = layer_change;
      state.weight = weight;
      state.weight_change = weight_node;
      if (changed[i])
        state.object_link = objects[i];
      state.inherited_object = !changed[i] && state.object_link != none;
    }
  }
  void links() {
    if (!s.extension)
      return;
    auto &d = *s.extension;
    auto coordinate = [&](Id i, Id visual, DwfxCoordinate::Kind kind) {
      DwfxCoordinate c;
      c.kind = kind;
      c.node = i;
      c.visual = visual;
      c.name = attr(d, i, "Name");
      c.label = attr(d, i, "Label");
      if (auto t = d.attribute(i, "Transform")) {
        std::array<double, 16> a;
        if (tuple(*t, a))
          c.transform = a;
        else
          issue("invalid coordinate transform", i);
      }
      s.coordinates.push_back(std::move(c));
    };
    children(d, d.root(), "Units", [&](Id i) {
      coordinate(i, find_id(visual_names, attr(d, i, "refName")),
                 DwfxCoordinate::Kind::units);
    });
    children(d, d.root(), "RenditionSync", [&](Id i) {
      auto vis = find_id(visual_names, attr(d, i, "refName"));
      if (vis != none)
        s.visuals[vis].sync.push_back(i);
      else
        issue("unresolved rendition target", i);
      children(d, i, "Viewport", [&](Id j) {
        coordinate(j, vis, DwfxCoordinate::Kind::viewport);
      });
      children(d, i, "Object_Node", [&](Id j) {
        Id instance = find_id(numbers, attr(d, j, "Number"));
        const auto name = attr(d, j, "Name");
        if (instance != none && !name.empty() &&
            attr(*s.objects, s.instances[instance].node, "object") != name)
          instance = none;
        if (instance == none)
          issue("unresolved object number or conflicting name", j);
        s.object_links.push_back({i, j, vis, instance});
      });
    });
  }
};
std::shared_ptr<const RcpReader> open_package(const std::filesystem::path &file,
                                              const Options &opts) {
  RcpArchiveOptions limits;
  limits.max_entries = std::min(limits.max_entries, opts.max_objects);
  limits.max_entry_bytes =
      std::min(limits.max_entry_bytes, opts.max_decoded_chunk);
  return std::make_shared<const RcpReader>(file, limits);
}
DwfxSheet decode(std::shared_ptr<const RcpReader> zip, View id,
                 const Options &options) {
  Decoder d(std::move(zip), options);
  d.directory(id);
  d.visual_tree();
  d.instances();
  d.links();
  d.measurements();
  d.viewport_data();
  d.annotations();
  d.rendition_state();
  d.hyperlinks();
  return std::move(d.s);
}
} // namespace
std::optional<std::array<double, 2>>
DwfxSheet::centered_paper_point(Id visual,
                                std::array<double, 2> point) const noexcept {
  if (visual >= visuals.size() || !visuals[visual].transform_known)
    return {};
  const auto &m = visuals[visual].to_page;
  std::array<double, 2> out;
  for (size_t j = 0; j < 2; j++) {
    if (!(page_size[j] > 0 && paper_size[j] > 0))
      return {};
    auto u = point[0] * m[j] + point[1] * m[j + 2] + m[j + 4];
    out[j] = (u / page_size[j] - .5) * paper_size[j] * (j ? -1 : 1);
    if (!std::isfinite(out[j]))
      return {};
  }
  return out;
}

DwfxPathCursor::DwfxPathCursor(const DwfxSheet &s, const DwfxRange &r)
    : index_(r.first), end_(r.first + r.count), commands_(s.commands),
      values_(s.values) {
  require(end_ >= index_ && end_ <= commands_.size(),
          "invalid DWFX path range");
  if (index_ < end_) {
    char op = commands_[index_].op;
    require(op == 'M' || op == 'm', "DWFX path must start with a move");
  }
}
bool DwfxPathCursor::next(DwfxSegment &out) {
  if (index_ == end_)
    return false;
  using Kind = DwfxSegment::Kind;
  using Point = std::array<double, 2>;
  const auto &c = commands_[index_];
  bool rel = c.op >= 'a' && c.op <= 'z';
  char op = rel ? char(c.op - 32) : c.op;
  require(c.count == arity(op) && uint64_t(c.first) + c.count <= values_.size(),
          "invalid DWFX operands");
  auto v = values_.subspan(c.first, c.count);
  auto point = [&](size_t i) -> Point {
    if (!rel)
      return {v[i], v[i + 1]};
    return {pen_[0] + v[i], pen_[1] + v[i + 1]};
  };
  auto reflect = [&](Kind k) -> Point {
    if (previous_ != k)
      return pen_;
    return {pen_[0] + (pen_[0] - control_[0]),
            pen_[1] + (pen_[1] - control_[1])};
  };
  DwfxSegment a;
  a.command = index_;
  a.from = pen_;
  switch (op) {
  case 'M':
    a.kind = Kind::move;
    a.to = point(0);
    break;
  case 'L':
    a.kind = Kind::line;
    a.to = point(0);
    break;
  case 'V':
  case 'H': {
    size_t axis = op == 'V';
    a.kind = Kind::line;
    a.to = pen_;
    a.to[axis] = rel ? pen_[axis] + v[0] : v[0];
    break;
  }
  case 'Q':
  case 'T':
    a.kind = Kind::quadratic;
    a.control1 = op == 'T' ? reflect(a.kind) : point(0);
    a.to = point(c.count - 2);
    break;
  case 'C':
  case 'S':
    a.kind = Kind::cubic;
    a.control1 = op == 'S' ? reflect(a.kind) : point(0);
    a.control2 = point(c.count - 4);
    a.to = point(c.count - 2);
    break;
  case 'A':
    a.kind = Kind::arc;
    a.radii = {v[0], v[1]};
    a.rotation_degrees = v[2];
    a.large_arc = v[3] != 0;
    a.sweep = v[4] != 0;
    a.to = point(5);
    break;
  case 'Z':
    a.kind = Kind::close;
    a.to = start_;
    break;
  default:
    throw Error("unknown DWFX path command");
  }
  auto finite = [](Point p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]);
  };
  require(finite(a.to) && finite(a.control1) && finite(a.control2) &&
              finite(a.radii) && std::isfinite(a.rotation_degrees),
          "nonfinite DWFX segment");
  if (a.kind == Kind::move)
    start_ = a.to;
  control_ = a.kind == Kind::cubic ? a.control2 : a.control1;
  previous_ = a.kind;
  pen_ = a.to;
  ++index_;
  out = a;
  return true;
}

const DwfxCoordinate *DwfxSheet::viewport_for(Id visual) const noexcept {
  if (visual >= renditions.size())
    return nullptr;
  auto &state = renditions[visual];
  if (state.viewport_coordinate >= coordinates.size())
    return nullptr;
  auto &c = coordinates[state.viewport_coordinate];
  return c.kind == DwfxCoordinate::Kind::viewport && c.node == state.viewport
             ? &c
             : nullptr;
}
std::string_view DwfxHyperlink::address(const DwfxSheet &sheet) const {
  if (!sheet.extension || definition == none ||
      definition >= sheet.extension->nodes().size() ||
      tag(*sheet.extension, definition) != "Item")
    return {};
  return attr(*sheet.extension, definition, "Address");
}
std::string_view DwfxHyperlink::view_name(const DwfxSheet &sheet) const {
  auto target = plot_address(address(sheet));
  return target ? target->second : View{};
}
DwfxSheet read_dwfx_sheet(const std::filesystem::path &file, View id,
                          const Options &options) {
  return decode(open_package(file, options), id, options);
}
DwfxOccurrence detail::DwfxCache::resolve(const std::string &key,
                                          const std::filesystem::path &file,
                                          View section, const Options &options,
                                          const NwfData &nwf, Id owner,
                                          Id node) {
  auto &package = files[key];
  if (!package.archive)
    package.archive = open_package(file, options);
  auto it = package.sheets.find(section);
  if (it == package.sheets.end()) {
    auto sheet = std::make_shared<const DwfxSheet>(
        decode(package.archive, section, options));
    File::Cached cached;
    cached.sheet = sheet;
    std::vector<bool> named(sheet->instances.size());
    for (auto &link : sheet->object_links)
      if (link.instance != none && link.visual != none &&
          !attr(*sheet->extension, link.object_node, "Name").empty())
        named[link.instance] = true;
    for (Id i = 0; i < sheet->instances.size(); ++i) {
      const auto &inst = sheet->instances[i];
      if (auto guid = inst.effective_guid()) {
        // Unnamed duplicates still preclude a unique identity.
        auto [at, added] = cached.guids.emplace(*guid, i);
        if (!added)
          at->second = none;
      }
      const auto name = attr(*sheet->objects, inst.node, "object");
      bool no_guid =
          !inst.guid &&
          std::none_of(inst.properties.begin(), inst.properties.end(),
                       [&](Id id) {
                         return attr(*sheet->objects, id, "name") == "Guid";
                       });
      insert(cached.names, name,
             named[i] && inst.definition != none && no_guid ? i : none);
    }
    for (auto it = cached.guids.begin(); it != cached.guids.end();) {
      const auto id = it->second;
      if (id != none && !sheet->instances[id].guid && !named[id])
        it = cached.guids.erase(it);
      else
        ++it;
    }
    it = package.sheets.emplace(std::string(section), std::move(cached)).first;
  }
  const auto &sheet = *it->second.sheet;
  DwfxOccurrence occurrence{owner, node, file, it->second.sheet, {}};
  const auto &index = it->second.guids;
  for (Id i = 1; i < nwf.paths.size(); ++i) {
    const auto &p = nwf.paths[i];
    if (!(p.flags & 512) || p.guid == Guid{})
      continue;
    require(selectors < options.max_objects, "DWFX selector limit");
    DwfxSelector sel;
    sel.path = i;
    auto hit = index.find(p.guid);
    using Status = DwfxSelector::Status;
    if (hit != index.end()) {
      auto id = hit->second;
      if (id == none)
        sel.status = Status::ambiguous;
      else if (!p.class_name.empty() &&
               p.class_name !=
                   attr(*sheet.objects, sheet.instances[id].node, "object"))
        sel.status = Status::class_conflict;
      else {
        sel.status = Status::matched;
        sel.instance = id;
      }
    }
    if (hit == index.end())
      sel.name_candidate = find_id(it->second.names, p.class_name);
    occurrence.selectors.push_back(sel);
    ++selectors;
  }
  return occurrence;
}
namespace {
// Project bindings may also refer to a private map local to one block.
// Return links only for records using the selected NWF's implicit map.
std::span<const Id> drawing_paths(const ProductBinding &binding,
                                  const ProductBlock &block) {
  auto record = binding.record;
  using Kind = ProductBindingKind;
  if (binding.kind == Kind::node_override || binding.kind == Kind::hyperlink) {
    auto paths = [&](const auto *data) -> std::span<const Id> {
      if (!data || data->embedded_map || !data->implicit_node_map)
        return {};
      if (binding.node_scope)
        return data->nodes.at(record).paths;
      return {&data->paths.at(record).path_link, 1};
    };
    if (binding.kind == Kind::node_override)
      return paths(std::get_if<NodeOverrides>(&block.value));
    return paths(std::get_if<HyperlinkOverrides>(&block.value));
  }
  if (binding.kind == Kind::property_override) {
    auto *data = std::get_if<PropertyOverrides>(&block.value);
    if (data && data->implicit_node_map && !data->embedded_map)
      return data->records.at(record).paths;
  }
  if (binding.kind == Kind::texture_space) {
    auto *data = std::get_if<TextureSpaceOverrides>(&block.value);
    if (data && data->implicit_node_map && !data->embedded_map)
      return data->records.at(record).paths;
  }
  if (auto *data = std::get_if<PresenterData>(&block.value);
      data && data->implicit_node_map) {
    if (binding.kind == Kind::presenter_texture)
      return data->texture_bindings.at(record).paths;
    if (binding.kind == Kind::presenter_material)
      return data->material_bindings.at(record).paths;
  }
  return {};
}
} // namespace
std::vector<DwfxBinding> dwfx_bindings(const Project &project,
                                       uint64_t max_entries) {
  using Kind = DwfxBinding::Kind;
  using Status = DwfxSelector::Status;
  std::vector<DwfxBinding> out;
  struct Target {
    Status status = Status::unmatched;
    Id occurrence = none, instance = none;
  };
  struct Scope {
    const ProjectSource *source = nullptr;
    std::unordered_map<Id, Target> targets;
  };
  std::unordered_map<Id, Scope> scopes;
  auto limit = std::min<uint64_t>(none - 1, max_entries);
  uint64_t work = 0;
  require(project.dwfx_sheets.size() <= limit, "DWFX occurrence limit");
  for (Id i = 0; i < project.dwfx_sheets.size(); ++i) {
    const auto &occ = project.dwfx_sheets[i];
    auto &scope = scopes[occ.owner];
    scope.source = &project.sources.at(project.nodes.at(occ.owner).source);
    require(scope.source->nwf && occ.sheet, "missing DWFX source");
    for (auto &sel : occ.selectors) {
      require(work++ < limit, "DWFX selector work limit");
      auto &target = scope.targets[sel.path];
      if (sel.status == Status::ambiguous ||
          (sel.status == Status::matched && target.status == Status::matched))
        target = {Status::ambiguous};
      else if (sel.status == Status::matched &&
               target.status != Status::ambiguous)
        target = {Status::matched, i, sel.instance};
      else if (sel.status == Status::class_conflict &&
               target.status == Status::unmatched)
        target.status = Status::class_conflict;
    }
  }
  if (scopes.empty())
    return out;
  auto emit = [&](Kind kind, Id id, Id owner, Id slot, Id path) {
    if (!path || path == none)
      return;
    if (auto it = scopes.find(owner); it != scopes.end()) {
      require(out.size() < limit, "DWFX binding limit");
      auto &row = out.emplace_back();
      row.kind = kind;
      row.binding = id;
      row.owner = owner;
      row.slot = slot;
      row.path = path;
      const auto &idx = it->second.targets;
      if (auto found = idx.find(path); found != idx.end()) {
        row.status = found->second.status;
        row.occurrence = found->second.occurrence;
        row.instance = found->second.instance;
      }
    }
  };
  auto block_at = [](const ProjectSource &src,
                     Id block) -> const ProductBlock * {
    if (!src.products || block >= src.products->chunks.size() ||
        block >= src.products->blocks.size())
      return nullptr;
    View name = src.products->chunks[block].name;
    auto p = name.rfind('\\');
    auto prefix = p == View::npos ? View{} : name.substr(0, p);
    const auto &b = src.products->blocks[block];
    return prefix == src.nwf->path_map_namespace &&
                   b.status == ProductStatus::decoded
               ? &b
               : nullptr;
  };
  auto each = [&](const auto &bindings, auto visit) {
    require(bindings.size() < none, "DWFX binding index limit");
    for (Id i = 0; i < bindings.size(); ++i) {
      const auto &b = bindings[i];
      auto it = scopes.find(b.owner);
      if (it != scopes.end())
        visit(*it->second.source, i, b);
    }
  };
  each(project.saved_path_bindings,
       [&](const ProjectSource &src, Id i, const SavedPathBinding &b) {
         auto block = block_at(src, b.block);
         if (!block)
           return;
         auto saved = std::get_if<SavedItems>(&block->value);
         if (saved && saved->implicit_node_map && !saved->embedded_path_map())
           emit(Kind::saved, i, b.owner, none, b.path_link);
       });
  each(project.product_bindings,
       [&](const ProjectSource &src, Id i, const ProductBinding &b) {
         auto block = block_at(src, b.block);
         if (!block)
           return;
         const auto &n = *src.nwf;
         if (b.kind == ProductBindingKind::texture_space &&
             n.texture_space_map && !n.texture_space_chunks.empty() &&
             b.block == n.texture_space_chunks.back())
           return;
         auto paths = drawing_paths(b, *block);
         require(paths.size() < none, "DWFX product slot limit");
         for (Id j = 0; j < paths.size(); ++j)
           emit(Kind::product, i, b.owner, j, paths[j]);
       });
  each(project.appearance_bindings, [&](const ProjectSource &src, Id i,
                                        const NwfAppearanceBinding &b) {
    const auto &selection = src.nwf->appearance_overrides.at(b.selection);
    if (!selection.implicit_set && b.slot != none)
      emit(Kind::appearance, i, b.owner, b.slot, selection.paths.at(b.slot));
  });
  each(project.transform_bindings,
       [&](const ProjectSource &src, Id i, const NwfTransformBinding &b) {
         emit(Kind::transform, i, b.owner, none,
              src.nwf->transform_overrides.at(b.record).path);
       });
  // Emit texture records once per owner, in first occurrence order.
  for (auto &occ : project.dwfx_sheets) {
    auto &scope = scopes.at(occ.owner);
    if (!scope.source)
      continue;
    const auto &n = *scope.source->nwf;
    scope.source = nullptr;
    if (n.texture_space_map)
      continue;
    require(n.texture_spaces.size() < none, "DWFX texture index limit");
    for (Id i = 0; i < n.texture_spaces.size(); ++i) {
      const auto &paths = n.texture_spaces[i].paths;
      require(paths.size() < none, "DWFX texture slot limit");
      for (Id j = 0; j < paths.size(); ++j)
        emit(Kind::texture_space, i, occ.owner, j, paths[j]);
    }
  }
  return out;
}

std::optional<bool>
DwfxDrawSpan::matches_layout(const NwfPath &path) const noexcept {
  if (!fragment_count || !path.bounds_bit16 || path.fragment_checksums.empty())
    return {};
  auto &b = *path.bounds_bit16;
  return b[2] == first_order && b[5] == last_order &&
         path.fragment_checksums.size() == fragment_count;
}

namespace {
using FragmentKind = DwfxFragment::Kind;
using PlotAnnotation = DwfxAnnotation::Kind;
struct PlotBuilder {
  const DwfxSheet &sheet;
  const uint64_t limit;
  DwfxLayout result;
  Id order = 0, visual = none, instance = none;
  Id annotations = 0;

  void emit(FragmentKind kind, Id first, Id end, Id figures) {
    require(result.fragments.size() < limit && figures &&
                figures < none - order,
            "DWFX layout limit");
    // A filled group shares one order at its final contour. For strokes
    // each figure advances the order, even inside a single fragment.
    Id low = order + (kind == FragmentKind::stroke ? 1 : figures);
    order += figures;
    result.fragments.push_back(
        {kind, visual, instance, first, end - first, low, order});
    if (instance != none) {
      auto &span = result.instances.at(instance);
      if (!span.fragment_count)
        span.first_order = low;
      ++span.fragment_count;
      span.last_order = order;
    }
  }
  bool lines(const DwfxVisual &v, const DwfxAnnotation *a) {
    const Id end = v.data.first + v.data.count;
    Id start = v.data.first, figures = 0, complexity = 0;
    auto figure = [&](Id i, Id points) {
      // The figure reaching the threshold starts the next batch unless
      // it is already the first figure. Never split a connected subpath.
      if (figures && complexity + points >= 100) {
        emit(FragmentKind::stroke, start, i, figures);
        start = i;
        complexity = figures = 0;
      }
      ++figures;
      complexity += points;
    };
    Id pairs = 0, pair_start = 0;
    auto flush = [&]() {
      if (pairs)
        figure(pair_start, 2 * pairs);
      pairs = 0;
    };
    for (Id i = start; i < end;) {
      Id begin = i++;
      auto op = sheet.commands[begin].op;
      if (op != 'M' && op != 'm')
        return false;
      bool closed = false;
      while (i < end) {
        op = sheet.commands[i].op;
        if (op == 'M' || op == 'm')
          break;
        if (closed)
          return false;
        if (op == 'Z' || op == 'z')
          closed = true;
        else if (op != 'l' && op != 'L' && op != 'H' && op != 'h' &&
                 op != 'V' && op != 'v')
          return false;
        ++i;
      }
      // The return edge contributes a point, including in an M L Z path.
      Id points = i - begin;
      if (points < 2 || (closed && points < 3))
        return false;
      if (a) {
        if (!closed || points < 4)
          return false;
        ++figures;
      } else if (points == 2) {
        if (!pairs)
          pair_start = begin;
        if (++pairs == 50)
          flush();
      } else {
        if (points > 100)
          return false;
        flush();
        figure(begin, points);
      }
    }
    if (!a) {
      flush();
      emit(FragmentKind::stroke, start, end, figures);
    } else {
      bool contour = a->kind == PlotAnnotation::contour_set;
      if (contour ? (a->contours != figures || a->count != v.data.count)
                  : figures != annotations)
        return false;
      emit(contour ? FragmentKind::contour_set : FragmentKind::polygon, start,
           end, figures);
    }
    return true;
  }
  bool append(const DwfxVisual &v, const DwfxAnnotation *a) {
    if (v.kind == DwfxVisual::Kind::canvas)
      return !a;
    auto link = sheet.renditions[visual].object_link;
    instance = link == none ? none : sheet.object_links.at(link).instance;
    if (v.kind == DwfxVisual::Kind::glyphs) {
      if (!a || a->kind != PlotAnnotation::text)
        return false;
      emit(FragmentKind::text, 0, 0, 1);
      return true;
    }
    auto first = v.data.first, count = v.data.count;
    if (!count || uint64_t(first) + count > sheet.commands.size() ||
        v.node >= sheet.page->nodes().size())
      return false;
    bool fill = !attr(*sheet.page, v.node, "Fill").empty();
    bool stroke = !attr(*sheet.page, v.node, "Stroke").empty();
    if (!a)
      return stroke && !fill && lines(v, nullptr);
    switch (a->kind) {
    case PlotAnnotation::contour_set:
    case PlotAnnotation::polygon:
      return fill && !stroke && lines(v, a);
    case PlotAnnotation::ellipse:
      if (!stroke || fill || a->start != 0 || a->end != 65536 || count != 4)
        return false;
      for (Id i = 0; i < count; ++i) {
        char op = sheet.commands[first + i].op;
        if (i % 2 ? op != 'a' && op != 'A' : op != 'm' && op != 'M')
          return false;
      }
      emit(FragmentKind::ellipse, first, first + count, 1);
      return true;
    case PlotAnnotation::image:
      if (!fill || stroke || a->entry == none || a->entry != v.image_entry)
        return false;
      emit(FragmentKind::image, first, first + count, 1);
      return true;
    default:
      return false;
    }
  }
};
} // namespace

DwfxLayout dwfx_layout(const DwfxSheet &sheet, uint64_t max_entries) {
  using Status = DwfxLayout::Status;
  const auto limit = std::min<uint64_t>(none - 1, max_entries);
  if (!sheet.page || !sheet.extension || !sheet.issues.empty() ||
      sheet.renditions.size() != sheet.visuals.size())
    return {};
  require(sheet.visuals.size() <= limit && sheet.instances.size() <= limit &&
              sheet.commands.size() <= limit &&
              sheet.annotations.size() <= limit,
          "DWFX layout input limit");
  struct Group {
    const DwfxAnnotation *first = nullptr;
    Id count = 0;
  };
  std::vector<Group> annotations(sheet.visuals.size());
  for (auto &a : sheet.annotations) {
    if (a.kind == PlotAnnotation::named_view)
      continue;
    if (a.visual >= annotations.size())
      return {};
    // Each polygon in a merged XPS path has its own W2X record.
    auto &group = annotations[a.visual];
    if (!group.first)
      group.first = &a;
    else if (a.kind != PlotAnnotation::polygon || group.first->kind != a.kind)
      return {Status::ambiguous_annotation, a.visual, {}, {}};
    ++group.count;
  }
  PlotBuilder b{sheet, limit, {}};
  b.result.instances.resize(sheet.instances.size());
  b.result.fragments.reserve(sheet.visuals.size());
  for (Id i = 0; i < sheet.visuals.size(); ++i) {
    b.visual = i;
    b.annotations = annotations[i].count;
    if (!b.append(sheet.visuals[i], annotations[i].first))
      return {Status::unsupported_visual, i, {}, {}};
  }
  b.result.status = Status::projected;
  return std::move(b.result);
}
} // namespace nwd
