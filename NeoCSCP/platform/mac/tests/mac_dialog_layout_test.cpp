// The layout checks of the dialogs of the app's own GUI (TEM-0253).
//
// The dialogs (the home folder wizard and the quit confirmation) are
// drawn into the overlay of the canvas with the font atlas of the menu.
// The checks of this file are the numeric ones of the acceptance:
//
//   * the legend of the keys (the band at the bottom of the panel) lies
//     inside the panel, in every shape of the window;
//   * the effective height of the text of the content and of the legend
//     is larger than the size the old wizard used (the body of the old
//     wizard was 16 * 0.9 = 14.4 pixels, its legend 16 * 0.72 = 11.52
//     pixels);
//   * the panel fits into the window, in a landscape and in a portrait
//     window;
//   * the size of the text follows the size of the window.
//
// The test needs no window and no AppKit.

#include "mac_dialog_layout.hpp"
#include "mac_home_wizard.hpp"
#include "mac_quit_confirmation.hpp"

#include <cstdio>
#include <string>
#include <vector>

using neo::mac::MacHomeWizard;
using neo::mac::MacQuitConfirmation;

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

bool inside(const neo::Rect& inner, const neo::Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y &&
         inner.x + inner.width <= outer.x + outer.width &&
         inner.y + inner.height <= outer.y + outer.height;
}

bool fits(const neo::Rect& inner, const neo::Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y &&
         inner.x + inner.width <= outer.x + outer.width &&
         inner.y + inner.height <= outer.y + outer.height;
}

struct Viewport {
  const char* name;
  std::int32_t width;
  std::int32_t height;
};

// The reference viewports of the acceptance and the portrait one.
const Viewport kViewports[] = {
    {"landscape 2560x1660", 2560, 1660},
    {"standard 1280x800", 1280, 800},
    {"portrait 800x1280", 800, 1280},
};

// The sizes the old wizard used (the atlas of the menu is 16 pixels).
constexpr double kOldBodyScale = 0.9;
constexpr double kOldLegendScale = 0.72;

}  // namespace

int main() {
  const double old_body = neo::mac::kDialogAtlasPixelSize * kOldBodyScale;
  const double old_legend = neo::mac::kDialogAtlasPixelSize * kOldLegendScale;
  std::printf("the old wizard: the body was %.2f pixels, the legend %.2f pixels\n",
              old_body, old_legend);

  std::int32_t previous_content = 0;
  for (const Viewport& viewport : kViewports) {
    const neo::Rect rect{0, 0, viewport.width, viewport.height};
    const char* tag = viewport.name;

    // --- the wizard of the first run (three choices) --------------------
    const auto wizard = MacHomeWizard::layout(
        rect, MacHomeWizard::Stage::Location, /*visible_rows=*/3);
    std::printf(
        "[%s] wizard: panel %dx%d at %d,%d  footer %dx%d at %d,%d  "
        "content %d pixels (scale %.3f)  title %d pixels\n",
        tag, wizard.panel.width, wizard.panel.height, wizard.panel.x,
        wizard.panel.y, wizard.footer.width, wizard.footer.height,
        wizard.footer.x, wizard.footer.y, wizard.content_height,
        wizard.content_scale, wizard.title_height);
    check(inside(wizard.footer, wizard.panel),
          std::string(tag) + ": the legend of the wizard is inside the panel");
    check(fits(wizard.panel, rect),
          std::string(tag) + ": the panel of the wizard fits into the window");
    check(wizard.content_height > old_body,
          std::string(tag) + ": the body of the wizard is larger than the old one");
    check(wizard.content_height > old_legend,
          std::string(tag) + ": the legend of the wizard is larger than the old one");
    // The body text is drawn at the same size as the title of the dialog
    // (the boss, supplement 5).
    check(wizard.content_height == wizard.title_height,
          std::string(tag) + ": the body of the wizard is the size of its title");
    check(wizard.footer.y >= wizard.list.y + wizard.list.height,
          std::string(tag) + ": the legend of the wizard is below the choices");

    // --- the quit confirmation ------------------------------------------
    const auto quit = MacQuitConfirmation::layout(rect);
    std::printf(
        "[%s] quit:   panel %dx%d at %d,%d  footer %dx%d at %d,%d  "
        "content %d pixels (scale %.3f)\n",
        tag, quit.panel.width, quit.panel.height, quit.panel.x, quit.panel.y,
        quit.footer.width, quit.footer.height, quit.footer.x, quit.footer.y,
        quit.content_height, quit.content_scale);
    check(inside(quit.footer, quit.panel),
          std::string(tag) + ": the legend of the quit dialog is inside the panel");
    check(quit.footer.y >= quit.cancel_button.y + quit.cancel_button.height &&
              quit.footer.y >= quit.confirm_button.y + quit.confirm_button.height,
          std::string(tag) + ": the legend of the quit dialog is below the buttons");
    check(fits(quit.panel, rect),
          std::string(tag) + ": the panel of the quit dialog fits into the window");
    check(quit.content_height > old_body,
          std::string(tag) + ": the body of the quit dialog is larger than the old one");
    check(quit.content_height > old_legend,
          std::string(tag) + ": the legend of the quit dialog is larger than the old one");
    check(quit.content_height == quit.title_height,
          std::string(tag) + ": the body of the quit dialog is the size of its title");

    // --- the size of the text follows the size of the window -------------
    if (previous_content > 0) {
      check(wizard.content_height != previous_content,
            std::string(tag) + ": the size of the text follows the window");
    }
    previous_content = wizard.content_height;
  }

  // The reference window (1280x800) shows the content larger than the old
  // wizard did, and as large as the title of the dialog.
  const neo::Rect reference{0, 0, 1280, 800};
  const auto wizard = MacHomeWizard::layout(
      reference, MacHomeWizard::Stage::Location, /*visible_rows=*/3);
  std::printf("the reference window: the content is %.2f times the old body\n",
              static_cast<double>(wizard.content_height) / old_body);
  check(static_cast<double>(wizard.content_height) / old_body > 1.5,
        "the content of the reference window is larger than the old body");
  check(wizard.content_height == wizard.title_height,
        "the content of the reference window is the size of the title");

  std::printf("UNIT RESULT: %s (%d/%d)\n", g_fail == 0 ? "PASS" : "FAIL",
              g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
