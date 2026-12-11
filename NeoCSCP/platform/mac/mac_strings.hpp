#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace neo::mac {

// Cached UTF-8 catalogs in Contents/Resources/i18n. UI values fall back to
// English and then to the id; untranslated menu labels keep their base text.

// One UI string in the requested locale ("en" fallback).
std::string mac_ui_string(const std::string& id, const std::string& locale);

// The ids of the table, in the order of the table.  The unit checks of
// the i18n walk them, so every text of the table is checked (TEM-0249).
std::vector<std::string> mac_ui_string_ids();

// The codepoints the Japanese texts of the table need beyond the
// charset of the atlas of the menu (the kanji).  The builder of the
// atlas adds them to the charset of the "ja" locale, so every text of
// the table renders in the canvas (TEM-0253).  TEM-0249: the blocks of
// the ideographs of the "ja" locale carry the kanji already, so the
// extra charset holds the symbols of the texts only.
std::vector<std::uint32_t> mac_ui_ja_extra_charset();

// The label overrides of the menu for a locale: a map from the
// English label of a menu node to its label in the locale.  Labels
// that read the same in the locale (proper nouns, numbers, unit
// strings) are absent.  For "en" the map is empty.
const std::map<std::string, std::string>& mac_menu_label_overrides(
    const std::string& locale);

// Characters used by the local UI strings and menu overrides.
std::vector<std::uint32_t> mac_locale_text_charset(const std::string& locale);

// Explicit locale wins; system tags are resolved by base language.
std::string mac_resolve_ui_locale(const std::string& system_language,
                                  const std::string& setting);

// Legacy en/ja menu settings follow the UI locale. A new locale can
// explicitly override just the menu labels.
std::string mac_resolve_menu_locale(const std::string& ui_locale, const std::string& menu_setting);

}  // namespace neo::mac
