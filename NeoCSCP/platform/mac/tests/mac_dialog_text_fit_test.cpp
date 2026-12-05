// The fit checks of the texts of the dialogs of the app's own GUI
// (TEM-0253, the supplement 5 of the boss).
//
// No text of a dialog may be cut off at the edge of the panel: the
// lines of the explanation have to fit into the inner width of the
// panel (with the margins on the left and on the right), and the rows of
// the choices and the legend of the keys have to fit as well.
//
// The check measures the texts with the font atlas of the menu (the
// advance of every glyph), so it is the real width of every line that is
// compared with the width of the panel.
//
// The test needs the atlas of the menu (CoreText): it is the only
// measurement of the real width of the text.

#include "mac_dialog_layout.hpp"
#include "mac_home_wizard.hpp"
#include "mac_menu_font.hpp"
#include "mac_quit_confirmation.hpp"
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

// The codepoints of a UTF-8 text.
std::vector<std::uint32_t> decode(const std::string& text) {
  std::vector<std::uint32_t> out;
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t codepoint = 0;
    std::size_t length = 1;
    if (lead < 0x80) {
      codepoint = lead;
    } else if ((lead & 0xE0) == 0xC0) {
      codepoint = lead & 0x1Fu;
      length = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      codepoint = lead & 0x0Fu;
      length = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      codepoint = lead & 0x07u;
      length = 4;
    } else {
      codepoint = lead;
    }
    if (index + length > text.size()) length = 1;
    for (std::size_t i = 1; i < length; ++i) {
      codepoint = (codepoint << 6) |
                  (static_cast<unsigned char>(text[index + i]) & 0x3Fu);
    }
    out.push_back(codepoint);
    index += length;
  }
  return out;
}

// The lines of a text that fit into `width` at the given scale (the
// wrapping of the drawing).
std::vector<std::string> wrap(const neo::mac::MacFontAtlas& atlas,
                               const std::string& text, std::int32_t width,
                               double scale) {
  std::vector<std::string> lines;
  std::string line;
  std::int32_t line_width = 0;
  std::size_t index = 0;
  while (index < text.size()) {
    if (text[index] == '\n') {
      lines.push_back(line);
      line.clear();
      line_width = 0;
      ++index;
      continue;
    }
    const auto lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 1;
    if (lead >= 0xF0) {
      length = 4;
    } else if (lead >= 0xE0) {
      length = 3;
    } else if (lead >= 0xC0) {
      length = 2;
    }
    if (index + length > text.size()) length = 1;
    const std::vector<std::uint32_t> one =
        decode(text.substr(index, length));
    const std::uint32_t codepoint = one.empty() ? ' ' : one.front();
    const neo::mac::MacFontGlyph& glyph = atlas.glyph(codepoint);
    const std::int32_t advance = glyph.advance > 0 ? glyph.advance : 8;
    const std::int32_t scaled =
        static_cast<std::int32_t>(static_cast<double>(advance) * scale + 0.5);
    if (!line.empty() && line_width + scaled > width) {
      lines.push_back(line);
      line.clear();
      line_width = 0;
    }
    line.append(text, index, length);
    line_width += scaled;
    index += length;
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

// The width of a line at the given scale.
std::int32_t width_of(const neo::mac::MacFontAtlas& atlas, const std::string& text,
                      double scale) {
  std::int32_t width = 0;
  for (const std::uint32_t codepoint : decode(text)) {
    const neo::mac::MacFontGlyph& glyph = atlas.glyph(codepoint);
    const std::int32_t advance = glyph.advance > 0 ? glyph.advance : 8;
    width += static_cast<std::int32_t>(static_cast<double>(advance) * scale + 0.5);
  }
  return width;
}

// The texts of the wizard in a locale.
std::vector<std::pair<std::string, std::string>> wizard_texts(
    const std::string& locale, const std::string& machine) {
  auto fill = [&](const std::string& id) {
    std::string text = neo::mac::mac_ui_string(id, locale);
    const std::size_t at = text.find("{machine}");
    if (at != std::string::npos) text.replace(at, 8, machine);
    return std::make_pair(id, text);
  };
  std::vector<std::pair<std::string, std::string>> texts;
  texts.push_back(fill("wizard.title"));
  texts.push_back(fill("wizard.first_run.info"));
  texts.push_back(fill("wizard.list.use_current"));
  texts.push_back(fill("wizard.list.documents"));
  texts.push_back(fill("wizard.list.app_support"));
  texts.push_back(fill("wizard.legend"));
  return texts;
}

struct Viewport {
  const char* name;
  std::int32_t width;
  std::int32_t height;
};

const Viewport kViewports[] = {
    {"landscape 2560x1660", 2560, 1660},
    {"standard 1280x800", 1280, 800},
    {"portrait 800x1280", 800, 1280},
};

}  // namespace

int main(int argc, char** argv) {
  const std::string font =
      argc > 1 ? argv[1] : "persistent/font/dotgothic16/DotGothic16-Regular.ttf";
  const std::string machine = argc > 2 ? argv[2] : "x1turbo";

  for (const char* locale : {"ja", "en"}) {
    const auto built = neo::mac::MacFontAtlas::build(
        font, neo::mac::mac_menu_locale_charset(locale), 16);
    if (!built.status.ok() || !built.value.has_value()) {
      std::printf("FAIL: the atlas of the %s locale could not be built: %s\n",
                  locale, built.status.detail.c_str());
      return 1;
    }
    const neo::mac::MacFontAtlas& atlas = **built.value;
    for (const Viewport& viewport : kViewports) {
      const neo::Rect rect{0, 0, viewport.width, viewport.height};
      const auto wizard = neo::mac::MacHomeWizard::layout(
          rect, neo::mac::MacHomeWizard::Stage::Location, /*visible_rows=*/3);
      const auto quit = neo::mac::MacQuitConfirmation::layout(rect);
      const std::string tag =
          std::string(locale) + " " + viewport.name;

      // --- the wizard ----------------------------------------------------
      // The title is one line.
      const std::string title =
          neo::mac::mac_ui_string("wizard.title", locale);
      const std::int32_t title_width =
          width_of(atlas, title, wizard.content_scale);
      std::printf("[%s] the title: %d pixels of %d\n", tag.c_str(),
                  title_width, wizard.title.width);
      check(title_width <= wizard.title.width,
            tag + ": the title fits into the panel");

      // The explanation is wrapped into the lines that fit.
      const std::string explanation =
          neo::mac::mac_ui_string("wizard.first_run.info", locale);
      const std::vector<std::string> lines =
          wrap(atlas, explanation, wizard.message.width, wizard.content_scale);
      std::printf("[%s] the explanation: %d lines\n", tag.c_str(),
                  static_cast<int>(lines.size()));
      bool all_fit = true;
      for (const std::string& line : lines) {
        const std::int32_t width =
            width_of(atlas, line, wizard.content_scale);
        std::printf("   the line is %d pixels of %d\n", width,
                    wizard.message.width);
        if (width > wizard.message.width) all_fit = false;
      }
      check(all_fit, tag + ": every line of the explanation fits into the panel");
      check(static_cast<std::int32_t>(lines.size()) <= wizard.message_lines,
            tag + ": the explanation fits into the band of the message");

      // The rows of the choices and the legend fit as well.  The
      // explanation is not among them: it is the text that is wrapped
      // (the check of the lines above).
      for (const auto& entry : wizard_texts(locale, machine)) {
        if (entry.first == "wizard.first_run.info") continue;
        const std::int32_t width =
            width_of(atlas, entry.second, wizard.content_scale);
        const std::int32_t room =
            entry.first == "wizard.legend" ? wizard.footer.width
                                           : wizard.list.width -
                                                 2 * wizard.margin;
        std::printf("[%s] %-24s %d pixels of %d\n", tag.c_str(),
                    entry.first.c_str(), width, room);
        check(width <= room, tag + ": " + entry.first + " fits into the panel");
      }

      // --- the notices of the wizard -------------------------------------
      // The guidance of the missing ROM/FONT files (the MissingRom stage)
      // and the completion notice (the Done stage) are messages of the
      // wizard as well: they have to fit into their band, too.
      {
        const auto missing = neo::mac::MacHomeWizard::layout(
            rect, neo::mac::MacHomeWizard::Stage::MissingRom,
            /*visible_rows=*/5);
        for (const char* id : {"wizard.missing.info", "wizard.missing.generic"}) {
          std::string text = neo::mac::mac_ui_string(id, locale);
          const std::size_t at = text.find("{machine}");
          if (at != std::string::npos) text.replace(at, 8, machine);
          const std::vector<std::string> notice_lines =
              wrap(atlas, text, missing.message.width, missing.content_scale);
          std::printf("[%s] %-24s %d lines of %d\n", tag.c_str(), id,
                      static_cast<int>(notice_lines.size()),
                      missing.message_lines);
          check(static_cast<std::int32_t>(notice_lines.size()) <=
                    missing.message_lines,
                tag + ": " + std::string(id) + " fits into the band");
          for (const std::string& line : notice_lines) {
            check(width_of(atlas, line, missing.content_scale) <=
                      missing.message.width,
                  tag + ": every line of " + std::string(id) + " fits");
          }
        }
      }

      // --- the quit confirmation -----------------------------------------
      for (const char* id : {"quit.title", "quit.cancel", "quit.confirm",
                             "quit.legend"}) {
        const std::string text = neo::mac::mac_ui_string(id, locale);
        const std::int32_t width = width_of(atlas, text, quit.content_scale);
        const std::int32_t room =
            std::string(id) == "quit.legend"
                ? quit.footer.width
                : quit.panel.width - 2 * quit.pad - 2 * quit.margin;
        std::printf("[%s] %-24s %d pixels of %d\n", tag.c_str(), id, width,
                    room);
        check(width <= room, tag + ": " + std::string(id) + " fits into the panel");
      }
    }
  }

  std::printf("UNIT RESULT: %s (%d/%d)\n", g_fail == 0 ? "PASS" : "FAIL",
              g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
