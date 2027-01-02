#include "internal.hpp"
#include <nwd/import_report.hpp>
#include <nwd/partition.hpp>
#include <charconv>
#include <map>

namespace nwd {
namespace {
using Kind = ImportLineKind;
using View = std::string_view;
using detail::require;
bool take(View &s, View start, View end = {}) {
  if (s.size() < start.size() + end.size() || !s.starts_with(start) ||
      !s.ends_with(end))
    return false;
  s.remove_prefix(start.size());
  s.remove_suffix(end.size());
  return true;
}
std::optional<uint64_t> number(View s) {
  if (s.empty())
    return {};
  uint64_t n = 0;
  auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
  if (ec != std::errc{} || p != s.data() + s.size())
    return {};
  return n;
}
bool file_heading(View s) {
  if (s.empty() || s.front() == ' ' || s.find_first_of("\t\r\n") != s.npos)
    return false;
  auto dot = s.rfind('.');
  if (dot == s.npos || !dot || s.size() - dot != 4)
    return false;
  char suffix[3];
  for (size_t j = 0; j < 3; ++j) {
    char c = s[dot + 1 + j];
    suffix[j] = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
  }
  for (View ext : {"nwd", "nwc", "nwf", "dwg", "dxf", "rvm", "3ds", "ifc",
                   "wrl", "rvt", "rfa", "rcs", "fbx"})
    if (View(suffix, 3) == ext)
      return true;
  return false;
}
bool file_label(Kind k) {
  return k == Kind::source || k == Kind::xref || k == Kind::ignored_xref ||
         k == Kind::unloaded || k == Kind::not_found ||
         k == Kind::parsed_file || k == Kind::incomplete_file;
}
struct Pattern {
  View start, end;
  Kind kind;
};
enum class Section {
  normal,
  links,
  added,
  ignored,
  rvm,
  primitives,
  view,
  warnings,
  fbx_converted,
  fbx_failed,
  fbx_ignored,
  fbx_summary,
  conversion_warning
};
void interpret(ImportLine &line, Section &section) {
  auto s = line.text;
  if (s.empty()) {
    line.kind = Kind::blank;
    if (section != Section::rvm)
      section = Section::normal;
    return;
  }
  static constexpr std::pair<View, Section> headings[] = {
      {"Convert linked Revit files:", Section::links},
      {"以下のノードを追加:", Section::added},
      {"以下のノードを無視:", Section::ignored},
      {"Reading geometry file:", Section::rvm},
      {"正在读取几何图形文件:", Section::rvm},
      {"    Primitive counts by type:", Section::primitives},
      {"    按类型划分的图元数量:", Section::primitives},
      {"First 3D View:", Section::view},
      {"1 番目の 3D ビュー:", Section::view},
      {"Navisworks ビュー:", Section::view},
      {"Warnings:", Section::warnings},
      {"警告:", Section::warnings},
      {"変換:", Section::fbx_converted},
      {"失敗:", Section::fbx_failed},
      {"無視:", Section::fbx_ignored},
      {"概要:", Section::fbx_summary}};
  for (auto [label, kind] : headings)
    if (s == label) {
      section = kind;
      line.kind = Kind::heading;
      line.label = s;
      return;
    }
  if (s.front() == '\t') {
    auto v = s.substr(1);
    if (section == Section::view && !v.empty()) {
      line.kind = Kind::view;
      line.label = v;
    } else if (section == Section::warnings && !v.empty()) {
      line.kind =
          (v == "None" || v == "なし") ? Kind::no_warnings : Kind::warning;
      line.label = v;
    } else if (section == Section::conversion_warning && !v.empty()) {
      line.kind = Kind::warning;
      line.label = v;
    } else if (section == Section::fbx_summary && take(v, " 変換: ")) {
      auto a = v.find(", 失敗: ");
      if (a == v.npos)
        return;
      auto converted = number(v.substr(0, a));
      v.remove_prefix(a + View(", 失敗: ").size());
      auto b = v.find(", 無視: ");
      if (b == v.npos)
        return;
      auto failed = number(v.substr(0, b)),
           ignored = number(v.substr(b + View(", 無視: ").size()));
      if (converted && failed && ignored) {
        line.kind = Kind::summary;
        line.summary = ImportSummary{*converted, *failed, *ignored};
      }
    } else if (section == Section::fbx_converted ||
               section == Section::fbx_failed ||
               section == Section::fbx_ignored) {
      if (auto pos = v.find(' '); pos != v.npos && pos + 1 < v.size())
        if (auto n = number(v.substr(0, pos))) {
          line.kind = section == Section::fbx_converted ? Kind::converted
                      : section == Section::fbx_failed  ? Kind::failed
                                                        : Kind::ignored;
          line.label = v.substr(pos + 1);
          line.count = n;
        }
    } else if (section == Section::links) {
      for (auto p : {Pattern{"\t", ":Unloaded", Kind::unloaded},
                     Pattern{"\t", ":NotFound", Kind::not_found}}) {
        auto link = s;
        if (take(link, p.start, p.end) && !link.empty()) {
          line.kind = p.kind;
          line.label = link;
          return;
        }
      }
    } else if (section == Section::added || section == Section::ignored) {
      if (auto sep = s.rfind(" - "); sep != s.npos && sep > 1)
        if (auto n = number(s.substr(sep + 3))) {
          line.kind = section == Section::added ? Kind::added : Kind::ignored;
          line.label = s.substr(1, sep - 1);
          line.count = n;
        }
    }
    return;
  }
  if ((section == Section::rvm || section == Section::primitives) &&
      s.starts_with("    ")) {
    auto pos = s.find(": ");
    size_t indent = s.starts_with("        ") ? 8 : 4;
    if (pos != s.npos && pos > indent &&
        ((indent == 8) == (section == Section::primitives)))
      if (auto n = number(s.substr(pos + 2))) {
        line.kind = indent == 8 ? Kind::rvm_primitive : Kind::rvm_total;
        line.label = s.substr(indent, pos - indent);
        line.count = n;
        return;
      }
  }
  section = Section::normal;
  if (s == "Converted Keyframe Data" || s == "Entire project" ||
      s == "----------") {
    line.kind = s == "Entire project" ? Kind::project
                : s == "----------"   ? Kind::separator
                                      : Kind::converted_keyframes;
    return;
  }
  static constexpr Pattern files[] = {
      {"Some parts of ", " could not be completely converted.",
       Kind::incomplete_file},
      {"*** Data for XRef ", " ***", Kind::xref},
      {"Ignored Xref ", "", Kind::ignored_xref},
      {"構文解析 ", " 成功", Kind::parsed_file},
      {"Color definition file: ", "", Kind::color_file},
      {"颜色定义文件: ", "", Kind::color_file},
      {"RVS-file, ", ", could not be opened.", Kind::unavailable_file},
      {"RVS-file, ", ", 无法打开。", Kind::unavailable_file}};
  for (auto p : files) {
    auto v = s;
    if (take(v, p.start, p.end) && !v.empty()) {
      line.label = v;
      line.kind = p.kind;
      if (p.kind == Kind::incomplete_file)
        section = Section::conversion_warning;
      return;
    }
  }
  static constexpr Pattern counts[] = {
      {"Converted Mesh (Version ", ")", Kind::mesh_version},
      {"Loader - v", "", Kind::loader_version},
      {"    ", " primitives were degenerate and generated no geometry.",
       Kind::rvm_degenerate},
      {"    ", " 图元已经退化并且未生成任何几何图形。.", Kind::rvm_degenerate},
      {"    ", " groups were empty and were culled.", Kind::rvm_culled},
      {"    ", " 组是空的且已经被剔除。", Kind::rvm_culled},
      {"There were ", " duplicate node names in the file.",
       Kind::rvm_duplicates},
      {"Attempting to load ", " attributes files.", Kind::attribute_files},
      {"尝试载入 ", " 属性文件。", Kind::attribute_files}};
  for (auto p : counts) {
    auto v = s;
    if (take(v, p.start, p.end))
      if (auto n = number(v)) {
        line.kind = p.kind;
        line.count = n;
        line.value = v;
        return;
      }
  }
  for (auto p : {Pattern{"Processed ", "", Kind::processed},
                 Pattern{"Ignored ", "", Kind::ignored},
                 Pattern{"Converted ", "", Kind::converted},
                 Pattern{"    Ignored ", " chunks", Kind::ignored},
                 Pattern{"", " を処理済み", Kind::processed},
                 Pattern{"    Ignored ", ")", Kind::unknown_chunks}}) {
    auto v = s;
    if (!take(v, p.start, p.end))
      continue;
    View separator = p.start.empty()                  ? " 個の "
                     : p.kind == Kind::unknown_chunks ? " unknown chunks ("
                                                      : " ";
    auto pos = v.find(separator);
    if (pos != v.npos && pos + separator.size() < v.size())
      if (auto n = number(v.substr(0, pos))) {
        line.count = n;
        line.kind = p.kind;
        line.label = v.substr(pos + separator.size());
        return;
      }
  }
  auto v = s;
  if (take(v, "Missing object enabler for application \"", " objects)")) {
    auto sep = v.rfind("\" (");
    if (sep != v.npos && sep)
      if (auto n = number(v.substr(sep + 3))) {
        line.kind = Kind::missing_enabler;
        line.count = n;
        line.label = v.substr(0, sep);
        return;
      }
  }
  auto sep = s.rfind(".dll - ");
  if (sep != s.npos && sep) {
    auto rest = s.substr(sep + 7);
    for (unsigned i = 0; i < 4; ++i) {
      auto dot = rest.find('.');
      if ((dot == rest.npos) != (i == 3) || !number(rest.substr(0, dot)))
        return;
      if (i != 3)
        rest.remove_prefix(dot + 1);
    }
    line.kind = Kind::module_version;
    line.label = s.substr(0, sep + 4);
    line.value = s.substr(sep + 7);
  }
}
} // namespace

void ImportReport::parse(View text, uint64_t &budget) {
  Section section = Section::normal;
  Id source = none;
  for (size_t begin = 0; begin < text.size();) {
    require(budget && lines_.size() < none - 1, "statistics line limit");
    --budget;
    auto stop = text.find_first_of("\r\n", begin);
    if (stop == text.npos)
      stop = text.size();
    size_t end = stop;
    if (end < text.size() && text[end] == '\r')
      ++end;
    if (end < text.size() && text[end] == '\n')
      ++end;
    auto &line = lines_.emplace_back();
    line.offset = begin;
    line.end = end;
    line.text = text.substr(begin, stop - begin);
    interpret(line, section);
    if (line.kind == Kind::other && lines_.size() > 1 &&
        lines_[lines_.size() - 2].kind == Kind::blank && end < text.size() &&
        (text[end] == '\n' || text[end] == '\r') && file_heading(line.text)) {
      line.kind = Kind::source;
      line.label = line.text;
      source = static_cast<Id>(lines_.size() - 1);
      section = Section::normal;
    }
    line.source = source;
    begin = end;
  }
}

ImportReport::ImportReport(const SceneStatistics &s, uint64_t max_records) {
  parse(s.text, max_records);
}

ImportReport::ImportReport(const Scene &scene, Id block, uint64_t budget) {
  require(scene.products && block < scene.products->blocks.size() &&
              block < scene.products->chunks.size(),
          "statistics block missing");
  const auto &b = scene.products->blocks[block];
  const auto *s = std::get_if<SceneStatistics>(&b.value);
  const View key = scene.products->chunks[block].name;
  const auto sep = key.rfind('\\');
  const auto prefix = sep == key.npos ? View{} : key.substr(0, sep);
  require(s && b.status == ProductStatus::decoded &&
              key.substr(sep == key.npos ? 0 : sep + 1) == "LcOpNwdStats",
          "expected a decoded statistics block");
  parse(s->text, budget);
  require(scene.models.size() < none, "statistics model limit");
  for (Id j = 0; j < scene.models.size(); ++j)
    if (scene.models[j].name == prefix) {
      if (model_ != none) {
        model_ = none;
        return;
      }
      model_ = j;
    }
  if (model_ == none ||
      std::none_of(lines_.begin(), lines_.end(),
                   [](const ImportLine &l) { return file_label(l.kind); }))
    return;

  const auto &m = scene.models[model_];
  PartitionLightIndex partitions(m, budget);
  struct Match {
    Id part;
    unsigned fields;
  };
  std::map<View, std::vector<Match>> by_name;
  auto list = partitions.partitions();
  for (Id i = 0; i < list.size(); ++i) {
    auto add = [&](View name, unsigned flags) {
      if (name.empty())
        return;
      auto &hits = by_name[name];
      if (hits.empty() || hits.back().part != i)
        hits.push_back({i, flags});
      else
        hits.back().fields |= flags;
    };
    auto ref = list[i].object;
    const auto &graph = m.graphs.at(ref.graph);
    const auto &object = graph.objects.at(ref.object);
    auto f = partition_fields(object, scene.version);
    add(resolve_string(graph, object.name), 1);
    if (f.source_filename) {
      auto file = resolve_string(graph, *f.source_filename);
      add(file, 2);
      const auto slash = file.find_last_of("/\\");
      if (slash != file.npos)
        add(file.substr(slash + 1), 4);
    }
  }
  for (Id i = 0; i < lines_.size(); ++i) {
    auto &line = lines_[i];
    if (!file_label(line.kind))
      continue;
    auto found = by_name.find(line.label);
    if (found == by_name.end())
      continue;
    for (const auto &hit : found->second) {
      const auto &part = list[hit.part];
      auto emit = [&](Id path) {
        require(budget && candidates_.size() < none - 1,
                "statistics candidate limit");
        --budget;
        candidates_.push_back({i, part.object, path, bool(hit.fields & 1),
                               bool(hit.fields & 2), bool(hit.fields & 4)});
      };
      if (part.paths.empty())
        emit(none);
      else
        for (auto path : part.paths)
          emit(path);
    }
  }
}

std::span<const ImportCandidate>
ImportReport::candidates(Id line) const noexcept {
  auto begin =
      std::lower_bound(candidates_.begin(), candidates_.end(), line,
                       [](auto &entry, Id key) { return entry.line < key; });
  auto end =
      std::upper_bound(begin, candidates_.end(), line,
                       [](Id key, auto &entry) { return key < entry.line; });
  return {begin, end};
}
} // namespace nwd
