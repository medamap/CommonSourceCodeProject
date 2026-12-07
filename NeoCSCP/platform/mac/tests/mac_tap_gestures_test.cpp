// The unit test of the tap gestures of the recovery of the configuration
// (TEM-0231).
//
// The taps are injected with their own time, so the counts, the gaps, the
// timing of the commit, the band of the counts that do nothing (four to
// nine) and the overshoot beyond ten are all covered.

#include "mac_tap_gestures.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

namespace {

using neo::mac::MacTapFlash;
using neo::mac::MacTapGestureAction;
using neo::mac::MacTapGestureRecognizer;
using neo::mac::MacTapIndicator;
using neo::mac::MacTapIndicatorLayout;
using neo::Rect;

int g_failures = 0;

void check(bool ok, const std::string& name) {
  if (!ok) {
    ++g_failures;
    std::cout << "FAIL: " << name << "\n";
    return;
  }
  std::cout << "PASS: " << name << "\n";
}

// Taps a sequence of `count` taps, `gap_ms` apart, starting at `start_ms`.
void tap_sequence(MacTapGestureRecognizer& recognizer, int count, std::int64_t gap_ms,
                  std::int64_t start_ms) {
  for (int index = 0; index < count; ++index) {
    recognizer.tap(start_ms + static_cast<std::int64_t>(index) * gap_ms);
  }
}

}  // namespace

int main() {
  // The commit of a sequence happens one second after the last tap.
  {
    MacTapGestureRecognizer recognizer;
    recognizer.tap(0);
    MacTapGestureAction action = MacTapGestureAction::kNothing;
    check(!recognizer.tick(999, &action), "no commit before the pause of one second");
    check(recognizer.count() == 1, "the count survives the pause");
    check(recognizer.tick(1000, &action), "the commit happens after one second");
    check(action == MacTapGestureAction::kNone, "one tap does nothing");
    check(recognizer.count() == 0, "the count is cleared by the commit");
  }

  // Exactly three taps open the config menu.
  {
    MacTapGestureRecognizer recognizer;
    tap_sequence(recognizer, 3, 100, 0);
    check(recognizer.count() == 3, "three taps are counted");
    MacTapGestureAction action = MacTapGestureAction::kNone;
    int committed = 0;
    check(recognizer.tick(1200, &action, &committed), "the sequence of three taps commits");
    check(committed == 3, "the commit reports the count of three");
    check(action == MacTapGestureAction::kConfigMenu, "three taps open the config menu");
    check(MacTapGestureRecognizer::toast_of_count(3) == "3-TAP Config Menu Open",
          "the toast of three taps");
    check(MacTapGestureRecognizer::flash_of_count(3) == MacTapFlash::kYellow,
          "the flash of three taps is yellow");
  }

  // One and two taps are fully silent.
  {
    for (int count = 1; count <= 2; ++count) {
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      MacTapGestureAction action = MacTapGestureAction::kNothing;
      int committed = 0;
      check(recognizer.tick(1100, &action, &committed), "the sequence commits");
      check(action == MacTapGestureAction::kNone, "one or two taps do nothing");
      check(MacTapGestureRecognizer::toast_of_count(count).empty(),
            "one or two taps have no toast");
      check(MacTapGestureRecognizer::flash_of_count(count) == MacTapFlash::kNone,
            "one or two taps have no flash");
    }
  }

  // Exactly five taps toggle maximized rendering (TEM-0256).
  {
    MacTapGestureRecognizer recognizer;
    tap_sequence(recognizer, 5, 100, 0);
    check(recognizer.count() == 5, "five taps are counted");
    MacTapGestureAction action = MacTapGestureAction::kNone;
    int committed = 0;
    check(recognizer.tick(1400, &action, &committed), "the sequence of five taps commits");
    check(committed == 5, "the commit reports the count of five");
    check(action == MacTapGestureAction::kMaximizeToggle,
          "five taps toggle maximized rendering");
    check(MacTapGestureRecognizer::flash_of_count(5) == MacTapFlash::kLightBlue,
          "the flash of five taps is light blue (#00FFFF)");
    check(MacTapGestureRecognizer::toast_of_maximize(true) == "5-TAP Maximize On",
          "the toast for entering maximized rendering");
    check(MacTapGestureRecognizer::toast_of_maximize(false) == "5-TAP Maximize Off",
          "the toast for exiting maximized rendering");
  }

  // The band of the counts that do nothing: four and six to nine taps.
  {
    for (int count = 4; count <= 9; ++count) {
      if (count == 5) continue;
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      MacTapGestureAction action = MacTapGestureAction::kNone;
      int committed = 0;
      const std::int64_t commit_at =
          static_cast<std::int64_t>(count - 1) * 100 + 1000;
      check(recognizer.tick(commit_at, &action, &committed), "the sequence commits");
      check(committed == count, "the commit reports the count");
      check(action == MacTapGestureAction::kNothing, "four and six to nine taps do nothing");
      check(MacTapGestureRecognizer::toast_of_count(count) ==
                std::to_string(count) + "-TAP Nothing",
            "the toast of the count names the count");
      check(MacTapGestureRecognizer::flash_of_count(count) == MacTapFlash::kBlue,
            "the flash of four and six to nine taps is blue");
    }
  }

  // Ten taps and more undo the configuration.
  {
    for (int count = 10; count <= 12; ++count) {
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      MacTapGestureAction action = MacTapGestureAction::kNone;
      int committed = 0;
      const std::int64_t commit_at =
          static_cast<std::int64_t>(count - 1) * 100 + 1000;
      check(recognizer.tick(commit_at, &action, &committed), "the sequence commits");
      check(committed == count, "the commit reports the count");
      check(action == MacTapGestureAction::kUndoConfig, "ten taps undo the configuration");
      check(MacTapGestureRecognizer::toast_of_count(count) == "10+ TAP Undo Config",
            "the toast of ten taps and more");
      check(MacTapGestureRecognizer::flash_of_count(count) == MacTapFlash::kRed,
            "the flash of ten taps and more is red");
    }
  }

  // The gap between two taps: half a second keeps the count, a longer gap
  // starts the count over.
  {
    MacTapGestureRecognizer recognizer;
    recognizer.tap(0);
    recognizer.tap(500);
    check(recognizer.count() == 2, "a gap of half a second keeps the count");
    MacTapGestureRecognizer other;
    other.tap(0);
    other.tap(501);
    check(other.count() == 1, "a longer gap starts the count over");
    // The count that was started over never commits as the old sequence.
    MacTapGestureAction action = MacTapGestureAction::kNothing;
    check(!other.tick(600, &action), "the reset sequence waits for its own pause");
    check(other.count() == 1, "the reset sequence keeps its own count");
  }

  // The indicator: it appears from the third tap on and counts up.
  {
    MacTapIndicator indicator;
    indicator.begin_sequence();
    indicator.set_count(1);
    check(!indicator.visible(), "the indicator shows nothing at one tap");
    indicator.set_count(2);
    check(!indicator.visible(), "the indicator shows nothing at two taps");
    indicator.set_count(3);
    check(indicator.visible(), "the indicator appears at three taps");
    check(indicator.shows_numeral(), "the numeral is shown at three taps");
    check(indicator.count() == 3, "the numeral is the count of three");
    indicator.set_count(5);
    check(indicator.count() == 5, "the numeral counts up");
    // The commit: the numeral disappears and the square flashes.
    indicator.flash(MacTapFlash::kYellow, 1000);
    check(indicator.visible(), "the square is on the screen during the flash");
    check(!indicator.shows_numeral(), "the numeral disappears on the commit");
    check(indicator.flash() == MacTapFlash::kYellow, "the square flashes yellow");
    indicator.tick(1999);
    check(indicator.flash() == MacTapFlash::kYellow, "the flash lasts one second");
    indicator.tick(2000);
    check(indicator.visible(), "the square stays on the screen after the flash");
    check(!indicator.shows_numeral(), "the square carries no numeral after the flash");
    check(indicator.flash() == MacTapFlash::kNone, "the square is white after the flash");
  }

  // The place of the indicator: the bottom right of the screen, and in the
  // landscape below the lowest system icon.
  {
    const Rect viewport{0, 0, 960, 640};
    MacTapIndicatorLayout portrait;
    portrait.is_landscape = false;
    portrait.icon_size_px = 48;
    const Rect portrait_rect = neo::mac::tap_indicator_rect(viewport, portrait);
    check(portrait_rect.x + portrait_rect.width <= viewport.width,
          "the indicator stays inside the screen");
    check(portrait_rect.y + portrait_rect.height <= viewport.height,
          "the indicator stays inside the screen");
    check(portrait_rect.x + portrait_rect.width <= viewport.x + viewport.width - 12,
          "the indicator sits at the right edge in the portrait");
    check(portrait_rect.y + portrait_rect.height <= viewport.y + viewport.height - 12,
          "the indicator sits at the bottom edge in the portrait");

    MacTapIndicatorLayout landscape;
    landscape.is_landscape = true;
    landscape.icon_size_px = 48;
    landscape.lowest_system_icon = Rect{880, 300, 48, 48};
    const Rect landscape_rect = neo::mac::tap_indicator_rect(viewport, landscape);
    check(landscape_rect.y == 356, "the indicator sits below the lowest system icon");
    check(landscape_rect.x == 880, "the indicator sits under the system icon");
  }

  if (g_failures != 0) {
    std::cout << "FAIL: " << g_failures << " checks failed\n";
    return 1;
  }
  std::cout << "PASS: the tap gestures of the recovery of the configuration\n";
  return 0;
}
