#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace neo::mac {

// The UI string table of the Mac shell (TEM-0156).  The strings the
// user sees are data, not literals in the code: each string has an id
// and a text per locale.  The supported locales are "en" and "ja";
// any other locale falls back to "en".
//
// Lookup rule: the text of the requested locale, else the "en" text.
// The table is complete for "en" by construction (the unit checks
// assert that every id has both texts), so a lookup never surfaces a
// bare id or an empty string for a known id.
//
// Japanese texts that render through the menu font atlas are written in
// ordinary Japanese: a word that has a kanji spelling is written with it
// (TEM-0249).  The charset of the "ja" locale carries ASCII, the CJK
// punctuation, the kana and the ideographs, so every text of the table
// and every label of the menu renders in the canvas (the blocks of the
// ideographs cover the kanji of the texts and the kanji of the file names
// of the media; see `mac_ui_ja_extra_charset` and
// `mac_menu_locale_charset`, TEM-0253 and TEM-0249).  The rule of the kana
// writing is abolished: the unit checks of the i18n follow the charset of
// the locale and not the other way round.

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

// Resolves the effective UI locale: an explicit setting ("ja" or
// "en") wins; the setting "system" (or anything else) follows the
// system language (a BCP-47 / POSIX language string such as "ja-JP"
// or "en_US"); a system language other than Japanese falls back to
// "en".
std::string mac_resolve_ui_locale(const std::string& system_language,
                                  const std::string& setting);

}  // namespace neo::mac
