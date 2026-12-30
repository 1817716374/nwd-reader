#include "dwfx_cache.hpp"
#include "internal.hpp"
#include <charconv>
#include <map>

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
      s.instances.push_back(std::move(instance));
    });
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
  return std::move(d.s);
}
} // namespace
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
      if (auto guid = inst.guid) {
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
} // namespace nwd
