// Mac concretization of the core's osd_input.
//
// The keyboard, the mouse and the joystick of the Mac port are normalized
// here. The keyboard is normalized into the M4 host key events of
// NeoCSCP/include/neo/input.hpp and delivered through the M4 router, so the
// virtual key codes, the GUI consumption and the legacy key bridge of the M4
// design apply to the Mac port unchanged. The mouse and the joystick are
// normalized into the core's own buffers.

#include "osd_input.hpp"

#include <algorithm>
#include <utility>

namespace neo::mac {
namespace {

// Number of frames a short lived key (caps lock, kana, kanji, the joystick
// center key) stays pressed. The value is the one of the core
// (src/vm/vm.h, KEY_KEEP_FRAMES).
constexpr std::uint8_t kKeepFrames = 3;

// Host platform name of the Mac port in the M4 host key domain.
constexpr const char* kHostPlatform = "mac";

// Source id space of the joystick to key path. The host key events of the
// keyboard use the source ids the host chooses; the joystick uses this
// reserved range so that both never collide.
constexpr std::uint64_t kJoySourceBase = 0x8000000000000000ull;

// Source id space of the core entry points (key_down / key_up). The host
// path uses the source ids the host chooses.
constexpr std::uint64_t kCoreSourceBase = 0x4000000000000000ull;

struct KeyBinding {
  std::uint32_t native;
  int legacy;
  neo::KeyLocation location;
  const char* name;
};

// Native Mac key code table.
//
// The native codes are the macOS virtual key codes. The legacy codes are the
// Win32 compatible codes the frozen core speaks. The names are the M4
// legacy vocabulary of datastore/m4/TEM-0026/virtual-key-candidates.json.
//
// The symbol keys follow the JIS layout of the core's key matrix
// (src/vm/x1/keyboard.cpp), the layout the Win32 original assumes on a
// Japanese host: the legacy code of a symbol key is the code whose key
// the matrix prints at that physical position (TEM-0152). The letter
// and digit codes are layout independent.
constexpr KeyBinding kBindings[] = {
    {mac_key::kA, legacy::kA, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_A"},
    {mac_key::kS, legacy::kS, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_S"},
    {mac_key::kD, legacy::kD, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_D"},
    {mac_key::kF, legacy::kF, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F"},
    {mac_key::kH, legacy::kH, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_H"},
    {mac_key::kG, legacy::kG, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_G"},
    {mac_key::kZ, legacy::kZ, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_Z"},
    {mac_key::kX, legacy::kX, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_X"},
    {mac_key::kC, legacy::kC, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_C"},
    {mac_key::kV, legacy::kV, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_V"},
    {mac_key::kB, legacy::kB, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_B"},
    {mac_key::kQ, legacy::kQ, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_Q"},
    {mac_key::kW, legacy::kW, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_W"},
    {mac_key::kE, legacy::kE, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_E"},
    {mac_key::kR, legacy::kR, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_R"},
    {mac_key::kY, legacy::kY, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_Y"},
    {mac_key::kT, legacy::kT, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_T"},
    {mac_key::kDigit1, legacy::kDigit1, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_1"},
    {mac_key::kDigit2, legacy::kDigit2, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_2"},
    {mac_key::kDigit3, legacy::kDigit3, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_3"},
    {mac_key::kDigit4, legacy::kDigit4, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_4"},
    {mac_key::kDigit5, legacy::kDigit5, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_5"},
    {mac_key::kDigit6, legacy::kDigit6, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_6"},
    {mac_key::kDigit7, legacy::kDigit7, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_7"},
    {mac_key::kDigit8, legacy::kDigit8, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_8"},
    {mac_key::kDigit9, legacy::kDigit9, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_9"},
    {mac_key::kDigit0, legacy::kDigit0, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_0"},
    {mac_key::kEqual, legacy::kOemQuotes, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_7"},
    {mac_key::kMinus, legacy::kOemMinus, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_OEM_MINUS"},
    {mac_key::kRightBracket, legacy::kOemOpenBrackets, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_4"},
    {mac_key::kLeftBracket, legacy::kOemtilde, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_3"},
    {mac_key::kQuote, legacy::kOemSemicolon, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_1"},
    {mac_key::kSemicolon, legacy::kOemPlus, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_PLUS"},
    {mac_key::kBackslash, legacy::kOemCloseBrackets, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_6"},
    {mac_key::kComma, legacy::kOemComma, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_OEM_COMMA"},
    {mac_key::kSlash, legacy::kOemQuestion, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_OEM_2"},
    {mac_key::kPeriod, legacy::kOemPeriod, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_OEM_PERIOD"},
    {mac_key::kGrave, legacy::kKanji, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_KANJI"},
    {mac_key::kO, legacy::kO, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_O"},
    {mac_key::kU, legacy::kU, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_U"},
    {mac_key::kI, legacy::kI, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_I"},
    {mac_key::kP, legacy::kP, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_P"},
    {mac_key::kL, legacy::kL, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_L"},
    {mac_key::kJ, legacy::kJ, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_J"},
    {mac_key::kK, legacy::kK, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_K"},
    {mac_key::kN, legacy::kN, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_N"},
    {mac_key::kM, legacy::kM, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_M"},
    {mac_key::kJisYen, legacy::kOemPipe, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_5"},
    {mac_key::kJisUnderscore, legacy::kOem102, neo::KeyLocation::Standard,
     "Keyboard.Legacy.VK_OEM_102"},
    {mac_key::kReturn, legacy::kReturn, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_RETURN"},
    {mac_key::kTab, legacy::kTab, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_TAB"},
    {mac_key::kSpace, legacy::kSpace, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_SPACE"},
    {mac_key::kDelete, legacy::kBack, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_BACK"},
    {mac_key::kEscape, legacy::kEscape, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_ESCAPE"},
    {mac_key::kHelp, legacy::kHelp, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_HELP"},
    {mac_key::kHome, legacy::kHome, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_HOME"},
    {mac_key::kEnd, legacy::kEnd, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_END"},
    {mac_key::kPageUp, legacy::kPrior, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_PRIOR"},
    {mac_key::kPageDown, legacy::kNext, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_NEXT"},
    {mac_key::kForwardDelete, legacy::kDelete, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_DELETE"},
    {mac_key::kLeftArrow, legacy::kLeft, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_LEFT"},
    {mac_key::kRightArrow, legacy::kRight, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_RIGHT"},
    {mac_key::kDownArrow, legacy::kDown, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_DOWN"},
    {mac_key::kUpArrow, legacy::kUp, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_UP"},
    {mac_key::kShift, legacy::kLShift, neo::KeyLocation::Left, "Keyboard.Legacy.VK_LSHIFT"},
    {mac_key::kRightShift, legacy::kRShift, neo::KeyLocation::Right, "Keyboard.Legacy.VK_RSHIFT"},
    {mac_key::kControl, legacy::kLControl, neo::KeyLocation::Left, "Keyboard.Legacy.VK_LCONTROL"},
    {mac_key::kRightControl, legacy::kRControl, neo::KeyLocation::Right, "Keyboard.Legacy.VK_RCONTROL"},
    {mac_key::kOption, legacy::kLMenu, neo::KeyLocation::Left, "Keyboard.Legacy.VK_LMENU"},
    {mac_key::kRightOption, legacy::kRMenu, neo::KeyLocation::Right, "Keyboard.Legacy.VK_RMENU"},
    {mac_key::kCommand, legacy::kLWin, neo::KeyLocation::Left, "Keyboard.Legacy.VK_LWIN"},
    {mac_key::kRightCommand, legacy::kRWin, neo::KeyLocation::Right, "Keyboard.Legacy.VK_RWIN"},
    {mac_key::kCapsLock, legacy::kCapital, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_CAPITAL"},
    {mac_key::kF1, legacy::kF1, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F1"},
    {mac_key::kF2, legacy::kF2, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F2"},
    {mac_key::kF3, legacy::kF3, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F3"},
    {mac_key::kF4, legacy::kF4, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F4"},
    {mac_key::kF5, legacy::kF5, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F5"},
    {mac_key::kF6, legacy::kF6, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F6"},
    {mac_key::kF7, legacy::kF7, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F7"},
    {mac_key::kF8, legacy::kF8, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F8"},
    {mac_key::kF9, legacy::kF9, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F9"},
    {mac_key::kF10, legacy::kF10, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F10"},
    {mac_key::kF11, legacy::kF11, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F11"},
    {mac_key::kF12, legacy::kF12, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F12"},
    {mac_key::kF13, legacy::kF13, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F13"},
    {mac_key::kF14, legacy::kF14, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F14"},
    {mac_key::kF15, legacy::kF15, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F15"},
    {mac_key::kF16, legacy::kF16, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F16"},
    {mac_key::kF17, legacy::kF17, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F17"},
    {mac_key::kKeypad0, legacy::kNumpad0, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD0"},
    {mac_key::kKeypad1, legacy::kNumpad1, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD1"},
    {mac_key::kKeypad2, legacy::kNumpad2, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD2"},
    {mac_key::kKeypad3, legacy::kNumpad3, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD3"},
    {mac_key::kKeypad4, legacy::kNumpad4, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD4"},
    {mac_key::kKeypad5, legacy::kNumpad5, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD5"},
    {mac_key::kKeypad6, legacy::kNumpad6, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD6"},
    {mac_key::kKeypad7, legacy::kNumpad7, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD7"},
    {mac_key::kKeypad8, legacy::kNumpad8, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD8"},
    {mac_key::kKeypad9, legacy::kNumpad9, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMPAD9"},
    {mac_key::kKeypadPlus, legacy::kAdd, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_ADD"},
    {mac_key::kKeypadMinus, legacy::kSubtract, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_SUBTRACT"},
    {mac_key::kKeypadMultiply, legacy::kMultiply, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_MULTIPLY"},
    {mac_key::kKeypadDivide, legacy::kDivide, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_DIVIDE"},
    {mac_key::kKeypadDecimal, legacy::kDecimal, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_DECIMAL"},
    {mac_key::kKeypadClear, legacy::kClear, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_CLEAR"},
    {mac_key::kKeypadEquals, legacy::kOemPlus, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_OEM_PLUS"},
    {mac_key::kKeypadEnter, legacy::kReturn, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_RETURN"},
    // TEM-0309: complete coverage for the remaining legacy codes required by
    // core machine tables (VK_PAUSE, VK_KANA, VK_INSERT, VK_SEPARATOR,
    // VK_F18..VK_F20, VK_NUMLOCK).
    {mac_key::kPause, legacy::kPause, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_PAUSE"},
    {mac_key::kJisKana, legacy::kKana, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_KANA"},
    {mac_key::kInsert, legacy::kInsert, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_INSERT"},
    {mac_key::kJisKeypadComma, legacy::kSeparator, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_SEPARATOR"},
    {mac_key::kF18, legacy::kF18, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F18"},
    {mac_key::kF19, legacy::kF19, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F19"},
    {mac_key::kF20, legacy::kF20, neo::KeyLocation::Standard, "Keyboard.Legacy.VK_F20"},
    {mac_key::kNumLock, legacy::kNumLock, neo::KeyLocation::Numpad, "Keyboard.Legacy.VK_NUMLOCK"},
};

constexpr std::size_t kBindingCount = sizeof(kBindings) / sizeof(kBindings[0]);

// The legacy code of the semicolon key. It is spelled out here because the
// core's Win32 domain uses a separate code for it.

const KeyBinding* find_native(std::uint32_t native) {
  for (std::size_t i = 0; i < kBindingCount; ++i) {
    if (kBindings[i].native == native) return &kBindings[i];
  }
  return nullptr;
}

const KeyBinding* find_legacy(int legacy_code, neo::KeyLocation location) {
  const KeyBinding* fallback = nullptr;
  for (std::size_t i = 0; i < kBindingCount; ++i) {
    if (kBindings[i].legacy != legacy_code) continue;
    if (kBindings[i].location == location) return &kBindings[i];
    if (!fallback) fallback = &kBindings[i];
  }
  return fallback;
}

}  // namespace

// The legacy sink of the Mac port.
//
// The sink is the single point where the legacy key codes leave the layer.
// It keeps the core's key buffer, reproduces the aggregate modifier keys of
// the core (VK_SHIFT, VK_CONTROL and VK_MENU are reported once, while
// either side is held) and forwards the codes to the VM.
class MacInput::AggregateSink final : public neo::LegacySink {
 public:
  AggregateSink(MacInput* owner, neo::LegacySink* vm) : owner_(owner), vm_(vm) {}

  void key_down(int vk, bool repeat) override {
    if (owner_->keep_frames_code_ == vk) {
      owner_->keep_frames_code_ = -1;
      owner_->key_status_[static_cast<std::size_t>(vk)] = kKeepFrames;
    } else {
      owner_->key_status_[static_cast<std::size_t>(vk)] = 0x80;
    }
    switch (vk) {
      case legacy::kLShift:
      case legacy::kRShift:
        if (shift_held_++ == 0) emit_down(legacy::kShift, repeat);
        break;
      case legacy::kLControl:
      case legacy::kRControl:
        if (control_held_++ == 0) emit_down(legacy::kControl, repeat);
        break;
      case legacy::kLMenu:
      case legacy::kRMenu:
        if (menu_held_++ == 0) emit_down(legacy::kMenu, repeat);
        break;
      default:
        break;
    }
    emit_down(vk, repeat);
  }

  void key_up(int vk) override {
    const auto index = static_cast<std::size_t>(vk);
    if (index >= owner_->key_status_.size()) return;
    if (owner_->key_status_[index] == 0) return;
    owner_->key_status_[index] = 0;
    // The core releases the key first and the aggregate key afterwards
    // (src/win32/osd_input.cpp, OSD::key_up_native).
    emit_up(vk);
    switch (vk) {
      case legacy::kLShift:
      case legacy::kRShift:
        if (shift_held_ > 0 && --shift_held_ == 0) emit_up(legacy::kShift);
        break;
      case legacy::kLControl:
      case legacy::kRControl:
        if (control_held_ > 0 && --control_held_ == 0) emit_up(legacy::kControl);
        break;
      case legacy::kLMenu:
      case legacy::kRMenu:
        if (menu_held_ > 0 && --menu_held_ == 0) emit_up(legacy::kMenu);
        break;
      default:
        break;
    }
  }

 private:
  void emit_down(int vk, bool repeat) {
    if (vm_) vm_->key_down(vk, repeat);
  }
  void emit_up(int vk) {
    if (vm_) vm_->key_up(vk);
  }

  MacInput* owner_ = nullptr;
  neo::LegacySink* vm_ = nullptr;
  int shift_held_ = 0;
  int control_held_ = 0;
  int menu_held_ = 0;
};

MacInput::MacInput() = default;

MacInput::~MacInput() { (void)release(); }

std::shared_ptr<const neo::ImmutableKeyProfile> MacInput::default_profile() {
  std::vector<neo::Mapping> rows;
  rows.reserve(kBindingCount);
  for (std::size_t i = 0; i < kBindingCount; ++i) {
    const KeyBinding& binding = kBindings[i];
    const int legacy_code = binding.legacy;
    neo::HostKey host;
    host.platform = kHostPlatform;
    host.code = binding.native;
    host.scan = 0;
    host.location = binding.location;
    rows.push_back(neo::Mapping{host, neo::VirtualKey{binding.name}, legacy_code, 1});
  }
  return std::make_shared<const neo::ImmutableKeyProfile>(std::move(rows));
}

int MacInput::legacy_for_native(std::uint32_t native_code, neo::KeyLocation* location) {
  const KeyBinding* binding = find_native(native_code);
  if (!binding) return -1;
  if (location) *location = binding->location;
  return binding->legacy;
}

bool MacInput::native_for_legacy(int legacy_code, neo::KeyLocation location,
                                 std::uint32_t* native_code) {
  const KeyBinding* binding = find_legacy(legacy_code, location);
  if (!binding) return false;
  if (native_code) *native_code = binding->native;
  return true;
}

Status MacInput::initialize(const MacInputConfig& config) {
  if (initialized_) return {Status::InvalidArgument, "input layer is already initialized"};
  config_ = config;
  joy_to_key_ = config.joy_to_key;

  profile_ = config.profile ? config.profile : default_profile();
  if (!profile_) return {Status::InvalidArgument, "no key profile"};
  mapper_ = config.mapper
                ? config.mapper
                : std::shared_ptr<const neo::IKeyMapper>(
                      std::make_shared<neo::ProfileKeyMapper>(profile_, config.generation));
  if (!mapper_) return {Status::InvalidArgument, "no key mapper"};
  text_ = config.text ? config.text : &null_text_;
  gui_ = config.gui ? config.gui : &null_gui_;
  vm_ = config.vm;
  if (!vm_) diagnostics_.push_back("no VM sink: the legacy key codes are not delivered");

  owned_bridge_ = std::make_unique<neo::LegacyKeyBridge>(config.queue_capacity);
  bridge_ = owned_bridge_.get();
  owned_router_ = std::make_unique<neo::InputRouter>(profile_, mapper_, *bridge_, *text_, *gui_);
  router_ = owned_router_.get();
  aggregate_sink_ = std::make_unique<AggregateSink>(this, vm_);

  const Status owner = router_->bind_input_owner();
  if (!owner.ok()) return owner;
  const Status input_owner = bridge_->bind_input_owner();
  if (!input_owner.ok()) return input_owner;
  const Status drain_owner = bridge_->bind_drain_owner();
  if (!drain_owner.ok()) return drain_owner;

  key_status_.fill(0);
  joy_status_.fill(0);
  physical_joy_to_key_word_ = 0;
  mouse_buffer_.fill(0);
  joy_to_key_status_.fill(false);
  mouse_status_ = MouseStatus{};
  mouse_enabled_ = config.mouse_enabled;
  mouse_captured_ = false;
  caps_lock_known_ = false;
  caps_locked_ = false;
  keep_frames_code_ = -1;
  initialized_ = true;
  return {};
}

Status MacInput::release() {
  if (!initialized_) return {};
  const Status lost = key_lost_focus();
  if (bridge_) (void)bridge_->drain(*aggregate_sink_);
  initialized_ = false;
  owned_router_.reset();
  owned_bridge_.reset();
  aggregate_sink_.reset();
  bridge_ = nullptr;
  router_ = nullptr;
  vm_ = nullptr;
  text_ = nullptr;
  gui_ = nullptr;
  profile_.reset();
  mapper_.reset();
  return lost;
}

Status MacInput::require_ready() const {
  if (!initialized_) return {Status::InvalidArgument, "input layer is not initialized"};
  return {};
}

Status MacInput::host_key(const MacKeyEvent& event) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  const bool caps = (event.modifiers & mac_modifier::kCapsLock) != 0;
  if (!caps_lock_known_) {
    caps_lock_known_ = true;
    caps_locked_ = caps;
  } else if (caps != caps_locked_) {
    caps_locked_ = caps;
    const Status pseudo = deliver_pseudo(legacy::kPseudoCapsLock, false);
    if (!pseudo.ok()) return pseudo;
  }
  return route_native_key(event.native_code, event.phase, event.repeat, event.modifiers,
                          event.source_id);
}

Status MacInput::route_native_key(std::uint32_t native_code, neo::KeyPhase phase, bool repeat,
                                   std::uint32_t modifiers, std::uint64_t source_id) {
  neo::KeyLocation location = neo::KeyLocation::Standard;
  const int legacy_code = legacy_for_native(native_code, &location);
  if (legacy_code < 0) {
    diagnostics_.push_back("native key code is not part of the Mac table");
    return {Status::Unsupported, "unmapped native key code"};
  }
  neo::HostKey host;
  host.platform = kHostPlatform;
  host.code = native_code;
  host.scan = 0;
  host.location = location;
  neo::HostKeyEvent host_event;
  host_event.key = host;
  host_event.phase = phase;
  host_event.repeat = repeat;
  host_event.modifiers = modifiers;
  host_event.source_id = source_id;
  return router_->host(host_event);
}

Status MacInput::route_legacy_key(int legacy_code, neo::KeyPhase phase, bool repeat,
                                   std::uint64_t source_id) {
  neo::KeyLocation location = neo::KeyLocation::Standard;
  std::uint32_t native_code = 0;
  if (!native_for_legacy(legacy_code, location, &native_code)) {
    diagnostics_.push_back("legacy key code has no native Mac counterpart");
    return {Status::Unsupported, "unmapped legacy key code"};
  }
  return route_native_key(native_code, phase, repeat, 0, source_id);
}

Status MacInput::key_down(int code, bool extended, bool repeat) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  (void)extended;
  return route_legacy_key(code, neo::KeyPhase::Down, repeat,
                          kCoreSourceBase | static_cast<std::uint64_t>(code & 0xff));
}

Status MacInput::key_up(int code, bool extended) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  (void)extended;
  return route_legacy_key(code, neo::KeyPhase::Up, false,
                          kCoreSourceBase | static_cast<std::uint64_t>(code & 0xff));
}

Status MacInput::key_down_native(int code, bool repeat) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  if (code >= legacy::kPseudoCapsLock && code <= legacy::kPseudoKanji2) {
    return deliver_pseudo(code, repeat);
  }
  return route_legacy_key(code, neo::KeyPhase::Down, repeat,
                          kCoreSourceBase | static_cast<std::uint64_t>(code & 0xff));
}

Status MacInput::key_up_native(int code) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  if (code >= legacy::kPseudoCapsLock && code <= legacy::kPseudoKanji2) {
    return {};
  }
  return route_legacy_key(code, neo::KeyPhase::Up, false,
                          kCoreSourceBase | static_cast<std::uint64_t>(code & 0xff));
}

Status MacInput::deliver_pseudo(int pseudo_code, bool repeat) {
  int legacy_code = legacy::kCapital;
  if (pseudo_code == legacy::kPseudoKana || pseudo_code == legacy::kPseudoKana2) {
    legacy_code = legacy::kKana;
  } else if (pseudo_code == legacy::kPseudoKanji || pseudo_code == legacy::kPseudoKanji2) {
    legacy_code = legacy::kKanji;
  } else if (pseudo_code != legacy::kPseudoCapsLock) {
    return {Status::InvalidArgument, "unknown pseudo key code"};
  }
  keep_frames_code_ = legacy_code;
  aggregate_sink_->key_down(legacy_code, repeat);
  return {};
}

Status MacInput::host_mouse(const MacMouseEvent& event) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  mouse_status_.buttons = event.buttons;
  mouse_buffer_[2] = static_cast<std::int32_t>(event.buttons);
  if (!mouse_enabled_) {
    mouse_status_.x = 0;
    mouse_status_.y = 0;
    mouse_buffer_[0] = 0;
    mouse_buffer_[1] = 0;
    return {};
  }
  mouse_status_.x += event.dx;
  mouse_status_.y += event.dy;
  if (config_.host_window_width > 0) {
    const std::int32_t limit_x = config_.host_window_width / 2;
    mouse_status_.x = std::max(-limit_x, std::min(limit_x, mouse_status_.x));
  }
  if (config_.host_window_height > 0) {
    const std::int32_t limit_y = config_.host_window_height / 2;
    mouse_status_.y = std::max(-limit_y, std::min(limit_y, mouse_status_.y));
  }
  mouse_buffer_[0] = mouse_status_.x;
  mouse_buffer_[1] = mouse_status_.y;
  return {};
}

Status MacInput::host_joystick(const MacJoystickEvent& event) {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  if (event.device_index >= joy_status_.size()) {
    return {Status::InvalidArgument, "joystick device index is out of range"};
  }
  const auto index = static_cast<std::size_t>(event.device_index);
  joy_status_[index] = joystick_word(event);
  return {};
}

bool MacInput::set_physical_joy_to_key_word(std::uint32_t word) {
  if (physical_joy_to_key_word_ == word) return false;
  physical_joy_to_key_word_ = word;
  return true;
}

std::uint32_t MacInput::joystick_word(const MacJoystickEvent& event) const {
  if (!event.connected) return 0;
  const std::int32_t deadzone = joy_to_key_.deadzone;
  std::uint32_t status = 0;
  if (event.axis_y < -deadzone) status |= 0x00000001;  // up
  if (event.axis_y > deadzone) status |= 0x00000002;   // down
  if (event.axis_x < -deadzone) status |= 0x00000004;  // left
  if (event.axis_x > deadzone) status |= 0x00000008;   // right
  status |= (event.buttons & 0x0f) << 4;
  return status;
}

Status MacInput::host_text(const neo::TextInputEvent& event) { return router_->text(event); }

Status MacInput::host_focus(bool focused) { return router_->focus(neo::FocusEvent{focused}); }

Status MacInput::key_lost_focus() { return host_focus(false); }

Status MacInput::update_input() {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  const Status joy = apply_joy_to_key();
  if (!joy.ok()) return joy;
  const Status drained = bridge_->drain(*aggregate_sink_);
  if (!drained.ok()) return drained;
  release_expired_keys();
  return {};
}

Status MacInput::apply_joy_to_key() {
  if (!joy_to_key_.enabled) return {};
  const std::uint32_t status = joy_status_[0] | physical_joy_to_key_word_;
  const bool up = (status & 0x01) != 0;
  const bool down = (status & 0x02) != 0;
  const bool left = (status & 0x04) != 0;
  const bool right = (status & 0x08) != 0;

  std::vector<int> desired;
  if (joy_to_key_.type == 0) {
    if (up) desired.push_back(legacy::kUp);
    if (down) desired.push_back(legacy::kDown);
    if (left) desired.push_back(legacy::kLeft);
    if (right) desired.push_back(legacy::kRight);
  } else if (joy_to_key_.type == 1) {
    if (up) desired.push_back(legacy::kNumpad8);
    if (down) desired.push_back(legacy::kNumpad2);
    if (left) desired.push_back(legacy::kNumpad4);
    if (right) desired.push_back(legacy::kNumpad6);
    if (joy_to_key_.numpad5 && !up && !down && !left && !right) {
      desired.push_back(legacy::kNumpad5);
    }
  } else if (joy_to_key_.type == 2) {
    if (up && left) desired.push_back(legacy::kNumpad7);
    if (up) desired.push_back(legacy::kNumpad8);
    if (up && right) desired.push_back(legacy::kNumpad9);
    if (left) desired.push_back(legacy::kNumpad4);
    if (right) desired.push_back(legacy::kNumpad6);
    if (down && left) desired.push_back(legacy::kNumpad1);
    if (down) desired.push_back(legacy::kNumpad2);
    if (down && right) desired.push_back(legacy::kNumpad3);
    if (joy_to_key_.numpad5 && !up && !down && !left && !right) {
      desired.push_back(legacy::kNumpad5);
    }
  }

  for (std::size_t i = 0; i < joy_to_key_.buttons.size(); ++i) {
    if ((status & (0x10u << i)) == 0) continue;
    const int configured = joy_to_key_.buttons[i];
    if (configured < 0 && -configured < 256) desired.push_back(-configured);
  }

  for (const int code : desired) {
    const auto index = static_cast<std::size_t>(code);
    if (joy_to_key_status_[index]) continue;
    joy_to_key_status_[index] = true;
    if (code == legacy::kNumpad5) keep_frames_code_ = code;
    const Status routed = route_legacy_key(code, neo::KeyPhase::Down, false,
                                            kJoySourceBase | static_cast<std::uint64_t>(code));
    if (!routed.ok()) return routed;
    // TEM-0291: the observation counters of the conversion.
    ++joy_to_key_key_events_;
    joy_to_key_last_key_ = code;
  }

  for (std::size_t code = 0; code < joy_to_key_status_.size(); ++code) {
    if (!joy_to_key_status_[code]) continue;
    bool still_desired = false;
    for (const int wanted : desired) {
      if (static_cast<std::size_t>(wanted) == code) {
        still_desired = true;
        break;
      }
    }
    if (still_desired) continue;
    joy_to_key_status_[code] = false;
    const Status routed = route_legacy_key(static_cast<int>(code), neo::KeyPhase::Up, false,
                                            kJoySourceBase | static_cast<std::uint64_t>(code));
    if (!routed.ok()) return routed;
  }
  return {};
}

void MacInput::release_expired_keys() {
  for (std::size_t i = 0; i < key_status_.size(); ++i) {
    const std::uint8_t status = key_status_[i];
    if (status == 0 || (status & 0x80) != 0) continue;
    key_status_[i] = static_cast<std::uint8_t>(status - 1);
    if (key_status_[i] == 0 && vm_) vm_->key_up(static_cast<int>(i));
  }
}

void MacInput::update_mouse_buttons(std::uint32_t buttons) {
  mouse_status_.buttons = buttons;
  mouse_buffer_[2] = static_cast<std::int32_t>(buttons);
}

Status MacInput::enable_mouse() {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  mouse_enabled_ = true;
  mouse_status_.x = 0;
  mouse_status_.y = 0;
  mouse_buffer_[0] = 0;
  mouse_buffer_[1] = 0;
  return {};
}

Status MacInput::disable_mouse() {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  mouse_enabled_ = false;
  mouse_captured_ = false;
  update_mouse_buttons(mouse_status_.buttons);
  mouse_status_.x = 0;
  mouse_status_.y = 0;
  mouse_buffer_[0] = 0;
  mouse_buffer_[1] = 0;
  return {};
}

Status MacInput::toggle_mouse() {
  if (!mouse_enabled_) return enable_mouse();
  return disable_mouse();
}

Status MacInput::start_mouse_capture() {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  if (!mouse_enabled_) {
    return Status{Status::InvalidArgument, "cannot capture mouse while mouse is disabled"};
  }
  if (!mouse_captured_) {
    mouse_captured_ = true;
    mouse_status_.x = 0;
    mouse_status_.y = 0;
    mouse_buffer_[0] = 0;
    mouse_buffer_[1] = 0;
  }
  return {};
}

Status MacInput::release_mouse_capture() {
  const Status ready = require_ready();
  if (!ready.ok()) return ready;
  mouse_captured_ = false;
  mouse_status_.x = 0;
  mouse_status_.y = 0;
  mouse_buffer_[0] = 0;
  mouse_buffer_[1] = 0;
  return {};
}

Status MacInput::set_mouse_captured(bool captured) {
  return captured ? start_mouse_capture() : release_mouse_capture();
}

std::uint32_t MacInput::joy_status(int index) const {
  if (index < 0 || static_cast<std::size_t>(index) >= joy_status_.size()) return 0;
  return joy_status_[static_cast<std::size_t>(index)];
}

// TEM-0291: replaces the joystick to key configuration.
//
// The keys the old configuration held are released first, so that a change
// of the configuration never leaves a key pressed in the VM.
void MacInput::set_joy_to_key(const JoyToKeyConfig& config) {
  if (!initialized_) {
    joy_to_key_ = config;
    return;
  }
  for (std::size_t code = 0; code < joy_to_key_status_.size(); ++code) {
    if (!joy_to_key_status_[code]) continue;
    joy_to_key_status_[code] = false;
    (void)route_legacy_key(static_cast<int>(code), neo::KeyPhase::Up, false,
                            kJoySourceBase | static_cast<std::uint64_t>(code));
  }
  joy_to_key_ = config;
}

std::vector<std::string> MacInput::diagnostics() const {
  std::vector<std::string> out = diagnostics_;
  if (bridge_) {
    for (const auto& entry : bridge_->diagnostics()) out.push_back(entry);
  }
  return out;
}

}  // namespace neo::mac
