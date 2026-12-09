#pragma once

// The tap gestures of the recovery of the configuration (TEM-0231, the
// "Undo Config" ticket).
//
// The gestures are the recovery path for a machine whose screen shows
// nothing usable: the taps are counted on the canvas, and a committed
// sequence of taps opens the config menu (exactly three taps) or undoes the
// configuration (ten taps or more).
//
// The rules (the numbers are fixed by the boss):
//
//   * the taps of a sequence are counted while the gap between two
//     consecutive taps is at most 0.5 s; a longer gap resets the count;
//   * a sequence of three taps or fewer commits when 0.5 s passes with no
//     tap after the last tap of the sequence; a sequence of four taps or
//     more commits when 1 s passes with no tap (TEM-0297: the boss of
//     2026-12-08 shortened the wait of the config menu to half a second
//     and left the wait of the maximize of five taps and of the undo of
//     ten taps at one second);
//   * exactly three taps open the config menu, one or two taps and four to
//     nine taps do nothing, ten taps or more undo the configuration;
//   * one or two taps are fully silent: no toast and no menu (TEM-0297:
//     the counter of the indicator is on the screen from the start, so
//     the count of the taps is visible, but nothing else happens);
//   * until a sequence commits, no menu is shown and no tap is delivered to
//     an item of a menu.
//
// The recognizer is free of the GUI and of the clock: the taps and the
// ticks carry their own time, so the behaviour can be tested with injected
// tap sequences.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "neo/types.hpp"

namespace neo::mac {

// The result of a committed sequence of taps.
enum class MacTapGestureAction {
  // One or two taps: nothing happens at all (the sequence is silent).
  kNone,
  // Exactly three taps: the config menu opens.
  kConfigMenu,
  // Exactly five taps: toggles maximized rendering inside the window (TEM-0256).
  kMaximizeToggle,
  // Four and six to nine taps: nothing happens.
  kNothing,
  // Ten taps or more: the configuration is undone.
  kUndoConfig,
};

// The colour of the flash of the counter indicator.
enum class MacTapFlash {
  kNone,
  kYellow,
  kLightBlue,  // #00FFFF (TEM-0256: exactly 5 taps)
  kBlue,
  kRed,
};

// TEM-0296: Host-side UI audio feedback events for tap gestures.
//
// Emitted independently of the rendering path and independently of the
// emulated sound device so the user receives audible feedback even when the
// display path fails (e.g. Direct black screen).
enum class MacTapSoundEvent {
  kNone,
  // Small tick emitted on every counted tap.
  kTick,
  // Distinct confirm sound for 3-tap Config Menu Open.
  kConfirmConfigMenu,
  // Distinct confirm sound for 5-tap Maximize Toggle.
  kConfirmMaximize,
  // Distinct confirm sound for 10+-tap Undo Config.
  kConfirmUndoConfig,
};

// TEM-0296: Host-side tap audio event emitter and observer.
//
// Pure C++ event layer decoupled from AppKit NSSound, display rendering, and
// the emulated sound device.  Records emitted events for tests and mailbox
// observation, and forwards them to an optional host playback sink without
// ever letting playback failure interrupt tap gesture handling.
class MacTapAudioFeedback {
 public:
  using Sink = std::function<void(MacTapSoundEvent)>;
  static constexpr std::size_t kMaxRecentEvents = 64;

  void set_sink(Sink sink) { sink_ = std::move(sink); }

  void emit(MacTapSoundEvent event) {
    if (event == MacTapSoundEvent::kNone) return;
    ++total_events_;
    last_event_ = event;
    switch (event) {
      case MacTapSoundEvent::kTick:
        ++tick_count_;
        break;
      case MacTapSoundEvent::kConfirmConfigMenu:
        ++confirm_config_menu_count_;
        break;
      case MacTapSoundEvent::kConfirmMaximize:
        ++confirm_maximize_count_;
        break;
      case MacTapSoundEvent::kConfirmUndoConfig:
        ++confirm_undo_config_count_;
        break;
      case MacTapSoundEvent::kNone:
        break;
    }
    if (recent_events_.size() >= kMaxRecentEvents) {
      recent_events_.erase(recent_events_.begin());
    }
    recent_events_.push_back(event);
    if (sink_) {
#if defined(__cpp_exceptions)
      try {
        sink_(event);
      } catch (...) {
        // Never allow audio playback failure to stop tap gesture handling.
      }
#else
      sink_(event);
#endif
    }
  }

  std::uint64_t total_events() const { return total_events_; }
  std::uint64_t tick_count() const { return tick_count_; }
  std::uint64_t confirm_config_menu_count() const { return confirm_config_menu_count_; }
  std::uint64_t confirm_maximize_count() const { return confirm_maximize_count_; }
  std::uint64_t confirm_undo_config_count() const { return confirm_undo_config_count_; }
  MacTapSoundEvent last_event() const { return last_event_; }
  const std::vector<MacTapSoundEvent>& recent_events() const { return recent_events_; }

  void reset_stats() {
    total_events_ = 0;
    tick_count_ = 0;
    confirm_config_menu_count_ = 0;
    confirm_maximize_count_ = 0;
    confirm_undo_config_count_ = 0;
    last_event_ = MacTapSoundEvent::kNone;
    recent_events_.clear();
  }

 private:
  Sink sink_;
  std::uint64_t total_events_ = 0;
  std::uint64_t tick_count_ = 0;
  std::uint64_t confirm_config_menu_count_ = 0;
  std::uint64_t confirm_maximize_count_ = 0;
  std::uint64_t confirm_undo_config_count_ = 0;
  MacTapSoundEvent last_event_ = MacTapSoundEvent::kNone;
  std::vector<MacTapSoundEvent> recent_events_;
};

// The counter indicator of the tap gestures.
//
// The indicator is drawn by the GUI of the application: a rounded square at
// the bottom right of the screen.
//
// TEM-0297 (the boss of 2026-12-08): the square is on the screen from the
// start of the application and it never disappears.  It always carries a
// count in black numerals: the count of the running sequence, zero while no
// tap runs, and the count of the sequence that has just committed while the
// square flashes the colour of its result.
//
// The colours of the results (TEM-0256) stay on the square itself: when a
// sequence commits, the square is filled with the colour of the result for
// one second.  The numeral is always black: the colour of a result belongs
// to the square, never to the numeral.
class MacTapIndicator {
 public:
  // How long the flash of the result lasts.
  static constexpr std::int64_t kFlashDurationMs = 1000;

  // A new sequence starts: the count is zero and the square is plain.
  void begin_sequence() {
    count_ = 0;
    flash_ = MacTapFlash::kNone;
    flash_until_ms_ = 0;
  }

  // The count of the running sequence.
  void set_count(int count) { count_ = count; }

  // The result of a committed sequence: the square is filled with the
  // colour of the result for one second and the numeral carries the count
  // that has just been committed.  When there is no flash (one or two taps),
  // the count returns to zero immediately.
  void flash(MacTapFlash flash, int count, std::int64_t now_ms) {
    if (flash == MacTapFlash::kNone) {
      count_ = 0;
      flash_ = MacTapFlash::kNone;
      flash_until_ms_ = 0;
      return;
    }
    count_ = count;
    flash_ = flash;
    flash_until_ms_ = now_ms + kFlashDurationMs;
  }

  // The end of the flash: the square is plain white again and the count is
  // zero (no sequence runs).
  void tick(std::int64_t now_ms) {
    if (flash_ != MacTapFlash::kNone && now_ms >= flash_until_ms_) {
      flash_ = MacTapFlash::kNone;
      flash_until_ms_ = 0;
      count_ = 0;
    }
  }

  // True when the square is on the screen.  TEM-0297: always.
  bool visible() const { return true; }

  // The count that is shown (zero while no sequence runs).
  int count() const { return count_; }

  // The colour of the square (kNone outside of a flash).
  MacTapFlash flash() const { return flash_; }

  // True while the indicator carries something that changes: the count of a
  // running sequence or the flash of a result.  The plain square with the
  // zero of the idle state is part of the chrome of the window (like the
  // icon band), so the mailbox reads the presented frame only when the
  // indicator is in one of these states.
  bool shows_transient_state() const {
    return count_ > 0 || flash_ != MacTapFlash::kNone;
  }

 private:
  int count_ = 0;
  MacTapFlash flash_ = MacTapFlash::kNone;
  std::int64_t flash_until_ms_ = 0;
};

// The recognizer of the tap gestures.
//
// The recognizer counts the taps and commits a sequence when the pause of
// one second has passed.  The commit is reported once: the caller reads the
// action and the toast of the result.
class MacTapGestureRecognizer {
 public:
  // The longest gap between two taps of the same sequence.
  static constexpr std::int64_t kMaxGapMs = 500;

  // The pause after the last tap that commits a sequence of four taps or
  // more: one second.  The maximize of five taps and the undo of ten taps
  // wait this long (TEM-0231, TEM-0256).
  static constexpr std::int64_t kCommitDelayMs = 1000;

  // The pause after the last tap that commits a sequence of three taps or
  // fewer: half a second (TEM-0297: the boss of 2026-12-08 shortened the
  // wait of the config menu to half a second).
  static constexpr std::int64_t kShortCommitDelayMs = 500;

  // The largest count that commits after the short pause.
  static constexpr int kShortCommitMaxCount = 3;

  // The count that opens the config menu.
  static constexpr int kConfigMenuCount = 3;

  // The count that toggles maximized rendering inside the window (TEM-0256).
  static constexpr int kMaximizeCount = 5;

  // The count that does nothing (four and six to nine taps).
  static constexpr int kNothingCountFrom = 4;
  static constexpr int kNothingCountTo = 9;

  // The count that undoes the configuration.
  static constexpr int kUndoConfigCount = 10;

  // The pause that commits a sequence of the given count: half a second for
  // the counts one, two and three (the config menu opens that fast), one
  // second for the counts four and more (the maximize of five taps and the
  // undo of ten taps keep the second of TEM-0231).
  static std::int64_t commit_delay_ms(int count) {
    return count <= kShortCommitMaxCount ? kShortCommitDelayMs : kCommitDelayMs;
  }

  // A tap of the sequence.  A tap that comes after a longer pause than the
  // maximum gap starts a new sequence.
  void tap(std::int64_t now_ms) {
    if (count_ > 0 && now_ms > last_tap_ms_ &&
        now_ms - last_tap_ms_ > kMaxGapMs) {
      // The pause was too long: the count starts over.
      count_ = 0;
    }
    ++count_;
    last_tap_ms_ = now_ms;
  }

  // The clock of the recognizer.  Returns true when a sequence committed at
  // this tick; the action of the commit is written to `action` and the count
  // that committed to `count_out`.
  //
  // The pause that commits a sequence depends on the count of the sequence
  // (TEM-0297, the boss of 2026-12-08):
  //
  //   * a sequence of three taps or fewer commits after half a second of
  //     silence: the menu of the recovery opens that fast;
  //   * a sequence of four taps or more commits after a full second: the
  //     maximize of five taps and the undo of ten taps keep the pause of
  //     TEM-0231.
  //
  // A sequence can only grow while the gap between two taps is at most
  // kMaxGapMs, so the short band commits on the first tick after the pause
  // passed the gap limit: a tap that is exactly kMaxGapMs after the
  // previous one still belongs to the sequence (the rule of TEM-0231).
  bool tick(std::int64_t now_ms, MacTapGestureAction* action, int* count_out = nullptr) {
    if (action != nullptr) *action = MacTapGestureAction::kNone;
    if (count_out != nullptr) *count_out = 0;
    if (count_ <= 0) return false;
    if (now_ms < last_tap_ms_) return false;
    const std::int64_t elapsed = now_ms - last_tap_ms_;
    // The sequence can not grow any more once the pause passed the longest
    // gap between two taps: the count of the sequence is final.
    if (elapsed <= kMaxGapMs) return false;
    const std::int64_t delay = commit_delay_ms(count_);
    if (elapsed < delay) return false;
    const int committed = count_;
    count_ = 0;
    last_tap_ms_ = 0;
    if (action != nullptr) *action = action_of_count(committed);
    if (count_out != nullptr) *count_out = committed;
    return true;
  }

  // The count of the running sequence (zero when there is none).
  int count() const { return count_; }

  // True while a sequence is running.
  bool counting() const { return count_ > 0; }

  // The action of a committed count.
  static MacTapGestureAction action_of_count(int count) {
    if (count == kConfigMenuCount) return MacTapGestureAction::kConfigMenu;
    if (count == kMaximizeCount) return MacTapGestureAction::kMaximizeToggle;
    if (count >= kNothingCountFrom && count <= kNothingCountTo) {
      return MacTapGestureAction::kNothing;
    }
    if (count >= kUndoConfigCount) return MacTapGestureAction::kUndoConfig;
    return MacTapGestureAction::kNone;
  }

  // The colour of the flash of the result of a committed count.
  static MacTapFlash flash_of_count(int count) {
    if (count == kConfigMenuCount) return MacTapFlash::kYellow;
    if (count == kMaximizeCount) return MacTapFlash::kLightBlue;
    if (count >= kNothingCountFrom && count <= kNothingCountTo) return MacTapFlash::kBlue;
    if (count >= kUndoConfigCount) return MacTapFlash::kRed;
    return MacTapFlash::kNone;
  }

  // The toast for entering/exiting maximized rendering (TEM-0256).
  static std::string toast_of_maximize(bool maximized) {
    return maximized ? "5-TAP Maximize On" : "5-TAP Maximize Off";
  }

  // The toast of the result of a committed count.  The counts one and two
  // have no toast at all: they are fully silent.
  static std::string toast_of_count(int count) {
    if (count == kConfigMenuCount) return "3-TAP Config Menu Open";
    if (count == kMaximizeCount) return "5-TAP Maximize";
    if (count >= kNothingCountFrom && count <= kNothingCountTo) {
      return std::to_string(count) + "-TAP Nothing";
    }
    if (count >= kUndoConfigCount) return "10+ TAP Undo Config";
    return std::string();
  }

  // TEM-0296: Host-side UI sound event for every counted tap.
  static MacTapSoundEvent sound_of_tap() { return MacTapSoundEvent::kTick; }

  // TEM-0296: Distinct host-side UI confirm sound for committed actions.
  // Only 3 (Config Menu), 5 (Maximize), and 10+ (Undo Config) emit confirm
  // sounds; 1-2 (kNone) and 4/6-9 (kNothing) emit no confirm sound.
  static MacTapSoundEvent sound_of_action(MacTapGestureAction action) {
    switch (action) {
      case MacTapGestureAction::kConfigMenu:
        return MacTapSoundEvent::kConfirmConfigMenu;
      case MacTapGestureAction::kMaximizeToggle:
        return MacTapSoundEvent::kConfirmMaximize;
      case MacTapGestureAction::kUndoConfig:
        return MacTapSoundEvent::kConfirmUndoConfig;
      case MacTapGestureAction::kNone:
      case MacTapGestureAction::kNothing:
        return MacTapSoundEvent::kNone;
    }
    return MacTapSoundEvent::kNone;
  }

  static MacTapSoundEvent sound_of_count(int count) {
    return sound_of_action(action_of_count(count));
  }

  // Stable event identifier for diagnostics, tests, and mailbox observation.
  static const char* sound_event_name(MacTapSoundEvent event) {
    switch (event) {
      case MacTapSoundEvent::kNone:
        return "none";
      case MacTapSoundEvent::kTick:
        return "tick";
      case MacTapSoundEvent::kConfirmConfigMenu:
        return "confirm_config_menu";
      case MacTapSoundEvent::kConfirmMaximize:
        return "confirm_maximize";
      case MacTapSoundEvent::kConfirmUndoConfig:
        return "confirm_undo_config";
    }
    return "none";
  }

  // Standard macOS AppKit system sound name ([NSSound soundNamed:...]).
  // Distinct per event so tick and 3/5/10+ confirms are audibly distinct.
  static const char* sound_system_name(MacTapSoundEvent event) {
    switch (event) {
      case MacTapSoundEvent::kNone:
        return "";
      case MacTapSoundEvent::kTick:
        return "Tink";
      case MacTapSoundEvent::kConfirmConfigMenu:
        return "Pop";
      case MacTapSoundEvent::kConfirmMaximize:
        return "Glass";
      case MacTapSoundEvent::kConfirmUndoConfig:
        return "Submarine";
    }
    return "";
  }

  // Modest fixed playback volume (0.0 .. 1.0) for AppKit NSSound.
  static float sound_volume(MacTapSoundEvent event) {
    switch (event) {
      case MacTapSoundEvent::kTick:
        return 0.25f;
      case MacTapSoundEvent::kConfirmConfigMenu:
      case MacTapSoundEvent::kConfirmMaximize:
      case MacTapSoundEvent::kConfirmUndoConfig:
        return 0.35f;
      case MacTapSoundEvent::kNone:
        return 0.0f;
    }
    return 0.0f;
  }

 private:
  int count_ = 0;
  std::int64_t last_tap_ms_ = 0;
};

// The place of the counter indicator.
//
// The indicator sits at the bottom right of the screen; in the landscape
// orientation it sits below the lowest system icon, because the band of the
// system icons is the band of the right edge there.
struct MacTapIndicatorLayout {
  bool is_landscape = true;
  // The rectangle of the lowest system icon (empty when there is none).
  Rect lowest_system_icon{};
  // The size of the system icons (the size of the indicator).
  std::int32_t icon_size_px = 48;
};

// The rectangle of the counter indicator.
inline Rect tap_indicator_rect(const Rect& viewport, const MacTapIndicatorLayout& layout) {
  if (viewport.width <= 0 || viewport.height <= 0) return Rect{};
  // The gap between the indicator and the icon above it.
  constexpr std::int32_t kIndicatorGapPx = 8;
  // The margin between the indicator and the edge of the screen.
  constexpr std::int32_t kIndicatorMarginPx = 12;
  // The smallest size of the indicator.
  constexpr std::int32_t kIndicatorMinSizePx = 32;
  std::int32_t size = layout.icon_size_px > 0 ? layout.icon_size_px : kIndicatorMinSizePx;
  if (size < kIndicatorMinSizePx) size = kIndicatorMinSizePx;
  if (size > std::min(viewport.width, viewport.height)) {
    size = std::min(viewport.width, viewport.height);
  }
  if (size <= 0) return Rect{};

  std::int32_t x = viewport.x + viewport.width - size - kIndicatorMarginPx;
  std::int32_t y = viewport.y + viewport.height - size - kIndicatorMarginPx;

  if (layout.is_landscape && layout.lowest_system_icon.width > 0 &&
      layout.lowest_system_icon.height > 0) {
    // In the landscape the band of the system icons is the band of the right
    // edge: the indicator sits below the lowest icon of the band.
    const Rect& icon = layout.lowest_system_icon;
    x = icon.x;
    y = icon.y + icon.height + kIndicatorGapPx;
    // The indicator stays inside the screen.
    if (x + size > viewport.x + viewport.width) {
      x = viewport.x + viewport.width - size;
    }
    if (y + size > viewport.y + viewport.height) {
      y = viewport.y + viewport.height - size;
    }
  }
  if (x < viewport.x) x = viewport.x;
  if (y < viewport.y) y = viewport.y;
  return Rect{x, y, size, size};
}

}  // namespace neo::mac
