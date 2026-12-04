#include "mac_quit_confirmation.hpp"

#include <cassert>
#include <iostream>

using neo::KeyPhase;
using neo::mac::MacHostKeyEvent;
using neo::mac::MacPointerEvent;
using neo::mac::MacPointerPhase;
using Dialog = neo::mac::MacQuitConfirmation;

static MacHostKeyEvent key(std::uint32_t code, KeyPhase phase = KeyPhase::Down) {
  MacHostKeyEvent e; e.native_code = code; e.phase = phase; return e;
}
static MacPointerEvent pointer(std::int32_t x, std::int32_t y, MacPointerPhase phase,
                               std::uint64_t time, std::uint64_t clicks = 1) {
  MacPointerEvent e; e.x = x; e.y = y; e.phase = phase;
  e.buttons = phase == MacPointerPhase::Down ? 1u : 0u;
  e.timestamp_ms = time; e.native_click_count = clicks; return e;
}

int main() {
  Dialog d;
  const neo::Rect viewport{0, 0, 800, 600};
  const auto r = Dialog::layout(viewport);
  assert(r.panel.width > 0 && r.title.height > 0 && r.footer.height > 0);
  assert(r.cancel_button.x < r.confirm_button.x);

  assert(d.open());
  assert(d.is_open() && d.selected() == Dialog::Choice::Cancel);
  assert(!d.open()); // Re-entry is ignored; keep the selected choice.
  assert(d.key(key(124)) == Dialog::Result::None); // right
  assert(d.selected() == Dialog::Choice::Confirm);
  assert(!d.open() && d.selected() == Dialog::Choice::Confirm);
  assert(d.key(key(36)) == Dialog::Result::Confirmed); // Return
  assert(!d.is_open() && d.result() == Dialog::Result::Confirmed);
  assert(d.key(key(36, KeyPhase::Up)) == Dialog::Result::None); // no key-up leak

  assert(d.open());
  assert(d.selected() == Dialog::Choice::Cancel); // each new dialog defaults to cancel
  assert(d.key(key(53)) == Dialog::Result::Cancelled); // Escape
  assert(d.key(key(53, KeyPhase::Up)) == Dialog::Result::None);

  // Toggle directions, and key repeats do not toggle repeatedly.
  assert(d.open());
  assert(d.key(key(125)) == Dialog::Result::None); // down
  assert(d.selected() == Dialog::Choice::Confirm);
  auto repeated = key(125); repeated.repeat = true;
  d.key(repeated);
  assert(d.selected() == Dialog::Choice::Confirm);
  d.key(key(125, KeyPhase::Up));
  d.key(key(123)); // left
  assert(d.selected() == Dialog::Choice::Cancel);
  d.key(key(123, KeyPhase::Up));
  d.key(key(126)); // up
  assert(d.selected() == Dialog::Choice::Confirm);
  d.close();
  d.key(key(126, KeyPhase::Up));

  // First click only selects; mouse-up and outside clicks do nothing.
  assert(d.open());
  const auto cx = r.confirm_button.x + r.confirm_button.width / 2;
  const auto cy = r.confirm_button.y + r.confirm_button.height / 2;
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Down, 1000), viewport) == Dialog::Result::None);
  assert(d.selected() == Dialog::Choice::Confirm && d.is_open());
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Up, 1010), viewport) == Dialog::Result::None);
  assert(d.pointer(pointer(r.panel.x + 1, r.panel.y + 1, MacPointerPhase::Down, 1020), viewport) == Dialog::Result::None);
  assert(d.is_open());
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Down, 1499), viewport) == Dialog::Result::Confirmed);
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Down, 1500, 2), viewport) == Dialog::Result::None);

  // Native double-click resolves on that down; repeated completion is impossible.
  assert(d.open());
  const auto ax = r.cancel_button.x + 8, ay = r.cancel_button.y + 8;
  assert(d.pointer(pointer(ax, ay, MacPointerPhase::Down, 2000, 2), viewport) == Dialog::Result::Cancelled);
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Down, 2001, 2), viewport) == Dialog::Result::None);

  // A second tap after the 500ms window only selects, and outside/up events
  // do not replace the first tap's candidate.
  assert(d.open());
  d.pointer(pointer(cx, cy, MacPointerPhase::Down, 3000), viewport);
  d.pointer(pointer(cx, cy, MacPointerPhase::Up, 3001), viewport);
  assert(d.pointer(pointer(cx, cy, MacPointerPhase::Down, 3501), viewport) == Dialog::Result::None);
  assert(d.is_open());

  std::cout << "PASS: quit confirmation state machine\n";
}
