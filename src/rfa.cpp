#include "nwd/rfa.hpp"
#include <algorithm>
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
struct Budget {
  uint64_t objects, remaining;
  void take(size_t n, size_t width = 1) {
    check(n <= objects && n < none && n <= remaining / width,
          "RFA object limit");
    objects -= n;
    remaining -= n * width;
  }
  void bytes(size_t n) {
    check(n <= remaining, "RFA decoded size limit");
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
  Budget budget;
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
} // namespace
RfaGraph rfa_graph(const RfaData &f, const RfaRecord &record,
                   const Options &options) {
  check(record.data.size() <= options.max_decoded_chunk,
        "RFA graph size limit");
  return GraphReader{f,
                     {record.data},
                     {options.max_objects, options.max_decoded_chunk},
                     {},
                     {}}
      .parse(record.root_wire_id);
}
std::span<const uint8_t> RfaGraph::bytes(const RfaRecord &record,
                                         Id index) const {
  const auto &v = values.at(index);
  check(v.offset <= v.end && v.end <= record.data.size(),
        "RFA value outside record");
  return View(record.data).subspan(v.offset, v.end - v.offset);
}
namespace {
struct TopologyReader {
  const RfaData &f;
  const RfaRecord &record;
  RfaTopology result;
  Budget b;
  const RfaValue &value(const RfaObject &o, std::string_view name) const {
    for (Id i = o.first; i < o.first + o.count; i++) {
      const auto &v = result.graph.values[i];
      if (f.classes[v.schema].fields[v.field].name == name)
        return v;
    }
    throw Error("missing RFA topology field: " + std::string(name));
  }
  template <class T> T raw(const RfaValue &v) const {
    check(v.end - v.offset == sizeof(T), "RFA topology field width");
    return Cursor{record.data, v.offset}.get<T>();
  }
  template <class T = Id>
  T get(const RfaObject &o, std::string_view name) const {
    return raw<T>(value(o, name));
  }
  Id target(const RfaValue &v) const {
    check(v.kind == RfaValue::Kind::reference, "RFA topology reference");
    return v.target;
  }
  Id ref(const RfaObject &o, std::string_view name) const {
    return target(value(o, name));
  }
  const RfaValue &child(const RfaValue &a, Id i) const {
    check(a.kind == RfaValue::Kind::array && i < a.count, "RFA topology array");
    return result.graph.values[a.first + i];
  }
  std::array<Id, 2> pair(const RfaObject &o, std::string_view name) const {
    auto &a = value(o, name);
    check(a.count == 2, "RFA edge side count");
    return {target(child(a, 0)), target(child(a, 1))};
  }
  std::vector<Id> links(const RfaObject &o, std::string_view name) {
    const auto &a = value(o, name);
    check(a.kind == RfaValue::Kind::array, "RFA topology links");
    b.take(a.count, sizeof(Id));
    std::vector<Id> ids;
    ids.reserve(a.count);
    for (Id i = 0; i < a.count; i++)
      ids.push_back(target(child(a, i)));
    return ids;
  }
  using Kind = RfaTopology::Index::Kind;
  template <class T> T &add(std::vector<T> &items, Id id, Kind k) {
    b.take(1, sizeof(T));
    result.by_object[id] = {k, static_cast<Id>(items.size())};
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
} // namespace
RfaTopology rfa_topology(const RfaData &f, const RfaElement &e,
                         const Options &options) {
  TopologyReader reader{
      f, e.records[2], {}, {options.max_objects, options.max_decoded_chunk}};
  auto &out = reader.result;
  out.graph = rfa_graph(f, e.records[2], options);
  reader.b.take(out.graph.objects.size(), sizeof(RfaObject));
  reader.b.take(out.graph.values.size(), sizeof(RfaValue));
  reader.b.take(out.graph.objects.size(), sizeof(RfaTopology::Index));
  out.by_object.resize(out.graph.objects.size());
  for (Id i = 0; i < out.graph.objects.size(); i++)
    reader.project(i);
  reader.order();
  return std::move(out);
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
std::vector<RfaPathCandidate> rfa_path_candidates(const Project &p, Id owner,
                                                  Id path) {
  const auto &root = p.nodes.at(owner);
  const auto &nwf = p.sources.at(root.source).nwf;
  check(bool(nwf), "RFA binding requires a SceneSet owner");
  const auto &saved = nwf->paths.at(path);
  if (!(saved.flags & 8) || !saved.entity || saved.entity >= none)
    return {};
  auto link = path;
  while (nwf->paths[link].type != 32) {
    auto parent = nwf->paths[link].parent;
    if (parent >= link)
      return {};
    link = parent;
  }
  const auto &file = nwf->paths[link];
  const bool guid = std::any_of(file.guid.begin(), file.guid.end(),
                                [](auto x) { return x != 0; });
  if (!guid && file.name.empty())
    return {};
  std::vector<RfaPathCandidate> result;
  for (Id i = 0; i < p.nodes.size(); i++) {
    const auto &node = p.nodes[i];
    if (node.parent != owner || node.reference == none || node.source == none)
      continue;
    const auto &ref = nwf->references.at(node.reference);
    const auto &data = p.sources.at(node.source).rfa;
    if (!data || ref.plugin != "LcNwcLoaderPlugin:lcldrevit")
      continue;
    if (guid ? (file.guid != ref.reference_guid && file.guid != ref.source_guid)
             : file.name != ref.name)
      continue;
    std::optional<bool> guid_match;
    if (saved.guid != RfaGuid{}) {
      if (auto candidate =
              rfa_element_guid(*data, static_cast<Id>(saved.entity)))
        guid_match = *candidate == saved.guid;
    }
    for (Id j = 0; j < data->partitions.size(); j++) {
      if (data->partitions[j].documents.empty())
        continue;
      const auto &doc = data->partitions[j].documents.front();
      auto it = std::lower_bound(
          doc.by_id.begin(), doc.by_id.end(), saved.entity,
          [&](Id k, uint64_t key) { return doc.elements[k].id < key; });
      for (; it != doc.by_id.end() && doc.elements[*it].id == saved.entity;
           ++it)
        result.push_back({i, j, *it, guid_match});
    }
  }
  return result;
}
} // namespace nwd
