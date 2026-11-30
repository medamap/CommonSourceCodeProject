// TEM-0156 unit checks: the UI string table, the locale resolution,
// and the menu label overrides.
//
// Covers the table (both locales present and non-empty for every id,
// the en fallback for unknown locales), the resolver (explicit
// setting wins, system Japanese resolves to ja, anything else to
// en), the menu label overrides (every key is a real menu label,
// every Japanese label renders in the ja atlas charset: ASCII plus
// the 0x3000-0x30FF block), and the controller seam (overrides change
// the rows and restore on an empty map).
//
// Usage: test_i18n
// Exit code 0 = all checks pass.

#include "mac_config.hpp"
#include "mac_menu_data.hpp"
#include "mac_menu_view.hpp"
#include "mac_strings.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& label) {
  if (cond) {
    ++g_pass;
    std::printf("PASS %s\n", label.c_str());
  } else {
    ++g_fail;
    std::printf("FAIL %s\n", label.c_str());
  }
}

bool charset_safe(const std::string& utf8) {
  // Decode UTF-8 and require ASCII or the 0x3000-0x30FF block (the ja
  // atlas charset of mac_menu_locale_charset).
  std::size_t i = 0;
  while (i < utf8.size()) {
    const auto c = static_cast<unsigned char>(utf8[i]);
    std::uint32_t cp = 0;
    std::size_t len = 0;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else return false;
    if (i + len > utf8.size()) return false;
    for (std::size_t k = 1; k < len; ++k) {
      cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
    }
    if (!(cp <= 0x7E || (cp >= 0x3000 && cp <= 0x30FF))) return false;
    i += len;
  }
  return true;
}

}  // namespace

int main() {
  using namespace neo::mac;

  // --- The resolver ------------------------------------------------------
  check(mac_resolve_ui_locale("en-US", "system") == "en", "resolve_system_en");
  check(mac_resolve_ui_locale("ja-JP", "system") == "ja", "resolve_system_ja");
  check(mac_resolve_ui_locale("ja_JP", "system") == "ja", "resolve_system_ja_posix");
  check(mac_resolve_ui_locale("fr-FR", "system") == "en", "resolve_system_other_en");
  check(mac_resolve_ui_locale("", "system") == "en", "resolve_system_empty_en");
  check(mac_resolve_ui_locale("en-US", "ja") == "ja", "resolve_setting_ja_wins");
  check(mac_resolve_ui_locale("ja-JP", "en") == "en", "resolve_setting_en_wins");

  // --- The string table ----------------------------------------------------
  const char* kIds[] = {
      "toast.color_vision",   "toast.screenshot_saved",
      "toast.screenshot_failed", "wizard.ask.title",
      "wizard.ask.info",      "wizard.ask.documents",
      "wizard.ask.app_support", "wizard.ask.choose",
      "wizard.panel.prompt",  "wizard.done.title",
      "wizard.done.info",     "wizard.done.open",
      "wizard.done.ok",       "wizard.must.title",
      "wizard.must.info",     "wizard.must.ok",
  };
  bool table_ok = true;
  for (const char* id : kIds) {
    const std::string en = mac_ui_string(id, "en");
    const std::string ja = mac_ui_string(id, "ja");
    if (en.empty() || en == id || ja.empty() || ja == id) table_ok = false;
  }
  check(table_ok, "table_complete_both_locales");
  check(mac_ui_string("toast.screenshot_failed", "fr") ==
            mac_ui_string("toast.screenshot_failed", "en"),
        "unknown_locale_falls_back_to_en");
  check(mac_ui_string("toast.color_vision", "ja") !=
            mac_ui_string("toast.color_vision", "en"),
        "ja_text_differs_from_en");

  // --- The config key ------------------------------------------------------
  std::string canonical;
  check(normalize_mac_ui_locale("system", &canonical) && canonical == "system",
        "normalize_system");
  check(normalize_mac_ui_locale("JA", &canonical) && canonical == "ja",
        "normalize_ja_case");
  check(normalize_mac_ui_locale("", &canonical) && canonical == "system",
        "normalize_empty_is_system");
  check(!normalize_mac_ui_locale("fr", &canonical), "normalize_rejects_other");

  // --- The menu label overrides ---------------------------------------------
  const auto& nodes = mac_menu_nodes();
  std::vector<std::string> labels;
  for (const auto& n : nodes) labels.push_back(n.label);
  const auto& ja = mac_menu_label_overrides("ja");
  check(!ja.empty(), "ja_overrides_exist");
  check(mac_menu_label_overrides("en").empty(), "en_overrides_empty");
  bool keys_ok = true, safe_ok = true;
  for (const auto& pair : ja) {
    bool found = false;
    for (const auto& l : labels) {
      if (l == pair.first) { found = true; break; }
    }
    if (!found) keys_ok = false;
    if (!charset_safe(pair.second)) safe_ok = false;
  }
  check(keys_ok, "override_keys_are_real_labels");
  check(safe_ok, "ja_labels_fit_atlas_charset");
  check(ja.count("Control") == 1 && ja.at("Control") == "コントロール",
        "control_label_translated");
  check(ja.count("Draw Method") == 1, "draw_method_label_translated");

  // --- The controller seam ---------------------------------------------------
  auto controller = MacMenuController::create(
      "persistent/font/dotgothic16/DotGothic16-Regular.ttf", "ja", 16);
  check(controller.status.ok() && controller.value.has_value(),
        "menu_controller_created");
  if (controller.value.has_value()) {
    MacMenuController& menu = **controller.value;
    menu.open_root();
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    std::string first_label;
    for (const auto& row : menu.rows()) { first_label = row.label; break; }
    check(first_label == "Control", "rows_start_in_english");
    menu.set_label_overrides(ja);
    menu.open_root();
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    first_label.clear();
    for (const auto& row : menu.rows()) { first_label = row.label; break; }
    check(first_label == "コントロール", "rows_switch_to_japanese");
    menu.set_label_overrides(mac_menu_label_overrides("en"));
    menu.open_root();
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    first_label.clear();
    for (const auto& row : menu.rows()) { first_label = row.label; break; }
    check(first_label == "Control", "rows_restore_to_english");
  }

  std::printf("UNIT RESULT: %s (%d/%d)\n", g_fail == 0 ? "PASS" : "FAIL",
              g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
