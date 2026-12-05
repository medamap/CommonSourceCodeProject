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

MacHostKeyEvent typed(std::uint32_t code, const std::string& text) {
  MacHostKeyEvent e = key(code);
  e.text = text;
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
constexpr std::uint32_t kDelete = 51;
constexpr std::uint32_t kA = 0;

// A key press of the host: the key-down carries the decision, the key-up
// retires the key (as the AppKit layer does).
MacHomeWizard::Decision press(MacHomeWizard& wizard, std::uint32_t code) {
  const MacHomeWizard::Decision decision = wizard.key(key(code));
  wizard.key(key(code, KeyPhase::Up));
  return decision;
}

MacHomeWizard::Decision press_typed(MacHomeWizard& wizard, std::uint32_t code,
                                    const std::string& text) {
  const MacHomeWizard::Decision decision = wizard.key(typed(code, text));
  wizard.key(key(code, KeyPhase::Up));
  return decision;
}

std::vector<MacHomeWizard::Row> rows_of(const std::string& browse) {
  return {
      {MacHomeWizard::RowKind::UseCurrent, "use", browse},
      {MacHomeWizard::RowKind::Documents, "documents", browse + "/Documents"},
      {MacHomeWizard::RowKind::AppSupport, "appsupport", browse + "/Library"},
      {MacHomeWizard::RowKind::CustomPath, "custom", browse},
      {MacHomeWizard::RowKind::Directory, "sub", browse + "/sub"},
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
  assert(layout.footer.y > layout.panel.y);

  MacHomeWizard wizard;
  wizard.set_row_provider([]() { return rows_of("/home/user"); });

  // --- the opening -------------------------------------------------------
  assert(!wizard.is_open());
  assert(wizard.open("/home/user"));
  assert(wizard.is_open());
  assert(wizard.stage() == MacHomeWizard::Stage::Location);
  assert(wizard.rows().size() == 6);  // five rows of the provider and the parent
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

  // --- the browsing ------------------------------------------------------
  MacHomeWizard browse;
  browse.set_row_provider([]() { return rows_of("/home/user"); });
  browse.open("/home/user");
  // The sub folder is the fifth row of the provider (the parent is the last).
  for (int i = 0; i < 4; ++i) press(browse, kDown);
  assert(browse.selected() == 4);
  assert(press(browse, kReturn) == MacHomeWizard::Decision::None);
  assert(browse.browse_dir() == "/home/user/sub");
  assert(browse.stage() == MacHomeWizard::Stage::Location);
  // The left key goes to the parent folder.
  assert(press(browse, kLeft) == MacHomeWizard::Decision::None);
  assert(browse.browse_dir() == "/home/user");

  // --- the typed path ----------------------------------------------------
  MacHomeWizard custom;
  custom.set_row_provider([]() { return rows_of("/home/user"); });
  custom.open("/home/user");
  for (int i = 0; i < 3; ++i) press(custom, kDown);
  assert(custom.selected() == 3);
  assert(press(custom, kReturn) == MacHomeWizard::Decision::None);
  assert(custom.stage() == MacHomeWizard::Stage::Custom);
  assert(custom.typed_path() == "/home/user");
  press_typed(custom, kA, "/x");
  assert(custom.typed_path() == "/home/user/x");
  custom.key(key(kDelete));
  assert(custom.typed_path() == "/home/user/");
  assert(press(custom, kReturn) == MacHomeWizard::Decision::None);
  assert(custom.stage() == MacHomeWizard::Stage::Confirm);
  assert(custom.chosen_path() == "/home/user/");

  // --- the double click decides ------------------------------------------
  MacHomeWizard pointer_wizard;
  pointer_wizard.set_row_provider([]() { return rows_of("/home/user"); });
  pointer_wizard.open("/home/user");
  const auto list = MacHomeWizard::layout(viewport);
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
