#pragma once

// Mac concretization of the core's osd_input.
//
// The layer normalizes the three Mac input sources (keyboard, mouse and
// joystick) into the M4 key code abstraction (NeoCSCP/include/neo/input.hpp)
// and into the legacy key codes the frozen core understands.
//
// The layer is deliberately independent of the frozen core headers: the
// legacy key codes are mirrored here as constants, exactly like the render
// layer mirrors the core's screen semantics. The core code (src/**) and the
// .rc files are not touched.
//
// The window system event source is *not* wired here. The host (the event
// handler ticket) only has to translate its native events into the
// MacKeyEvent / MacMouseEvent / MacJoystickEvent structs below and hand them
// to the layer.

#include "neo/input.hpp"
#include "neo/legacy_vk.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// Legacy key codes of the frozen core.
//
// The core speaks the Win32 compatible key code domain
// (src/win32/osd.h, src/Android/windows_define.h). The values below are the
// ones the core's OSD uses; they are mirrored so that this layer does not
// have to include a frozen core header.
namespace legacy {
enum KeyCode : int {
  kBack = 0x08,
  kTab = 0x09,
  kClear = 0x0C,
  kReturn = 0x0D,
  kShift = 0x10,
  kControl = 0x11,
  kMenu = 0x12,
  kPause = 0x13,
  kCapital = 0x14,
  kKana = neo::legacy_vk::kKana,
  kKanji = neo::legacy_vk::kKanji,
  kEscape = 0x1B,
  kSpace = 0x20,
  kPrior = 0x21,
  kNext = 0x22,
  kEnd = 0x23,
  kHome = 0x24,
  kLeft = 0x25,
  kUp = 0x26,
  kRight = 0x27,
  kDown = 0x28,
  kInsert = 0x2D,
  kDelete = 0x2E,
  kHelp = 0x2F,
  kDigit0 = 0x30,
  kDigit1 = 0x31,
  kDigit2 = 0x32,
  kDigit3 = 0x33,
  kDigit4 = 0x34,
  kDigit5 = 0x35,
  kDigit6 = 0x36,
  kDigit7 = 0x37,
  kDigit8 = 0x38,
  kDigit9 = 0x39,
  kA = 0x41,
  kB = 0x42,
  kC = 0x43,
  kD = 0x44,
  kE = 0x45,
  kF = 0x46,
  kG = 0x47,
  kH = 0x48,
  kI = 0x49,
  kJ = 0x4A,
  kK = 0x4B,
  kL = 0x4C,
  kM = 0x4D,
  kN = 0x4E,
  kO = 0x4F,
  kP = 0x50,
  kQ = 0x51,
  kR = 0x52,
  kS = 0x53,
  kT = 0x54,
  kU = 0x55,
  kV = 0x56,
  kW = 0x57,
  kX = 0x58,
  kY = 0x59,
  kZ = 0x5A,
  kLWin = neo::legacy_vk::kLWin,
  kRWin = neo::legacy_vk::kRWin,
  kNumpad0 = 0x60,
  kNumpad1 = 0x61,
  kNumpad2 = 0x62,
  kNumpad3 = 0x63,
  kNumpad4 = 0x64,
  kNumpad5 = 0x65,
  kNumpad6 = 0x66,
  kNumpad7 = 0x67,
  kNumpad8 = 0x68,
  kNumpad9 = 0x69,
  kMultiply = 0x6A,
  kAdd = 0x6B,
  kSeparator = 0x6C,
  kSubtract = 0x6D,
  kDecimal = 0x6E,
  kDivide = 0x6F,
  kF1 = 0x70,
  kF2 = 0x71,
  kF3 = 0x72,
  kF4 = 0x73,
  kF5 = 0x74,
  kF6 = 0x75,
  kF7 = 0x76,
  kF8 = 0x77,
  kF9 = 0x78,
  kF10 = 0x79,
  kF11 = 0x7A,
  kF12 = 0x7B,
  kF13 = 0x7C,
  kF14 = 0x7D,
  kF15 = 0x7E,
  kF16 = 0x7F,
  kF17 = 0x80,
  kF18 = 0x81,
  kF19 = 0x82,
  kF20 = 0x83,
  kNumLock = 0x90,
  kOemSemicolon = 0xBA,
  kOemPlus = 0xBB,
  kOemComma = 0xBC,
  kOemMinus = 0xBD,
  kOemPeriod = 0xBE,
  kOemQuestion = 0xBF,
  kOemtilde = 0xC0,
  kOemOpenBrackets = 0xDB,
  kOemPipe = 0xDC,
  kOemCloseBrackets = 0xDD,
  kOemQuotes = 0xDE,
  kOem102 = 0xE2,
  kLShift = 0xA0,
  kRShift = 0xA1,
  kLControl = 0xA2,
  kRControl = 0xA3,
  kLMenu = 0xA4,
  kRMenu = 0xA5,
  // The core's pseudo codes (src/win32/osd_input.cpp). They are not host
  // keys: they are the core's way of telling the VM that a mode key
  // (caps lock, kana, kanji) changed.
  kPseudoCapsLock = 0xF0,
  kPseudoKana = 0xF1,
  kPseudoKana2 = 0xF2,
  kPseudoKanji = 0xF3,
  kPseudoKanji2 = 0xF4,
};
}  // namespace legacy

// Native macOS key codes.
//
// The values are the macOS virtual key codes as they are reported by the
// window system (NSEvent/Carbon kVK_* domain). Function keys and the arrow
// keys use the function key range of that domain.
namespace mac_key {
enum NativeCode : std::uint32_t {
  kA = 0x00,
  kS = 0x01,
  kD = 0x02,
  kF = 0x03,
  kH = 0x04,
  kG = 0x05,
  kZ = 0x06,
  kX = 0x07,
  kC = 0x08,
  kV = 0x09,
  kB = 0x0B,
  kQ = 0x0C,
  kW = 0x0D,
  kE = 0x0E,
  kR = 0x0F,
  kY = 0x10,
  kT = 0x11,
  kDigit1 = 0x12,
  kDigit2 = 0x13,
  kDigit3 = 0x14,
  kDigit4 = 0x15,
  kDigit6 = 0x16,
  kDigit5 = 0x17,
  kEqual = 0x18,
  kDigit9 = 0x19,
  kDigit7 = 0x1A,
  kMinus = 0x1B,
  kDigit8 = 0x1C,
  kDigit0 = 0x1D,
  kRightBracket = 0x1E,
  kO = 0x1F,
  kU = 0x20,
  kLeftBracket = 0x21,
  kI = 0x22,
  kP = 0x23,
  kReturn = 0x24,
  kL = 0x25,
  kJ = 0x26,
  kQuote = 0x27,
  kK = 0x28,
  kSemicolon = 0x29,
  kBackslash = 0x2A,
  kComma = 0x2B,
  kSlash = 0x2C,
  kN = 0x2D,
  kM = 0x2E,
  kPeriod = 0x2F,
  kTab = 0x30,
  kSpace = 0x31,
  kGrave = 0x32,
  kDelete = 0x33,
  kEscape = 0x35,
  kRightCommand = 0x36,
  kCommand = 0x37,
  kShift = 0x38,
  kCapsLock = 0x39,
  kOption = 0x3A,
  kControl = 0x3B,
  kRightShift = 0x3C,
  kRightOption = 0x3D,
  kRightControl = 0x3E,
  kFunction = 0x3F,
  kF17 = 0x40,
  kKeypadDecimal = 0x41,
  kKeypadMultiply = 0x43,
  kKeypadPlus = 0x45,
  kKeypadClear = 0x47,
  kKeypadDivide = 0x4B,
  kKeypadEnter = 0x4C,
  kKeypadMinus = 0x4E,
  kKeypadEquals = 0x51,
  kKeypad0 = 0x52,
  kKeypad1 = 0x53,
  kKeypad2 = 0x54,
  kKeypad3 = 0x55,
  kKeypad4 = 0x56,
  kKeypad5 = 0x57,
  kKeypad6 = 0x58,
  kKeypad7 = 0x59,
  kKeypad8 = 0x5B,
  kKeypad9 = 0x5C,
  kJisYen = 0x5D,
  kJisUnderscore = 0x5E,
  kHelp = 0x72,
  kHome = 0x73,
  kPageUp = 0x74,
  kForwardDelete = 0x75,
  kEnd = 0x77,
  kPageDown = 0x79,
  kF1 = 0x7A,
  kF2 = 0x78,
  kF3 = 0x63,
  kF4 = 0x76,
  kF5 = 0x60,
  kF6 = 0x61,
  kF7 = 0x62,
  kF8 = 0x64,
  kF9 = 0x65,
  kF10 = 0x6D,
  kF11 = 0x67,
  kF12 = 0x6F,
  kF13 = 0x69,
  kF14 = 0x6B,
  kF15 = 0x71,
  kF16 = 0x6A,
  kF18 = 0x4F,
  kF19 = 0x50,
  kF20 = 0x5A,
  kJisKeypadComma = 0x5F,
  kJisKana = 0x68,
  kLeftArrow = 0x7B,
  kRightArrow = 0x7C,
  kDownArrow = 0x7D,
  kUpArrow = 0x7E,
  // Synthetic non-colliding native codes for legacy keys that have no
  // dedicated macOS kVK_* hardware code (outside the 0x00..0x7F hardware range).
  kPause = 0x10013,
  kInsert = 0x1002D,
  kNumLock = 0x10090,
};
}  // namespace mac_key

// Modifier flags of the Mac event domain (NSEvent modifier flags).
namespace mac_modifier {
enum Flags : std::uint32_t {
  kCapsLock = 0x00010000,
  kShift = 0x00020000,
  kControl = 0x00040000,
  kOption = 0x00080000,
  kCommand = 0x00100000,
  kFunction = 0x00800000,
};
}  // namespace mac_modifier

// Mouse buttons of the Mac event domain. The bit order is the one of the
// core's mouse buffer (src/win32/osd.h): bit0 left, bit1 right, bit2 middle.
enum class MouseButton : std::uint32_t {
  kLeft = 1u << 0,
  kRight = 1u << 1,
  kMiddle = 1u << 2,
};

// Normalized keyboard event.
struct MacKeyEvent {
  std::uint32_t native_code = 0;
  neo::KeyPhase phase = neo::KeyPhase::Down;
  bool repeat = false;
  std::uint32_t modifiers = 0;
  // Stable identity of the physical press. Two presses of the same key must
  // use different source ids while the first one is still held.
  std::uint64_t source_id = 0;
};

// Normalized mouse event. The motion is relative, the buttons are absolute.
struct MacMouseEvent {
  std::int32_t dx = 0, dy = 0;
  std::uint32_t buttons = 0;
  std::uint64_t source_id = 0;
};

// Normalized joystick event. The axes are in the raw HID range
// (-32768 .. 32767), the buttons are absolute.
struct MacJoystickEvent {
  std::uint32_t device_index = 0;
  bool connected = false;
  std::int32_t axis_x = 0, axis_y = 0;
  std::uint32_t buttons = 0;
};

// Joystick to key configuration. The shape is the one of the core's config
// (src/config.h): the button table holds the negated legacy key code.
struct JoyToKeyConfig {
  bool enabled = false;
  // 0: cursor keys, 1: numpad four directions, 2: numpad eight directions.
  int type = 0;
  bool numpad5 = false;
  std::array<int, 16> buttons{};
  // Half width of the neutral zone of an axis.
  std::int32_t deadzone = 4096;
};

// Mouse state in the core's mouse buffer shape.
struct MouseStatus {
  std::int32_t x = 0, y = 0;
  std::uint32_t buttons = 0;
};

// Configuration of the Mac input layer.
struct MacInputConfig {
  // Optional. When null the layer uses its own default profile, which maps
  // every native Mac key of the table onto the M4 legacy vocabulary.
  std::shared_ptr<const neo::ImmutableKeyProfile> profile;
  // Optional. When null a ProfileKeyMapper over the effective profile is
  // used.
  std::shared_ptr<const neo::IKeyMapper> mapper;
  // Optional. The GUI consumer decides whether a key reaches the VM.
  neo::IGuiInputConsumer* gui = nullptr;
  // Optional. Receives the committed text input.
  neo::ITextInputConsumer* text = nullptr;
  // Optional. Receives the legacy key codes the core understands.
  neo::LegacySink* vm = nullptr;
  std::size_t queue_capacity = 64;
  bool mouse_enabled = false;
  JoyToKeyConfig joy_to_key;
  // Host window size in pixels. Used to keep the relative mouse position
  // inside the window. Zero means "no limit".
  std::int32_t host_window_width = 0, host_window_height = 0;
  // Generation of the effective profile.
  neo::Generation generation = 1;
};

// Default consumers, used when the host does not provide one.
class NullTextConsumer final : public neo::ITextInputConsumer {
 public:
  void consume(const neo::TextInputEvent&) override {}
};

class NullGuiConsumer final : public neo::IGuiInputConsumer {
 public:
  neo::GuiKeyOutcome key(const neo::KeyEvent&) override { return {}; }
  void text(const neo::TextInputEvent&) override {}
  void focus(const neo::FocusEvent&) override {}
};

// Mac implementation of the core's osd_input.
//
// The layer owns the path from the Mac input sources to the core:
//
//   host event -> native key code -> legacy key code -> M4 key mapping
//              -> GUI consumer -> legacy key bridge -> VM
//
// The keyboard, the mouse and the joystick are normalized separately. The
// keyboard is normalized into M4 host key events and delivered through the
// M4 router, so the virtual key codes and the GUI consumption of the M4
// design apply to the Mac port as well. The mouse and the joystick are
// normalized into the core's own buffers (the relative mouse position and
// the joystick status words), and the joystick can additionally be mapped
// onto key codes with the core's joy to key configuration.
class MacInput {
 public:
  MacInput();
  ~MacInput();
  MacInput(const MacInput&) = delete;
  MacInput& operator=(const MacInput&) = delete;

  // Prepares the layer. The caller must call this on the thread that owns
  // the emulation, because the M4 router and the legacy key bridge bind
  // their owners here.
  Status initialize(const MacInputConfig& config);

  // Releases the layer and every key that is still held.
  Status release();

  bool initialized() const { return initialized_; }

  // Host side. The window system wiring belongs to the event handler
  // ticket; the layer only accepts the normalized events.
  Status host_key(const MacKeyEvent& event);
  Status host_mouse(const MacMouseEvent& event);
  Status host_joystick(const MacJoystickEvent& event);
  std::uint32_t joystick_word(const MacJoystickEvent& event) const;
  bool set_physical_joy_to_key_word(std::uint32_t word);
  Status host_text(const neo::TextInputEvent& event);
  Status host_focus(bool focused);

  // Core side. The entry points the core's OSD exposes.
  Status update_input();
  Status key_down(int code, bool extended, bool repeat);
  Status key_up(int code, bool extended);
  Status key_down_native(int code, bool repeat);
  Status key_up_native(int code);
  Status key_lost_focus();

  // Mouse.
  Status enable_mouse();
  Status disable_mouse();
  Status toggle_mouse();
  Status start_mouse_capture();
  Status release_mouse_capture();
  Status set_mouse_captured(bool captured);
  bool mouse_enabled() const { return mouse_enabled_; }
  bool mouse_captured() const { return mouse_captured_; }
  const MouseStatus& mouse_status() const { return mouse_status_; }

  // Joystick.
  std::uint32_t joy_status(int index) const;

  // TEM-0291: the joystick to key configuration of the layer.  The values
  // are the ones of the core config (`use_joy_to_key`, `joy_to_key_type`,
  // `joy_to_key_numpad5` and `joy_to_key_buttons`), so the conversion uses
  // the configuration of the machine.
  const JoyToKeyConfig& joy_to_key() const { return joy_to_key_; }
  // Replaces the configuration and releases the keys the old configuration
  // held, so a change of the configuration never leaves a key stuck.
  void set_joy_to_key(const JoyToKeyConfig& config);

  // TEM-0291: the number of the keys the joystick to key conversion has
  // delivered and the legacy code of the last one.  The counters are the
  // observation surface of the conversion.
  std::uint64_t joy_to_key_key_events() const { return joy_to_key_key_events_; }
  int joy_to_key_last_key() const { return joy_to_key_last_key_; }

  // Core buffers. The key buffer holds the 256 legacy key codes, the joy
  // buffer the four joystick words, the mouse buffer the three mouse
  // values.
  const std::uint8_t* key_buffer() const { return key_status_.data(); }
  const std::uint32_t* joy_buffer() const { return joy_status_.data(); }
  const std::int32_t* mouse_buffer() const { return mouse_buffer_.data(); }

  // Diagnostics of the layer and of the legacy key bridge.
  std::vector<std::string> diagnostics() const;

  // Default M4 profile of the Mac port. Every native key of the table is
  // mapped onto the M4 legacy vocabulary ("Keyboard.Legacy.VK_*") with the
  // legacy key code of the core.
  static std::shared_ptr<const neo::ImmutableKeyProfile> default_profile();

  // Native key code to legacy key code. Returns -1 when the native code is
  // not part of the table. The location of the key (left, right or numpad)
  // is reported through `location`.
  static int legacy_for_native(std::uint32_t native_code, neo::KeyLocation* location);

  // Legacy key code to native key code. Returns false when the legacy code
  // has no native counterpart.
  static bool native_for_legacy(int legacy_code, neo::KeyLocation location,
                                std::uint32_t* native_code);

 private:
  class AggregateSink;

  Status require_ready() const;
  Status route_native_key(std::uint32_t native_code, neo::KeyPhase phase, bool repeat,
                          std::uint32_t modifiers, std::uint64_t source_id);
  Status route_legacy_key(int legacy_code, neo::KeyPhase phase, bool repeat,
                          std::uint64_t source_id);
  Status deliver_pseudo(int pseudo_code, bool repeat);
  Status apply_joy_to_key();
  void release_expired_keys();
  void update_mouse_buttons(std::uint32_t buttons);

  MacInputConfig config_{};
  std::shared_ptr<const neo::ImmutableKeyProfile> profile_;
  std::shared_ptr<const neo::IKeyMapper> mapper_;
  neo::InputRouter* router_ = nullptr;
  neo::LegacyKeyBridge* bridge_ = nullptr;
  std::unique_ptr<neo::LegacyKeyBridge> owned_bridge_;
  std::unique_ptr<neo::InputRouter> owned_router_;
  std::unique_ptr<AggregateSink> aggregate_sink_;
  NullTextConsumer null_text_;
  NullGuiConsumer null_gui_;
  neo::ITextInputConsumer* text_ = nullptr;
  neo::IGuiInputConsumer* gui_ = nullptr;
  neo::LegacySink* vm_ = nullptr;

  std::array<std::uint8_t, 256> key_status_{};
  std::array<std::uint32_t, 4> joy_status_{};
  std::uint32_t physical_joy_to_key_word_ = 0;
  std::array<std::int32_t, 3> mouse_buffer_{};
  std::array<bool, 256> joy_to_key_status_{};
  MouseStatus mouse_status_{};
  JoyToKeyConfig joy_to_key_{};
  // TEM-0291: the observation counters of the joystick to key conversion.
  std::uint64_t joy_to_key_key_events_ = 0;
  int joy_to_key_last_key_ = -1;
  bool mouse_enabled_ = false;
  bool mouse_captured_ = false;
  bool initialized_ = false;
  bool caps_locked_ = false;
  bool caps_lock_known_ = false;
  // Legacy code whose next delivery must be a short lived key.
  int keep_frames_code_ = -1;
  std::vector<std::string> diagnostics_;
};

}  // namespace neo::mac
