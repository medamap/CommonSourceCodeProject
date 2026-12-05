// The policy test of the home folder wizard of the app's own GUI
// (TEM-0241).  The wizard is a portable state machine: the test needs no
// window and no AppKit.

#include "mac_home_wizard.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using neo::KeyPhase;
using neo::mac::MacHostKeyEvent;
using neo::mac::MacHomeWizard;
using neo::mac::MacPointerEvent;
using neo::mac::MacPointerPhase;

namespace {

MacHostKeyEvent key(std::uint32_t code, KeyPhase phase = KeyPhase::Down) {
  MacHostKeyEvent e;
  e.native_code = code;
  e.phase = phase;
  return e;
}

MacPointerEvent pointer(std::int32_t x, std::int32_t y, MacPointerPhase phase,
                        std::uint64_t time, std::uint64_t clicks = 1) {
  MacPointerEvent e;
  e.x = x;
  e.y = y;
  e.phase = phase;
  e.buttons = phase == MacPointerPhase::Down ? 1u : 0u;
  e.timestamp_ms = time;
  e.native_click_count = clicks;
  return e;
}

constexpr std::uint32_t kUp = 126;
constexpr std::uint32_t kDown = 125;
constexpr std::uint32_t kLeft = 123;
constexpr std::uint32_t kReturn = 36;
constexpr std::uint32_t kEscape = 53;

// A key press of the host: the key-down carries the decision, the key-up
// retires the key (as the AppKit layer does).
MacHomeWizard::Decision press(MacHomeWizard& wizard, std::uint32_t code) {
  const MacHomeWizard::Decision decision = wizard.key(key(code));
  wizard.key(key(code, KeyPhase::Up));
  return decision;
}

// TEM-0253: the first run offers exactly three choices.  The provider of
// the shell answers with them; the rows of the browsing that the wizard
// used to show are not part of the stage any more.
std::vector<MacHomeWizard::Row> rows_of(const std::string& browse) {
  return {
      {MacHomeWizard::RowKind::UseCurrent, "use", browse},
      {MacHomeWizard::RowKind::Documents, "documents", browse + "/Documents"},
      {MacHomeWizard::RowKind::AppSupport, "appsupport", browse + "/Library"},
  };
}

}  // namespace

int main() {
  const neo::Rect viewport{0, 0, 800, 600};
  const auto layout = MacHomeWizard::layout(viewport);
  assert(layout.panel.width > 0 && layout.panel.height > 0);
  assert(layout.title.height > 0 && layout.path_field.height > 0);
  assert(layout.list.height > 0 && layout.footer.height > 0);
  assert(layout.list.y > layout.path_field.y);
  // TEM-0253: the legend of the keys is a band inside the panel, at its
  // bottom (it used to sit at the bottom edge of the window).
  assert(layout.footer.y > layout.panel.y);
  assert(layout.footer.y + layout.footer.height <=
         layout.panel.y + layout.panel.height);
  assert(layout.footer.x >= layout.panel.x);
  assert(layout.footer.x + layout.footer.width <=
         layout.panel.x + layout.panel.width);
  // The content of the dialog is larger than the old wizard (16 * 0.9).
  assert(layout.content_height > 16 * 0.9);

  MacHomeWizard wizard;
  wizard.set_row_provider([]() { return rows_of("/home/user"); });

  // --- the opening -------------------------------------------------------
  assert(!wizard.is_open());
  assert(wizard.open("/home/user"));
  assert(wizard.is_open());
  assert(wizard.stage() == MacHomeWizard::Stage::Location);
  // TEM-0253: exactly the three choices of the first run.
  assert(wizard.rows().size() == 3);
  assert(wizard.rows()[0].kind == MacHomeWizard::RowKind::UseCurrent);
  assert(wizard.rows()[1].kind == MacHomeWizard::RowKind::Documents);
  assert(wizard.rows()[2].kind == MacHomeWizard::RowKind::AppSupport);
  assert(wizard.selected() == 0);
  assert(wizard.decision() == MacHomeWizard::Decision::None);
  assert(!wizard.open("/home/user"));  // re-entry is ignored

  // --- the cursor keys move the selection --------------------------------
  assert(press(wizard, kDown) == MacHomeWizard::Decision::None);
  assert(wizard.selected() == 1);
  // A key repeat does not move the selection twice.
  auto repeated = key(kDown);
  repeated.repeat = true;
  wizard.key(repeated);
  assert(wizard.selected() == 1);
  wizard.key(key(kDown, KeyPhase::Up));
  assert(press(wizard, kUp) == MacHomeWizard::Decision::None);
  assert(wizard.selected() == 0);

  // --- the choice of the folder and its confirmation ---------------------
  assert(press(wizard, kReturn) == MacHomeWizard::Decision::None);
  assert(wizard.stage() == MacHomeWizard::Stage::Confirm);
  assert(wizard.chosen_path() == "/home/user");
  assert(wizard.rows().size() == 2);
  assert(wizard.rows()[0].kind == MacHomeWizard::RowKind::Accept);
  assert(wizard.rows()[1].kind == MacHomeWizard::RowKind::Back);

  // The second row goes back to the list.
  assert(press(wizard, kDown) == MacHomeWizard::Decision::None);
  assert(wizard.selected() == 1);
  assert(press(wizard, kReturn) == MacHomeWizard::Decision::None);
  assert(wizard.stage() == MacHomeWizard::Stage::Location);

  // The Documents row chooses its own path.
  assert(press(wizard, kDown) == MacHomeWizard::Decision::None);
  assert(wizard.selected() == 1);
  assert(press(wizard, kReturn) == MacHomeWizard::Decision::None);
  assert(wizard.stage() == MacHomeWizard::Stage::Confirm);
  assert(wizard.chosen_path() == "/home/user/Documents");
  // The confirmation decides.
  assert(press(wizard, kReturn) == MacHomeWizard::Decision::Accepted);
  assert(wizard.decision() == MacHomeWizard::Decision::Accepted);

  // --- the folder of the app (TEM-0253) ----------------------------------
  // The wizard starts in the folder the app sits in, and the first
  // choice is that folder.
  MacHomeWizard app_folder;
  app_folder.set_row_provider([]() { return rows_of("/apps/NeoCSCP"); });
  app_folder.open("/apps/NeoCSCP");
  assert(app_folder.app_folder() == "/apps/NeoCSCP");
  assert(app_folder.rows()[0].path == "/apps/NeoCSCP");
  assert(app_folder.path_field_text() == "/apps/NeoCSCP");
  assert(press(app_folder, kReturn) == MacHomeWizard::Decision::None);
  assert(app_folder.stage() == MacHomeWizard::Stage::Confirm);
  assert(app_folder.chosen_path() == "/apps/NeoCSCP");

  // --- the left key changes nothing (there is no browsing any more) ------
  MacHomeWizard left_key;
  left_key.set_row_provider([]() { return rows_of("/home/user"); });
  left_key.open("/home/user");
  assert(press(left_key, kLeft) == MacHomeWizard::Decision::None);
  assert(left_key.stage() == MacHomeWizard::Stage::Location);
  assert(left_key.selected() == 0);

  // --- the double click decides ------------------------------------------
  MacHomeWizard pointer_wizard;
  pointer_wizard.set_row_provider([]() { return rows_of("/home/user"); });
  pointer_wizard.open("/home/user");
  // The layout of the stage of the wizard (the hit test and the drawing
  // have to agree).
  const auto list = MacHomeWizard::layout(
      viewport, MacHomeWizard::Stage::Location, /*visible_rows=*/3);
  const auto row0 = MacHomeWizard::row_rect(list, 0);
  // The first click only selects.
  assert(pointer_wizard.pointer(pointer(row0.x + 4, row0.y + 4,
                                        MacPointerPhase::Down, 1000),
                                 viewport) == MacHomeWizard::Decision::None);
  assert(pointer_wizard.selected() == 0);
  // The second click (a double click) decides.
  assert(pointer_wizard.pointer(pointer(row0.x + 4, row0.y + 4,
                                        MacPointerPhase::Down, 1200, 2),
                                 viewport) == MacHomeWizard::Decision::None);
  assert(pointer_wizard.stage() == MacHomeWizard::Stage::Confirm);

  // --- the notices -------------------------------------------------------
  MacHomeWizard notices;
  notices.open("/home/user");
  notices.set_stage(MacHomeWizard::Stage::Done, "the home folder is set");
  assert(notices.stage() == MacHomeWizard::Stage::Done);
  assert(notices.message() == "the home folder is set");
  assert(notices.rows().size() == 2);
  assert(notices.rows()[0].kind == MacHomeWizard::RowKind::OpenInFinder);
  assert(notices.rows()[1].kind == MacHomeWizard::RowKind::Continue);
  notices.set_stage(MacHomeWizard::Stage::MissingRom, "the ROM files are missing");
  // TEM-0245: the guidance has a way forward: the user closes it with
  // "Continue" and the startup continues (the application is never ended
  // over the missing files).
  assert(notices.rows().size() == 4);
  assert(notices.rows()[0].kind == MacHomeWizard::RowKind::OpenInFinder);
  assert(notices.rows()[1].kind == MacHomeWizard::RowKind::CheckAgain);
  assert(notices.rows()[2].kind == MacHomeWizard::RowKind::Continue);
  assert(notices.rows()[3].kind == MacHomeWizard::RowKind::Quit);
  notices.set_stage(MacHomeWizard::Stage::Failed, "the folder is not writable");
  assert(notices.rows().size() == 2);
  assert(notices.rows()[0].kind == MacHomeWizard::RowKind::Retry);
  assert(notices.rows()[1].kind == MacHomeWizard::RowKind::Quit);

  // --- the cancellation --------------------------------------------------
  MacHomeWizard cancel;
  cancel.open("/home/user");
  assert(press(cancel, kEscape) == MacHomeWizard::Decision::Cancelled);
  assert(cancel.decision() == MacHomeWizard::Decision::Cancelled);
  assert(cancel.key(key(kEscape, KeyPhase::Up)) == MacHomeWizard::Decision::None);

  std::cout << "PASS mac_home_wizard_test" << std::endl;
  return 0;
}
