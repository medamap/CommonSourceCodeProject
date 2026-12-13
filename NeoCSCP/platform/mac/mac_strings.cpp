#include "mac_strings.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <string_view>
#include <utility>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace neo::mac {
namespace {

namespace fs = std::filesystem;
using TextMap = std::map<std::string, std::string>;
constexpr std::array<std::string_view, 6> kLocales{"en", "ja", "zh", "ko", "fr", "es"};

struct Catalog {
  TextMap ui;
  TextMap menu;
  std::vector<std::string> ui_order;
};

std::string_view base_language(std::string_view tag) {
  return tag.substr(0, tag.find_first_of("-_.@"));
}

std::string canonical_language(std::string_view tag) {
  std::string base(base_language(tag));
  for (char& c : base) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return std::find(kLocales.begin(), kLocales.end(), base) == kLocales.end()
      ? std::string{} : base;
}

fs::path resource_directory() {
  fs::path executable_dir;
#ifdef __APPLE__
  std::uint32_t size = 0;
  (void)_NSGetExecutablePath(nullptr, &size);
  std::vector<char> executable(size);
  if (size != 0 && _NSGetExecutablePath(executable.data(), &size) == 0) {
    std::error_code ec;
    const auto resolved = fs::canonical(executable.data(), ec);
    const fs::path path = ec ? fs::path(executable.data()) : resolved;
    executable_dir = path.parent_path();
    const auto contents = executable_dir.parent_path();
    // A packaged app must not silently pick up a catalog from its cwd.
    if (executable_dir.filename() == "MacOS" && contents.filename() == "Contents" &&
        contents.parent_path().extension() == ".app") {
      return contents / "Resources" / "i18n";
    }
  }
#endif
  // Bare developer builds and existing unit fixtures can run from the source
  // tree without packaging. No search outside an ancestor of that tree.
  std::error_code ec;
  const auto cwd = fs::current_path(ec);
  for (auto start : {executable_dir, ec ? fs::path{} : cwd}) {
    for (auto p = start; !p.empty(); p = p.parent_path()) {
      const auto candidate = p / "NeoCSCP/platform/mac/i18n";
      if (fs::is_regular_file(candidate / "en.txt", ec)) return candidate;
      if (p.parent_path() == p) break;
    }
  }
  return {};
}

bool decode_utf8(std::string_view text, std::vector<std::uint32_t>* out = nullptr) {
  for (std::size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i++]);
    std::uint32_t cp = 0;
    int extra = 0;
    std::uint32_t minimum = 0;
    if (lead < 0x80) cp = lead;
    else if (lead >= 0xC2 && lead <= 0xDF) { cp = lead & 0x1F; extra = 1; minimum = 0x80; }
    else if (lead >= 0xE0 && lead <= 0xEF) { cp = lead & 0x0F; extra = 2; minimum = 0x800; }
    else if (lead >= 0xF0 && lead <= 0xF4) { cp = lead & 0x07; extra = 3; minimum = 0x10000; }
    else return false;
    for (int n = 0; n < extra; ++n) {
      if (i == text.size()) return false;
      const auto ch = static_cast<unsigned char>(text[i++]);
      if ((ch & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (ch & 0x3F);
    }
    if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0) return false;
    if (out != nullptr) out->push_back(cp);
  }
  return true;
}

bool unescape(std::string_view raw, std::string* value) {
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] != '\\') { value->push_back(raw[i]); continue; }
    if (++i == raw.size()) return false;
    switch (raw[i]) {
      case '\\': value->push_back('\\'); break;
      case 'n': value->push_back('\n'); break;
      case 'r': value->push_back('\r'); break;
      case 't': value->push_back('\t'); break;
      default: return false;
    }
  }
  return !value->empty() && decode_utf8(*value);
}

std::set<std::string> placeholders(const std::string& value) {
  std::set<std::string> out;
  for (auto i = value.find('{'); i != std::string::npos; i = value.find('{', i + 1)) {
    const auto end = value.find('}', i + 1);
    if (end == std::string::npos) break;
    out.insert(value.substr(i, end - i + 1));
  }
  return out;
}

Catalog read_catalog(const fs::path& file, const Catalog* english) {
  Catalog out;
  std::ifstream in(file, std::ios::binary);
  TextMap* section = nullptr;
  std::string line;
  bool first = true;
  while (std::getline(in, line)) {
    if (first && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
    first = false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto begin = line.find_first_not_of(" \t");
    if (begin == std::string::npos || line[begin] == '#') continue;
    if (line[begin] == '[') {
      const auto name = line.substr(begin, line.find_last_not_of(" \t") - begin + 1);
      section = name == "[ui]" ? &out.ui : name == "[menu]" ? &out.menu : nullptr;
      continue;
    }
    const auto equal = line.find('=', begin);
    if (section == nullptr || equal == std::string::npos || equal == begin) continue;
    const auto key_end = line.find_last_not_of(" \t", equal - 1);
    const std::string key = line.substr(begin, key_end - begin + 1);
    std::string value;
    if (!decode_utf8(key) || !unescape(std::string_view(line).substr(equal + 1), &value)) continue;
    if (section == &out.ui && english != nullptr) {
      const auto ref = english->ui.find(key);
      if (ref == english->ui.end() || placeholders(ref->second) != placeholders(value)) continue;
    }
    if (section->emplace(key, std::move(value)).second && section == &out.ui) {
      out.ui_order.push_back(key);
    }
  }
  return out;
}

using Catalogs = std::map<std::string, Catalog>;

const Catalogs& catalogs() {
  static const auto loaded = [] {
    Catalogs data;
    const auto root = resource_directory();
    auto& english = data["en"];
    if (!root.empty()) {
      english = read_catalog(root / "en.txt", nullptr);
      for (const auto locale : kLocales) {
        if (locale == "en") continue;
        const std::string name(locale);
        Catalog local = read_catalog(root / (name + ".txt"), &english);
        local.menu.insert(english.menu.begin(), english.menu.end());
        data.emplace(name, std::move(local));
      }
    }
    return data;
  }();
  return loaded;
}

const Catalog& catalog(const std::string& locale) {
  const auto& all = catalogs();
  const auto found = all.find(canonical_language(locale));
  return found == all.end() ? all.at("en") : found->second;
}

}  // namespace

std::string mac_ui_string(const std::string& id, const std::string& locale) {
  const auto& local = catalog(locale).ui;
  if (auto item = local.find(id); item != local.end()) return item->second;
  const auto& english = catalog("en").ui;
  if (auto item = english.find(id); item != english.end()) return item->second;
  return id;
}

std::vector<std::string> mac_ui_string_ids() { return catalog("en").ui_order; }

std::vector<std::uint32_t> mac_ui_ja_extra_charset() {
  std::vector<std::uint32_t> out;
  std::set<std::uint32_t> seen;
  for (const auto& id : catalog("en").ui_order) {
    std::vector<std::uint32_t> points;
    (void)decode_utf8(mac_ui_string(id, "ja"), &points);
    for (const auto cp : points) {
      if (cp > 0x7E && !(cp >= 0x3000 && cp <= 0x30FF) && seen.insert(cp).second) out.push_back(cp);
    }
  }
  return out;
}

std::vector<std::uint32_t> mac_locale_text_charset(const std::string& locale) {
  std::set<std::uint32_t> unique;
  const auto& selected = catalog(locale);
  for (const auto* text : {&selected.ui, &selected.menu}) {
    for (const auto& item : *text) {
      std::vector<std::uint32_t> points;
      (void)decode_utf8(item.second, &points);
      for (const auto cp : points) if (cp >= 0x20 && cp != 0x7F) unique.insert(cp);
    }
  }
  return {unique.begin(), unique.end()};
}

const std::map<std::string, std::string>& mac_menu_label_overrides(const std::string& locale) {
  return catalog(locale).menu;
}

std::string mac_resolve_ui_locale(const std::string& system_language,
                                  const std::string& setting) {
  if (const auto explicit_locale = canonical_language(setting); !explicit_locale.empty()) {
    return explicit_locale;
  }
  const auto system_locale = canonical_language(system_language);
  return system_locale.empty() ? "en" : system_locale;
}

std::string mac_resolve_menu_locale(const std::string& ui_locale, const std::string& menu_setting) {
  const auto locale = canonical_language(menu_setting);
  // en/ja were legacy atlas settings; the old shell used the UI setting for
  // labels regardless (its default INI says menu_locale=en even on a ja Mac).
  return locale.empty() || locale == "en" || locale == "ja"
      ? mac_resolve_ui_locale("", ui_locale) : locale;
}

}  // namespace neo::mac
