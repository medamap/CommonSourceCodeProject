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
//   * a sequence commits when 1 second passes with no tap after the last
//     tap of the sequence;
//   * exactly three taps open the config menu, one or two taps and four to
//     nine taps do nothing, ten taps or more undo the configuration;
//   * one or two taps are fully silent: no indicator, no toast;
//   * until a sequence commits, no menu is shown and no tap is delivered to
//     an item of a menu.
//
// The recognizer is free of the GUI and of the clock: the taps and the
// ticks carry their own time, so the behaviour can be tested with injected
// tap sequences.

#include <algorithm>
#include <cstdint>
#include <string>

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

// The counter indicator of the tap gestures.
//
// The indicator is drawn by the GUI of the application: a rounded square at
// the bottom right of the screen.  While the count is running the square is
// white and carries the count in black numerals; when the sequence commits
// the numeral disappears and the square flashes the colour of the result for
// one second; after the flash the square is a plain white rounded square
// again.
class MacTapIndicator {
 public:
  // How long the flash of the result lasts.
  static constexpr std::int64_t kFlashDurationMs = 1000;

  // The count that makes the indicator appear: the counts one and two show
  // nothing at all.
  static constexpr int kVisibleFromCount = 3;

  // A new sequence starts: the indicator shows nothing while the count is
  // below the visible threshold.
  void begin_sequence() {
    phase_ = Phase::kIdle;
    count_ = 0;
    flash_ = MacTapFlash::kNone;
    flash_until_ms_ = 0;
  }

  // The count of the running sequence.  The numeral is shown from the third
  // tap on; the counts one and two are silent.
  void set_count(int count) {
    count_ = count;
    if (count >= kVisibleFromCount) {
      phase_ = Phase::kCounting;
      flash_ = MacTapFlash::kNone;
    } else {
      phase_ = Phase::kIdle;
    }
  }

  // The result of a committed sequence: the square flashes the colour of
  // the result for one second.
  void flash(MacTapFlash flash, std::int64_t now_ms) {
    phase_ = Phase::kFlash;
    count_ = 0;
    flash_ = flash;
    flash_until_ms_ = now_ms + kFlashDurationMs;
  }

  // The end of the flash: the square is a plain white rounded square again.
  void tick(std::int64_t now_ms) {
    if (phase_ == Phase::kFlash && now_ms >= flash_until_ms_) {
      phase_ = Phase::kPlain;
      flash_ = MacTapFlash::kNone;
    }
  }

  // True when the square is on the screen.
  bool visible() const { return phase_ != Phase::kIdle; }

  // True when the square carries the count of the running sequence.
  bool shows_numeral() const { return phase_ == Phase::kCounting; }

  // The count that is shown (zero when no numeral is shown).
  int count() const { return shows_numeral() ? count_ : 0; }

  // The colour of the flash (kNone outside of a flash).
  MacTapFlash flash() const { return flash_; }

 private:
  enum class Phase { kIdle, kCounting, kFlash, kPlain };
  Phase phase_ = Phase::kIdle;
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

  // The pause after the last tap that commits the sequence.
  static constexpr std::int64_t kCommitDelayMs = 1000;

  // The count that opens the config menu.
  static constexpr int kConfigMenuCount = 3;

  // The count that toggles maximized rendering inside the window (TEM-0256).
  static constexpr int kMaximizeCount = 5;

  // The count that does nothing (four and six to nine taps).
  static constexpr int kNothingCountFrom = 4;
  static constexpr int kNothingCountTo = 9;

  // The count that undoes the configuration.
  static constexpr int kUndoConfigCount = 10;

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
  bool tick(std::int64_t now_ms, MacTapGestureAction* action, int* count_out = nullptr) {
    if (action != nullptr) *action = MacTapGestureAction::kNone;
    if (count_out != nullptr) *count_out = 0;
    if (count_ <= 0) return false;
    if (now_ms < last_tap_ms_) return false;
    if (now_ms - last_tap_ms_ < kCommitDelayMs) return false;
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
