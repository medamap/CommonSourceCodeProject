// The locale specific font atlas of the menu of the Mac version.
//
// This is the only module of the port that asks the operating system for a
// font.  It builds the coverage atlas of DotGothic16 for the character set
// of one locale and it decides the shaping of the text: the glyphs are
// placed on the pen of the line and the pen advances by the advance of the
// glyph.  The render backends never see a font: they sample the coverage
// atlas with the colour of the draw command.
//
// The atlas is built on the host side of the port, so the product code of
// the port stays free of the operating system, and the texture that is
// uploaded to the backend is a plain RGBA8 image like any other.

#include "mac_menu_font.hpp"

#include "mac_strings.hpp"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <vector>

namespace neo::mac {
namespace {

// The cell of the atlas.  It holds the coverage of one glyph.
constexpr std::uint32_t kCellSize = 40;
// The pen inside the cell, and the height of the baseline above the bottom
// of the cell.
constexpr std::int32_t kPenX = 8;
constexpr std::int32_t kBaseline = 20;

// The width of the atlas, in pixels.  The atlas packs the tight boxes of
// the glyphs in rows of this width (TEM-0249).  The width is a multiple of
// 64 pixels, so the bytes of a row of the RGBA8 texture are a multiple of
// 256 bytes, the alignment Metal wants for the upload of a texture.
constexpr std::uint32_t kAtlasWidth = 1024;
// The empty pixels between two boxes of a row of the atlas.  The glyphs
// are drawn with the nearest filter, so the boxes do not have to be
// apart, but a gap keeps the box of a glyph out of the texel of its
// neighbour.
constexpr std::uint32_t kBoxGap = 1;
// The maximum size of a texture of the render backend.  The atlas is one
// texture, so it has to fit in it (Metal: 16 384 pixels).
constexpr std::uint32_t kMaxTextureDimension = 16384;

// The blocks of the character set of a locale.
//
// The character set of a locale is "the ASCII range plus the characters
// of the locale" (TEM-0249).  The blocks belong to the locale that uses
// them: the kana are in the Japanese locale only, so the locale of
// another script (a Chinese one) never depends on them.  The blocks of
// the ideographs are the coverage of the font: a codepoint the font does
// not have is skipped by the builder of the atlas.

// The CJK punctuation (every CJK locale).
constexpr std::uint32_t kPunctuationFirst = 0x3000;
constexpr std::uint32_t kPunctuationLast = 0x303F;
// The kana (the Japanese locale only).
constexpr std::uint32_t kKanaFirst = 0x3040;
constexpr std::uint32_t kKanaLast = 0x30FF;
// The ideographs: the extension A of the unified block.
constexpr std::uint32_t kIdeographExtAFirst = 0x3400;
constexpr std::uint32_t kIdeographExtALast = 0x4DBF;
// The ideographs: the unified block.
constexpr std::uint32_t kIdeographUnifiedFirst = 0x4E00;
constexpr std::uint32_t kIdeographUnifiedLast = 0x9FFF;
// The ideographs: the compatibility block.
constexpr std::uint32_t kIdeographCompatFirst = 0xF900;
constexpr std::uint32_t kIdeographCompatLast = 0xFAFF;

Status font_error(const char* detail) { return Status{Status::Unavailable, detail}; }

// One rasterized glyph, before it is placed in the atlas.
struct RasterizedGlyph {
  std::uint32_t codepoint = 0;
  std::vector<std::uint8_t> coverage;
  std::int32_t width = 0;
  std::int32_t height = 0;
  std::int32_t advance = 0;
  std::int32_t offset_left = 0;
  std::int32_t offset_up = 0;
};

// The place of a glyph in the atlas: the left and the top of its box.
struct Placement {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

void append_range(std::vector<std::uint32_t>& charset, std::uint32_t first,
                  std::uint32_t last) {
  for (std::uint32_t codepoint = first; codepoint <= last; ++codepoint) {
    charset.push_back(codepoint);
  }
}

// The ideographs of the font.  Every locale of a CJK script has them, so
// the kanji of the texts and the kanji of the file names of the media are
// drawn (TEM-0249).
void append_ideographs(std::vector<std::uint32_t>& charset) {
  append_range(charset, kIdeographExtAFirst, kIdeographExtALast);
  append_range(charset, kIdeographUnifiedFirst, kIdeographUnifiedLast);
  append_range(charset, kIdeographCompatFirst, kIdeographCompatLast);
}

// True when the codepoint is in one of the blocks of the locale.
bool in_blocks(std::uint32_t codepoint, bool kana, bool ideographs) {
  if (codepoint >= kPunctuationFirst && codepoint <= kPunctuationLast) return true;
  if (kana && codepoint >= kKanaFirst && codepoint <= kKanaLast) return true;
  if (ideographs) {
    if (codepoint >= kIdeographExtAFirst && codepoint <= kIdeographExtALast) return true;
    if (codepoint >= kIdeographUnifiedFirst && codepoint <= kIdeographUnifiedLast) return true;
    if (codepoint >= kIdeographCompatFirst && codepoint <= kIdeographCompatLast) return true;
  }
  return false;
}

// The blocks of the locale: the kana and the ideographs.
struct LocaleBlocks {
  bool kana = false;
  bool ideographs = false;
};

LocaleBlocks blocks_of_locale(const std::string& locale) {
  if (locale == "ja") return LocaleBlocks{true, true};
  // Chinese retains the existing ideographs and punctuation, without kana.
  if (locale == "zh") return LocaleBlocks{false, true};
  return LocaleBlocks{false, false};
}

} // namespace

std::vector<std::uint32_t> mac_menu_locale_charset(const std::string& language) {
  const auto locale = mac_resolve_ui_locale("", language);
  std::vector<std::uint32_t> charset;
  charset.reserve(8192);
  // The ASCII range is in every locale.
  for (std::uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
    charset.push_back(codepoint);
  }
  // The arrows of the key-hint line of the menu footer (TEM-0160): the text
  // is fixed for every locale, so the glyphs are in every locale too.
  charset.push_back(0x2191);  // upwards arrow
  charset.push_back(0x2193);  // downwards arrow

  // The characters of the locale itself (TEM-0249): the CJK punctuation of
  // every CJK locale, the kana of the Japanese locale and the ideographs
  // of the coverage of the font.
  const LocaleBlocks blocks = blocks_of_locale(locale);
  if (blocks.kana || blocks.ideographs) {
    append_range(charset, kPunctuationFirst, kPunctuationLast);
    if (blocks.kana) append_range(charset, kKanaFirst, kKanaLast);
    if (blocks.ideographs) append_ideographs(charset);
  }
  if (blocks.kana) {
    // The codepoints the Japanese texts of the UI string table need beyond
    // the blocks of the locale (the symbols they use).  TEM-0253: the
    // texts of the table are written in kanji, so the atlas has to carry
    // them (the table names them itself, so the charset follows the texts).
    for (const std::uint32_t codepoint : mac_ui_ja_extra_charset()) {
      if (in_blocks(codepoint, blocks.kana, blocks.ideographs)) continue;
      charset.push_back(codepoint);
    }
  }
  if (locale == "fr" || locale == "es") {
    append_range(charset, 0x00A0, 0x00FF);  // printable Latin-1
    if (locale == "fr") {
      for (const std::uint32_t cp : {0x0152, 0x0153, 0x0178, 0x2019}) charset.push_back(cp);
    } else {
      charset.push_back(0x2019);
    }
  }
  if (locale == "ko" || locale == "fr" || locale == "es") {
    std::set<std::uint32_t> seen(charset.begin(), charset.end());
    for (const auto cp : mac_locale_text_charset(locale)) {
      if (seen.insert(cp).second) charset.push_back(cp);
    }
  }
  return charset;
}

bool mac_menu_locale_has_codepoint(const std::string& language, std::uint32_t cp) {
  if ((cp >= 0x20 && cp <= 0x7E) || cp == 0x2191 || cp == 0x2193) return true;
  const auto locale = mac_resolve_ui_locale("", language);
  const LocaleBlocks blocks = blocks_of_locale(locale);
  if (in_blocks(cp, blocks.kana, blocks.ideographs)) return true;
  if (locale == "ja") {
    const auto extra = mac_ui_ja_extra_charset();
    return std::find(extra.begin(), extra.end(), cp) != extra.end();
  }
  if (locale == "ko" || locale == "fr" || locale == "es") {
    const auto charset = mac_menu_locale_charset(locale);
    return std::find(charset.begin(), charset.end(), cp) != charset.end();
  }
  return false;
}

std::vector<std::uint32_t> mac_shared_menu_charset() {
  auto charset = mac_menu_locale_charset("ja");
  std::set<std::uint32_t> seen(charset.begin(), charset.end());
  for (const std::string locale : {"zh", "ko", "fr", "es"}) {
    for (const auto cp : mac_menu_locale_charset(locale)) {
      if (seen.insert(cp).second) charset.push_back(cp);
    }
  }
  return charset;
}

MacFontAtlas::MacFontAtlas() = default;

MacFontAtlas::~MacFontAtlas() = default;

const MacFontGlyph& MacFontAtlas::glyph(std::uint32_t codepoint) const {
  static const MacFontGlyph empty{};
  if (codepoint >= glyphs_.size()) return empty;
  return glyphs_[codepoint];
}

Result<std::shared_ptr<const MacFontAtlas>> MacFontAtlas::build(
    const std::string& font_path, const std::vector<std::uint32_t>& charset,
    std::int32_t pixel_size) {
  if (font_path.empty()) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        Status{Status::InvalidArgument, "the font of the menu has no path"},
        std::nullopt};
  }
  if (charset.empty() || pixel_size <= 0) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        Status{Status::InvalidArgument, "the charset or the size of the menu font is empty"},
        std::nullopt};
  }

  CFStringRef path_string =
      CFStringCreateWithCString(kCFAllocatorDefault, font_path.c_str(), kCFStringEncodingUTF8);
  if (path_string == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the path of the menu font is not a string"), std::nullopt};
  }
  CFURLRef url = CFURLCreateWithFileSystemPath(kCFAllocatorDefault, path_string,
                                                kCFURLPOSIXPathStyle, false);
  CFRelease(path_string);
  if (url == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the path of the menu font is not a url"), std::nullopt};
  }
  CGDataProviderRef raw = CGDataProviderCreateWithURL(url);
  CFRelease(url);
  if (raw == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the font of the menu cannot be read"), std::nullopt};
  }
  CFDataRef data = CGDataProviderCopyData(raw);
  CGDataProviderRelease(raw);
  if (data == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the font of the menu has no data"), std::nullopt};
  }
  CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
  CFRelease(data);
  CGFontRef cg_font = CGFontCreateWithDataProvider(provider);
  CGDataProviderRelease(provider);
  if (cg_font == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the font of the menu is not a font"), std::nullopt};
  }
  CTFontRef font = CTFontCreateWithGraphicsFont(cg_font, static_cast<CGFloat>(pixel_size),
                                                 nullptr, nullptr);
  CGFontRelease(cg_font);
  if (font == nullptr) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        font_error("the font of the menu cannot be scaled"), std::nullopt};
  }

  const auto ascent = static_cast<std::int32_t>(std::ceil(CTFontGetAscent(font)));
  const auto descent = static_cast<std::int32_t>(std::ceil(CTFontGetDescent(font)));

  auto atlas = std::shared_ptr<MacFontAtlas>(new MacFontAtlas());
  atlas->line_height_ = ascent + descent;
  atlas->ascent_ = ascent;
  std::uint32_t highest = 0;
  for (const auto codepoint : charset) highest = std::max(highest, codepoint);
  atlas->glyphs_.resize(highest + 1);

  // The raster of one glyph: the cell of the atlas, with the pen in the
  // middle of the cell and the baseline near its bottom.
  std::vector<std::uint8_t> cell(kCellSize * kCellSize * 4, 0);
  std::vector<RasterizedGlyph> built;
  built.reserve(charset.size());

  // The context of the raster is made once: the atlas of a locale with
  // thousands of kanji rasterizes thousands of glyphs (TEM-0249), and a
  // context per glyph is the slowest part of the build.
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGContextRef context = CGBitmapContextCreate(
      cell.data(), kCellSize, kCellSize, 8, kCellSize * 4, space,
      kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
  CGColorSpaceRelease(space);
  if (context == nullptr) {
    CFRelease(font);
    return Result<std::shared_ptr<const MacFontAtlas>>{
        Status{Status::OutOfMemory, "the cell of the menu font cannot be allocated"},
        std::nullopt};
  }
  // The dot matrix look of the font: the coverage is not smoothed.
  CGContextSetShouldAntialias(context, false);
  CGContextSetBlendMode(context, kCGBlendModeCopy);

  for (const auto codepoint : charset) {
    // A codepoint that is already in the atlas (the character set holds a
    // codepoint twice) is rasterized once.
    if (atlas->glyphs_[codepoint].source.width != 0) continue;
    const UniChar character = static_cast<UniChar>(codepoint);
    CGGlyph glyph = 0;
    if (!CTFontGetGlyphsForCharacters(font, &character, &glyph, 1)) continue;
    CGSize advance = CGSizeZero;
    CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, &advance, 1);

    // The line of the one character: the line knows the font, so the glyph
    // is drawn with the font of the atlas and not with the font of the
    // context.
    CFStringRef text = CFStringCreateWithCharacters(kCFAllocatorDefault, &character, 1);
    if (text == nullptr) continue;
    const void* keys[] = {kCTFontAttributeName};
    const void* values[] = {font};
    CFDictionaryRef attributes = CFDictionaryCreate(
        kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef attributed =
        CFAttributedStringCreate(kCFAllocatorDefault, text, attributes);
    if (attributes != nullptr) CFRelease(attributes);
    CFRelease(text);
    if (attributed == nullptr) continue;
    CTLineRef line = CTLineCreateWithAttributedString(attributed);
    CFRelease(attributed);
    if (line == nullptr) continue;

    std::fill(cell.begin(), cell.end(), static_cast<std::uint8_t>(0));
    CGContextSetTextPosition(context, CGFloat(kPenX), CGFloat(kBaseline));
    CTLineDraw(line, context);
    CFRelease(line);

    // The tight box of the coverage.  The rows of the bitmap of a context
    // run from the top to the bottom, like the rows of the atlas.
    std::int32_t top = -1, bottom = -1, left = -1, right = -1;
    for (std::uint32_t row = 0; row < kCellSize; ++row) {
      const std::uint32_t source_row = row;
      for (std::uint32_t column = 0; column < kCellSize; ++column) {
        const std::size_t offset =
            (static_cast<std::size_t>(source_row) * kCellSize + column) * 4;
        if (cell[offset + 3] == 0) continue;
        if (top < 0) top = static_cast<std::int32_t>(row);
        bottom = static_cast<std::int32_t>(row);
        if (left < 0 || static_cast<std::int32_t>(column) < left) {
          left = static_cast<std::int32_t>(column);
        }
        if (right < 0 || static_cast<std::int32_t>(column) > right) {
          right = static_cast<std::int32_t>(column);
        }
      }
    }
    if (top < 0) continue;

    RasterizedGlyph entry;
    entry.codepoint = codepoint;
    entry.width = right - left + 1;
    entry.height = bottom - top + 1;
    entry.coverage.resize(static_cast<std::size_t>(entry.width) * entry.height);
    for (std::int32_t row = 0; row < entry.height; ++row) {
      const std::uint32_t source_row = static_cast<std::uint32_t>(top + row);
      for (std::int32_t column = 0; column < entry.width; ++column) {
        const std::size_t offset =
            (static_cast<std::size_t>(source_row) * kCellSize + (left + column)) * 4;
        entry.coverage[static_cast<std::size_t>(row) * entry.width + column] = cell[offset + 3];
      }
    }
    entry.advance = static_cast<std::int32_t>(std::lround(advance.width));
    entry.offset_left = left - kPenX;
    // The baseline of the line, measured from the top of the cell.
    const std::int32_t baseline_from_top = static_cast<std::int32_t>(kCellSize) - kBaseline;
    entry.offset_up = baseline_from_top - top;
    built.push_back(std::move(entry));
  }
  CGContextRelease(context);
  CFRelease(font);

  // The atlas holds the tight boxes of the glyphs, packed in rows: a row is
  // as wide as the atlas, and the height of a row is the height of its
  // tallest box (TEM-0249).  The rasterisation cell (the 40x40 pixels with
  // the pen in the middle) is not stored in the atlas: a grid of the cells
  // would need a texture of 17 840 pixels of height for the kanji of the
  // font, over the 16 384 pixels a texture may have, so the boxes are
  // packed tightly instead.  The offsets of a glyph are measured from the
  // pen and from the baseline, so they do not change with the place of the
  // box in the atlas: every glyph is drawn as it was drawn before.
  std::vector<Placement> places;
  places.reserve(built.size());
  std::uint32_t pen_x = 0;
  std::uint32_t row_y = 0;
  std::uint32_t row_height = 0;
  std::uint32_t used_width = 0;
  for (const auto& item : built) {
    const auto width = static_cast<std::uint32_t>(item.width);
    const auto height = static_cast<std::uint32_t>(item.height);
    if (pen_x + width > kAtlasWidth) {
      pen_x = 0;
      row_y += row_height;
      row_height = 0;
    }
    places.push_back(Placement{pen_x, row_y});
    used_width = std::max(used_width, pen_x + width);
    pen_x += width + kBoxGap;
    row_height = std::max(row_height, height);
  }
  const std::uint32_t atlas_height = row_y + row_height;
  // The width of the atlas is the width that the boxes use, rounded up to
  // a multiple of 64 pixels (the alignment of the rows of the texture).
  atlas->width_ = ((used_width + 63) / 64) * 64;
  atlas->height_ = std::max(atlas_height, 1u);
  if (atlas->width_ > kMaxTextureDimension || atlas->height_ > kMaxTextureDimension) {
    return Result<std::shared_ptr<const MacFontAtlas>>{
        Status{Status::Unavailable, "the atlas of the menu font does not fit in a texture"},
        std::nullopt};
  }
  atlas->pixels_.assign(static_cast<std::size_t>(atlas->width_) * atlas->height_ * 4, 0);

  std::size_t index = 0;
  for (const auto& item : built) {
    const Placement& place = places[index];
    ++index;
    for (std::int32_t row = 0; row < item.height; ++row) {
      for (std::int32_t column = 0; column < item.width; ++column) {
        const std::size_t destination =
            (static_cast<std::size_t>(place.y + static_cast<std::uint32_t>(row)) * atlas->width_ +
             (place.x + static_cast<std::uint32_t>(column))) * 4;
        const std::uint8_t coverage =
            item.coverage[static_cast<std::size_t>(row) * item.width + column];
        // The atlas is white with the coverage as its alpha: the colour of
        // a glyph comes from the draw command that samples the atlas.
        atlas->pixels_[destination + 0] = coverage;
        atlas->pixels_[destination + 1] = coverage;
        atlas->pixels_[destination + 2] = coverage;
        atlas->pixels_[destination + 3] = coverage;
      }
    }
    MacFontGlyph entry;
    entry.source = Rect{static_cast<std::int32_t>(place.x), static_cast<std::int32_t>(place.y),
                        item.width, item.height};
    entry.advance = item.advance;
    entry.offset_left = item.offset_left;
    entry.offset_up = item.offset_up;
    entry.offset_down = item.height - item.offset_up;
    atlas->glyphs_[item.codepoint] = entry;
  }

  return Result<std::shared_ptr<const MacFontAtlas>>{Status{}, atlas};
}

} // namespace neo::mac
