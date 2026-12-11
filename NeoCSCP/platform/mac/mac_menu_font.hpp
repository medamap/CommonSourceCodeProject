#pragma once

// The locale specific font atlas of the menu of the Mac version.
//
// The font of the menu is DotGothic16 and the atlas is built for one locale:
// the atlas holds the glyphs of the character set of the locale, so the
// texture that is uploaded to the render backend holds only what the locale
// needs.
//
// The shaping of the text is decided here, on the GUI side of the port: the
// render backends never ask an operating system for a font and never shape a
// text themselves.  The atlas is a coverage atlas: the alpha of a pixel is
// the coverage of the glyph, and the colour of the glyph comes from the draw
// command that samples it.
//
// The builder of the atlas is mac_menu_font.mm.  It is the only module of the
// port that talks to CoreText, and it does so on the host side of the port:
// the atlas is a texture like any other texture of the port.

#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// One glyph of the atlas.
//
// The source rectangle is the tight box of the coverage of the glyph in the
// atlas.  The left and the vertical offsets place the box on the pen of the
// text: the left offset is measured from the pen, the vertical offset is
// measured from the baseline of the line.
struct MacFontGlyph {
  Rect source{};
  std::int32_t advance = 0;
  std::int32_t offset_left = 0;
  std::int32_t offset_up = 0;
  std::int32_t offset_down = 0;
};

// The character set of a locale.
//
// The set of a locale is the ASCII range for every locale, plus the
// characters of the locale itself (TEM-0249).  The Japanese locale adds
// the CJK punctuation, the kana and the ideographs (the kanji of the
// texts and the kanji of the file names of the media), because the texts
// of the Japanese locale are written with them.  The blocks belong to the
// locale that uses them: a locale of another script (a Chinese one) adds
// the punctuation and the ideographs, and no kana, so it never depends on
// the kana of the Japanese locale.
std::vector<std::uint32_t> mac_menu_locale_charset(const std::string& locale);
// One atlas for the runtime switcher, retaining the Japanese base ordering.
std::vector<std::uint32_t> mac_shared_menu_charset();

// True when the codepoint is in the character set of the locale.
bool mac_menu_locale_has_codepoint(const std::string& locale, std::uint32_t codepoint);

// The atlas of one locale.
class MacFontAtlas {
 public:
  ~MacFontAtlas();
  MacFontAtlas(const MacFontAtlas&) = delete;
  MacFontAtlas& operator=(const MacFontAtlas&) = delete;

  // Builds the atlas of the given font file for the given character set.
  //
  // The pixel size is the size of the em box of the font: DotGothic16 is a
  // 16 pixel font, so the half width glyphs advance by 8 pixels and the
  // full width glyphs by 16 pixels.
  //
  // The atlas holds the tight box of the coverage of every glyph of the
  // character set, packed in rows (TEM-0249): the boxes are as wide as
  // their ink, so the atlas of a locale with thousands of kanji stays
  // inside the maximum size of a texture.  The build fails when the atlas
  // does not fit in a texture.
  static Result<std::shared_ptr<const MacFontAtlas>> build(const std::string& font_path,
                                                          const std::vector<std::uint32_t>& charset,
                                                          std::int32_t pixel_size);

  // The pixels of the atlas: the RGBA8 coverage of the glyphs, row major.
  const std::vector<std::uint8_t>& pixels() const { return pixels_; }
  std::uint32_t width() const { return width_; }
  std::uint32_t height() const { return height_; }

  // The glyph of a codepoint.  A codepoint that is not in the atlas has a
  // zero source rectangle.
  const MacFontGlyph& glyph(std::uint32_t codepoint) const;

  // The height of a line of text, in pixels.
  std::int32_t line_height() const { return line_height_; }

  // The height of the baseline of a line above the top of the line.
  std::int32_t ascent() const { return ascent_; }

  // The number of the glyphs of the atlas.
  std::size_t glyph_count() const { return glyphs_.size(); }

 private:
  MacFontAtlas();

  std::vector<std::uint8_t> pixels_;
  std::vector<MacFontGlyph> glyphs_;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::int32_t line_height_ = 0;
  std::int32_t ascent_ = 0;
};

} // namespace neo::mac
