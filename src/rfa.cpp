#include "nwd/rfa.hpp"
#include "nwd/rfa_properties.hpp"
#include "nwd/rfa_storage.hpp"
#include "nwd/rfa_assembly.hpp"
#include "nwd/native_paths.hpp"
#include "matrix4.hpp"
#include "rfa_paths.hpp"
#include "nwd/rfa_conversion.hpp"
#include "nwd/rfa_materials.hpp"
#include "grid_project.hpp"
#include "logical_box.hpp"
#include <numbers>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <zlib.h>

namespace nwd {
namespace {
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
void check(bool ok, const char *message) {
  if (!ok)
    throw Error(message);
}
struct LimitError : Error {
  using Error::Error;
};
struct Budget {
  uint64_t objects, remaining;
  void take(size_t n, size_t width = 1) {
    if (n > objects || n >= none || n > remaining / width)
      throw LimitError("RFA object limit");
    objects -= n;
    remaining -= n * width;
  }
  void bytes(size_t n) {
    if (n > remaining)
      throw LimitError("RFA decoded size limit");
    remaining -= n;
  }
};
struct Cursor {
  View data;
  size_t pos = 0;
  size_t left() const { return data.size() - pos; }
  View read(size_t n) {
    check(n <= left(), "truncated RFA field");
    auto v = data.subspan(pos, n);
    pos += n;
    return v;
  }
  template <class T> T get() {
    static_assert(std::endian::native == std::endian::little);
    T v;
    std::memcpy(&v, read(sizeof(v)).data(), sizeof(v));
    return v;
  }
  uint16_t u16() { return get<uint16_t>(); }
  Id u() { return get<Id>(); }
  std::string text(size_t n) {
    auto v = read(n);
    return std::string(v.begin(), v.end());
  }
};
Id word(View data, size_t at) {
  check(at <= data.size(), "RFA offset");
  return Cursor{data, at}.u();
}
std::string name16(View data) {
  std::u16string chars(data.size() / 2, u'\0');
  std::memcpy(chars.data(), data.data(), data.size());
  check(chars.find(u'\0') == chars.npos, "invalid RFA stream name");
  auto bytes = std::filesystem::path(chars).u8string();
  return {bytes.begin(), bytes.end()};
}
// MS-CFB. Read sector chains with exclusive ownership; never use stored
// stream names as filesystem paths.
struct Compound {
  static constexpr Id end = 0xfffffffe;
  size_t unit;
  View file;
  std::vector<Id> fat, mini;
  std::vector<bool> used, small;
  Bytes pool, dir;
  View sector(Id id) {
    check(id < used.size() && !used[id], "RFA invalid or repeated sector");
    used[id] = true;
    return file.subspan((size_t(id) + 1) * unit, unit);
  }
  Bytes chain(Id id, uint64_t size, bool use_mini = false,
              bool unknown = false) {
    const auto &links = use_mini ? mini : fat;
    auto stride = use_mini ? size_t(64) : unit;
    check(size <= file.size(), "RFA stream size");
    Bytes out;
    while (id != end) {
      check(id < links.size() && (unknown || out.size() < size),
            "RFA invalid chain");
      View block;
      if (use_mini) {
        check(id < small.size() && !small[id],
              "RFA invalid or repeated mini sector");
        small[id] = true;
        block = View(pool).subspan(size_t(id) * 64, 64);
      } else
        block = sector(id);
      size_t n = unknown ? stride : std::min<size_t>(stride, size - out.size());
      out.insert(out.end(), block.begin(), block.begin() + n);
      id = links[id];
    }
    check(unknown || out.size() == size, "short RFA sector chain");
    return out;
  }
  Compound(View bytes, Budget &b, std::vector<RfaStream> &result)
      : file(bytes) {
    Cursor h{file};
    check(h.get<uint64_t>() == 0xe11ab1a1e011cfd0ULL,
          "not an RFA compound document");
    h.read(18);
    auto version = h.u16();
    check(h.u16() == 0xfffe, "RFA byte order");
    auto shift = h.u16();
    check(((version == 4 && shift == 12) || (version == 3 && shift == 9)) &&
              h.u16() == 6,
          "RFA sector size");
    unit = size_t(1) << shift;
    check(file.size() >= unit * 2 && file.size() % unit == 0,
          "RFA incomplete sectors");
    size_t count = file.size() / unit - 1;
    check(count < none, "RFA sector limit");
    used.resize(count);
    h.read(6);
    auto dirs = h.u(), nf = h.u(), first = h.u();
    h.u();
    check(h.u() == 4096 && nf <= count, "RFA FAT size");
    auto mf = h.u(), nm = h.u(), dif = h.u(), nd = h.u();
    check(nd <= count && nm <= count && dirs <= count, "RFA directory size");
    std::vector<Id> fs, ds;
    auto append = [&](Cursor &c, size_t n) {
      for (size_t i = 0; i < n; i++) {
        auto id = c.u();
        if (id != none) {
          check(id < count && fs.size() < nf, "RFA DIFAT range");
          fs.push_back(id);
        }
      }
    };
    append(h, 109);
    for (Id j = 0; j < nd; j++) {
      ds.push_back(dif);
      Cursor c{sector(dif)};
      append(c, unit / 4 - 1);
      dif = c.u();
    }
    check(dif == end && fs.size() == nf, "RFA DIFAT terminator");
    for (auto id : fs) {
      Cursor c{sector(id)};
      while (c.left() && fat.size() < count)
        fat.push_back(c.u());
    }
    check(fat.size() == count, "RFA short FAT");
    for (auto id : fs)
      check(fat[id] == 0xfffffffd, "RFA FAT marker");
    for (auto id : ds)
      check(fat[id] == 0xfffffffc, "RFA DIFAT marker");
    dir = chain(first, uint64_t(dirs) * unit, false, version == 3);
    check(dir.size() >= 128 && dir[66] == 5, "RFA root entry");
    auto alloc = chain(mf, uint64_t(nm) * unit);
    Cursor mc{alloc};
    while (mc.left())
      mini.push_back(mc.u());
    auto length = [&](View row) -> uint64_t {
      return version == 3 ? word(row, 120) : Cursor{row, 120}.get<uint64_t>();
    };
    pool = chain(word(dir, 116), length(dir));
    small.resize(pool.size() / 64);
    std::vector<bool> seen(dir.size() / 128);
    seen[0] = true;
    struct Work {
      Id id;
      std::string prefix;
    };
    std::vector<Work> stack{{word(dir, 76), {}}};
    std::set<std::string> names;
    while (!stack.empty()) {
      auto work = std::move(stack.back());
      stack.pop_back();
      if (work.id == none)
        continue;
      check(work.id < seen.size() && !seen[work.id], "RFA cyclic directory");
      seen[work.id] = true;
      View row = View(dir).subspan(size_t(work.id) * 128, 128);
      auto n = Cursor{row, 64}.u16();
      check(n >= 4 && n <= 64 && n % 2 == 0 && row[n - 1] == 0 &&
                row[n - 2] == 0,
            "RFA directory name");
      std::string name = name16(row.first(n - 2));
      check(name.find_first_of("/\\") == name.npos &&
                work.prefix.size() <= 2048,
            "invalid RFA directory path");
      std::string path = work.prefix + name;
      b.take(1, sizeof(RfaStream));
      b.bytes(path.size());
      check(names.insert(path).second, "duplicate RFA stream");
      for (size_t off : {68, 72})
        if (auto id = word(row, off); id != none)
          stack.push_back({id, work.prefix});
      if (row[66] == 1)
        stack.push_back({word(row, 76), path + "/"});
      else {
        check(row[66] == 2 && word(row, 76) == none, "RFA directory type");
        auto size = length(row);
        result.push_back(
            {work.id, path, chain(word(row, 116), size, size < 4096)});
      }
    }
  }
};
Bytes unframe(View data) {
  Bytes result;
  result.reserve(data.size());
  while (!data.empty()) {
    auto n = std::min<size_t>(64896, data.size());
    result.insert(result.end(), data.begin(), data.begin() + n);
    data = data.subspan(n);
    if (!data.empty()) {
      check(data.size() >= 353 && data.front() == 0,
            "unsupported RFA page framing");
      data = data.subspan(353);
    }
  }
  return result;
}
Bytes inflate_member(View data, Budget &b, bool exact) {
  z_stream z{};
  check(data.size() <= UINT_MAX, "RFA compressed size");
  z.next_in = const_cast<Bytef *>(data.data());
  z.avail_in = static_cast<uInt>(data.size());
  check(inflateInit2(&z, 31) == Z_OK, "RFA gzip init");
  struct End {
    z_stream *stream;
    ~End() { inflateEnd(stream); }
  } end{&z};
  Bytes out;
  std::array<uint8_t, 32768> buf;
  for (;;) {
    z.next_out = buf.data();
    z.avail_out = static_cast<uInt>(buf.size());
    auto rc = inflate(&z, Z_NO_FLUSH);
    check(rc == Z_OK || rc == Z_STREAM_END, "RFA gzip validation failed");
    auto n = buf.size() - z.avail_out;
    b.bytes(n);
    out.insert(out.end(), buf.begin(), buf.begin() + n);
    if (rc == Z_STREAM_END)
      break;
  }
  check(!exact || !z.avail_in, "RFA extra compressed data");
  return out;
}
struct Schema {
  Cursor c;
  Budget &b;
  std::vector<RfaClass> &types;
  Id ref(unsigned depth) {
    Id id = c.u16();
    if (id & 0x8000) {
      id &= 0x7fff;
      check(id == types.size(), "RFA schema reference order");
      definition(depth + 1);
    }
    check(!id || (id >= 12 && id < types.size()), "RFA schema reference");
    return id ? id : none;
  }
  void field(RfaClass &type, Id parent, unsigned depth) {
    check(depth <= 128, "RFA field depth");
    b.take(1, sizeof(RfaField));
    auto index = static_cast<Id>(type.fields.size());
    auto &f = type.fields.emplace_back();
    f.parent = parent;
    f.name = c.text(c.u());
    f.code = c.u();
    if ((f.code & 0xf000) == 0x1000)
      f.extent = c.u();
    if (f.code == 14 || f.code == 0x100e || f.code == 0x500e)
      f.target = ref(depth);
    if (f.code == 0x100d || f.code == 0x500d) {
      field(type, index, depth + 1);
      if (type.fields[index].code == 0x100d &&
          type.fields[index + 1].code == 0x100e) {
        auto n = type.fields[index].extent;
        check(n > 0 && n <= c.left() / 2 + 1, "RFA nested extent");
        b.take(n - 1, sizeof(Id));
        for (Id j = 1; j < n; j++)
          type.fields[index + 1].extra_targets.push_back(ref(depth));
      }
    }
  }
  void definition(unsigned depth) {
    check(depth <= 128 && types.size() < 32768 && c.u16() == 0,
          "RFA class definition");
    b.take(1, sizeof(RfaClass));
    auto id = types.size();
    types.emplace_back();
    RfaClass t;
    t.name = c.text(c.u16());
    t.base = ref(depth);
    t.version = c.u();
    auto n = c.u();
    for (Id i = 0; i < n; i++)
      field(t, none, depth);
    auto count = c.u();
    b.take(count, 16);
    for (Id i = 0; i < count; i++)
      t.ids.push_back(c.get<std::array<uint8_t, 16>>());
    types[id] = std::move(t);
  }
  void parse() {
    types.resize(12);
    while (c.left() > 8)
      definition(0);
    check(c.get<uint64_t>() == 0 && !c.left(), "RFA class table terminator");
  }
};
struct Records {
  RfaData &out;
  Budget &b;
  const RfaClass &type(Id id) const {
    check(id >= 12 && id < out.classes.size(), "RFA class outside schema");
    return out.classes[id];
  }
  void expect(Id id, std::string_view name, Id version) const {
    auto &t = type(id);
    check(t.name == name && t.version == version,
          "unsupported RFA record class or version");
  }
  void table(Cursor c) {
    expect(c.u16(), "ElemTable", 9);
    auto n = c.u();
    b.take(n, sizeof(RfaElementRow));
    check(n <= c.left() / 28, "truncated RFA element table");
    out.elements.reserve(n);
    for (Id i = 0; i < n; i++) {
      auto &r = out.elements.emplace_back();
      r = {c.u(), c.u(), c.u(), c.u(), c.u(), c.u(), c.u()};
      check(i == 0 || r.id > out.elements[i - 1].id, "RFA element order");
    }
    n = c.u();
    b.take(n, sizeof(RfaElementRow));
    check(n <= c.left() / 24, "truncated RFA graveyard");
    out.graveyard.reserve(n);
    for (Id i = 0; i < n; i++) {
      Id id = c.u(), partition = c.u();
      out.graveyard.push_back(
          {id, c.u(), c.u(), c.u(), c.u(), partition, none});
    }
    check(c.u() == none, "RFA identifier source pointer");
    expect(c.u16(), "IdentifierSource", 1);
    c.u();     // IdentifierSource::m_last
    c.read(1); // ElemTable::m_bExpandAllOnLoad
    check(!c.left(), "extra RFA element table fields");
  }
  void history(View data, RfaGlobalRecord &global) {
    Cursor c{data};
    expect(c.u16(), "DocumentHistory", 12);
    check(c.u() == 1 && !c.u() && !c.u(), "unsupported RFA embedded history");
    RfaHistory h{};
    h.next_sequence = c.u();
    h.subsequence_deficit = c.u();
    h.creation = c.get<RfaGuid>();
    h.detach = c.get<RfaGuid>();
    h.upgrade = c.get<RfaGuid>();
    h.previous_upgrade = c.get<RfaGuid>();
    h.save_as = c.get<RfaGuid>();
    auto count = c.u();
    check(count <= c.left() / 4, "RFA upgrade version count");
    b.take(count, sizeof(Id));
    h.upgrade_versions.reserve(count);
    for (Id j = 0; j < count; j++)
      h.upgrade_versions.push_back(c.u());
    auto end = c.pos;
    auto n = c.u();
    check(n <= c.left() / 17, "RFA episode count");
    b.take(n, sizeof(RfaEpisode));
    h.episodes.reserve(n);
    for (Id j = 0; j < n; j++)
      h.episodes.push_back({c.get<RfaGuid>(), c.get<uint8_t>()});
    check(!c.left(), "trailing RFA history data");
    global.record.data.resize(end);
    out.history = std::move(h);
  }
  void increments(View data) {
    Cursor c{data};
    expect(c.u16(), "DocumentIncrementTable", 9);
    RfaIncrementTable table;
    auto string = [&]() {
      auto n = c.u();
      check(n <= c.left() / 2, "RFA increment string length");
      b.bytes(size_t(n) * 2);
      std::u16string v(n, u'\0');
      if (n)
        std::memcpy(v.data(), c.read(size_t(n) * 2).data(), size_t(n) * 2);
      return v;
    };
    for (auto *set : {&table.increments, &table.local}) {
      auto n = c.u();
      check(n <= c.left() / 85, "RFA increment count");
      b.take(n, sizeof(RfaIncrement));
      set->reserve(n);
      for (Id i = 0; i < n; i++) {
        auto &r = set->emplace_back();
        auto k = c.u();
        check(k <= c.left() / 8, "RFA increment versions");
        b.take(k, sizeof(RfaIncrement::Version));
        r.versions.reserve(k);
        for (Id j = 0; j < k; j++)
          r.versions.push_back({c.u(), c.u()});
        r.user = string();
        r.comment = string();
        r.greatest = c.u();
        r.total_episodes = c.u();
        r.timestamp = uint64_t(c.u()) << 32;
        r.timestamp |= c.u();
        r.major_version = c.u();
        r.elements = c.u();
        r.revisions = c.get<std::array<Id, 12>>();
        auto flag = c.get<uint8_t>();
        check(flag <= 1, "RFA increment overwrite flag");
        r.overwrite = flag != 0;
      }
    }
    auto n = c.u();
    check(n <= c.left() / 8, "RFA increment permutation");
    b.take(n, sizeof(RfaIncrementTable::Entry));
    table.permutation.reserve(n);
    for (Id j = 0; j < n; j++)
      table.permutation.push_back({c.u(), c.u()});
    check(!c.left(), "trailing RFA increment table");
    out.increment_table = std::move(table);
  }
  void global(Id stream, Bytes data) {
    check(data.size() >= 6 && data.size() < none &&
              word(data, data.size() - 4) == 0,
          "RFA global terminator");
    data.resize(data.size() - 4);
    const auto &name = out.streams[stream].path;
    if (name == "Global/ContentDocuments") {
      Cursor c{data};
      std::vector<RfaGlobalRecord> pending;
      std::set<RfaGuid> keys;
      for (;;) {
        expect(c.u16(), "ContentMarker", 1);
        auto ptr = c.u();
        if (!ptr) {
          check(c.u() == none && !c.left(), "RFA content terminator");
          break;
        }
        check(ptr == none, "RFA content pointer");
        expect(c.u16(), "ContentKey", 1);
        check(c.u() == none, "RFA content count");
        auto key = c.get<RfaGuid>();
        check(keys.insert(key).second, "duplicate RFA content key");
        auto length = c.u();
        auto start = static_cast<Id>(c.pos);
        auto v = c.read(length);
        expect(Cursor{v}.u16(), "ADocument", 2662);
        check(c.u() == length, "RFA content document footer");
        b.take(1, sizeof(RfaGlobalRecord));
        b.bytes(length);
        pending.push_back({stream,
                           start,
                           key,
                           {none, start, {}, Bytes(v.begin(), v.end()), 2}});
      }
      for (auto &r : pending)
        out.globals.push_back(std::move(r));
      return;
    }
    b.take(1, sizeof(RfaGlobalRecord));
    RfaGlobalRecord entry{stream, 0, {}, {none, 0, {}, std::move(data), none}};
    auto &raw = entry.record.data;
    auto tag = Cursor{raw}.u16();
    if (name == "Global/ElemTable")
      table({raw});
    else if (name == "Global/History")
      history(raw, entry);
    else if (name == "Global/DocumentIncrementTable")
      increments(raw);
    else if (name == "Global/PartitionTable")
      expect(tag, "PartitionTable", 9);
    else if (name == "Contents")
      expect(tag, "DocumentStorageIndexImpl", 29);
    else {
      expect(tag, "ADocument", 2662);
      entry.record.root_wire_id = 1;
    }
    out.globals.push_back(std::move(entry));
  }
  void header(RfaElement &e) {
    Cursor c{e.records[0].data};
    expect(c.u16(), "ElementHeader", 24);
    check(c.u() == 0, "unsupported RFA regeneration history");
    e.category = c.u();
    e.family = c.u();
    e.view = c.u();
    e.design_option = c.u();
    e.unplaced_owner = c.u();
    e.misc = c.u();
    e.view_rules = c.u();
    e.flags = c.u();
    e.class_id = c.u16();
    type(e.class_id);
    auto box = c.u();
    check(box == none || !box, "RFA outline pointer");
    if (box)
      expect(c.u16(), "Outline", 1);
    check(c.u() == none, "RFA parent list pointer");
    expect(c.u16(), "ElementParents", 12);
    if (box)
      e.outline = c.get<std::array<double, 6>>();
    for (size_t j = 0; j < 8; j++) {
      auto n = c.u();
      b.take(n, sizeof(Id));
      for (Id i = 0; i < n; i++)
        e.parents[j].push_back(j == 2 ? c.u16() : c.u());
    }
    e.has_nondeterministic_children = c.get<uint8_t>() != 0;
    check(!c.left(), "extra RFA element header fields");
  }
  void graphics(RfaElement &e) {
    Cursor c{e.records[2].data};
    auto id = c.u16();
    if (type(id).name == "SerializedDummy") {
      check(!c.left(), "RFA dummy payload");
      return;
    }
    expect(id, "GElement", 4);
    auto base = type(id).base;
    expect(base, "GRep", 5);
    base = type(base).base;
    expect(base, "GGroup", 1);
    expect(type(base).base, "GNode", 2);
    auto &g = e.geometry.emplace();
    check(c.u() == e.id, "RFA graphics element mismatch");
    c.read(12);
    auto n = c.u();
    b.take(n, sizeof(Id));
    for (Id j = 0; j < n; j++) {
      check(c.u() == j + 3, "unsupported RFA subnode reference");
      auto tag = c.u16();
      type(tag);
      g.children.push_back(tag);
    }
    g.bounds = c.get<std::array<double, 6>>();
    g.tight_bounds = c.get<std::array<double, 6>>();
    g.type = c.u();
    g.flags = c.u();
    g.consumed = c.pos;
    for (auto child : g.children) {
      const auto &t = type(child);
      if (t.name == "GInstance" && t.version == 6 && n == 1 &&
          c.left() == 144) {
        c.read(16);
        if (c.u() != none)
          return;
        auto info = c.u16();
        expect(info, "InstanceInfo", 2);
        expect(type(info).base, "InstInfoBase", 2);
        if (c.u() != 0)
          return;
        c.read(10);
        auto &x = g.instance.emplace();
        x.transform = c.get<std::array<double, 12>>();
        x.symbol = c.u();
        x.representation = c.u();
        c.u();
        g.consumed = c.pos;
        return;
      }
      bool line = t.name == "GLine" && t.version == 4;
      bool arc = t.name == "GArc" && t.version == 5;
      bool ellipse = t.name == "GEllipse" && t.version == 1;
      if (!line && !arc && !ellipse)
        return;
      expect(t.base, "GCurve", 3);
      b.take(1, sizeof(RfaCurve));
      auto &curve = g.curves.emplace_back();
      curve.tag = c.u();
      curve.command = c.u();
      curve.category = c.u();
      curve.flags = c.u();
      curve.parameters = c.get<std::array<double, 2>>();
      using Vec = std::array<double, 3>;
      if (line) {
        curve.kind = RfaCurve::Kind::line;
        curve.origin = c.get<Vec>();
        curve.direction = c.get<Vec>();
      } else if (arc) {
        curve.kind = RfaCurve::Kind::arc;
        curve.x_axis = c.get<Vec>();
        curve.y_axis = c.get<Vec>();
        curve.radii.fill(c.get<double>());
        curve.origin = c.get<Vec>();
        curve.filled = c.get<uint8_t>() != 0;
      } else {
        curve.kind = RfaCurve::Kind::ellipse;
        curve.origin = c.get<Vec>();
        curve.x_axis = c.get<Vec>();
        curve.y_axis = c.get<Vec>();
        curve.radii = c.get<std::array<double, 2>>();
      }
      g.consumed = c.pos;
    }
  }
  void partition(RfaPartition &p, Cursor c) {
    check(c.get<uint64_t>() == 9, "RFA partition profile");
    for (;;) {
      expect(c.u16(), "ContentMarker", 1);
      auto ptr = c.u();
      check(ptr == none || !ptr, "RFA content key");
      if (ptr)
        expect(c.u16(), "ContentKey", 1);
      auto n = c.u();
      if (n == none)
        break;
      check(bool(ptr) == !p.documents.empty(), "RFA content document order");
      b.take(1, sizeof(RfaDocument));
      auto &doc = p.documents.emplace_back();
      if (ptr)
        doc.content_key = c.get<std::array<uint8_t, 16>>();
      b.take(n, sizeof(RfaElement));
      doc.elements.resize(n);
      Id section = 101, ordinal = 0;
      bool spanning = false;
      Id length = 0, key = 0;
      RfaRecord record{};
      auto finish = [&]() {
        check(record.data.size() == length && section <= 103,
              "RFA record length");
        if (record.adler)
          check(adler32(1, record.data.data(), length) == *record.adler,
                "RFA record checksum");
        if (key == none) {
          check(!length && ordinal == n, "RFA record count");
          ordinal = 0;
          ++section;
          return;
        }
        check(ordinal < n && length >= 2, "RFA element ordinal");
        auto &e = doc.elements[ordinal++];
        if (section == 101)
          e.id = key;
        check(e.id == key, "RFA mismatched record ID");
        e.records[section - 101] = std::move(record);
        if (section == 101)
          header(e);
        else if (section == 102)
          check(Cursor{e.records[1].data}.u16() == e.class_id,
                "RFA body class mismatch");
        else
          graphics(e);
      };
      for (;;) {
        auto off = c.pos;
        expect(c.u16(), "SegmentMarker", 1);
        Id flags = c.u(), count = c.u(), size = c.u(), unpacked = c.u();
        if (!flags) {
          check(!count && !size && !unpacked && !spanning && section == 104,
                "RFA unfinished section");
          break;
        }
        check(section <= 103 && flags >= 4 && flags <= 7 && size >= 8 &&
                  c.get<uint64_t>() == section,
              "RFA segment header");
        b.take(1, sizeof(RfaSegment));
        auto segment = static_cast<Id>(p.segments.size());
        p.segments.push_back({off, flags, count, size, unpacked, section});
        auto raw = inflate_member(c.read(size - 8), b, true);
        expect(c.u16(), "SegmentCheckback", 1);
        check(c.u() == size, "RFA segment checkback");
        Cursor r{raw};
        check(spanning == bool(flags & 1), "RFA continuation order");
        if (spanning) {
          check(!count && unpacked <= length - record.data.size(),
                "RFA continuation length");
          auto piece = r.read(unpacked);
          record.data.insert(record.data.end(), piece.begin(), piece.end());
          if (flags == 5) {
            check(r.u() == length, "RFA split record footer");
            spanning = false;
            finish();
          }
        } else {
          check(count <= n + 1 && (flags == 4 || count == 1),
                "RFA segment count");
          uint64_t total = 0;
          for (Id j = 0; j < count; j++) {
            record = {};
            record.segment = segment;
            check(r.pos < none, "RFA segment offset");
            record.offset = static_cast<Id>(r.pos);
            key = r.u();
            if (section != 101)
              record.adler = r.u();
            length = r.u();
            auto piece = r.read(flags == 6 ? unpacked : length);
            total += piece.size();
            check(piece.size() <= length, "RFA split record length");
            record.data.assign(piece.begin(), piece.end());
            if (flags == 6)
              spanning = true;
            else {
              check(r.u() == length, "RFA record footer");
              finish();
            }
          }
          check(total == unpacked, "RFA segment decoded length");
        }
        check(!r.left(), "RFA trailing segment bytes");
      }
      b.take(n, sizeof(Id));
      doc.by_id.reserve(n);
      for (Id id = 0; id < n; id++)
        doc.by_id.push_back(id);
      std::sort(doc.by_id.begin(), doc.by_id.end(), [&](Id a, Id b) {
        return doc.elements[a].id < doc.elements[b].id;
      });
      expect(c.u16(), "SignatureMarker", 1);
      c.read(c.u());
      c.read(size_t(c.u()) * 2);
    }
    check(!p.documents.empty(), "empty RFA partition");
  }
};
void catalog(RfaData &f, View data, Budget &budget) {
  RcpXmlOptions limits;
  limits.max_bytes = std::min(limits.max_bytes, budget.remaining);
  limits.max_nodes =
      static_cast<Id>(std::min<uint64_t>(limits.max_nodes, budget.objects));
  limits.max_attributes = std::min(limits.max_attributes, limits.max_nodes);
  limits.max_text_bytes = std::min(limits.max_text_bytes, budget.remaining);
  f.part_atom.emplace(data, limits);
  auto &xml = *f.part_atom;
  auto nodes = xml.nodes();
  check(nodes[xml.root()].name == "entry", "RFA PartAtom root");
  for (Id i = 0; i < nodes.size(); i++) {
    const auto &x = nodes[i];
    if (x.kind != RcpXmlNodeKind::element || x.parent == none)
      continue;
    const auto &owner = nodes[x.parent].name;
    if (x.name == "title" && x.parent == xml.root())
      f.title = xml.text_content(i);
    else if (x.name == "term" && owner == "category")
      f.categories.push_back(xml.text_content(i));
    else if (x.name == "A:product-version" && owner == "A:design-file")
      f.product_version = xml.text_content(i);
    else if ((owner == "A:group" || owner == "A:part") && x.name != "A:title" &&
             x.name != "title") {
      budget.take(1, sizeof(RfaParameter));
      auto attr = [&](std::string_view key) {
        return std::string(xml.attribute(i, key).value_or(""));
      };
      f.parameters.push_back({i, x.parent, x.name, attr("displayName"),
                              attr("type"), attr("typeOfParameter"),
                              attr("units"), xml.text_content(i)});
    }
  }
}
} // namespace
RfaData::RfaData(const std::filesystem::path &path, const Options &options) {
  auto size = std::filesystem::file_size(path);
  check(size > 0 && size <= options.max_decoded_chunk && size <= SIZE_MAX &&
            size <= INT64_MAX,
        "RFA input size limit");
  Budget b{options.max_objects, options.max_decoded_chunk};
  {
    Bytes file(static_cast<size_t>(size));
    std::ifstream in(path, std::ios::binary);
    check(bool(in.read(reinterpret_cast<char *>(file.data()),
                       static_cast<std::streamsize>(file.size()))),
          "RFA input read");
    Compound compound(file, b, streams);
  }
  auto find = [&](std::string_view name) -> View {
    for (auto &s : streams)
      if (s.path == name)
        return s.bytes;
    throw Error("missing RFA stream: " + std::string(name));
  };
  catalog(*this, find("PartAtom"), b);
  if (product_version != "2023") {
    diagnostics.push_back(
        "unverified RFA product version; only catalog and streams available");
    return;
  }
  try {
    auto framed = unframe(find("Formats/Latest"));
    auto raw = inflate_member(framed, b, false);
    Schema{{raw}, b, classes}.parse();
  } catch (const Error &e) {
    classes.clear();
    diagnostics.push_back(e.what());
    return;
  }
  Records rec{*this, b};
  for (Id i = 0; i < streams.size(); i++) {
    const auto &s = streams[i];
    const auto &name = s.path;
    try {
      if (name == "Contents") {
        auto data = View(s.bytes);
        check(data.size() > 91 && word(data, 0) == 0x05221962 &&
                  word(data, 4) == 26 && word(data, 83) == word(data, 0) &&
                  word(data, 87) == 25,
              "unsupported RFA storage index profile");
        rec.global(i, inflate_member(data.subspan(91), b, false));
        continue;
      }
      uint64_t version;
      if (name == "Global/Latest")
        version = 5;
      else if (name == "Global/ElemTable" || name == "Global/PartitionTable")
        version = 0;
      else if (name == "Global/History" ||
               name == "Global/DocumentIncrementTable" ||
               name == "Global/ContentDocuments")
        version = 1;
      else
        continue;
      auto framed = unframe(s.bytes);
      Cursor c{framed};
      check(c.get<uint64_t>() == version, "RFA global profile");
      rec.global(i, inflate_member(c.data.subspan(c.pos), b, false));
    } catch (const Error &e) {
      if (name == "Global/ElemTable") {
        elements.clear();
        graveyard.clear();
      }
      diagnostics.push_back(name + ": " + e.what());
    }
  }
  if (std::none_of(streams.begin(), streams.end(),
                   [](auto &s) { return s.path == "Global/ElemTable"; }))
    diagnostics.push_back("missing RFA stream: Global/ElemTable");
  for (Id i = 0; i < streams.size(); i++)
    if (streams[i].path.starts_with("Partitions/")) {
      try {
        RfaPartition p;
        p.stream = i;
        auto framed = unframe(streams[i].bytes);
        rec.partition(p, {framed});
        partitions.push_back(std::move(p));
      } catch (const Error &e) {
        diagnostics.push_back(streams[i].path + ": " + e.what());
      }
    }
  if (partitions.empty())
    diagnostics.push_back("RFA has no decoded partitions");
}
namespace {
struct GraphReader {
  const RfaData &f;
  Cursor c;
  Budget &budget;
  RfaGraph g;
  std::map<Id, Id> ids;
  const RfaClass &type(Id id) const {
    check(id >= 12 && id < f.classes.size(), "invalid RFA graph class");
    return f.classes[id];
  }
  Id at() const {
    check(c.pos < none, "RFA graph offset limit");
    return static_cast<Id>(c.pos);
  }
  void add(Id id, Id tag) {
    type(tag);
    budget.take(1, sizeof(RfaObject));
    check(g.objects.size() < none, "RFA graph object limit");
    if (id != none)
      ids.emplace(id, static_cast<Id>(g.objects.size()));
    g.objects.push_back({tag, id, 0, 0, 0, 0});
  }
  Id slots(size_t count) {
    budget.take(count, sizeof(RfaValue));
    auto i = g.values.size();
    check(count < none - i, "RFA value index limit");
    g.values.resize(i + count);
    return static_cast<Id>(i);
  }
  void fields(Id cls, Id parent, Id &first, Id &n, unsigned depth) {
    check(cls != none && depth <= 128, "invalid RFA inline class or depth");
    std::array<Id, 128> lineage;
    size_t size = 0;
    uint64_t total = 0;
    for (Id t = cls; t != none; t = type(t).base) {
      check(size < lineage.size(), "RFA class inheritance depth");
      lineage[size++] = t;
      for (auto &field : type(t).fields)
        total += field.parent == none;
    }
    check(total < none, "RFA field count");
    n = static_cast<Id>(total);
    first = slots(n);
    auto slot = first;
    while (size) {
      auto tag = lineage[--size];
      auto &schema = type(tag);
      for (Id j = 0; j < schema.fields.size(); j++)
        if (schema.fields[j].parent == none)
          field(tag, j, parent, slot++, false, depth);
    }
  }
  void field(Id tag, Id index, Id parent, Id slot, bool item, unsigned depth) {
    check(depth <= 128, "RFA array depth");
    auto &schema = type(tag);
    check(index < schema.fields.size(), "missing RFA field");
    const auto &def = schema.fields[index];
    const auto code = def.code;
    check(code <= 0xffff || code == 0x40004, "unsupported RFA field modifier");
    const auto wire = code & 0xfff, form = code & 0xf000;
    check((wire == 8 && form == 0x6000) ||
              (wire != 8 &&
               (form == 0x1000 || form == 0x5000 || (!form && wire != 13))),
          "unknown RFA field shape");
    Id count = item             ? 1
               : form == 0x5000 ? c.u()
               : form == 0x1000 ? def.extent
                                : 1;
    RfaValue v{};
    v.schema = tag;
    v.field = index;
    v.parent = parent;
    v.offset = at();
    v.count = count;
    using K = RfaValue::Kind;
    auto next = [&]() {
      check(index + 1 < schema.fields.size() &&
                schema.fields[index + 1].parent == index,
            "RFA missing array descriptor");
      return index + 1;
    };
    if (wire == 13 ||
        (!item && (form == 0x1000 || form == 0x5000) && wire >= 14)) {
      v.kind = K::array;
      if (wire == 13) {
        const auto &nested = schema.fields[next()];
        for (auto id : nested.extra_targets)
          check(id == nested.target, "heterogeneous RFA inline array");
      }
      v.first = slots(count);
      for (Id j = 0; j < count; j++) {
        if (wire == 13)
          field(tag, next(), slot, v.first + j, false, depth + 1);
        else
          field(tag, index, slot, v.first + j, true, depth + 1);
      }
    } else if (wire == 14) {
      v.kind = K::inline_class;
      fields(def.target, slot, v.first, v.count, depth + 1);
    } else if (wire == 8) {
      v.kind = K::utf16;
      v.count = c.u();
      v.offset = at();
      check(v.count <= c.left() / 2, "truncated RFA string");
      c.read(size_t(v.count) * 2);
    } else if (wire == 0x10e || wire == 0x20e || wire == 0x30e ||
               wire == 0x40e) {
      v.kind = K::reference;
      v.wire_reference = c.u();
      if (wire != 0x30e && v.wire_reference > 1 &&
          !ids.contains(v.wire_reference)) {
        v.target = static_cast<Id>(g.objects.size());
        add(v.wire_reference, c.u16());
      }
    } else {
      constexpr unsigned widths[] = {0, 1, 1, 2, 4, 4, 4, 8, 0, 16, 2};
      check(wire < std::size(widths) && widths[wire] &&
                count <= c.left() / widths[wire],
            "unsupported RFA primitive or size");
      c.read(size_t(count) * widths[wire]);
    }
    v.end = at();
    g.values[slot] = v;
  }
  RfaGraph parse(Id root) {
    check(root == 1 || root == 2 || root == none, "invalid RFA graph root");
    add(root, c.u16());
    for (Id i = 0; i < g.objects.size(); i++) {
      auto obj = g.objects[i];
      obj.offset = at();
      fields(obj.class_id, none, obj.first, obj.count, 0);
      obj.end = at();
      g.objects[i] = obj;
    }
    check(!c.left(), "extra RFA graph data");
    for (auto &v : g.values) {
      if (v.kind != RfaValue::Kind::reference || v.target != none ||
          !v.wire_reference || (v.wire_reference == 1 && root != 1))
        continue;
      auto it = ids.find(v.wire_reference);
      check(it != ids.end(), "unknown RFA record reference");
      v.target = it->second;
    }
    return std::move(g);
  }
};
RfaGraph read_record_graph(const RfaData &f, const RfaRecord &record,
                           Budget &budget) {
  if (record.data.size() > budget.remaining)
    throw LimitError("RFA graph size limit");
  return GraphReader{f, {record.data}, budget, {}, {}}.parse(
      record.root_wire_id);
}
} // namespace
RfaGraph rfa_graph(const RfaData &f, const RfaRecord &record,
                   const Options &options) {
  Budget budget{options.max_objects, options.max_decoded_chunk};
  return read_record_graph(f, record, budget);
}
std::span<const uint8_t> RfaGraph::bytes(const RfaRecord &record,
                                         Id index) const {
  const auto &v = values.at(index);
  check(v.offset <= v.end && v.end <= record.data.size(),
        "RFA value outside record");
  return View(record.data).subspan(v.offset, v.end - v.offset);
}
namespace {
template <class Result> struct Projection {
  const RfaData &f;
  const RfaRecord &record;
  Result result;
  Budget b;
  const RfaValue &value(const RfaObject &o, std::string_view name) const {
    for (Id i = o.first; i < o.first + o.count; i++) {
      const auto &v = result.graph.values[i];
      if (f.classes[v.schema].fields[v.field].name == name)
        return v;
    }
    throw Error("missing RFA schema field: " + std::string(name));
  }
  template <class T> T raw(const RfaValue &v) const {
    check(v.end - v.offset == sizeof(T), "RFA field width");
    return Cursor{record.data, v.offset}.get<T>();
  }
  template <class T = Id>
  T get(const RfaObject &o, std::string_view name) const {
    return raw<T>(value(o, name));
  }
  Id target(const RfaValue &v) const {
    check(v.kind == RfaValue::Kind::reference, "RFA field reference");
    return v.target;
  }
  Id ref(const RfaObject &o, std::string_view name) const {
    return target(value(o, name));
  }
  const RfaValue &child(const RfaValue &a, Id i) const {
    check(a.kind == RfaValue::Kind::array && i < a.count, "RFA field array");
    return result.graph.values[a.first + i];
  }
  std::array<Id, 2> pair(const RfaObject &o, std::string_view name) const {
    auto &a = value(o, name);
    check(a.count == 2, "RFA edge side count");
    return {target(child(a, 0)), target(child(a, 1))};
  }
  std::vector<Id> links(const RfaObject &o, std::string_view name) {
    const auto &a = value(o, name);
    check(a.kind == RfaValue::Kind::array, "RFA reference array");
    b.take(a.count, sizeof(Id));
    std::vector<Id> ids;
    ids.reserve(a.count);
    for (Id i = 0; i < a.count; i++)
      ids.push_back(target(child(a, i)));
    return ids;
  }
  void read_graph() { result.graph = read_record_graph(f, record, b); }
  using K = RfaValue::Kind;
  const RfaClass &cls(const RfaObject &o) const {
    return f.classes.at(o.class_id);
  }
  const RfaObject &object(Id id) const {
    check(id < result.graph.objects.size(), "invalid RFA property object");
    return result.graph.objects[id];
  }
  RfaObject nested(const RfaValue &v) const {
    check(v.kind == K::inline_class, "expected inline RFA property");
    auto tag = f.classes.at(v.schema).fields.at(v.field).target;
    return {tag, none, v.first, v.count, v.offset, v.end};
  }
  std::u16string text(const RfaObject &o, std::string_view name) {
    auto &v = value(o, name);
    check(v.kind == K::utf16, "expected RFA property string");
    b.bytes(v.end - v.offset);
    std::u16string s(v.count, u'\0');
    if (v.count)
      std::memcpy(s.data(), record.data.data() + v.offset, v.end - v.offset);
    return s;
  }
  std::u16string type_id(const RfaObject &o, std::string_view name) {
    return text(nested(value(o, name)), "m_typeId");
  }
  bool bit(const RfaObject &o, std::string_view name) const {
    return get<uint8_t>(o, name) != 0;
  }
  template <class T> T &push(std::vector<T> &v) {
    b.take(1, sizeof(T));
    return v.emplace_back();
  }
  template <class Fn>
  void each(const RfaObject &o, std::string_view name, Fn fn) const {
    auto &v = value(o, name);
    check(v.kind == K::array, "expected RFA property array");
    for (Id i = 0; i < v.count; i++)
      fn(nested(child(v, i)), i);
  }
};
struct PropertyReader : Projection<RfaProperties> {
  std::vector<Id> ids(const RfaObject &o, std::string_view name) {
    auto &v = value(o, name);
    check(v.kind == K::array, "expected RFA property IDs");
    b.take(v.count, sizeof(Id));
    std::vector<Id> a;
    a.reserve(v.count);
    for (Id i = 0; i < v.count; i++)
      a.push_back(raw<Id>(child(v, i)));
    return a;
  }
  void group(Id id, const RfaObject &o, Id index = none) {
    auto &g = push(result.groups);
    g.object = id;
    g.type_index = index;
    each(o, "m_params", [&](const RfaObject &item, Id) {
      auto &v = push(g.values);
      v.parameter = get(item, "m_paramId");
      v.element = get(item, "m_elemId");
      v.expression = ref(item, "m_oExpression");
      if (v.expression != none) {
        auto &expr = object(v.expression);
        if (cls(expr).name == "ParameterExpression")
          v.expression_parameter = get(expr, "m_paramId");
      }
      v.number = get<double>(item, "m_value");
      v.integer = get<int32_t>(item, "m_int");
      v.text = text(item, "m_str");
      v.instance = bit(item, "m_instance");
      v.reporting = bit(item, "m_reporting");
    });
  }
  void definition(const RfaObject &root) {
    auto id = ref(root, "m_pParamDef");
    if (id == none)
      return;
    auto &o = object(id);
    auto &p = result.definition.emplace();
    p.object = id;
    p.parameter = get(o, "m_paramElemId");
    p.group = get(o, "m_groupElemId");
    p.caption = text(o, "m_caption");
    p.description = text(root, "m_description");
    p.dynamic_group = text(o, "m_dynamicGroupName");
    p.type_id = type_id(o, "m_typeId");
    p.variable = bit(o, "m_allowVaryBetweenGroups");
    p.read_only = bit(o, "m_readOnly");
    p.visible = bit(o, "m_userVisible");
    p.instance =
        cls(root).name == "ParamElemFamily" && bit(root, "m_instanceParam");
    p.material = cls(o).name == "ParamDefMaterialBrowse";
    if (cls(o).name == "ParamDefValue") {
      p.spec_id = type_id(o, "m_specTypeId");
      p.restriction = get(o, "m_restriction");
      p.boundless = bit(o, "m_boundless");
    }
  }
  void family(const RfaObject &o) {
    auto &v = result.family.emplace();
    v.name = text(o, "m_name");
    v.document_guid = get<RfaGuid>(o, "m_famDocGUID");
    v.dependencies = links(o, "m_fsdos");
    v.category = get(o, "m_categoryId");
    v.surrogate = get(o, "m_surrogateId");
    auto types = ref(o, "m_pFamilyTypes");
    if (types != none)
      v.active_type = get(object(types), "m_idx");
    auto doc = ref(o, "m_oFamDoc");
    if (doc == none)
      return;
    auto &d = object(doc);
    check(cls(d).name == "FamilyDocument", "RFA family document type");
    v.content_key = get<RfaGuid>(d, "m_contentDocGUID");
    each(d, "m_big2SmallMap2", [&](const RfaObject &item, Id) {
      push(v.mappings) = {get(item, "first"), get(item, "second")};
    });
    v.core_ids = ids(d, "m_coreIds");
  }
  void material(Id id) {
    auto &o = object(id);
    check(cls(o).name == "Material", "RFA material type");
    auto &m = result.material.emplace();
    m.object = id;
    m.name = text(o, "m_name");
    m.color = get(o, "m_color");
    m.transparency = get<float>(o, "m_transparency");
    m.smoothness = get<float>(o, "m_smoothness");
    m.shininess = get(o, "m_shininess");
    m.glow = bit(o, "m_glow");
    m.use_render_appearance = bit(o, "m_bUseRenderAppearance");
    m.appearance = get(o, "m_appearanceAssetId");
    m.structural_set = get(o, "m_structuralPropertySetId");
    m.physical = ref(o, "m_oStructuralPropertySet");
    m.physical_new = ref(o, "m_oStructuralPropertySetNew");
    m.material_class = text(o, "m_sMaterialClass");
    m.category = text(o, "m_sCategory");
    m.keywords = text(o, "m_keywords");
    m.legacy_library = text(o, "m_accuRenderLib");
    m.legacy_name = text(o, "m_accuRenderName");
    m.cut = {get(o, "m_cutPatternId"), get(o, "m_cutPatternColor")};
    m.cut_background = {get(o, "m_cutBackgroundPatternId"),
                        get(o, "m_cutBackgroundPatternColor")};
    m.surface = {get(o, "m_surfacePatternId"), get(o, "m_surfacePatternColor")};
    m.surface_background = {get(o, "m_surfaceBackgroundPatternId"),
                            get(o, "m_surfaceBackgroundPatternColor")};
    auto map = nested(value(o, "m_assetMap"));
    auto keys = [&](std::string_view name, auto &list) {
      each(map, name, [&](const RfaObject &item, Id) {
        push(list) = {get<RfaGuid>(item, "first"), get(item, "second")};
      });
    };
    keys("m_ownedAssetIndexMap", m.owned_indices);
    keys("m_sharedAssetIdMap", m.shared_ids);
    m.owned_objects = links(map, "m_ownedAssets");
    asset(id, nested(value(o, "m_asset")));
  }
  void asset(Id id, const RfaObject &o) {
    check(cls(o).name == "Asset", "invalid RFA asset");
    auto &a = push(result.assets);
    a.object = id;
    a.offset = o.offset;
    a.name = text(o, "m_sName");
    a.library = text(o, "m_sLibrary");
    a.scene = text(o, "m_sScene");
    a.type = get(o, "m_eAssetType");
    a.image = ref(o, "m_oImage");
    a.child = ref(o, "m_aChild");
    a.connected = links(o, "m_aConnected");
    a.properties = links(o, "m_aAProperties");
  }
  void property(Id id, const RfaObject &o) {
    auto &p = push(result.properties);
    p.object = id;
    p.name = text(o, "m_sName");
    p.child = ref(o, "m_aChild");
    p.connected = links(o, "m_aConnected");
    const auto &name = cls(o).name;
    if (name == "APropertyString")
      p.value = text(o, "m_value");
    else if (name == "APropertyInteger" || name == "APropertyEnum")
      p.value = get<int32_t>(o, "m_value");
    else if (name == "APropertyBoolean")
      p.value = bit(o, "m_value");
    else if (name == "APropertyReference")
      p.value = ref(o, "m_value");
    else if (name == "APropertyDistance") {
      p.unit = type_id(o, "m_unitTypeId");
      p.value = get<double>(o, "m_value");
    } else if (name == "APropertyDouble1" || name == "APropertyTime")
      p.value = get<double>(o, "m_value");
    else if (name == "APropertyFloat")
      p.value = get<float>(o, "m_value");
    else if (name == "APropertyDouble2" || name == "APropertyDouble3" ||
             name == "APropertyDouble4" || name == "APropertyDouble44") {
      auto &v = value(o, "m_value");
      check(v.count <= 16 && v.end - v.offset == v.count * sizeof(double),
            "invalid RFA property vector");
      b.take(v.count, sizeof(double));
      std::vector<double> a(v.count);
      if (v.count)
        std::memcpy(a.data(), record.data.data() + v.offset, v.end - v.offset);
      p.value = std::move(a);
    } else
      push(result.unprojected_properties) = id;
  }
  void physical(Id id, const RfaObject &o) {
    auto &v = push(result.physical);
    v.object = id;
    v.grade = text(o, "m_grade");
    v.name = text(o, "m_name");
    v.species = text(o, "m_species");
    v.subclass = text(o, "m_subClass");
    v.bending = get<double>(o, "m_bending");
    v.bending_reinforcement = get<double>(o, "m_bendingReinforcement");
    v.compression_parallel = get<double>(o, "m_compressionParallel");
    v.compression_perpendicular = get<double>(o, "m_compressionPerpendicular");
    v.concrete_compression = get<double>(o, "m_concreteCompression");
    v.minimum_tensile_strength = get<double>(o, "m_minimumTensileStrength");
    v.minimum_yield_stress = get<double>(o, "m_minimumYieldStress");
    v.reduction_factor = get<double>(o, "m_reductionFactor");
    v.resistance_calc_strength = get<double>(o, "m_resistanceCalcStrength");
    v.shear_parallel = get<double>(o, "m_shearParallel");
    v.shear_perpendicular = get<double>(o, "m_shearPerpendicular");
    v.shear_reinforcement = get<double>(o, "m_shearReinforcement");
    v.shear_strength_reduction = get<double>(o, "m_shearStrengthReduction");
    v.unit_weight = get<double>(o, "m_unitWeight");
    using Vec = std::array<double, 3>;
    v.poisson_modulus = get<Vec>(o, "m_poissonModulus");
    v.shear_modulus = get<Vec>(o, "m_shearModulus");
    v.thermal_expansion = get<Vec>(o, "m_thermalExpansionCoefficient");
    v.young_modulus = get<Vec>(o, "m_youngModulus");
    v.behavior = get(o, "m_behavior2");
    v.material_type = get(o, "m_structuralMaterialType");
    v.lightweight = bit(o, "m_lightweight");
    v.thermally_treated = bit(o, "m_thermallyTreated");
  }
  void view(const RfaObject &o) {
    auto &v = result.view.emplace();
    v.name = text(o, "m_viewName");
    v.description = text(o, "m_viewDescription");
    v.custom_scale = text(o, "m_strCustomScaleName");
    using Vec = std::array<double, 3>;
    v.origin = get<Vec>(o, "m_origin");
    v.horizontal = get<Vec>(o, "m_horzDir");
    v.vertical = get<Vec>(o, "m_vertDir");
    v.direction = get<Vec>(o, "m_viewDir");
    v.scale = get<double>(o, "m_scale");
    v.drawing = get(o, "m_dbDrawingId");
    v.type = get(o, "m_dbViewTypeId");
    v.extent = get(o, "m_extentElemId");
    v.primary = get(o, "m_primaryViewId");
    v.viewer = get(o, "m_viewerId");
    v.view_template = get(o, "m_viewTemplateId");
    v.default_template = get(o, "m_defaultTemplateId");
    v.viewport = get(o, "m_sheetViewportElemId");
    v.model_display = get(o, "m_modelDisplayMode");
    v.parts_visibility = get(o, "m_partsVisibility");
    v.back_clipping = get(o, "m_backClipping");
    v.light_scheme = get(o, "m_lightSchemeId");
    v.is_template = bit(o, "m_isTemplate");
    v.named = bit(o, "m_named");
    v.dependent = ids(o, "m_dependentViewIds");
    v.hidden = ids(o, "m_explicitlyHiddenElements");
    v.draw_filters = links(o, "m_oaDrawFilters");
    v.display = ref(o, "m_pViewDisplayMgr");
    v.filter_overrides = ref(o, "m_oFilterOverrides");
    v.graphic_overrides = ref(o, "m_oGraphicOverrides");
    v.hidden_settings = ref(o, "m_oHiddenElementsViewSettings");
    if (v.display == none)
      return;
    auto &mgr = object(v.display);
    check(cls(mgr).name == "ViewDisplayMgr",
          "invalid RFA view display manager");
    auto &d = result.display.emplace();
    d.object = v.display;
    d.raytrace = ref(mgr, "m_oRaytraceSettings");
    d.static_render = ref(mgr, "m_oStaticRRTRenderSettings");
    d.watercolor = get(mgr, "m_waterColorType");
    d.hidden_line = bit(mgr, "m_hlr");
    d.lighting = bit(mgr, "m_lighting");
    d.use_gdi = bit(mgr, "m_useGDI");
    auto sh = nested(value(mgr, "m_shadows"));
    d.ambient_shadows = bit(sh, "m_ambientShadows");
    d.cast_shadows = bit(sh, "m_castShadows");
    auto bg = nested(value(mgr, "m_background"));
    d.image_path = text(bg, "m_imagePath");
    d.offsets = get<std::array<double, 2>>(bg, "m_bkImageOffsets");
    d.scales = get<std::array<double, 2>>(bg, "m_bkImageScales");
    d.background = get(bg, "m_backgroundColor");
    d.ground = get(bg, "m_groundColor");
    d.sky = get(bg, "m_skyColor");
    d.image_flags = get(bg, "m_imageFlags");
    d.background_type = get(bg, "m_type");
    auto fog = nested(value(mgr, "m_fog"));
    d.fog_color = get(fog, "m_color");
    d.fog_density = get(fog, "m_density");
    d.fog_start = get(fog, "m_start");
    d.fog_end = get(fog, "m_end");
    d.fog_enabled = bit(fog, "m_enable");
    auto model = nested(value(mgr, "m_model"));
    d.edges = get(model, "m_edges");
    d.hidden_lines = get(model, "m_showHiddenLinesVal");
    d.silhouette_style = get(model, "m_silhouetteEdgesGStyleId");
    d.surfaces = get(model, "m_surfaces");
    d.transparency = get(model, "m_transparency");
    d.silhouettes = bit(model, "m_enableSilhouettes");
    d.surface_patterns = bit(model, "m_bShowSurfacePatterns");
    d.smooth_edges = bit(model, "m_smoothEdges");
    auto sketch = nested(value(mgr, "m_sketchyLines"));
    d.extension = get(sketch, "m_extension");
    d.jitter = get(sketch, "m_jitter");
    d.sketchy = bit(sketch, "m_enableSketchyLines");
    auto ex = nested(value(mgr, "m_exposure"));
    d.burn = get<double>(ex, "m_burnHighlights");
    d.crush = get<double>(ex, "m_crushBlacks");
    d.gamma = get<double>(ex, "m_gamma");
    d.exposure = get<double>(ex, "m_exposureDouble");
    d.physical_scale = get<double>(ex, "m_physicalScale");
    d.saturation = get<double>(ex, "m_saturation");
    d.vignetting = get<double>(ex, "m_vignetting");
    d.white_point = get<double>(ex, "m_whitePoint");
    d.rpc_appearance = get(ex, "m_RPCAppearance");
    d.exposure_type = get(ex, "m_type");
    auto lights = nested(value(mgr, "m_lights"));
    d.ambient = get(lights, "m_ambientLightIntensity");
    d.shadow = get(lights, "m_shadowIntensity");
    d.sun_settings = get(lights, "m_sunAndShadowSettingsId");
    d.sunlight = get(lights, "m_sunlightIntensity");
  }
  void render(Id id, const RfaObject &o) {
    auto &s = push(result.render_settings);
    s.object = id;
    s.light_scheme = ref(o, "m_oLightScheme");
    s.visibility_distance = get<float>(o, "m_fVisibilityDistance");
    s.resolution = get(o, "m_iResolution");
    s.page_width = get(o, "m_iPrintPageWidth");
    s.quality = get(o, "m_eQuality");
    s.lighting = get(o, "m_eLighting");
    s.background = get(o, "m_eBackground");
    s.color = get(o, "m_clrBackground");
    s.screen_resolution = bit(o, "m_screenResolution");
    auto bg = nested(value(o, "m_BkIamgeSettings"));
    s.image = text(bg, "m_ImageFileName");
    s.offset_width = get<double>(bg, "m_OffsetWidth");
    s.offset_height = get<double>(bg, "m_OffsetHeight");
    s.fit = get(bg, "m_FitType");
    auto add_asset = [&](std::string_view key) {
      auto &v = value(o, key);
      asset(id, nested(v));
      return static_cast<Id>(result.assets.size() - 1);
    };
    s.environment_asset = add_asset("m_oEnvironmentAssets");
    s.quality_asset = add_asset("m_customQualityAsset");
    s.exposure_asset = add_asset("m_oExposureAssets");
  }
  void project(Id entity) {
    auto &o = object(0);
    auto &root = cls(o).name;
    auto &r = result;
    check(derived(o, "Element"), "RFA body is not an element");
    r.element = get(o, "m_id");
    check(r.element == entity, "RFA element body ID mismatch");
    r.owner_family = get(o, "m_famId");
    r.level = get(o, "m_assocLevelId");
    std::array<Id, 4> direct = {
        ref(o, "m_pParamValueSetDouble"), ref(o, "m_pParamValueSetInt"),
        ref(o, "m_pParamValueSetAString"), ref(o, "m_pParamValueSetElementId")};
    if (root == "Family")
      family(o);
    else if (root == "FamilySymbol") {
      r.symbol_family = get(o, "m_familyId");
      each(o, "m_geomTag2MaterialId", [&](const RfaObject &item, Id) {
        push(r.tag_materials) = {get(item, "first"), get(item, "second")};
      });
    } else if (root == "FamilyInstance")
      r.symbol = get(o, "m_masterSymbolId");
    else if (root == "GStyleElem") {
      auto id = ref(o, "m_pGStyle");
      if (id != none) {
        auto &style = object(id);
        check(cls(style).name == "GStyle", "RFA graphics style type");
        r.style = RfaStyle{
            get(o, "m_categoryId"),         get(o, "m_ownerId"),
            get(o, "m_gstyleType"),         get(style, "m_penNumber"),
            get(style, "m_color"),          get(style, "m_linePatternId"),
            get(style, "m_materialElemId"), bit(style, "m_isScreenSized")};
      }
    } else if (root == "CategoryElem") {
      auto id = ref(o, "m_pCategory");
      if (id != none) {
        auto &cat = object(id);
        check(cls(cat).name == "Category", "RFA category type");
        r.category = RfaCategory{text(cat, "m_name"),
                                 get(o, "m_ownerId"),
                                 get(cat, "m_parentCategoryId"),
                                 get(cat, "m_categoryType"),
                                 get(cat, "m_flags"),
                                 ids(o, "m_gstyleIds")};
      }
    } else if (root == "MaterialElem" || root == "AppearanceAssetElem") {
      r.thumbnail = ref(o, "m_pThumbnail");
      each(o, "m_materialPathMap", [&](const RfaObject &item, Id) {
        auto pair = nested(value(item, "second"));
        push(r.material_paths) = {get<int32_t>(item, "first"),
                                  text(pair, "first"),
                                  get<int32_t>(pair, "second")};
      });
      if (root == "MaterialElem") {
        auto id = ref(o, "m_pMaterial");
        if (id != none)
          material(id);
      } else {
        auto id = ref(o, "m_pAppearanceAsset");
        if (id != none) {
          auto &a = object(id);
          check(cls(a).name == "AppearanceAsset", "RFA appearance type");
          r.appearance =
              RfaAppearance{id, get(a, "m_color"),
                            get<float>(a, "m_transparency"), text(a, "m_Name")};
          asset(id, nested(value(a, "m_Asset")));
        }
      }
    }
    if (derived(o, "DBView"))
      view(o);
    if (derived(o, "ParamElem"))
      definition(o);
    for (Id i = 1; i < r.graph.objects.size(); i++) {
      auto &obj = object(i);
      auto &name = cls(obj).name;
      if (name == "ParamValueSetDouble" || name == "ParamValueSetInt" ||
          name == "ParamValueSetAString" || name == "ParamValueSetElementId") {
        each(obj, "m_paramSet", [&](const RfaObject &item, Id) {
          auto &p = push(r.parameters);
          p.object = i;
          p.parameter = get(item, "m_paramId");
          p.direct = std::find(direct.begin(), direct.end(), i) != direct.end();
          if (name == "ParamValueSetDouble")
            p.value = get<double>(item, "m_value");
          else if (name == "ParamValueSetInt")
            p.value = get<int32_t>(item, "m_value");
          else if (name == "ParamValueSetAString")
            p.value = text(item, "m_value");
          else
            p.value = get(item, "m_value");
        });
      } else if (name == "FamilyParams")
        group(i, obj);
      else if (name == "FamilyTypeTable") {
        each(obj, "m_pairs", [&](const RfaObject &pair, Id index) {
          group(i, nested(value(pair, "params")), index);
          r.groups.back().type_name = text(pair, "name");
        });
      } else if (derived(obj, "ParametrizedElemParamsCellBase")) {
        each(obj, "m_paramDrivenData", [&](const RfaObject &item, Id) {
          push(r.bindings) = {i, get(item, "m_famParamId"),
                              get(item, "m_elemPropId"), get(item, "m_geomTag"),
                              bit(item, "m_bIsSymbol")};
        });
      } else if (name == "FamilyParamsOrderCell") {
        each(obj, "m_sortedParams", [&](const RfaObject &item, Id) {
          push(r.parameter_order) = {i, get(item, "m_groupId"),
                                     ids(item, "m_paramIds")};
        });
      } else if (name == "MaterialFSDO") {
        push(r.material_dependencies) = {i, get(obj, "m_categoryId"),
                                         get(obj, "m_materialId"),
                                         get(obj, "m_famParamId")};
      } else if (name == "PhysicalParamSet") {
        physical(i, obj);
      } else if (name == "GRenderSettings") {
        render(i, obj);
      } else if (name == "DecalSymbolData") {
        asset(i, nested(value(obj, "m_decalAsset")));
      } else if (name == "ARasterImage") {
        auto &v = value(obj, "m_compressedImage");
        check(v.kind == K::scalar_array && v.end - v.offset == v.count,
              "invalid RFA raster data");
        push(r.rasters) = {i,
                           get(obj, "m_width"),
                           get(obj, "m_height"),
                           static_cast<Id>(&v - r.graph.values.data()),
                           get<double>(obj, "m_dpiX"),
                           get<double>(obj, "m_dpiY"),
                           get<double>(obj, "m_widthInFeet"),
                           get<double>(obj, "m_heightInFeet")};
      } else if (name == "Asset")
        asset(i, obj);
      else if (derived(obj, "AProperty"))
        property(i, obj);
    }
  }
  bool derived(const RfaObject &o, std::string_view name) const {
    for (Id t = o.class_id; t != none; t = f.classes.at(t).base)
      if (f.classes.at(t).name == name)
        return true;
    return false;
  }
};
} // namespace
namespace {
template <class Result, class Fn>
std::optional<Result>
storage_record(const RfaData &f, const Options &options, std::string_view path,
               std::string_view type, Id version, Fn extract,
               std::optional<RfaGuid> key = {}) {
  check(f.globals.size() < none && f.globals.size() <= options.max_objects,
        "RFA global index limit");
  Id index = none;
  for (Id i = 0; i < f.globals.size(); ++i) {
    const auto stream = f.globals[i].stream;
    check(stream < f.streams.size(), "RFA storage stream index");
    if (f.streams[stream].path != path || f.globals[i].content_key != key)
      continue;
    check(index == none, "duplicate RFA global record");
    index = i;
  }
  if (index == none)
    return {};
  Projection<Result> reader{f,
                            f.globals[index].record,
                            {},
                            {options.max_objects, options.max_decoded_chunk}};
  reader.read_graph();
  reader.result.global = index;
  const auto &root = reader.object(0);
  const auto &schema = reader.cls(root);
  check(schema.name == type && schema.version == version,
        "unsupported RFA storage schema");
  extract(reader, root);
  return std::move(reader.result);
}
constexpr std::string_view revision_names[] = {
    "m_previewStreamRevision",          "m_globalStreamRevision",
    "m_historyStreamRevision",          "m_elemTableStreamRevision",
    "m_contentDocumentsStreamRevision", "m_partitionTableStreamRevision",
    "m_incrementTableStreamRevision",   "m_basicFileInfoStreamRevision",
    "m_transmissionDataStreamRevision", "m_partAtomStreamRevision",
    "m_projectXMLInfoStreamRevision"};
bool revision_match(const RfaStorageIndex &index,
                    const RfaIncrement &increment) {
  for (size_t i = 0; i < index.revisions.size(); ++i)
    if (index.revisions[i] != increment.revisions[i + (i >= 7)])
      return false;
  return true;
}
template <class Row, class T>
Id unique_field(const std::vector<Row> &rows, const T &key,
                T Row::*field) noexcept {
  Id result = none;
  if (rows.size() >= none)
    return none;
  for (Id i = 0; i < rows.size(); ++i) {
    if (rows[i].*field != key)
      continue;
    if (result != none)
      return none;
    result = i;
  }
  return result;
}
} // namespace

std::optional<RfaStorageIndex> rfa_storage_index(const RfaData &f,
                                                 const Options &options) {
  return storage_record<RfaStorageIndex>(
      f, options, "Contents", "DocumentStorageIndexImpl", 29,
      [&](Projection<RfaStorageIndex> &r, const RfaObject &o) {
        auto &v = r.result;
        auto inner = [&](const RfaObject &a, std::string_view name) {
          return r.nested(r.value(a, name));
        };
        v.software = r.text(o, "m_softwareVersion");
        v.owner = r.text(o, "m_ownerName");
        v.version = r.get(o, "m_version");
        v.worksharing_increment = r.get(o, "m_incrementWhenWorksharingEnabled");
        v.max_backups = r.get(o, "m_maxBackups");
        v.masters_max_backups = r.get(o, "m_mastersMaxBackups");
        v.open_workset_default = r.get(o, "m_openWorksetDefault");
        v.single_user = r.bit(o, "m_bSingleUser");
        v.relativize_master_path = r.bit(o, "m_alwaysRelativizeMasterPath");
        v.separate_files = r.bit(o, "m_dataInSeparateFiles");
        v.permissions = r.ref(o, "m_oPermissions");
        v.requests = r.ref(o, "m_oRequests");
        auto loc = inner(o, "m_centralLocation");
        auto path = inner(loc, "m_lastKnownModelPath");
        v.central.server = r.text(path, "m_centralServerPath");
        v.central.path = r.text(path, "m_path");
        v.central.region = r.text(path, "m_region");
        v.central.type = r.get(path, "m_type");
        v.central.project = r.get<RfaGuid>(loc, "m_projectIdentity");
        v.central.model = r.get<RfaGuid>(loc, "m_modelIdentity");
        r.each(inner(o, "m_userTable"), "m_IDtoName",
               [&](const RfaObject &a, Id) {
                 r.push(v.users) = r.text(a, "m_name");
               });
        r.each(o, "m_checkoutRecords", [&](const RfaObject &a, Id) {
          r.push(v.checkouts) = {r.get<RfaGuid>(a, "m_guid"),
                                 r.get<uint16_t>(a, "m_userID"),
                                 r.bit(a, "m_atRisk")};
        });
        auto revisions = inner(o, "m_streamRevisions");
        check(r.cls(revisions).name == "NonelementStreamRevisions" &&
                  r.cls(revisions).version == 7 &&
                  revisions.count == std::size(revision_names),
              "unknown RFA stream revisions");
        for (Id i = 0; i < v.revisions.size(); i++)
          v.revisions[i] = r.get(revisions, revision_names[i]);
        if (!f.increment_table)
          return;
        auto matches = [&](const std::vector<RfaIncrement> &table,
                           std::vector<Id> &rows) {
          check(table.size() < none && table.size() <= options.max_objects,
                "RFA increment lookup limit");
          for (Id i = 0; i < table.size(); ++i)
            if (revision_match(v, table[i]))
              r.push(rows) = i;
        };
        matches(f.increment_table->increments, v.increments);
        matches(f.increment_table->local, v.local);
      });
}
std::optional<RfaPartitionTable> rfa_partition_table(const RfaData &f,
                                                     const Options &options) {
  return storage_record<RfaPartitionTable>(
      f, options, "Global/PartitionTable", "PartitionTable", 9,
      [](Projection<RfaPartitionTable> &r, const RfaObject &o) {
        auto &v = r.result;
        v.next_id = r.get(o, "m_nextPartitionId");
        v.active_id = r.get(o, "m_activePartition");
        v.known_episode_set = r.get(o, "m_knownEpisodeSetImplementation");
        r.each(o, "m_set", [&](const RfaObject &a, Id) {
          check(r.cls(a).name == "Partition" && r.cls(a).version == 25,
                "unsupported RFA logical partition");
          auto &p = r.push(v.partitions);
          p.id = r.get(a, "m_id");
          p.dependency = r.get(a, "m_dependentPartitionId");
          p.type = r.get(a, "m_type");
          p.guid = r.get<RfaGuid>(a, "m_PGuidValue");
          p.created = r.get(a, "m_creationDate");
          p.modified = r.get(a, "m_lastModificationDate");
          p.deleted = r.bit(a, "m_deleted");
          p.name = r.text(a, "m_name");
        });
      });
}
Id RfaPartitionTable::find(Id id) const noexcept {
  return id == none ? none
                    : unique_field(partitions, id, &RfaLogicalPartition::id);
}
Id RfaPartitionTable::find(const RfaGuid &guid) const noexcept {
  return guid == RfaGuid{}
             ? none
             : unique_field(partitions, guid, &RfaLogicalPartition::guid);
}
Id RfaDocumentInfo::find_content(const RfaGuid &key) const noexcept {
  return key == RfaGuid{} ? none
                          : unique_field(contents, key, &RfaContentEntry::key);
}
std::optional<RfaDocumentInfo> rfa_document_info(const RfaData &f,
                                                 std::optional<RfaGuid> key,
                                                 const Options &options) {
  return storage_record<RfaDocumentInfo>(
      f, options, key ? "Global/ContentDocuments" : "Global/Latest",
      "ADocument", 2662,
      [&](Projection<RfaDocumentInfo> &r, const RfaObject &o) {
        auto &v = r.result;
        v.key = key;
        v.owner_family = r.get(o, "m_ownerFamilyId");
        v.containing_group = r.get(o, "m_ownerFamilyContainingGroupId");
        auto branch = r.nested(r.value(o, "m_devBranchInfo"));
        v.branch = r.get(branch, "m_devBranchId");
        v.sync_version = r.get(branch, "m_syncVersion");
        v.group_file = r.bit(o, "m_groupFile");
        v.corrupt = r.bit(o, "m_corruptDocument");
        v.core = r.bit(o, "m_bIsCoreDocument");
        v.host_wire_id = r.value(o, "m_pHostDocument").wire_reference;
        v.host = r.ref(o, "m_pHostDocument");
        v.content_table = r.ref(o, "m_oContentTable");
        v.style_settings = r.ref(o, "m_pStyleSettings");
        v.history = r.ref(o, "m_pHistory");
        v.partition_table = r.ref(o, "m_pPartitionTable");
        v.element_table = r.ref(o, "m_elemTable");
        r.each(o, "m_executedUpgrades", [&](const RfaObject &x, Id) {
          r.push(v.upgrades) = r.get<RfaGuid>(x, "m_guid");
        });
        r.each(o, "m_storedByRevitBuild", [&](const RfaObject &x, Id) {
          r.push(v.builds) = r.text(x, "m_str");
        });
        auto history = [&](const RfaObject &x, auto &entry) {
          auto h = r.nested(r.value(x, "m_history"));
          check(r.cls(h).name == "ElementHistory" && r.cls(h).version == 8,
                "unsupported RFA element history");
          entry.original = r.get(h, "m_originalElementId");
          entry.created = r.get(h, "m_creationDate");
          entry.modified = r.get(h, "m_lastModificationDate");
          entry.user_modified = r.get(h, "m_lastUserModificationDate");
        };
        if (v.content_table != none) {
          const auto &table = r.object(v.content_table);
          check(r.cls(table).name == "ContentTable" &&
                    r.cls(table).version == 1,
                "unsupported RFA content table");
          r.each(table, "m_ContentRecSet", [&](const RfaObject &x, Id) {
            auto &row = r.push(v.contents);
            row.key = r.get<RfaGuid>(x, "m_ContentKey");
            row.author = r.text(x, "m_author");
            history(x, row);
            r.each(x, "m_EpisodeCounts", [&](const RfaObject &pair, Id) {
              r.push(row.counts) = {r.get(pair, "first"),
                                    r.get<int32_t>(pair, "second")};
            });
          });
        }
        if (v.element_table == none)
          return;
        const auto &table = r.object(v.element_table);
        check(r.cls(table).name == "ElemTable" && r.cls(table).version == 9,
              "unsupported RFA document element table");
        v.expand_on_load = r.bit(table, "m_bExpandAllOnLoad");
        auto source = r.ref(table, "m_pSource");
        if (source != none)
          v.last_id = r.get(r.object(source), "m_last");
        auto rows = [&](std::string_view name, auto &target, bool active) {
          r.each(table, name, [&](const RfaObject &x, Id) {
            auto &e = r.push(target);
            e.id = r.get(x, "m_id");
            e.partition = r.get(x, "m_partitionId");
            e.owner = active ? r.get(x, "m_OwningElementId") : none;
            history(x, e);
          });
        };
        rows("m_elemArr", v.elements, true);
        rows("m_graveyardRecs", v.graveyard, false);
      },
      key);
}
std::vector<RfaContentLink> rfa_content_links(const RfaData &f, Id partition,
                                              const Options &options) {
  check(partition < f.partitions.size(), "RFA content partition index");
  const auto &docs = f.partitions[partition].documents;
  Budget budget{options.max_objects, options.max_decoded_chunk};
  using Index = std::map<RfaGuid, RfaContentLink::Target>;
  Index local, global;
  auto add = [&](Index &index, const std::optional<RfaGuid> &key, Id pos) {
    if (!key || *key == RfaGuid{})
      return;
    budget.bytes(sizeof(Index::value_type));
    auto [it, inserted] =
        index.try_emplace(*key, RfaContentLink::Target{pos, false});
    if (!inserted)
      it->second = {none, true};
  };
  budget.take(docs.size());
  for (Id i = 0; i < docs.size(); ++i)
    add(local, docs[i].content_key, i);
  budget.take(f.globals.size());
  for (Id i = 0; i < f.globals.size(); ++i) {
    auto &g = f.globals[i];
    check(g.stream < f.streams.size(), "RFA content stream index");
    if (f.streams[g.stream].path == "Global/ContentDocuments")
      add(global, g.content_key, i);
  }
  std::vector<RfaContentLink> result;
  for (Id i = 0; i < docs.size(); ++i) {
    auto &doc = docs[i];
    budget.take(doc.elements.size());
    for (Id j = 0; j < doc.elements.size(); ++j) {
      auto &element = doc.elements[j];
      check(element.class_id < f.classes.size(), "RFA content class index");
      if (f.classes[element.class_id].name != "Family")
        continue;
      auto info = rfa_properties(f, element, options);
      if (!info.family || !info.family->content_key)
        continue;
      budget.take(1, sizeof(RfaContentLink));
      auto &e = result.emplace_back();
      e.document = i;
      e.element = j;
      e.key = *info.family->content_key;
      if (auto it = local.find(e.key); it != local.end())
        e.local = it->second;
      if (auto it = global.find(e.key); it != global.end())
        e.global = it->second;
    }
  }
  return result;
}
std::vector<RfaPartitionEvidence>
rfa_partition_evidence(const RfaData &f, const RfaStorageIndex &index,
                       const Options &options) {
  Budget budget{options.max_objects, options.max_decoded_chunk};
  std::vector<RfaPartitionEvidence> result;
  budget.take(f.partitions.size(), sizeof(RfaPartitionEvidence));
  result.reserve(f.partitions.size());
  for (Id i = 0; i < f.partitions.size(); ++i) {
    const auto &part = f.partitions[i];
    check(part.stream < f.streams.size(), "RFA partition stream index");
    auto &entry = result.emplace_back();
    entry.partition = i;
    entry.stream = part.stream;
    budget.take(part.documents.size());
    for (auto &doc : part.documents) {
      check(doc.elements.size() < none, "RFA document size");
      entry.elements += doc.elements.size();
    }
    std::string_view name = f.streams[part.stream].path;
    constexpr std::string_view prefix = "Partitions/";
    if (!name.starts_with(prefix))
      continue;
    name.remove_prefix(prefix.size());
    if (name.empty() || (name.size() > 1 && name.front() == '0'))
      continue;
    Id n = none;
    auto a = std::from_chars(name.data(), name.data() + name.size(), n);
    if (a.ec != std::errc{} || a.ptr != name.data() + name.size() || n == none)
      continue;
    entry.suffix = n;
    if (!f.increment_table)
      continue;
    auto compare = [&](const auto &table, std::optional<bool> &count,
                       std::optional<bool> &match) {
      if (n >= table.size())
        return;
      count = table[n].elements == entry.elements;
      match = revision_match(index, table[n]);
    };
    compare(f.increment_table->increments, entry.increment_count_match,
            entry.storage_match);
    compare(f.increment_table->local, entry.local_count_match,
            entry.local_storage_match);
  }
  return result;
}
std::vector<RfaElementComparison>
rfa_compare_documents(const RfaDocument &a, const RfaDocument &b,
                      const Options &options) {
  check(a.content_key == b.content_key, "different RFA document keys");
  auto validate = [&](const RfaDocument &d) {
    check(d.elements.size() == d.by_id.size() && d.elements.size() < none &&
              d.elements.size() <= options.max_objects,
          "RFA document comparison limit");
    Id previous = none;
    for (Id i : d.by_id) {
      check(i < d.elements.size(), "invalid RFA comparison index");
      Id id = d.elements[i].id;
      check(id != none && (previous == none || previous < id),
            "ambiguous RFA comparison ID");
      previous = id;
    }
  };
  validate(a);
  validate(b);
  Budget budget{options.max_objects, options.max_decoded_chunk};
  std::vector<RfaElementComparison> result;
  const auto lower = std::max(a.by_id.size(), b.by_id.size());
  check(lower <= budget.remaining / sizeof(RfaElementComparison),
        "RFA comparison size limit");
  result.reserve(lower);
  size_t i = 0, j = 0;
  while (i < a.by_id.size() || j < b.by_id.size()) {
    Id x = i < a.by_id.size() ? a.elements[a.by_id[i]].id : none;
    Id y = j < b.by_id.size() ? b.elements[b.by_id[j]].id : none;
    budget.take(1, sizeof(RfaElementComparison));
    auto &v = result.emplace_back();
    v.id = std::min(x, y);
    if (x <= y)
      v.before = a.by_id[i++];
    if (y <= x)
      v.after = b.by_id[j++];
    if (x == y)
      for (size_t k = 0; k < 3; ++k) {
        auto &left = a.elements[v.before].records[k].data;
        auto &right = b.elements[v.after].records[k].data;
        if (&left == &right)
          v.equal[k] = true;
        else if (left.size() != right.size())
          v.equal[k] = false;
        else {
          budget.bytes(left.size());
          v.equal[k] = left == right;
        }
      }
  }
  return result;
}
RfaProperties rfa_properties(const RfaData &f, const RfaElement &e,
                             const Options &options) {
  PropertyReader reader{
      {f, e.records[1], {}, {options.max_objects, options.max_decoded_chunk}}};
  reader.read_graph();
  check(reader.result.graph.objects.front().class_id == e.class_id,
        "RFA body class mismatch");
  reader.project(e.id);
  return std::move(reader.result);
}
std::span<const uint8_t> RfaRaster::bytes(const RfaElement &e,
                                          const RfaGraph &graph) const {
  return graph.bytes(e.records[1], bytes_value);
}
namespace {
struct Lookup {
  Id index = none;
  bool ambiguous = false;
};
Lookup lookup(const RfaDocument &doc, Id id) {
  if (id == none)
    return {};
  auto it = std::lower_bound(
      doc.by_id.begin(), doc.by_id.end(), id,
      [&](Id i, Id key) { return doc.elements.at(i).id < key; });
  if (it == doc.by_id.end() || doc.elements.at(*it).id != id)
    return {};
  if (it + 1 != doc.by_id.end() && doc.elements.at(*(it + 1)).id == id)
    return {none, true};
  return {*it, false};
}
} // namespace
Id rfa_element_index(const RfaDocument &doc, Id id) {
  return lookup(doc, id).index;
}
Id rfa_content_document(const RfaPartition &partition, const RfaGuid &key) {
  Id index = none;
  for (Id i = 0; i < partition.documents.size(); i++) {
    if (partition.documents[i].content_key != key)
      continue;
    if (index != none)
      return none;
    index = i;
  }
  return index;
}
namespace {
RfaElementLink element_link(const RfaData &f, Id partition, Id document, Id id,
                            std::string_view type) {
  using S = RfaElementLink::Status;
  if (id == none)
    return {};
  auto &docs = f.partitions.at(partition).documents;
  auto found = lookup(docs.at(document), id);
  if (document && found.index == none && !found.ambiguous) {
    document = 0;
    found = lookup(docs.at(0), id);
  }
  if (found.ambiguous)
    return {S::ambiguous, id, document, none};
  if (found.index == none)
    return {S::missing, id, none, none};
  auto tag = docs[document].elements.at(found.index).class_id;
  return {f.classes.at(tag).name == type ? S::resolved : S::wrong_type, id,
          document, found.index};
}

} // namespace
RfaMaterialLink rfa_material_link(const RfaData &f, Id partition, Id document,
                                  Id id) {
  return element_link(f, partition, document, id, "MaterialElem");
}
RfaElementLink rfa_appearance_link(const RfaData &f, Id partition, Id document,
                                   Id id) {
  return element_link(f, partition, document, id, "AppearanceAssetElem");
}
RfaElementLink rfa_style_link(const RfaData &f, Id partition, Id document,
                              Id id) {
  return element_link(f, partition, document, id, "GStyleElem");
}
RfaElementLink rfa_category_link(const RfaData &f, Id partition, Id document,
                                 Id id) {
  return element_link(f, partition, document, id, "CategoryElem");
}
namespace {
struct TopologyReader : Projection<RfaTopology> {
  using Kind = RfaTopology::Index::Kind;
  template <class T> T &add(std::vector<T> &items, Id id, Kind k) {
    b.take(1, sizeof(T));
    result.by_object[id].kind = k;
    result.by_object[id].index = static_cast<Id>(items.size());
    auto &v = items.emplace_back();
    v.object = id;
    return v;
  }
  using Vec = std::array<double, 3>;
  using Pair = std::array<double, 2>;
  template <class T>
  std::vector<T> items(const RfaObject &o, std::string_view name) {
    auto &a = value(o, name);
    check(a.kind == RfaValue::Kind::array, "RFA object array");
    b.take(a.count, sizeof(T));
    std::vector<T> out;
    out.reserve(a.count);
    for (Id i = 0; i < a.count; i++)
      out.push_back(raw<T>(child(a, i)));
    return out;
  }
  void profile(Id id, const RfaObject &o, const RfaClass &t) {
    using P = RfaProfile::Kind;
    auto &v = add(result.profiles, id, Kind::profile);
    v.parameters = get<Pair>(o, "m_endParams");
    if (t.name == "GLine") {
      v.kind = P::line;
      v.origin = get<Vec>(o, "m_origin");
      v.x_axis = get<Vec>(o, "m_dirVec");
    } else if (t.name == "GArc" || t.name == "GEllipse") {
      v.origin = get<Vec>(o, "m_center");
      v.x_axis = get<Vec>(o, "m_xVec");
      v.y_axis = get<Vec>(o, "m_yVec");
      if (t.name == "GArc") {
        v.kind = P::arc;
        v.radii.fill(get<double>(o, "m_radius"));
        v.filled = get<uint8_t>(o, "m_bFilled") != 0;
      } else {
        v.kind = P::ellipse;
        v.radii = {get<double>(o, "m_xLen"), get<double>(o, "m_yLen")};
      }
    } else if (t.name == "GHermiteSpline") {
      v.kind = P::hermite;
      v.periodic = get<uint8_t>(o, "m_Periodic") != 0;
      v.nodes = items<RfaProfile::Node>(o, "m_NodeArray");
      for (size_t j = 0; j < v.nodes.size(); ++j)
        check(std::isfinite(v.nodes[j].parameter) &&
                  (!j || v.nodes[j - 1].parameter < v.nodes[j].parameter),
              "invalid RFA Hermite parameters");
    } else {
      v.kind = P::nurbs;
      v.degree = get(o, "m_Degree");
      v.closed = get<uint8_t>(o, "m_Closed") != 0;
      v.rational = get<uint8_t>(o, "m_Rational") != 0;
      v.controls = items<RfaProfile::Control>(o, "m_ctrlPoints");
      auto &a = value(o, "m_Knots");
      check(a.kind == RfaValue::Kind::scalar_array &&
                uint64_t(a.count) * sizeof(double) == a.end - a.offset,
            "RFA spline knots");
      b.take(a.count, sizeof(double));
      v.knots.resize(a.count);
      if (a.count)
        std::memcpy(v.knots.data(), record.data.data() + a.offset,
                    a.end - a.offset);
    }
  }
  void project(Id id) {
    auto &o = result.graph.objects[id];
    const auto &t = f.classes[o.class_id];
    const auto &name = t.name;
    if (o.count) {
      const auto &v = result.graph.values[o.first];
      const auto &base = f.classes[v.schema];
      if (base.name == "GNode" && base.fields[v.field].name == "m_GInfo") {
        const auto &info = f.classes.at(base.fields[v.field].target);
        check(info.name == "GInfo" && info.version == 12 &&
                  v.kind == RfaValue::Kind::inline_class,
              "unsupported RFA GInfo");
        RfaObject g{base.fields[v.field].target,
                    none,
                    v.first,
                    v.count,
                    v.offset,
                    v.end};
        b.take(1, sizeof(RfaGraphicInfo));
        result.by_object[id].graphic_info =
            static_cast<Id>(result.graphic_info.size());
        result.graphic_info.push_back(
            {id, get(g, "m_tag"), get(g, "m_controlCommand"),
             get(g, "m_categoryId"), get(g, "m_flags")});
      }
    }
    if ((name == "GLine" && t.version == 4) ||
        (name == "GArc" && t.version == 5) ||
        (name == "GEllipse" && t.version == 1) ||
        (name == "GHermiteSpline" && t.version == 2) ||
        (name == "GNurbSpline" && t.version == 1)) {
      profile(id, o, t);
    } else if ((name == "GElement" && t.version == 4) ||
               (name == "GGroup" && t.version == 1) ||
               (name == "GFilter" && t.version == 3) ||
               (name == "GGTag" && t.version == 3)) {
      auto &v = add(result.groups, id, Kind::group);
      v.children = links(o, "m_subNodes");
      if (name == "GFilter")
        v.conditions = links(o, "m_oConditions");
      if (name == "GGTag") {
        v.model_test = get<Vec>(o, "m_modelTestPoint");
        v.use_test = get<uint8_t>(o, "m_bUseModelTestPoint") != 0;
        v.select_by_test = get<uint8_t>(o, "m_selectByModelTestPoint") != 0;
      }
    } else if (name == "GInstance" && t.version == 6) {
      auto &v = add(result.placements, id, Kind::placement);
      v.info = ref(o, "m_instanceInfo");
      v.embedded = ref(o, "m_oEmbeddedSymbolGRep");
      v.forbidden_target = get(o, "m_forbiddenTarget");
      v.tag = get(o, "m_tagId");
      v.resolve_in_view = get<uint8_t>(o, "m_resolveSymInView") != 0;
      v.has_scale = get<uint8_t>(o, "m_bHasScale") != 0;
      if (v.info != none) {
        auto &info = result.graph.objects.at(v.info);
        auto &cls = f.classes.at(info.class_id);
        if (cls.name == "InstanceInfo" && cls.version == 2) {
          auto &x = v.instance.emplace();
          x.transform = get<std::array<double, 12>>(info, "m_Trf");
          x.symbol = get(info, "m_symbolId");
          x.representation = get(info, "m_GRepId");
          const auto &cda = value(info, "m_cda");
          check(cda.kind == RfaValue::Kind::inline_class && cda.count == 1,
                "unsupported RFA document access");
          const auto &doc = result.graph.values[cda.first];
          check(doc.kind == RfaValue::Kind::reference &&
                    f.classes[doc.schema].fields[doc.field].name == "m_pDoc",
                "invalid RFA instance document");
          v.document_handle = doc.wire_reference;
        }
      }
    } else if (name == "GFilling" && t.version == 6) {
      auto &v = add(result.fillings, id, Kind::filling);
      v.face = ref(o, "m_pGFace");
      v.data = ref(o, "m_data");
      v.pattern = get(o, "m_patternId");
      v.color = get(o, "m_fillColor");
      v.flags = get(o, "m_flags");
      auto &placer = value(o, "m_placer");
      Cursor c{
          View(record.data).subspan(placer.offset, placer.end - placer.offset)};
      v.scale = c.get<double>();
      v.origin = c.get<Pair>();
      v.direction = c.get<Pair>();
      v.uv_scale = c.get<Pair>();
      v.mirrored = c.get<uint8_t>() != 0;
      v.placed_draft = c.get<uint8_t>() != 0;
      check(!c.left(), "RFA fill placement");
    } else if (t.version == 1 &&
               (name == "GConditionDir" || name == "GConditionInt" ||
                name == "GConditionSelected")) {
      auto &v = add(result.conditions, id, Kind::condition);
      v.comparison = get(o, "m_comp");
      using C = RfaCondition::Kind;
      if (name == "GConditionDir") {
        v.kind = C::direction;
        v.direction = get<Vec>(o, "m_dir");
        v.negate = get<uint8_t>(o, "m_negateDirCondition") != 0;
      } else if (name == "GConditionInt") {
        v.kind = C::integer;
        v.parameter = get(o, "m_param");
        v.value = get(o, "m_value");
      } else {
        v.kind = C::selected;
        v.view = get(o, "m_dbViewId");
      }
    } else if (name == "GPolyLine" && t.version == 3) {
      auto &v = add(result.polylines, id, Kind::polyline);
      v.points = items<Vec>(o, "m_coord");
      v.bounds = get<std::array<double, 6>>(o, "m_bbox");
      v.filled = get<uint8_t>(o, "m_bFilled") != 0;
    } else if (name == "GPoint" && t.version == 4) {
      auto &v = add(result.points, id, Kind::point);
      v.point = get<Vec>(o, "m_coord");
      v.size = get(o, "m_size");
      v.border = get(o, "m_borderSize");
      v.flags = get(o, "m_pointFlags");
    } else if (name == "GBitmap" && t.version == 3) {
      auto &v = add(result.bitmaps, id, Kind::bitmap);
      v.point = get<Vec>(o, "m_point");
      v.size = get<std::array<Id, 2>>(o, "m_size");
      v.type = get(o, "m_bitmapType");
      v.alignment = get(o, "m_alignment");
    } else if (name == "Geometry" && t.version == 3) {
      auto &v = add(result.bodies, id, Kind::body);
      v.flags = get(o, "m_flags");
      v.tag = get(o, "m_geometryTag");
      auto ctrl = get<std::array<Id, 2>>(o, "m_tessEpsCntrl");
      v.tessellation_type = ctrl[0];
      v.tessellation_version = ctrl[1];
      v.faces = links(o, "m_pFaces");
      v.edges = links(o, "m_pEdges");
      v.shared_surfaces = links(o, "m_sharedSurfInfo");
    } else if (name == "Face" && t.version == 6) {
      auto &v = add(result.faces, id, Kind::face);
      v.first_loop = ref(o, "m_pFirstLoop");
      v.surface = ref(o, "m_pSurf");
      v.filling = ref(o, "m_pGFilling");
      v.background = ref(o, "m_oBackgroundFilling");
      v.cut_type = get(o, "m_cutType");
      v.flags = get(o, "m_faceFlags_v9");
      v.render_style = get(o, "m_renderStyleId");
      v.regions = links(o, "m_faceRegions");
    } else if (name == "Edge" && t.version == 3) {
      auto &v = add(result.edges, id, Kind::edge);
      v.faces = pair(o, "m_pFace");
      v.next = pair(o, "m_next");
      v.previous = pair(o, "m_prev");
      v.flags = get<uint8_t>(o, "m_flags");
      auto &ends = value(o, "m_firstAndLastEdgePnts");
      check(ends.count == 2, "RFA edge endpoints");
      for (Id k = 0; k < 2; k++)
        v.endpoints[k] = raw<RfaEdge::Sample>(child(ends, k));
      auto &points = value(o, "m_interiorEdgePnts");
      b.take(points.count, sizeof(RfaEdge::Sample));
      v.interior.reserve(points.count);
      for (Id k = 0; k < points.count; k++)
        v.interior.push_back(raw<RfaEdge::Sample>(child(points, k)));
    } else if (name == "EdgeLoop" && t.version == 2) {
      auto &v = add(result.loops, id, Kind::loop);
      v.face = ref(o, "m_pFace");
      v.next_loop = ref(o, "m_nextLoop");
      v.first = ref(o, "m_next");
      v.last = ref(o, "m_prev");
      v.open = get<uint8_t>(o, "m_open") != 0;
      v.envelope = get<std::array<double, 4>>(o, "m_Envelope");
    } else if (t.base != none && f.classes.at(t.base).name == "Surface") {
      using S = RfaSurface::Kind;
      S kind;
      if (name == "Plane" && t.version == 3)
        kind = S::plane;
      else if (name == "CylSurf" && t.version == 2)
        kind = S::cylinder;
      else if (name == "SurfRev" && t.version == 1)
        kind = S::revolution;
      else if (name == "RuledSurf" && t.version == 2)
        kind = S::ruled;
      else
        return;
      auto &v = add(result.surfaces, id, Kind::surface);
      v.kind = kind;
      v.envelope = get<std::array<double, 4>>(o, "m_Envelope");
      v.orientation = get<uint8_t>(o, "m_orientFlag") != 0;
      if (kind == S::ruled) {
        v.profiles = {ref(o, "m_pProfileCurve1"), ref(o, "m_pProfileCurve2")};
        v.points = {get<Vec>(o, "m_Point1"), get<Vec>(o, "m_Point2")};
      } else {
        v.origin = get<Vec>(o, kind == S::plane ? "m_origin" : "m_center");
        v.x_axis = get<Vec>(o, "m_xVec");
        v.y_axis = get<Vec>(o, "m_yVec");
        if (kind != S::plane)
          v.z_axis = get<Vec>(o, "m_zVec");
        if (kind == S::cylinder)
          v.radius = get<double>(o, "m_radius");
        if (kind == S::revolution)
          v.profiles[0] = ref(o, "m_pProfileCurve");
      }
    }
  }
  void order() {
    b.take(result.edges.size(), sizeof(uint8_t));
    std::vector<uint8_t> used(result.edges.size());
    for (auto &loop : result.loops) {
      if (loop.open || loop.face == none ||
          result.by_object.at(loop.face).kind != Kind::face)
        continue;
      Id prev = loop.object, cur = loop.first;
      while (cur != none && cur != loop.object) {
        auto index = result.by_object.at(cur);
        if (index.kind != Kind::edge)
          break;
        auto &e = result.edges[index.index];
        const bool a = e.faces[0] == loop.face && e.previous[0] == prev;
        const bool bside = e.faces[1] == loop.face && e.previous[1] == prev;
        if (a == bside)
          break;
        unsigned side = bside ? 1 : 0;
        auto &mask = used[index.index];
        if (mask & (1u << side))
          break;
        mask |= static_cast<uint8_t>(1u << side);
        b.take(1, sizeof(RfaLoop::Side));
        loop.ordered.push_back({cur, side});
        prev = cur;
        cur = e.next[side];
      }
      loop.closed_chain =
          cur == loop.object && prev == loop.last && !loop.ordered.empty();
    }
    std::set<Id> seen;
    for (auto &face : result.faces)
      if (face.surface != none &&
          result.by_object.at(face.surface).kind != Kind::surface &&
          seen.insert(face.surface).second) {
        b.take(1, sizeof(Id));
        result.unprojected_surfaces.push_back(face.surface);
      }
  }
};
RfaTopology topology(const RfaData &f, const RfaElement &e, Budget &budget) {
  TopologyReader reader{{f, e.records[2], {}, budget}};
  // Charge partial work on a failed projection before trying another root.
  struct Charge {
    Budget &total, &remaining;
    ~Charge() { total = remaining; }
  } charge{budget, reader.b};
  reader.read_graph();
  auto &out = reader.result;
  reader.b.take(out.graph.objects.size(), sizeof(RfaTopology::Index));
  out.by_object.resize(out.graph.objects.size());
  for (Id i = 0; i < out.graph.objects.size(); i++)
    reader.project(i);
  reader.order();
  return std::move(out);
}
} // namespace
RfaTopology rfa_topology(const RfaData &f, const RfaElement &e,
                         const Options &opts) {
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  return topology(f, e, budget);
}

namespace {
void finite_matrix(const RfaMatrix &m) {
  for (double v : m)
    check(std::isfinite(v), "nonfinite RFA matrix");
}
using Point3 = std::array<double, 3>;
Point3 profile_point(const RfaProfile &p, double t) {
  using K = RfaProfile::Kind;
  Point3 x = p.origin;
  check(std::isfinite(t), "nonfinite RFA profile parameter");
  if (p.kind == K::line) {
    for (unsigned i = 0; i < 3; ++i)
      x[i] += t * p.x_axis[i];
  } else if (p.kind == K::arc || p.kind == K::ellipse) {
    double a = std::cos(t) * p.radii[0], b = std::sin(t) * p.radii[1];
    for (unsigned i = 0; i < 3; ++i)
      x[i] += a * p.x_axis[i] + b * p.y_axis[i];
  } else if (p.kind == K::hermite) {
    check(!p.periodic && p.nodes.size() >= 2,
          "unsupported RFA Hermite profile");
    auto it = std::lower_bound(
        p.nodes.begin() + 1, p.nodes.end() - 1, t,
        [](auto &node, double u) { return node.parameter < u; });
    const auto &a = *(it - 1), &b = *it;
    const double span = b.parameter - a.parameter;
    check(std::isfinite(span) && span > 0, "invalid RFA Hermite interval");
    double u = (t - a.parameter) / span, v = 1 - u;
    for (unsigned i = 0; i < 3; ++i)
      x[i] = v * v * ((1 + 2 * u) * a.point[i] + u * span * a.tangent[i]) +
             u * u * ((3 - 2 * u) * b.point[i] - v * span * b.tangent[i]);
  } else {
    // Only the clamped single-span rational quadratic has independent
    // edge-side evidence. Other splines retain their native arrays.
    const auto &kn = p.knots;
    check(p.rational && !p.closed && p.degree == 2 && p.controls.size() == 3 &&
              kn.size() == 6 && kn[0] == kn[1] && kn[1] == kn[2] &&
              kn[3] == kn[4] && kn[4] == kn[5] && kn[3] > kn[2],
          "unsupported RFA edge spline");
    const double u = (t - kn[2]) / (kn[3] - kn[2]), v = 1 - u;
    const double weights[] = {v * v, 2 * u * v, u * u};
    x = {};
    double den = 0;
    for (unsigned j = 0; j < 3; ++j) {
      const auto &c = p.controls[j];
      double w = weights[j] * c.weight;
      den += w;
      for (unsigned i = 0; i < 3; ++i)
        x[i] += w * c.point[i];
    }
    check(std::isfinite(den) && den != 0, "invalid RFA spline weight");
    for (double &value : x)
      value /= den;
  }
  for (double v : x)
    check(std::isfinite(v), "nonfinite RFA edge profile");
  return x;
}
Point3 surface_point(const RfaTopology &t, const RfaSurface &s,
                     const std::array<double, 2> &uv) {
  using S = RfaSurface::Kind;
  const double u = uv[0], v = uv[1];
  check(std::isfinite(u) && std::isfinite(v), "invalid RFA edge UV");
  auto profile = [&](unsigned i) -> const RfaProfile & {
    const auto &b = t.by_object.at(s.profiles[i]);
    check(b.kind == RfaTopology::Index::Kind::profile,
          "unsupported RFA edge profile");
    return t.profiles.at(b.index);
  };
  Point3 pt = s.origin;
  if (s.kind == S::ruled) {
    auto side = [&](unsigned i) {
      if (s.profiles[i] == none)
        return s.points[i];
      const auto &p = profile(i);
      return profile_point(p, p.parameters[0] +
                                  u * (p.parameters[1] - p.parameters[0]));
    };
    auto a = side(0), b = side(1);
    for (unsigned i = 0; i < 3; ++i)
      pt[i] = a[i] + v * (b[i] - a[i]);
  } else if (s.kind == S::plane) {
    for (unsigned i = 0; i < 3; ++i)
      pt[i] += u * s.x_axis[i] + v * s.y_axis[i];
  } else {
    double r = s.radius, h = v;
    if (s.kind == S::revolution) {
      auto p = profile_point(profile(0), v);
      r = p[0];
      h = p[2];
    }
    const double a = std::cos(u), b = std::sin(u);
    for (unsigned i = 0; i < 3; ++i)
      pt[i] += r * (a * s.x_axis[i] + b * s.y_axis[i]) + h * s.z_axis[i];
  }
  for (double x : pt)
    check(std::isfinite(x), "nonfinite RFA edge point");
  return pt;
}
} // namespace
std::optional<std::array<double, 3>>
rfa_edge_point(const RfaTopology &t, Id object, Id sample, unsigned side) {
  using K = RfaTopology::Index::Kind;
  const auto &idx = t.by_object.at(object);
  check(idx.kind == K::edge && side < 2, "invalid RFA edge or side");
  const auto &edge = t.edges.at(idx.index);
  check(sample <= edge.interior.size() + 1, "invalid RFA edge sample");
  if (edge.faces[side] == none)
    return {};
  const auto &fi = t.by_object.at(edge.faces[side]);
  check(fi.kind == K::face, "invalid RFA edge face");
  auto surface = t.faces.at(fi.index).surface;
  check(surface != none, "missing RFA edge surface");
  const auto &si = t.by_object.at(surface);
  check(si.kind == K::surface, "unsupported RFA edge surface");
  const auto &uv = sample == 0                     ? edge.endpoints[0]
                   : sample > edge.interior.size() ? edge.endpoints[1]
                                                   : edge.interior[sample - 1];
  return surface_point(t, t.surfaces.at(si.index), uv[side]);
}
RfaEdgeBounds rfa_edge_bounds(const RfaTopology &t, const RfaMatrix &m) {
  finite_matrix(m);
  check(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1,
        "non-affine RFA matrix");
  RfaEdgeBounds out;
  for (auto &e : t.edges) {
    check(e.interior.size() < none - 2, "RFA edge sample limit");
    for (Id j = 0; j < e.interior.size() + 2; ++j) {
      bool have = false;
      for (unsigned side = 0; side < 2; ++side) {
        auto pt = rfa_edge_point(t, e.object, j, side);
        if (!pt)
          continue;
        have = true;
        for (unsigned k = 0; k < 3; ++k) {
          double x = m[12 + k];
          for (unsigned i = 0; i < 3; ++i)
            x += m[4 * i + k] * (*pt)[i];
          check(std::isfinite(x), "nonfinite RFA transformed edge");
          if (!out.sides || x < out.bounds[k]) {
            out.bounds[k] = x;
            out.extrema[k] = {e.object, j, side};
          }
          if (!out.sides || x > out.bounds[k + 3]) {
            out.bounds[k + 3] = x;
            out.extrema[k + 3] = {e.object, j, side};
          }
        }
        ++out.sides;
      }
      if (!have)
        ++out.unlocated;
    }
  }
  return out;
}
RfaMatrix rfa_instance_matrix(const RfaInstance &instance) {
  auto m = detail::matrix4::identity();
  // Trf stores three rows and the origin, unlike NWF's row-vector affine.
  for (unsigned row = 0; row < 3; ++row) {
    for (unsigned col = 0; col < 3; ++col)
      m[4 * col + row] = instance.transform[3 * row + col];
    m[12 + row] = instance.transform[9 + row];
  }
  finite_matrix(m);
  return m;
}
std::array<double, 6> rfa_transform_bounds(const RfaMatrix &m,
                                           const std::array<double, 6> &box) {
  finite_matrix(m);
  check(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1,
        "non-affine RFA matrix");
  for (unsigned i = 0; i < 3; ++i)
    check(std::isfinite(box[i]) && std::isfinite(box[i + 3]) &&
              box[i] <= box[i + 3],
          "invalid RFA bounds");
  std::array<double, 6> out{};
  for (unsigned row = 0; row < 3; ++row) {
    double low = m[12 + row], high = low;
    for (unsigned col = 0; col < 3; ++col) {
      double a = m[4 * col + row] * box[col],
             b = m[4 * col + row] * box[col + 3];
      low += std::min(a, b);
      high += std::max(a, b);
    }
    check(std::isfinite(low) && std::isfinite(high), "RFA bounds overflow");
    out[row] = low;
    out[row + 3] = high;
  }
  return out;
}
namespace {
RfaAssembly read_assembly(const RfaData &f, Id partition, Id document,
                          Id element, Budget &b) {
  using K = RfaTopology::Index::Kind;
  using S = RfaOccurrence::Status;
  const auto &doc = f.partitions.at(partition).documents.at(document);
  RfaAssembly out;
  out.partition = partition;
  out.document = document;

  std::map<Id, Id> cache;
  auto definition = [&](Id index) {
    auto it = cache.find(index);
    if (it != cache.end())
      return it->second;
    b.take(1, sizeof(RfaDefinition) + 64);
    auto id = static_cast<Id>(out.definitions.size());
    const auto &e = doc.elements.at(index);
    RfaTopology t;
    if (e.geometry)
      t = topology(f, e, b);
    out.definitions.push_back({index, std::move(t)});
    cache.emplace(index, id);
    return id;
  };
  auto frame = [&](Id def, Id placement, const RfaMatrix &m) {
    finite_matrix(m);
    b.take(1, sizeof(RfaFrame));
    out.frames.push_back({def, placement, m});
    return static_cast<Id>(out.frames.size() - 1);
  };
  struct Step {
    Id occurrence, next;
  };
  std::vector<Step> stack;
  std::set<std::pair<Id, Id>> active;
  auto enter = [&](Id parent, Id slot, Id frame_id, Id obj) {
    b.take(1, sizeof(RfaOccurrence) + sizeof(Step) + 64);
    auto def = out.frames[frame_id].definition;
    const auto &t = out.definitions[def].topology;
    S status = S::projected;
    if (t.by_object.empty())
      status = S::no_graphics;
    else if (obj == none)
      status = S::null_link;
    else if (t.by_object.at(obj).kind == K::other)
      status = S::unsupported;
    else if (!active.emplace(def, obj).second)
      status = S::cycle;
    Id id = static_cast<Id>(out.occurrences.size());
    out.occurrences.push_back({status, parent, slot, def,
                               t.by_object.empty() ? none : obj, frame_id});
    if (status == S::projected)
      stack.push_back({id, 0});
  };
  enter(none, none,
        frame(definition(element), none, detail::matrix4::identity()), 0);
  while (!stack.empty()) {
    auto &step = stack.back();
    Id id = step.occurrence;
    auto &occ = out.occurrences[id];
    const auto &t = out.definitions[occ.definition].topology;
    const auto &index = t.by_object.at(occ.object);
    if (index.kind == K::group) {
      const auto &g = t.groups.at(index.index);
      if (step.next < g.children.size()) {
        auto slot = step.next++;
        enter(id, slot, occ.frame, g.children[slot]);
        continue;
      }
    } else if (index.kind == K::placement && !step.next) {
      ++step.next;
      const auto &p = t.placements.at(index.index);
      auto resolve = [&]() -> S {
        if (!p.instance || p.document_handle != 1 || p.embedded != none ||
            p.instance->representation != 0 || p.resolve_in_view)
          return S::unsupported_placement;
        auto found = lookup(doc, p.instance->symbol);
        if (found.ambiguous)
          return S::ambiguous_symbol;
        if (found.index == none)
          return S::missing_symbol;
        const auto &e = doc.elements[found.index];
        const auto &name = f.classes.at(e.class_id).name;
        if (name != "FamilySymbol" && name != "MasterImportSymbol" &&
            name != "SlaveImportSymbol")
          return S::wrong_type;
        auto m = detail::matrix4::multiply(out.frames[occ.frame].to_root,
                                           rfa_instance_matrix(*p.instance));
        auto target = definition(found.index);
        if (active.contains({target, 0}))
          return S::cycle;
        enter(id, none, frame(target, id, m), 0);
        return S::projected;
      };
      // Both definition() and enter() can reallocate the indexed arrays.
      auto status = resolve();
      if (status == S::projected)
        continue;
      occ.status = status;
    }
    active.erase({occ.definition, occ.object});
    stack.pop_back();
  }
  return out;
}
} // namespace
RfaAssembly rfa_assembly(const RfaData &f, Id partition, Id document,
                         Id element, const Options &opts) {
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  return read_assembly(f, partition, document, element, budget);
}
namespace {
struct FamilyRoot {
  RfaAssembly assembly;
  bool verified = false;
};
using FamilyRoots = std::map<std::pair<Id, Id>, FamilyRoot>;
bool equal_definitions(const RfaData &, const RfaAssembly &, Budget &);
NwfRfaAssembly read_nwf_assembly(const Project &p, Id node, Id path,
                                 Id partition, Budget &budget,
                                 FamilyRoots *roots = nullptr) {
  using S = NwfRfaAssembly::Status;
  const auto &child = p.nodes.at(node);
  auto entity_path = [](const NwfPath &s) {
    return (s.flags & 8) && s.entity && s.entity < none;
  };
  const auto &parent_source = p.sources.at(p.nodes.at(child.parent).source);
  check(bool(parent_source.nwf), "expected SceneSet owner");
  const auto &nwf = *parent_source.nwf;
  const auto &ref = nwf.references.at(child.reference);
  const auto &data = p.sources.at(child.source).rfa;
  if (!data || ref.plugin != "LcNwcLoaderPlugin:lcldrevit" ||
      !entity_path(nwf.paths.at(path)))
    throw Error("expected NWF family occurrence and entity path");
  const auto &doc = data->partitions.at(partition).documents.at(0);
  NwfRfaAssembly out;
  out.node = node;
  out.owner = child.parent;
  out.partition = partition;
  out.path = path;
  auto current = path;
  while (nwf.paths[current].type != 32) {
    const auto &saved = nwf.paths[current];
    if (saved.flags & 8) {
      budget.take(1, sizeof(NwfRfaAssembly::Entity));
      if (!entity_path(saved)) {
        out.status = S::missing_entity;
        return out;
      }
      out.entities.push_back({current, none, {}});
    }
    if (saved.parent >= current) {
      out.status = S::file_mismatch;
      return out;
    }
    current = saved.parent;
  }
  const auto &file = nwf.paths[current];
  out.file_guid = file.guid != RfaGuid{};
  if (out.file_guid
          ? (file.guid != ref.source_guid && file.guid != ref.reference_guid)
          : (file.name.empty() || file.name != ref.name)) {
    out.status = S::file_mismatch;
    return out;
  }
  std::reverse(out.entities.begin(), out.entities.end());
  for (auto &part : out.entities) {
    const auto &saved = nwf.paths[part.path];
    const auto id = static_cast<Id>(saved.entity);
    auto found = lookup(doc, id);
    if (found.ambiguous) {
      out.status = S::ambiguous_entity;
      return out;
    }
    if (found.index == none) {
      out.status = S::missing_entity;
      return out;
    }
    part.element = found.index;
    if (saved.guid != RfaGuid{}) {
      if (auto guid = rfa_element_guid(*data, id)) {
        part.guid_match = *guid == saved.guid;
        if (!*part.guid_match) {
          out.status = S::guid_mismatch;
          return out;
        }
      }
    }
  }
  if (out.entities.empty()) {
    out.status = S::missing_entity;
    return out;
  }
  const auto root = out.entities.front().element;
  const RfaAssembly *shared = nullptr;
  if (roots) {
    // Use partition 0 as a comparison baseline. Reuse its topology across
    // occurrences only if every reached definition agrees in all partitions.
    if (out.entities.front().guid_match != true)
      return out;
    auto [it, fresh] = roots->try_emplace({child.source, root});
    auto &cached = it->second;
    if (fresh) {
      budget.take(1, sizeof(FamilyRoot) + 64);
      cached.assembly = read_assembly(*data, partition, 0, root, budget);
      for (const auto &o : cached.assembly.occurrences)
        if (o.status != RfaOccurrence::Status::projected)
          return out;
      cached.verified = equal_definitions(*data, cached.assembly, budget);
    }
    if (!cached.verified)
      return out;
    shared = &cached.assembly;
  } else {
    out.assembly = read_assembly(*data, partition, 0, root, budget);
  }
  const auto &assembly = shared ? *shared : out.assembly;
  std::optional<RfaMatrix> base;
  if ((ref.load_flags & 2) && !(ref.load_flags & ~3u) &&
      !ref.orientation_flag) {
    base = detail::reference_unit_transform(3, detail::matrix4::identity(), ref,
                                            nwf.linear_units)
               .matrix;
  }
  // A frame can advance the prefix only through its own placement parent.
  budget.take(assembly.frames.size(), sizeof(Id));
  std::vector<Id> matched(assembly.frames.size());
  // Repeated links for the same symbol consume one placement. Compute
  // each run once, even for many occurrences of a shared definition.
  budget.take(out.entities.size(), sizeof(Id));
  std::vector<Id> after(out.entities.size());
  for (size_t end = after.size(); end; --end) {
    after[end - 1] = end < after.size() && out.entities[end - 1].element ==
                                               out.entities[end].element
                         ? after[end]
                         : static_cast<Id>(end);
  }
  for (Id i = 0; i < assembly.frames.size(); ++i) {
    const auto &fr = assembly.frames[i];
    Id from = 0;
    if (fr.placement != none) {
      auto parent = assembly.occurrences.at(fr.placement).frame;
      from = matched.at(parent);
      if (!from)
        continue;
    }
    const auto &def = assembly.definitions.at(fr.definition);
    if (from >= out.entities.size() ||
        out.entities[from].element != def.element)
      continue;
    from = after[from];
    matched[i] = from;
    if (from != out.entities.size())
      continue;
    budget.take(1, sizeof(NwfRfaAssembly::Target));
    auto &t = out.targets.emplace_back();
    t.frame = i;
    if (!base)
      continue;
    t.to_owner = detail::matrix4::multiply(*base, fr.to_root);
    for (double v : *t.to_owner)
      if (!std::isfinite(v))
        throw Error("nonfinite NWF family placement");
    const auto &geometry = doc.elements.at(def.element).geometry;
    if (!geometry)
      continue;
    t.tight_bounds = rfa_transform_bounds(*t.to_owner, geometry->tight_bounds);
    if (const auto &box = nwf.paths[path].bounds_bit16) {
      double err = 0;
      for (unsigned j = 0; j < 6; ++j) {
        auto delta = std::abs((*box)[j] - (*t.tight_bounds)[j]);
        if (!std::isfinite(delta))
          throw Error("invalid NWF family bounds difference");
        err = std::max(err, delta);
      }
      t.max_bounds_error = err;
    }
  }
  if (!out.targets.empty())
    out.status = S::matched;
  return out;
}
// A source ID alone cannot resolve an incremental save. Compare all three
// records for every definition reached by this assembly, including symbols
// that occur off the selected branch. Equal bytes and unique local IDs let
// us reuse the topology from one partition without selecting a revision.
bool equal_definitions(const RfaData &f, const RfaAssembly &a, Budget &budget) {
  auto &primary = f.partitions.front().documents.front();
  for (auto &part : f.partitions) {
    budget.take(1);
    if (part.documents.empty() || part.documents.front().content_key)
      return false;
    auto &other = part.documents.front();
    if (&primary == &other)
      continue;
    for (auto &def : a.definitions) {
      budget.take(1);
      auto &e = primary.elements.at(def.element);
      auto index = lookup(other, e.id).index;
      if (index == none)
        return false;
      auto &candidate = other.elements.at(index);
      for (size_t i = 0; i < e.records.size(); ++i) {
        const auto &left = e.records[i].data,
                   &right = candidate.records[i].data;
        if (left.size() != right.size())
          return false;
        budget.bytes(left.size());
        if (left != right)
          return false;
      }
    }
  }
  return true;
}
struct FamilySlot {
  Id node = none, frame = none;
  bool marked = false, conflict = false;
  std::optional<double> edge, tight;
};
void family_endpoint(const Project &p, const NwfData &nwf, Id link,
                     std::vector<FamilySlot> &slots, double scale,
                     Budget &budget, FamilyRoots &roots) {
  const auto &path = nwf.paths[link];
  const auto node = slots[link].node;
  const auto &f = *p.sources.at(p.nodes.at(node).source).rfa;
  if (!f.diagnostics.empty() || f.partitions.empty() ||
      f.partitions[0].documents.empty())
    return;
  // Do not splice a chain through an unverified entity or a second file.
  for (Id i = link; i != 0; i = nwf.paths[i].parent) {
    budget.take(1);
    const auto &s = nwf.paths[i];
    if (s.type == 32)
      break;
    if (i != link &&
        (s.terminal || s.bounds_bit16 || s.bounds_bit32 || (s.flags & 256)))
      return;
    if (!(s.flags & 8) && (s.flags & 512))
      return;
  }
  auto a = read_nwf_assembly(p, node, link, 0, budget, &roots);
  if (!a.file_guid || a.status != NwfRfaAssembly::Status::matched ||
      a.targets.size() != 1 || !a.targets[0].to_owner ||
      a.entities.front().guid_match != true)
    return;
  for (auto &e : a.entities) {
    const auto &saved = nwf.paths[e.path];
    if ((saved.flags & 512) && e.guid_match != true)
      return;
  }
  const auto &assembly =
      roots.at({p.nodes[node].source, a.entities.front().element}).assembly;
  const auto &t = a.targets[0];
  const auto &frames = assembly.frames;
  const auto &def = assembly.definitions.at(frames.at(t.frame).definition);
  const auto &box = *path.bounds_bit16;
  for (int k = 0; k < 3; k++)
    if (!std::isfinite(box[k]) || !std::isfinite(box[k + 3]) ||
        box[k] > box[k + 3])
      return;
  for (auto &e : def.topology.edges)
    budget.take(e.interior.size() + 2);
  auto edges = rfa_edge_bounds(def.topology, *t.to_owner);
  if (!edges.sides || edges.unlocated)
    return;
  double delta = 0;
  for (int k = 0; k < 6; k++) {
    double d = std::abs(edges.bounds[k] - box[k]) * scale;
    if (!std::isfinite(d) || d > 1e-6)
      return;
    delta = std::max(delta, d);
  }
  // Reconstruct the prefix from this exact frame, keeping repetitions of
  // the same saved symbol distinct in the path table.
  auto frame = t.frame;
  auto prev = none;
  for (auto it = a.entities.rbegin(); it != a.entities.rend(); ++it) {
    if (prev != none && prev != it->element) {
      auto parent = frames.at(frame).placement;
      frame = assembly.occurrences.at(parent).frame;
    }
    prev = it->element;
    auto &slot = slots[it->path];
    if (slot.frame != none && slot.frame != frame)
      slot.conflict = true;
    slot.frame = frame;
  }
  slots[link].edge = delta;
  if (t.max_bounds_error)
    slots[link].tight = *t.max_bounds_error * scale;
  for (Id i = link; i != 0 && !slots[i].marked; i = nwf.paths[i].parent)
    slots[i].marked = true;
}
} // namespace

NwfRfaAssembly nwf_rfa_assembly(const Project &p, Id node, Id path,
                                Id partition, const Options &opts) {
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  return read_nwf_assembly(p, node, path, partition, budget);
}
NwfRfaAssembly native_rfa_assembly(const Project &p, Id target, Id partition,
                                   const Options &opts) {
  check(target < p.rfa_targets.size(), "invalid native RFA target");
  const auto &t = p.rfa_targets[target];
  check(t.kind == NativeRfaTarget::Kind::entity && t.node < p.nodes.size(),
        "expected native RFA entity");
  const auto &node = p.nodes[t.node];
  const auto &data = p.sources.at(node.source).rfa;
  check(data && partition < data->partitions.size(),
        "invalid native RFA partition");
  auto a = nwf_rfa_assembly(p, t.node, t.link, partition, opts);
  check(a.status == NwfRfaAssembly::Status::matched &&
            data->partitions[partition]
                    .documents.at(0)
                    .elements.at(a.entities.back().element)
                    .id == t.entity,
        "native RFA identity mismatch");
  std::erase_if(a.targets, [&](auto &item) { return item.frame != t.frame; });
  check(a.targets.size() == 1, "native RFA placement mismatch");
  return a;
}
void detail::bind_rfa_paths(Project &p, Id owner, std::span<Id> ids,
                            double scale, const Options &opts) {
  const auto &nwf = *p.sources.at(p.nodes.at(owner).source).nwf;
  check(ids.size() == nwf.paths.size(), "RFA path table size");
  Budget budget{opts.max_objects, opts.max_decoded_chunk};
  budget.take(ids.size(), sizeof(Id) + sizeof(FamilySlot));
  std::vector<FamilySlot> slots(ids.size());
  FamilyRoots roots;
  for (Id i = 0; i < ids.size(); ++i) {
    const auto &s = nwf.paths[i];
    auto &slot = slots[i];
    Id file = ids[i];
    ids[i] = none;
    if (!i || s.parent >= i || !(s.flags & 1) || (s.flags & 128) ||
        s.bounds_bit32)
      continue;
    if (s.type == 32) {
      if (file != none && s.parent == 0 && (s.flags & 512) &&
          s.guid != RfaGuid{} && !s.bounds_bit16 && !(s.flags & (8 | 256))) {
        slot.node = file;
        slot.marked = true;
      }
      continue;
    }
    if (!s.parent || slots[s.parent].node == none ||
        (s.type != 53 && s.type != 22) ||
        (s.flags & 8 && (!s.entity || s.entity >= none)) ||
        ((s.flags & 256) && (s.type != 22 || s.fragment_checksums.empty())) ||
        (s.type == 22 && !s.terminal))
      continue;
    slot.node = slots[s.parent].node;
    if (!s.terminal || !(s.flags & 8) || !s.bounds_bit16 || !(scale > 0) ||
        !std::isfinite(scale))
      continue;
    try {
      family_endpoint(p, nwf, i, slots, scale, budget, roots);
    } catch (const LimitError &) {
      throw;
    } catch (const Error &error) {
      // The failed root stays unverified. Other roots can still resolve.
      budget.take(1, sizeof(std::string) + 64 + std::strlen(error.what()));
      p.warnings.push_back("RFA path " + std::to_string(i) + ": " +
                           error.what());
    }
  }
  using Kind = NativeRfaTarget::Kind;
  for (Id i = 1; i < ids.size(); ++i) {
    const auto &slot = slots[i];
    if (!slot.marked || slot.conflict)
      continue;
    auto &s = nwf.paths[i];
    auto parent = ids[s.parent];
    if (s.parent && parent == none)
      continue;
    budget.take(1, sizeof(NativeRfaTarget));
    check(p.rfa_targets.size() < none &&
              p.rfa_targets.size() < opts.max_objects,
          "RFA target limit");
    ids[i] = static_cast<Id>(p.rfa_targets.size());
    auto &t = p.rfa_targets.emplace_back();
    t.node = slot.node;
    t.link = i;
    t.parent = parent;
    if (s.flags & 8) {
      t.kind = Kind::entity;
      t.entity = static_cast<Id>(s.entity);
      t.frame = slot.frame;
      t.edge_error = slot.edge;
      t.tight_error = slot.tight;
    } else if (s.parent)
      t.kind = Kind::branch;
  }
}
std::optional<RfaGuid> rfa_element_guid(const RfaData &data, Id entity) {
  auto it = std::lower_bound(data.elements.begin(), data.elements.end(), entity,
                             [](auto &r, Id key) { return r.id < key; });
  if (it == data.elements.end() || it->id != entity || it->original == none ||
      !data.history)
    return {};
  const auto &h = *data.history;
  if (h.subsequence_deficit || h.next_sequence != h.episodes.size() ||
      it->created >= h.next_sequence || !data.increment_table ||
      !data.increment_table->permutation.empty())
    return {};
  auto guid = h.episodes[h.next_sequence - 1 - it->created].guid;
  if (guid == RfaGuid{})
    return {};
  for (unsigned j = 0; j < 4; j++)
    guid[15 - j] ^= static_cast<uint8_t>(it->original >> (8 * j));
  return guid;
}
#include "rfa_conversion.inc"
} // namespace nwd
