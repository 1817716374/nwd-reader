#include "internal.hpp"
#include "utf8.hpp"
#include <map>

namespace nwd {
using detail::require;
struct NameResources::Impl {
  struct Entry {
    std::string raw;
    std::optional<std::string> display;
    enum State { fresh, visiting, done } state = fresh;
    uint32_t depth = 1;
  };
  std::map<std::string, Entry, std::less<>> entries;

  void parse(std::string_view file, const NameResourceLimits &limits) {
    require(file.find('\0') == file.npos && detail::is_valid_utf8(file),
            "invalid UTF-8 name resource");
    if (file.starts_with("\xef\xbb\xbf"))
      file.remove_prefix(3);
    auto line = [&]() {
      require(!file.empty(), "truncated name resource");
      auto end = file.find('\n');
      auto text = file.substr(0, end);
      file.remove_prefix(end == file.npos ? file.size() : end + 1);
      if (text.ends_with('\r'))
        text.remove_suffix(1);
      require(text.find('\r') == text.npos, "invalid name resource line");
      return text;
    };
    auto trim = [](std::string_view s) {
      return s.substr(0, s.find_last_not_of(" \t") + 1);
    };
    bool utf8 = false;
    while (!file.empty()) {
      auto key = trim(line());
      if (key.empty() || key.front() == '#')
        continue;
      if (key == "$utf8") {
        utf8 = true;
        continue;
      }
      bool multi = key.ends_with("={");
      require(utf8 && (multi || key.ends_with('=')),
              "unsupported name resource syntax");
      key.remove_suffix(multi ? 2 : 1);
      require(!key.empty() && key.front() != '$' &&
                  std::all_of(key.begin(), key.end(), [](unsigned char c) {
                    return c > 32 && c < 127 && c != '=';
                  }),
              "invalid name resource key");
      require(entries.size() < limits.max_entries, "name resource entry limit");
      auto [it, inserted] = entries.try_emplace(std::string(key));
      require(inserted, "duplicate name resource key");
      auto &value = it->second.raw;
      if (multi) {
        for (;;) {
          auto s = line();
          if (s == "}")
            break;
          value.append(s);
          value.push_back('\n');
        }
      } else
        value.assign(trim(line()));
    }
    require(utf8, "missing UTF-8 name resource marker");
  }

  void expand(Entry &item, uint32_t depth, uint64_t &remaining) {
    require(depth && item.state != Entry::visiting,
            "recursive name resource or depth limit");
    if (item.state == Entry::done) {
      require(item.depth <= depth, "name resource depth limit");
      return;
    }
    item.state = Entry::visiting;
    std::string text;
    auto append = [&](std::string_view fragment) {
      require(fragment.size() <= remaining, "name resource expansion limit");
      remaining -= fragment.size();
      text.append(fragment);
    };
    bool complete = true;
    std::string_view rest = item.raw;
    while (!rest.empty()) {
      auto first = rest.find("${");
      append(rest.substr(0, first));
      if (first == rest.npos)
        break;
      rest.remove_prefix(first + 2);
      auto end = rest.find('}');
      require(end != rest.npos && end, "invalid name resource substitution");
      auto it = entries.find(rest.substr(0, end));
      if (it == entries.end())
        complete = false;
      else {
        auto &child = it->second;
        expand(child, depth - 1, remaining);
        item.depth = std::max(item.depth, child.depth + 1);
        if (child.display)
          append(*child.display);
        else
          complete = false;
      }
      rest.remove_prefix(end + 1);
    }
    if (complete)
      item.display = std::move(text);
    item.state = Entry::done;
  }
};
NameResources::NameResources(std::span<const std::string_view> files,
                             NameResourceLimits limits) {
  auto table = std::make_shared<Impl>();
  require(limits.max_depth <= 128, "name resource depth above 128");
  for (auto file : files) {
    require(file.size() <= limits.max_input_bytes, "name resource input limit");
    limits.max_input_bytes -= file.size();
    table->parse(file, limits);
  }
  for (auto &[key, item] : table->entries)
    table->expand(item, limits.max_depth, limits.max_expanded_bytes);
  impl_ = std::move(table);
}
size_t NameResources::size() const noexcept {
  return impl_ ? impl_->entries.size() : 0;
}
std::optional<std::string_view> NameResources::raw(std::string_view key) const {
  require(bool(impl_), "moved-from name resources");
  auto it = impl_->entries.find(key);
  if (it == impl_->entries.end())
    return {};
  return it->second.raw;
}
std::optional<std::string_view>
NameResources::display(std::string_view key) const {
  require(bool(impl_), "moved-from name resources");
  auto it = impl_->entries.find(key);
  if (it == impl_->entries.end() || !it->second.display)
    return {};
  return *it->second.display;
}
std::optional<std::string_view>
NameResources::linear_unit(uint32_t unit) const {
  static constexpr std::string_view keys[]{
      "LcOaUnitMetres",      "LcOaUnitCentimetres", "LcOaUnitMillimetres",
      "LcOaUnitFeet",        "LcOaUnitInches",      "LcOaUnitYards",
      "LcOaUnitKilometres",  "LcOaUnitMiles",       "LcOaUnitMicrometres",
      "LcOaUnitMils",        "LcOaUnitMicroInches"};
  if (unit >= std::size(keys))
    return {};
  return display(keys[unit]);
}
} // namespace nwd
