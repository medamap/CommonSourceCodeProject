// TEM-0363: measure the real CoreText cmap used by the Mac font atlas.
#include "mac_menu_font.hpp"
#include "mac_strings.hpp"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <array>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace neo::mac;

namespace {
using Points = std::set<std::uint32_t>;
constexpr std::array<const char*, 6> kLocales{"en", "ja", "zh", "ko", "fr", "es"};

std::string utf8(CFStringRef s) {
  if (!s) return "";
  std::vector<char> buf(CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1);
  return CFStringGetCString(s, buf.data(), buf.size(), kCFStringEncodingUTF8) ? buf.data() : "";
}

void include(Points& points, const std::string& text) {
  auto s = CFStringCreateWithBytes(kCFAllocatorDefault,
      reinterpret_cast<const UInt8*>(text.data()), text.size(), kCFStringEncodingUTF8, false);
  if (!s) throw std::runtime_error("invalid UTF-8 in measured strings");
  const CFIndex length = CFStringGetLength(s);
  for (CFIndex i = 0; i < length; ++i) {
    std::uint32_t cp = CFStringGetCharacterAtIndex(s, i);
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < length) {
      const auto low = CFStringGetCharacterAtIndex(s, ++i);
      cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
    }
    if (cp >= 0x20 && cp != 0x7F) points.insert(cp);
  }
  CFRelease(s);
}

Points sample(const std::string& locale) {
  Points values;
  for (const std::string id : {"toast.screenshot_saved", "toast.screenshot_failed", "volume.title"}) {
    include(values, mac_ui_string(id, locale));
  }
  const auto& menu = mac_menu_label_overrides(locale);
  for (const std::string label : {"Sound", "Volume"}) {
    const auto found = menu.find(label);
    include(values, found != menu.end() ? found->second : label);
  }
  return values;
}

Points effective(const std::string& locale) {
  auto values = sample(locale);
  for (const auto& key : mac_ui_string_ids()) include(values, mac_ui_string(key, locale));
  for (const auto& item : mac_menu_label_overrides(locale)) include(values, item.second);
  return values;
}

struct Counts {
  std::size_t have = 0;
  std::size_t total = 0;
  std::string missing;
};

Counts count(CTFontRef font, const Points& points, bool list_gaps) {
  Counts out;
  out.total = points.size();
  std::ostringstream missing;
  for (const auto cp : points) {
    const UniChar single = static_cast<UniChar>(cp);
    CGGlyph glyph = 0;
    // Same one-code-unit cmap path as MacFontAtlas, never OS fallback.
    if (cp <= 0xFFFFu && CTFontGetGlyphsForCharacters(font, &single, &glyph, 1) && glyph != 0) {
      ++out.have;
    } else if (list_gaps) {
      if (missing.tellp() > 0) missing << ',';
      missing << "U+" << std::uppercase << std::hex << std::setfill('0') << std::setw(4) << cp;
    }
  }
  out.missing = missing.str();
  return out;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 3) throw std::runtime_error("expected font id and actual font path");
  const std::string id = argv[1];
  const std::string path = argv[2];
  auto url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
      reinterpret_cast<const UInt8*>(path.data()), path.size(), false);
  if (!url) throw std::runtime_error("unusable font path");
  auto raw = CGDataProviderCreateWithURL(url);
  CFRelease(url);
  if (!raw) throw std::runtime_error("font not readable");
  auto data = CGDataProviderCopyData(raw);
  CGDataProviderRelease(raw);
  if (!data) throw std::runtime_error("font payload missing");
  auto provider = CGDataProviderCreateWithCFData(data);
  CFRelease(data);
  if (!provider) throw std::runtime_error("font data provider failed");
  auto cg = CGFontCreateWithDataProvider(provider);
  CGDataProviderRelease(provider);
  if (!cg) throw std::runtime_error("invalid font file");
  auto ct = CTFontCreateWithGraphicsFont(cg, 16, nullptr, nullptr);
  CGFontRelease(cg);
  if (!ct) throw std::runtime_error("cannot construct measurement instance");
  auto version_name = CTFontCopyName(ct, kCTFontVersionNameKey);
  auto postscript_name = CTFontCopyPostScriptName(ct);
  const auto version = utf8(version_name);
  const auto postscript = utf8(postscript_name);
  if (version_name) CFRelease(version_name);
  if (postscript_name) CFRelease(postscript_name);
  const auto atlas = MacFontAtlas::build(path, mac_shared_menu_charset(), 16);
  if (!atlas.status.ok() || !atlas.value) throw std::runtime_error(atlas.status.detail);
  for (const auto* locale : kLocales) {
    const auto chars = mac_menu_locale_charset(locale);
    const auto base = count(ct, Points(chars.begin(), chars.end()), false);
    const auto text = count(ct, sample(locale), true);
    const auto all = count(ct, effective(locale), true);
    std::cout << id << '\t' << version << '\t' << postscript << '\t' << locale << '\t'
              << base.have << '\t' << base.total << '\t'
              << text.have << '\t' << text.total << '\t' << text.missing << '\t'
              << all.have << '\t' << all.total << '\t' << all.missing << '\t'
              << (*atlas.value)->width() << '\t' << (*atlas.value)->height() << '\n';
  }
  CFRelease(ct);
}
