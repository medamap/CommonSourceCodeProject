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
#include <vector>

namespace neo::mac {
namespace {

// The cell of the atlas.  It holds the coverage of one glyph.
constexpr std::uint32_t kCellSize = 40;
// The number of the cells in one row of the atlas.
constexpr std::uint32_t kColumns = 16;
// The pen inside the cell, and the height of the baseline above the bottom
// of the cell.
constexpr std::int32_t kPenX = 8;
constexpr std::int32_t kBaseline = 20;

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

} // namespace

std::vector<std::uint32_t> mac_menu_locale_charset(const std::string& locale) {
  std::vector<std::uint32_t> charset;
  charset.reserve(256);
  // The ASCII range is in every locale.
  for (std::uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
    charset.push_back(codepoint);
  }
  // The arrows of the key-hint line of the menu footer (TEM-0160): the text
  // is fixed for every locale, so the glyphs are in every locale too.
  charset.push_back(0x2191);  // upwards arrow
  charset.push_back(0x2193);  // downwards arrow
  // The Japanese locale adds the CJK punctuation and the kana.
  if (locale == "ja" || locale == "ja_JP" || locale == "ja-JP") {
    for (std::uint32_t codepoint = 0x3000; codepoint <= 0x30FF; ++codepoint) {
      charset.push_back(codepoint);
    }
    // TEM-0253: the Japanese texts of the UI string table are written in
    // kanji, so the atlas has to carry the kanji they use (the table
    // names them itself, so the charset follows the texts).
    for (const std::uint32_t codepoint : mac_ui_ja_extra_charset()) {
      charset.push_back(codepoint);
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

  for (const auto codepoint : charset) {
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
    CGContextSetTextPosition(context, CGFloat(kPenX), CGFloat(kBaseline));
    CTLineDraw(line, context);
    CGContextRelease(context);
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
  CFRelease(font);

  // The atlas is a grid of the cells, in the order of the character set.
  const auto rows = static_cast<std::uint32_t>((built.size() + kColumns - 1) / kColumns);
  atlas->width_ = kColumns * kCellSize;
  atlas->height_ = std::max(rows, 1u) * kCellSize;
  atlas->pixels_.assign(static_cast<std::size_t>(atlas->width_) * atlas->height_ * 4, 0);

  std::size_t index = 0;
  for (const auto& item : built) {
    const auto cell_x = static_cast<std::uint32_t>(index % kColumns) * kCellSize;
    const auto cell_y = static_cast<std::uint32_t>(index / kColumns) * kCellSize;
    ++index;
    for (std::int32_t row = 0; row < item.height; ++row) {
      for (std::int32_t column = 0; column < item.width; ++column) {
        const std::size_t destination =
            (static_cast<std::size_t>(cell_y + static_cast<std::uint32_t>(row)) * atlas->width_ +
             (cell_x + static_cast<std::uint32_t>(column))) * 4;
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
    entry.source = Rect{static_cast<std::int32_t>(cell_x), static_cast<std::int32_t>(cell_y),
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
