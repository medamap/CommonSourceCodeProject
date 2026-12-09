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
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using neo::mac::MacTapAudioFeedback;
using neo::mac::MacTapFlash;
using neo::mac::MacTapGestureAction;
using neo::mac::MacTapGestureRecognizer;
using neo::mac::MacTapIndicator;
using neo::mac::MacTapIndicatorLayout;
using neo::mac::MacTapSoundEvent;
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
  // Commit delay bands (TEM-0297): 0.5 s for 1..3 taps, 1 s for 4+ taps.
  {
    check(MacTapGestureRecognizer::commit_delay_ms(1) == 500,
          "one tap uses the 0.5 s commit delay");
    check(MacTapGestureRecognizer::commit_delay_ms(2) == 500,
          "two taps use the 0.5 s commit delay");
    check(MacTapGestureRecognizer::commit_delay_ms(3) == 500,
          "three taps use the 0.5 s commit delay");
    check(MacTapGestureRecognizer::commit_delay_ms(4) == 1000,
          "four taps keep the 1 s commit delay");
    check(MacTapGestureRecognizer::commit_delay_ms(5) == 1000,
          "five taps keep the 1 s commit delay");
    check(MacTapGestureRecognizer::commit_delay_ms(10) == 1000,
          "ten taps keep the 1 s commit delay");
  }

  // The commit of a short sequence (one tap) happens after the 0.5 s pause
  // (once elapsed exceeds kMaxGapMs = 500 ms).
  {
    MacTapGestureRecognizer recognizer;
    recognizer.tap(0);
    MacTapGestureAction action = MacTapGestureAction::kNothing;
    check(!recognizer.tick(500, &action),
          "no commit at 500 ms (still inside kMaxGapMs)");
    check(recognizer.count() == 1, "the count survives the 500 ms boundary");
    check(recognizer.tick(501, &action),
          "one tap commits right after the 0.5 s pause");
    check(action == MacTapGestureAction::kNone, "one tap does nothing");
    check(recognizer.count() == 0, "the count is cleared by the commit");
  }

  // Exactly three taps open the config menu after 0.5 s of silence (TEM-0297).
  {
    MacTapGestureRecognizer recognizer;
    tap_sequence(recognizer, 3, 100, 0);  // last tap at 200 ms
    check(recognizer.count() == 3, "three taps are counted");
    MacTapGestureAction action = MacTapGestureAction::kNone;
    int committed = 0;
    check(!recognizer.tick(700, &action, &committed),
          "three taps do not commit at 500 ms (a 4th tap may still arrive)");
    check(recognizer.count() == 3, "three taps remain pending at 500 ms");
    check(recognizer.tick(701, &action, &committed),
          "the sequence of three taps commits after 0.5 s");
    check(committed == 3, "the commit reports the count of three");
    check(action == MacTapGestureAction::kConfigMenu, "three taps open the config menu");
    check(MacTapGestureRecognizer::toast_of_count(3) == "3-TAP Config Menu Open",
          "the toast of three taps");
    check(MacTapGestureRecognizer::flash_of_count(3) == MacTapFlash::kYellow,
          "the flash of three taps is yellow");
  }

  // One and two taps are silent (no toast, no flash, no action) and commit at 0.5 s.
  {
    for (int count = 1; count <= 2; ++count) {
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      const std::int64_t last_tap = static_cast<std::int64_t>(count - 1) * 100;
      MacTapGestureAction action = MacTapGestureAction::kNothing;
      int committed = 0;
      check(!recognizer.tick(last_tap + 500, &action, &committed),
            "one or two taps do not commit at 500 ms");
      check(recognizer.tick(last_tap + 501, &action, &committed),
            "one or two taps commit after 0.5 s");
      check(action == MacTapGestureAction::kNone, "one or two taps do nothing");
      check(MacTapGestureRecognizer::toast_of_count(count).empty(),
            "one or two taps have no toast");
      check(MacTapGestureRecognizer::flash_of_count(count) == MacTapFlash::kNone,
            "one or two taps have no flash");
    }
  }

  // Exactly five taps toggle maximized rendering (TEM-0256) and still wait 1 s.
  {
    MacTapGestureRecognizer recognizer;
    tap_sequence(recognizer, 5, 100, 0);  // last tap at 400 ms
    check(recognizer.count() == 5, "five taps are counted");
    MacTapGestureAction action = MacTapGestureAction::kNone;
    int committed = 0;
    check(!recognizer.tick(901, &action, &committed),
          "five taps do not commit at 0.5 s");
    check(!recognizer.tick(1399, &action, &committed),
          "five taps do not commit before 1 s");
    check(recognizer.tick(1400, &action, &committed),
          "the sequence of five taps commits at 1 s");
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

  // The band of the counts that do nothing: four and six to nine taps (1 s wait).
  {
    for (int count = 4; count <= 9; ++count) {
      if (count == 5) continue;
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      MacTapGestureAction action = MacTapGestureAction::kNone;
      int committed = 0;
      const std::int64_t last_tap = static_cast<std::int64_t>(count - 1) * 100;
      check(!recognizer.tick(last_tap + 501, &action, &committed),
            "four and six to nine taps do not commit at 0.5 s");
      check(!recognizer.tick(last_tap + 999, &action, &committed),
            "four and six to nine taps do not commit before 1 s");
      check(recognizer.tick(last_tap + 1000, &action, &committed),
            "the sequence commits at 1 s");
      check(committed == count, "the commit reports the count");
      check(action == MacTapGestureAction::kNothing, "four and six to nine taps do nothing");
      check(MacTapGestureRecognizer::toast_of_count(count) ==
                std::to_string(count) + "-TAP Nothing",
            "the toast of the count names the count");
      check(MacTapGestureRecognizer::flash_of_count(count) == MacTapFlash::kBlue,
            "the flash of four and six to nine taps is blue");
    }
  }

  // Ten taps and more undo the configuration and still wait 1 s.
  {
    for (int count = 10; count <= 12; ++count) {
      MacTapGestureRecognizer recognizer;
      tap_sequence(recognizer, count, 100, 0);
      MacTapGestureAction action = MacTapGestureAction::kNone;
      int committed = 0;
      const std::int64_t last_tap = static_cast<std::int64_t>(count - 1) * 100;
      check(!recognizer.tick(last_tap + 501, &action, &committed),
            "ten taps and more do not commit at 0.5 s");
      check(!recognizer.tick(last_tap + 999, &action, &committed),
            "ten taps and more do not commit before 1 s");
      check(recognizer.tick(last_tap + 1000, &action, &committed),
            "the sequence commits at 1 s");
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

  // The indicator (TEM-0297): always visible from startup with count 0,
  // counts up from tap 1, keeps numeral during colored flash, and returns to 0.
  {
    MacTapIndicator indicator;
    check(indicator.visible(), "the indicator is visible from startup");
    check(indicator.count() == 0, "the indicator shows 0 when idle at startup");
    check(indicator.flash() == MacTapFlash::kNone, "the indicator starts plain white");
    check(!indicator.shows_transient_state(), "startup idle is not transient");

    indicator.begin_sequence();
    indicator.set_count(1);
    check(indicator.visible(), "the indicator stays visible at one tap");
    check(indicator.count() == 1, "the numeral shows 1 at one tap");
    check(indicator.shows_transient_state(), "count 1 is transient");

    // Silent commit (1 or 2 taps -> kNone flash) returns count to 0 immediately.
    indicator.flash(MacTapFlash::kNone, 1, 600);
    check(indicator.visible(), "the indicator stays visible after silent commit");
    check(indicator.count() == 0, "silent commit resets count to 0 immediately");
    check(indicator.flash() == MacTapFlash::kNone, "silent commit has no flash");
    check(!indicator.shows_transient_state(), "idle after silent commit is not transient");

    indicator.begin_sequence();
    indicator.set_count(2);
    check(indicator.visible(), "the indicator stays visible at two taps");
    check(indicator.count() == 2, "the numeral shows 2 at two taps");
    indicator.set_count(3);
    check(indicator.visible(), "the indicator stays visible at three taps");
    check(indicator.count() == 3, "the numeral shows 3 at three taps");
    indicator.set_count(5);
    check(indicator.count() == 5, "the numeral counts up");

    // Colored commit: the square flashes and the numeral keeps the committed count.
    indicator.flash(MacTapFlash::kYellow, 3, 1000);
    check(indicator.visible(), "the square stays on the screen during the flash");
    check(indicator.count() == 3, "the numeral keeps the committed count during the flash");
    check(indicator.flash() == MacTapFlash::kYellow, "the square flashes yellow");
    check(indicator.shows_transient_state(), "flash state is transient");
    indicator.tick(1999);
    check(indicator.flash() == MacTapFlash::kYellow, "the flash lasts one second");
    check(indicator.count() == 3, "the committed count persists until flash ends");
    indicator.tick(2000);
    check(indicator.visible(), "the square stays on the screen after the flash");
    check(indicator.count() == 0, "the numeral returns to 0 after the flash");
    check(indicator.flash() == MacTapFlash::kNone, "the square is white after the flash");
    check(!indicator.shows_transient_state(), "idle after flash is not transient");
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

  // TEM-0296: Host-side tap audio feedback mapping, distinctness, fixed modest
  // volume, and fault isolation (audio failure never stops tap handling).
  {
    check(MacTapGestureRecognizer::sound_of_tap() == MacTapSoundEvent::kTick,
          "every counted tap maps to kTick");
    check(MacTapGestureRecognizer::sound_of_count(1) == MacTapSoundEvent::kNone,
          "one tap commit has no confirm sound");
    check(MacTapGestureRecognizer::sound_of_count(2) == MacTapSoundEvent::kNone,
          "two taps commit has no confirm sound");
    check(MacTapGestureRecognizer::sound_of_count(3) == MacTapSoundEvent::kConfirmConfigMenu,
          "three taps commit maps to kConfirmConfigMenu");
    check(MacTapGestureRecognizer::sound_of_count(5) == MacTapSoundEvent::kConfirmMaximize,
          "five taps commit maps to kConfirmMaximize");
    for (int count = 4; count <= 9; ++count) {
      if (count == 5) continue;
      check(MacTapGestureRecognizer::sound_of_count(count) == MacTapSoundEvent::kNone,
            "four and six to nine taps commit have no confirm sound");
    }
    for (int count = 10; count <= 12; ++count) {
      check(MacTapGestureRecognizer::sound_of_count(count) == MacTapSoundEvent::kConfirmUndoConfig,
            "ten or more taps commit maps to kConfirmUndoConfig");
    }

    // Distinct system sounds and modest fixed volumes for tick and 3/5/10+ confirms.
    const MacTapSoundEvent audible_events[] = {
        MacTapSoundEvent::kTick,
        MacTapSoundEvent::kConfirmConfigMenu,
        MacTapSoundEvent::kConfirmMaximize,
        MacTapSoundEvent::kConfirmUndoConfig,
    };
    std::set<std::string> event_names;
    std::set<std::string> system_names;
    for (MacTapSoundEvent ev : audible_events) {
      const std::string ev_name = MacTapGestureRecognizer::sound_event_name(ev);
      const std::string sys_name = MacTapGestureRecognizer::sound_system_name(ev);
      const float vol = MacTapGestureRecognizer::sound_volume(ev);
      check(!ev_name.empty() && ev_name != "none", "audible event has non-empty event name");
      check(!sys_name.empty(), "audible event has non-empty macOS system sound name");
      check(vol > 0.0f && vol <= 0.5f, "audible event uses modest fixed volume (0 < v <= 0.5)");
      event_names.insert(ev_name);
      system_names.insert(sys_name);
    }
    check(event_names.size() == 4, "tick and 3/5/10 confirm event names are all distinct");
    check(system_names.size() == 4, "tick and 3/5/10 macOS system sounds are all distinct");
    check(std::string(MacTapGestureRecognizer::sound_system_name(MacTapSoundEvent::kNone)).empty(),
          "kNone has no macOS system sound");
    check(MacTapGestureRecognizer::sound_volume(MacTapSoundEvent::kNone) == 0.0f,
          "kNone has zero volume");

    // End-to-end recognizer -> audio event emission check (pure C++, no display/VM).
    MacTapAudioFeedback audio;
    std::vector<MacTapSoundEvent> captured;
    audio.set_sink([&captured](MacTapSoundEvent ev) { captured.push_back(ev); });

    auto run_gesture = [&audio](int taps, std::int64_t wait_ms) -> MacTapGestureAction {
      MacTapGestureRecognizer r;
      std::int64_t t = 0;
      for (int i = 0; i < taps; ++i) {
        r.tap(t);
        audio.emit(MacTapGestureRecognizer::sound_of_tap());
        t += 100;
      }
      MacTapGestureAction action = MacTapGestureAction::kNone;
      int committed = 0;
      const bool ok = r.tick((t - 100) + wait_ms, &action, &committed);
      check(ok && committed == taps, "simulated gesture commits expected tap count");
      audio.emit(MacTapGestureRecognizer::sound_of_action(action));
      return action;
    };

    // 1 tap: 1 tick, no confirm.
    check(run_gesture(1, 501) == MacTapGestureAction::kNone, "1-tap gesture action");
    // 3 taps: 3 ticks + kConfirmConfigMenu.
    check(run_gesture(3, 501) == MacTapGestureAction::kConfigMenu, "3-tap gesture action");
    // 4 taps: 4 ticks, no confirm.
    check(run_gesture(4, 1000) == MacTapGestureAction::kNothing, "4-tap gesture action");
    // 5 taps: 5 ticks + kConfirmMaximize.
    check(run_gesture(5, 1000) == MacTapGestureAction::kMaximizeToggle, "5-tap gesture action");
    // 10 taps: 10 ticks + kConfirmUndoConfig.
    check(run_gesture(10, 1000) == MacTapGestureAction::kUndoConfig, "10-tap gesture action");

    check(audio.tick_count() == 23, "total ticks emitted equals total counted taps (1+3+4+5+10)");
    check(audio.confirm_config_menu_count() == 1, "exactly one 3-tap confirm sound emitted");
    check(audio.confirm_maximize_count() == 1, "exactly one 5-tap confirm sound emitted");
    check(audio.confirm_undo_config_count() == 1, "exactly one 10-tap confirm sound emitted");
    check(audio.total_events() == 26, "total audio events == 23 ticks + 3 distinct confirms");
    check(audio.last_event() == MacTapSoundEvent::kConfirmUndoConfig,
          "last emitted sound event tracks final 10-tap confirm");
    check(captured.size() == 26, "sink received every emitted audio event");

    // Audio unavailable (null sink) and failing sink (throws) never stop handling.
    MacTapAudioFeedback resilient;
    resilient.emit(MacTapSoundEvent::kNone);
    check(resilient.total_events() == 0, "kNone is ignored by MacTapAudioFeedback");
    resilient.emit(MacTapSoundEvent::kTick);
    check(resilient.total_events() == 1, "null sink records event without failing");
    resilient.set_sink([](MacTapSoundEvent) { throw std::runtime_error("audio device unavailable"); });
    resilient.emit(MacTapSoundEvent::kConfirmConfigMenu);
    check(resilient.total_events() == 2 &&
              resilient.confirm_config_menu_count() == 1 &&
              resilient.last_event() == MacTapSoundEvent::kConfirmConfigMenu,
          "throwing audio sink is swallowed and never stops tap gesture flow");
  }

  if (g_failures != 0) {
    std::cout << "FAIL: " << g_failures << " checks failed\n";
    return 1;
  }
  std::cout << "PASS: the tap gestures of the recovery of the configuration\n";
  return 0;
}
