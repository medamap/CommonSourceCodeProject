#pragma once

// TEM-0291: the in-app dialogs of the Host > Input items.
//
// The Windows original opens two native dialogs for the three items of the
// Host > Input popup:
//
//   * IDD_JOYSTICK  (src/res/x1turbo.rc:416-435) for "Joystick #1" and
//     "Joystick #2" (the same dialog is shared by the eight joystick items,
//     src/win32/winmain.cpp:1074-1080).  It holds six rows ("Button #1" to
//     "Button #6"), an OK button and a Reset button.  Every row shows the
//     source of the button of the machine (a key of the keyboard or a button
//     of a host joypad) and OK writes the sixteen values of the pad into
//     `config.joy_buttons` (src/win32/winmain.cpp:3854-3860).
//
//   * IDD_JOYTOKEY  (src/res/x1turbo.rc:437-465) for "Joystick To Keyboard".
//     It holds the check box "Enable Joystick To Keyboard", the three radio
//     buttons of the direction type, the check box "Press NumPad 5 To
//     Release Stick", eight rows of key assignments ("Button #1" to
//     "Button #8"), an OK button and a Reset button.  OK writes
//     `config.use_joy_to_key`, `config.joy_to_key_type`,
//     `config.joy_to_key_numpad5` and the sixteen values of
//     `config.joy_to_key_buttons` (src/win32/winmain.cpp:3928-3945).
//
// The port draws the two dialogs into the overlay of the canvas, in the
// shape of the own GUI of the app (TEM-0197): the cursor keys move the
// selection, Enter decides, a double click decides, Esc cancels and the
// legend of the keys is a band inside the panel, at its bottom.  No native
// dialog is used.
//
// The values the two dialogs hold are the values of the configuration of the
// core, so the commit of a dialog writes the configuration of the machine
// through the existing core configuration path (the [Input] section of the
// ini of the machine).
//
// The state machines are inline in this header: the list of the sources of
// the build of the apps is explicit (tools/neocscp/mac_app_bundle.py) and
// the scope of this ticket is `NeoCSCP/platform/mac/**` only, so the
// implementations cannot be added to the build as a separate translation
// unit.

#include "mac_dialog_layout.hpp"
#include "mac_events.hpp"
#include "osd_input.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <utility>

namespace neo::mac {

namespace input_dialogs_detail {

// The native codes of the keys the dialogs use (the Mac virtual key codes,
// the Carbon kVK_* domain of `mac_key`).
constexpr std::uint32_t kNativeEscape = 53;
constexpr std::uint32_t kNativeReturn = 36;
constexpr std::uint32_t kNativeKeypadEnter = 76;
constexpr std::uint32_t kNativeLeft = 123;
constexpr std::uint32_t kNativeRight = 124;
constexpr std::uint32_t kNativeDown = 125;
constexpr std::uint32_t kNativeUp = 126;
constexpr std::uint32_t kNativeDelete = 51;

// The names of the buttons of a host joypad (the vocabulary of the
// original, `joy_button_names`, src/win32/winmain.cpp:3638-3671).
inline const char* joy_button_name(int button) {
  static const char* const names[32] = {
      "Up",     "Down",   "Left",    "Right",  "Button #1", "Button #2", "Button #3",
      "Button #4", "Button #5", "Button #6", "Button #7", "Button #8", "Button #9",
      "Button #10", "Button #11", "Button #12", "Button #13", "Button #14",
      "Button #15", "Button #16", "Z-Axis Low", "Z-Axis High", "R-Axis Low",
      "R-Axis High", "U-Axis Low", "U-Axis High", "V-Axis Low", "V-Axis High",
      "POV 0deg", "POV 90deg", "POV 180deg", "POV 270deg",
  };
  if (button < 0 || button >= 32) return "Button";
  return names[button];
}

// The native codes of the modifier keys: they never assign a key.
inline bool is_modifier_native(std::uint32_t native_code) {
  switch (native_code) {
    case mac_key::kShift:
    case mac_key::kRightShift:
    case mac_key::kControl:
    case mac_key::kRightControl:
    case mac_key::kOption:
    case mac_key::kRightOption:
    case mac_key::kCommand:
    case mac_key::kRightCommand:
    case mac_key::kCapsLock:
    case mac_key::kFunction:
      return true;
    default:
      return false;
  }
}

}  // namespace input_dialogs_detail

// The name of a legacy key code (the Win32 compatible code the core
// speaks).  The names follow the vocabulary of the original
// (`vk_names`, src/win32/winmain.cpp:3584-3611).
inline std::string mac_legacy_key_name(int code) {
  if (code <= 0 || code > 0xff) return "VK_$00";
  switch (code) {
    case legacy::kBack: return "VK_BACK";
    case legacy::kTab: return "VK_TAB";
    case legacy::kReturn: return "VK_RETURN";
    case legacy::kShift: return "VK_SHIFT";
    case legacy::kControl: return "VK_CONTROL";
    case legacy::kMenu: return "VK_MENU";
    case legacy::kCapital: return "VK_CAPITAL";
    case legacy::kKana: return "VK_KANA";
    case legacy::kKanji: return "VK_KANJI";
    case legacy::kEscape: return "VK_ESCAPE";
    case legacy::kSpace: return "VK_SPACE";
    case legacy::kPrior: return "VK_PRIOR";
    case legacy::kNext: return "VK_NEXT";
    case legacy::kEnd: return "VK_END";
    case legacy::kHome: return "VK_HOME";
    case legacy::kLeft: return "VK_LEFT";
    case legacy::kUp: return "VK_UP";
    case legacy::kRight: return "VK_RIGHT";
    case legacy::kDown: return "VK_DOWN";
    case legacy::kInsert: return "VK_INSERT";
    case legacy::kDelete: return "VK_DELETE";
    case legacy::kHelp: return "VK_HELP";
    case legacy::kLWin: return "VK_LWIN";
    case legacy::kNumpad0: return "VK_NUMPAD0";
    case legacy::kNumpad1: return "VK_NUMPAD1";
    case legacy::kNumpad2: return "VK_NUMPAD2";
    case legacy::kNumpad3: return "VK_NUMPAD3";
    case legacy::kNumpad4: return "VK_NUMPAD4";
    case legacy::kNumpad5: return "VK_NUMPAD5";
    case legacy::kNumpad6: return "VK_NUMPAD6";
    case legacy::kNumpad7: return "VK_NUMPAD7";
    case legacy::kNumpad8: return "VK_NUMPAD8";
    case legacy::kNumpad9: return "VK_NUMPAD9";
    case legacy::kMultiply: return "VK_MULTIPLY";
    case legacy::kAdd: return "VK_ADD";
    case legacy::kSubtract: return "VK_SUBTRACT";
    case legacy::kDecimal: return "VK_DECIMAL";
    case legacy::kDivide: return "VK_DIVIDE";
    case legacy::kNumLock: return "VK_NUMLOCK";
    case legacy::kLShift: return "VK_LSHIFT";
    case legacy::kRShift: return "VK_RSHIFT";
    case legacy::kLControl: return "VK_LCONTROL";
    case legacy::kRControl: return "VK_RCONTROL";
    case legacy::kLMenu: return "VK_LMENU";
    case legacy::kRMenu: return "VK_RMENU";
    default:
      break;
  }
  if (code >= legacy::kA && code <= legacy::kZ) {
    return std::string("VK_") + static_cast<char>('A' + (code - legacy::kA));
  }
  if (code >= legacy::kDigit0 && code <= legacy::kDigit9) {
    return std::string("VK_") + static_cast<char>('0' + (code - legacy::kDigit0));
  }
  if (code >= legacy::kF1 && code <= legacy::kF20) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "VK_F%d", code - legacy::kF1 + 1);
    return std::string(buffer);
  }
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "VK_$%02X", code);
  return std::string(buffer);
}

// The name of the source of a button of a joypad.
//
// A negative value is the negated legacy key code of a key of the keyboard,
// zero is "no source" and a positive value is the host joypad and its
// button ((pad << 5) | button, the shape the core reads,
// src/emu.cpp:1485-1491).  The names of the buttons of a pad are the ones
// of the original (`joy_button_names`, src/win32/winmain.cpp:3638-3671).
inline std::string mac_joy_source_name(int value) {
  if (value < 0) {
    const int code = -value;
    if (code > 0 && code < 0x100) return mac_legacy_key_name(code);
    return "VK_$00";
  }
  if (value == 0) return "(None)";
  const int pad = (value >> 5) + 1;
  const int button = value & 0x1f;
  return "Joystick #" + std::to_string(pad) + " - " +
         input_dialogs_detail::joy_button_name(button);
}

// The dialog of the item "Joystick To Keyboard" (IDD_JOYTOKEY).
class MacJoyToKeyDialog {
 public:
  enum class Result : std::uint8_t { None, Cancelled, Committed };

  // The items of the dialog, in the order of the original.
  enum class Item : std::uint8_t {
    kEnable = 0,
    kTypeCursor,
    kTypeNumpad4,
    kTypeNumpad8,
    kNumpad5,
    kButton1,
    kButton2,
    kButton3,
    kButton4,
    kButton5,
    kButton6,
    kButton7,
    kButton8,
    kOk,
    kReset,
    kCount,
  };

  static constexpr std::size_t kItemCount = 15;
  // The number of the rows of the dialog that are visible at once.
  static constexpr std::size_t kVisibleRows = 12;

  struct Layout {
    neo::Rect panel{};
    neo::Rect title{};
    neo::Rect footer{};
    // The rectangle of every item of the dialog.
    std::array<neo::Rect, kItemCount> rows{};
    double title_scale = 1.0;
    double content_scale = 1.0;
    std::int32_t title_height = 16;
    std::int32_t content_height = 16;
  };

  // Opens the dialog with the values of the configuration of the machine.
  bool open(const JoyToKeyConfig& config) {
    if (open_) return false;
    open_ = true;
    config_ = config;
    selected_ = Item::kEnable;
    capturing_ = false;
    first_visible_ = 0;
    held_keys_.clear();
    return true;
  }
  void close() { open_ = false; }
  bool is_open() const { return open_; }
  bool owns_key(const MacHostKeyEvent& event) const {
    return held_keys_.count({event.native_code, event.source_id}) != 0;
  }

  // The layout of the dialog: the rows that are visible are the rows from
  // `first_visible`.
  static Layout layout(const neo::Rect& viewport, std::size_t first_visible) {
    const DialogMetrics metrics = mac_dialog_metrics(viewport, kDialogPanelWidthEm,
                                                     static_cast<std::int32_t>(kVisibleRows),
                                                     /*message_lines=*/0,
                                                     /*with_field=*/false);
    Layout out;
    out.title_scale = metrics.title_scale;
    out.content_scale = metrics.content_scale;
    out.title_height = metrics.title_height;
    out.content_height = metrics.content_height;
    out.panel = mac_dialog_panel_rect(viewport, metrics);
    const std::int32_t y = out.panel.y;
    out.title = mac_dialog_text_rect(out.panel, metrics, y + metrics.pad, metrics.title_box);
    const std::int32_t row_y = out.title.y + metrics.title_box + metrics.gap;
    for (std::size_t index = 0; index < kItemCount; ++index) {
      if (index < first_visible) {
        out.rows[index] = neo::Rect{0, 0, 0, 0};
        continue;
      }
      const std::size_t visible = index - first_visible;
      if (visible >= kVisibleRows) {
        out.rows[index] = neo::Rect{0, 0, 0, 0};
        continue;
      }
      out.rows[index] = mac_dialog_text_rect(
          out.panel, metrics, row_y + static_cast<std::int32_t>(visible) * metrics.row_height,
          metrics.row_height);
    }
    out.footer = mac_dialog_footer_rect(out.panel, metrics);
    return out;
  }

  // The first visible row of the dialog.
  std::size_t first_visible() const { return first_visible_; }

  // Handles a key event.  The result is `Committed` when the dialog was
  // confirmed, `Cancelled` when it was cancelled.
  Result key(const MacHostKeyEvent& event) {
    if (event.phase == neo::KeyPhase::Up || event.phase == neo::KeyPhase::Cancel) {
      held_keys_.erase({event.native_code, event.source_id});
      return Result::None;
    }
    if (!open_) return Result::None;
    if (event.repeat ||
        !held_keys_.insert({event.native_code, event.source_id}).second) {
      return Result::None;
    }
    if (capturing_) {
      // The dialog waits for the key of the selected button row.
      if (event.native_code == input_dialogs_detail::kNativeEscape) {
        capturing_ = false;
        return Result::None;
      }
      const auto index = static_cast<std::size_t>(selected_) -
                         static_cast<std::size_t>(Item::kButton1);
      if (index < 8) {
        if (event.native_code == input_dialogs_detail::kNativeDelete) {
          config_.buttons[index] = 0;
          capturing_ = false;
          return Result::None;
        }
        if (input_dialogs_detail::is_modifier_native(event.native_code)) return Result::None;
        const int code = MacInput::legacy_for_native(event.native_code, nullptr);
        if (code < 0) return Result::None;
        config_.buttons[index] = -code;
        capturing_ = false;
      }
      return Result::None;
    }
    switch (event.native_code) {
      case input_dialogs_detail::kNativeEscape:
        open_ = false;
        return Result::Cancelled;
      case input_dialogs_detail::kNativeReturn:
      case input_dialogs_detail::kNativeKeypadEnter:
        return activate();
      case input_dialogs_detail::kNativeUp:
      case input_dialogs_detail::kNativeLeft:
        move(-1);
        return Result::None;
      case input_dialogs_detail::kNativeDown:
      case input_dialogs_detail::kNativeRight:
        move(1);
        return Result::None;
      default:
        return Result::None;
    }
  }

  // Handles a pointer event.  A double click on a row decides it, a double
  // click on the OK row confirms the dialog.
  Result pointer(const MacPointerEvent& event, const neo::Rect& viewport) {
    if (!open_ || event.phase != MacPointerPhase::Down || !event.primary_down()) {
      return Result::None;
    }
    const Layout rows = layout(viewport, first_visible_);
    for (std::size_t index = 0; index < kItemCount; ++index) {
      if (!contains(rows.rows[index], event.x, event.y)) continue;
      selected_ = static_cast<Item>(index);
      scroll_to_selection();
      if (event.native_click_count >= 2) return activate();
      return Result::None;
    }
    return Result::None;
  }

  // The state of the dialog.
  const JoyToKeyConfig& config() const { return config_; }
  bool enabled() const { return config_.enabled; }
  int type() const { return config_.type; }
  bool numpad5() const { return config_.numpad5; }
  const std::array<int, 16>& buttons() const { return config_.buttons; }
  Item selected() const { return selected_; }
  // True while the dialog waits for the key of a button row.
  bool capturing() const { return capturing_; }

  // The default values of the dialog (the values of the Reset button of the
  // original, src/win32/winmain.cpp:3946-3956).
  static JoyToKeyConfig defaults() {
    JoyToKeyConfig config;
    config.enabled = false;
    config.type = 2;
    config.numpad5 = false;
    config.buttons.fill(0);
    config.buttons[0] = -static_cast<int>('Z');
    config.buttons[1] = -static_cast<int>('X');
    return config;
  }

 private:
  static bool contains(const neo::Rect& r, std::int32_t x, std::int32_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }
  void move(std::int32_t delta) {
    auto index = static_cast<std::int32_t>(selected_) + delta;
    if (index < 0) index = 0;
    if (index >= static_cast<std::int32_t>(kItemCount)) {
      index = static_cast<std::int32_t>(kItemCount) - 1;
    }
    selected_ = static_cast<Item>(index);
    scroll_to_selection();
  }
  void scroll_to_selection() {
    const auto index = static_cast<std::size_t>(selected_);
    if (index < first_visible_) {
      first_visible_ = index;
    } else if (index >= first_visible_ + kVisibleRows) {
      first_visible_ = index - kVisibleRows + 1;
    }
  }
  Result activate() {
    switch (selected_) {
      case Item::kEnable:
        config_.enabled = !config_.enabled;
        return Result::None;
      case Item::kTypeCursor:
        config_.type = 0;
        return Result::None;
      case Item::kTypeNumpad4:
        config_.type = 1;
        return Result::None;
      case Item::kTypeNumpad8:
        config_.type = 2;
        return Result::None;
      case Item::kNumpad5:
        config_.numpad5 = !config_.numpad5;
        return Result::None;
      case Item::kOk:
        // The OK button of the original confirms the dialog and closes it.
        open_ = false;
        return Result::Committed;
      case Item::kReset:
        config_ = defaults();
        return Result::None;
      default:
        break;
    }
    // The rows of the buttons: the dialog waits for the key of the row.
    const auto index = static_cast<std::size_t>(selected_) -
                       static_cast<std::size_t>(Item::kButton1);
    if (index < 8) capturing_ = true;
    return Result::None;
  }

  bool open_ = false;
  JoyToKeyConfig config_{};
  Item selected_ = Item::kEnable;
  bool capturing_ = false;
  std::size_t first_visible_ = 0;
  std::set<std::pair<std::uint32_t, std::uint64_t>> held_keys_;
};

// The dialog of the items "Joystick #1" and "Joystick #2" (IDD_JOYSTICK).
class MacJoystickDialog {
 public:
  enum class Result : std::uint8_t { None, Cancelled, Committed };

  // The items of the dialog: the six rows of the original, the OK button
  // and the Reset button.
  enum class Item : std::uint8_t {
    kButton1 = 0,
    kButton2,
    kButton3,
    kButton4,
    kButton5,
    kButton6,
    kOk,
    kReset,
    kCount,
  };

  static constexpr std::size_t kItemCount = 8;
  static constexpr std::size_t kVisibleRows = 8;

  struct Layout {
    neo::Rect panel{};
    neo::Rect title{};
    neo::Rect footer{};
    std::array<neo::Rect, kItemCount> rows{};
    double title_scale = 1.0;
    double content_scale = 1.0;
    std::int32_t title_height = 16;
    std::int32_t content_height = 16;
  };

  // Opens the dialog for the pad `pad` (0: "Joystick #1", 1: "Joystick #2")
  // with the values of the configuration of the machine.
  bool open(int pad, const std::array<int, 16>& buttons) {
    if (open_) return false;
    open_ = true;
    pad_ = pad;
    buttons_ = buttons;
    selected_ = Item::kButton1;
    capturing_ = false;
    held_keys_.clear();
    return true;
  }
  void close() { open_ = false; }
  bool is_open() const { return open_; }
  bool owns_key(const MacHostKeyEvent& event) const {
    return held_keys_.count({event.native_code, event.source_id}) != 0;
  }

  static Layout layout(const neo::Rect& viewport) {
    const DialogMetrics metrics = mac_dialog_metrics(viewport, kDialogPanelWidthEm,
                                                     static_cast<std::int32_t>(kVisibleRows),
                                                     /*message_lines=*/0,
                                                     /*with_field=*/false);
    Layout out;
    out.title_scale = metrics.title_scale;
    out.content_scale = metrics.content_scale;
    out.title_height = metrics.title_height;
    out.content_height = metrics.content_height;
    out.panel = mac_dialog_panel_rect(viewport, metrics);
    const std::int32_t y = out.panel.y;
    out.title = mac_dialog_text_rect(out.panel, metrics, y + metrics.pad, metrics.title_box);
    const std::int32_t row_y = out.title.y + metrics.title_box + metrics.gap;
    for (std::size_t index = 0; index < kItemCount; ++index) {
      out.rows[index] = mac_dialog_text_rect(
          out.panel, metrics, row_y + static_cast<std::int32_t>(index) * metrics.row_height,
          metrics.row_height);
    }
    out.footer = mac_dialog_footer_rect(out.panel, metrics);
    return out;
  }

  Result key(const MacHostKeyEvent& event) {
    if (event.phase == neo::KeyPhase::Up || event.phase == neo::KeyPhase::Cancel) {
      held_keys_.erase({event.native_code, event.source_id});
      return Result::None;
    }
    if (!open_) return Result::None;
    if (event.repeat ||
        !held_keys_.insert({event.native_code, event.source_id}).second) {
      return Result::None;
    }
    if (capturing_) {
      const auto index = static_cast<std::size_t>(selected_) -
                         static_cast<std::size_t>(Item::kButton1);
      if (index < 6) {
        if (event.native_code == input_dialogs_detail::kNativeEscape) {
          capturing_ = false;
          return Result::None;
        }
        if (event.native_code == input_dialogs_detail::kNativeDelete) {
          buttons_[index] = 0;
          capturing_ = false;
          return Result::None;
        }
        if (input_dialogs_detail::is_modifier_native(event.native_code)) return Result::None;
        const int code = MacInput::legacy_for_native(event.native_code, nullptr);
        if (code < 0) return Result::None;
        buttons_[index] = -code;
        capturing_ = false;
      }
      return Result::None;
    }
    switch (event.native_code) {
      case input_dialogs_detail::kNativeEscape:
        open_ = false;
        return Result::Cancelled;
      case input_dialogs_detail::kNativeReturn:
      case input_dialogs_detail::kNativeKeypadEnter:
        return activate();
      case input_dialogs_detail::kNativeUp:
      case input_dialogs_detail::kNativeLeft:
        move(-1);
        return Result::None;
      case input_dialogs_detail::kNativeDown:
      case input_dialogs_detail::kNativeRight:
        move(1);
        return Result::None;
      default:
        return Result::None;
    }
  }

  Result pointer(const MacPointerEvent& event, const neo::Rect& viewport) {
    if (!open_ || event.phase != MacPointerPhase::Down || !event.primary_down()) {
      return Result::None;
    }
    const Layout rows = layout(viewport);
    for (std::size_t index = 0; index < kItemCount; ++index) {
      if (!contains(rows.rows[index], event.x, event.y)) continue;
      selected_ = static_cast<Item>(index);
      if (event.native_click_count >= 2) return activate();
      return Result::None;
    }
    return Result::None;
  }

  // The state of the dialog.
  int pad() const { return pad_; }
  const std::array<int, 16>& buttons() const { return buttons_; }
  Item selected() const { return selected_; }
  bool capturing() const { return capturing_; }

 private:
  static bool contains(const neo::Rect& r, std::int32_t x, std::int32_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }
  void move(std::int32_t delta) {
    auto index = static_cast<std::int32_t>(selected_) + delta;
    if (index < 0) index = 0;
    if (index >= static_cast<std::int32_t>(kItemCount)) {
      index = static_cast<std::int32_t>(kItemCount) - 1;
    }
    selected_ = static_cast<Item>(index);
  }
  Result activate() {
    switch (selected_) {
      case Item::kOk:
        // The OK button of the original confirms the dialog and closes it.
        open_ = false;
        return Result::Committed;
      case Item::kReset:
        // The Reset button of the original sets the identity mapping
        // (src/win32/winmain.cpp:3861-3867): the button i of the pad comes
        // from the button i of the same host pad.
        for (std::size_t index = 0; index < buttons_.size(); ++index) {
          buttons_[index] = static_cast<int>((pad_ << 5) | static_cast<int>(index));
        }
        return Result::None;
      default:
        break;
    }
    const auto index = static_cast<std::size_t>(selected_) -
                       static_cast<std::size_t>(Item::kButton1);
    if (index < 6) capturing_ = true;
    return Result::None;
  }

  bool open_ = false;
  int pad_ = 0;
  std::array<int, 16> buttons_{};
  Item selected_ = Item::kButton1;
  bool capturing_ = false;
  std::set<std::pair<std::uint32_t, std::uint64_t>> held_keys_;
};

}  // namespace neo::mac
