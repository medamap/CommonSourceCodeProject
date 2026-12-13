#include "mac_config.hpp"
#include "mac_menu_font.hpp"
#include "mac_strings.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace neo::mac;

void check(bool ok, const std::string& label) {
  if (!ok) throw std::runtime_error(label);
  std::cout << "PASS " << label << '\n';
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--bad-catalog") {
    check(mac_ui_string("volume.title", "fr") == "  valeur=deux ",
          "preserved whitespace and literal second equals from the bundle");
    check(mac_ui_string("toast.screenshot_saved", "fr") ==
              mac_ui_string("toast.screenshot_saved", "en"),
          "wrong placeholder falls back to English");
    check(mac_ui_string("toast.screenshot_failed", "fr") ==
              mac_ui_string("toast.screenshot_failed", "en"),
          "bad escape and invalid UTF-8 fall back to English");
    check(mac_menu_label_overrides("fr").at("Sound") == "Son",
          "first duplicate wins with BOM and CRLF");
    check(mac_ui_string("volume.title", "es") == mac_ui_string("volume.title", "en"),
          "missing bundled locale does not load the checkout file");
    return 0;
  }
  struct Sample { const char* locale; const char* tag; const char* title; const char* menu; };
  for (const auto& sample : {Sample{"zh","zh-Hant-TW","音量","声音"},
                            Sample{"ko","ko-KR","음량","소리"},
                            Sample{"fr","fr_CA","Volume","Son"},
                            Sample{"es","es-419","Volumen","Sonido"}}) {
    const std::string locale = sample.locale;
    std::string normalized;
    check(normalize_mac_ui_locale(locale, &normalized) && normalized == locale &&
          mac_resolve_ui_locale(sample.tag,"system") == locale &&
          mac_resolve_ui_locale("ja-JP",locale) == locale, "settings and system tags " + locale);
    check(mac_ui_string("volume.title",locale) == sample.title &&
          mac_ui_string("toast.screenshot_saved",locale).find("{file}") != std::string::npos &&
          mac_ui_string("toast.screenshot_failed",locale) != mac_ui_string("toast.screenshot_failed","en"),
          "three UI samples " + locale);
    check(mac_menu_label_overrides(locale).at("Sound") == sample.menu &&
          mac_menu_label_overrides(locale).count("Volume") == 1 &&
          mac_menu_label_overrides(locale).count("Open Home Folder") == 0,
          "two menu labels, missing label keeps base " + locale);
    check(mac_ui_string("wizard.title",locale) == mac_ui_string("wizard.title","en"),
          "missing UI key fallback " + locale);
  }
  check(mac_resolve_ui_locale("de-DE", "system") == "en" &&
        mac_ui_string("unknown.id","fr") == "unknown.id", "unknown locale and id");
  check(mac_resolve_menu_locale("ja","en") == "ja" &&
        mac_resolve_menu_locale("ja","ko") == "ko", "legacy menu behavior and explicit new override");
  MacShellConfig configured;
  std::string error;
  check(argc == 2 && load_mac_shell_config(argv[1], &configured, &error).ok() &&
        configured.ui_locale == "fr" && configured.menu_locale == "ko",
        "actual INI parsing of both locale settings");
  check(mac_menu_locale_has_codepoint("zh",0x4E2D) &&
        !mac_menu_locale_has_codepoint("zh",0x3042), "Chinese ideographs without kana");
  check(mac_menu_locale_has_codepoint("ko",0xC74C) &&
        !mac_menu_locale_has_codepoint("ko",0xD7A3), "Korean used Hangul only");
  check(mac_menu_locale_has_codepoint("fr",0x0153) &&
        mac_menu_locale_has_codepoint("fr",0x00E9) &&
        mac_menu_locale_has_codepoint("es",0x00F1) &&
        mac_menu_locale_has_codepoint("es",0x00BF), "French and Spanish Latin characters");
  const auto ja = mac_menu_locale_charset("ja");
  const auto all = mac_shared_menu_charset();
  check(all.size() > ja.size() && std::equal(ja.begin(), ja.end(), all.begin()) &&
        std::find(all.begin(),all.end(),0xC74C) != all.end(), "shared atlas preserves Japanese prefix");
}
