#include "mac_joystick.hpp"

#include "osd_input.hpp"

namespace neo::mac {
namespace {

// The status word bits of the core (src/win32/osd_input.cpp).
constexpr std::uint32_t kJoyUp = 0x00000001u;
constexpr std::uint32_t kJoyDown = 0x00000002u;
constexpr std::uint32_t kJoyLeft = 0x00000004u;
constexpr std::uint32_t kJoyRight = 0x00000008u;

bool held(const std::uint8_t* key_held, int legacy_code) {
  if (key_held == nullptr || legacy_code < 0 || legacy_code > 255) return false;
  return key_held[legacy_code] != 0;
}

}  // namespace

const char* to_string(MacJoystickMode mode) {
  switch (mode) {
    case MacJoystickMode::NotPermitted: return "not_permitted";
    case MacJoystickMode::Permitted: return "permitted";
    case MacJoystickMode::JoyKey: return "joykey";
  }
  return "not_permitted";
}

PackedRgba8 mac_joystick_icon_color(MacJoystickMode mode, bool connected) {
  switch (mode) {
    case MacJoystickMode::NotPermitted:
      return connected ? kMacJoystickColorNotPermittedConnected
                       : kMacJoystickColorNotPermitted;
    case MacJoystickMode::Permitted:
      return connected ? kMacJoystickColorPermittedConnected
                       : kMacJoystickColorPermitted;
    case MacJoystickMode::JoyKey:
      // The JoyKey mode does not read the connection state.
      return kMacJoystickColorJoyKey;
  }
  return kMacJoystickColorNotPermitted;
}

MacJoystickMode mac_joystick_next_mode(MacJoystickMode mode) {
  switch (mode) {
    case MacJoystickMode::NotPermitted: return MacJoystickMode::Permitted;
    case MacJoystickMode::Permitted: return MacJoystickMode::JoyKey;
    case MacJoystickMode::JoyKey: return MacJoystickMode::NotPermitted;
  }
  return MacJoystickMode::NotPermitted;
}

std::uint32_t mac_joykey_status(const MacJoyKeyAssignment& assignment,
                                 const std::uint8_t* key_held) {
  std::uint32_t status = 0;

  // The directions follow the type of the joy to key configuration of the
  // core.  The assignment is the inverse of the mapping of the core
  // (src/win32/osd_input.cpp): the core turns a direction into a key, this
  // mode turns the key back into the direction.
  if (assignment.type == 0) {
    // The cursor keys.
    if (held(key_held, legacy::kUp)) status |= kJoyUp;
    if (held(key_held, legacy::kDown)) status |= kJoyDown;
    if (held(key_held, legacy::kLeft)) status |= kJoyLeft;
    if (held(key_held, legacy::kRight)) status |= kJoyRight;
  } else if (assignment.type == 1) {
    // The numpad, four directions.
    if (held(key_held, legacy::kNumpad8)) status |= kJoyUp;
    if (held(key_held, legacy::kNumpad2)) status |= kJoyDown;
    if (held(key_held, legacy::kNumpad4)) status |= kJoyLeft;
    if (held(key_held, legacy::kNumpad6)) status |= kJoyRight;
  } else {
    // The numpad, eight directions.  The diagonals of the numpad are the
    // diagonals of the joypad.
    if (held(key_held, legacy::kNumpad1)) status |= kJoyDown | kJoyLeft;
    if (held(key_held, legacy::kNumpad2)) status |= kJoyDown;
    if (held(key_held, legacy::kNumpad3)) status |= kJoyDown | kJoyRight;
    if (held(key_held, legacy::kNumpad4)) status |= kJoyLeft;
    if (held(key_held, legacy::kNumpad6)) status |= kJoyRight;
    if (held(key_held, legacy::kNumpad7)) status |= kJoyUp | kJoyLeft;
    if (held(key_held, legacy::kNumpad8)) status |= kJoyUp;
    if (held(key_held, legacy::kNumpad9)) status |= kJoyUp | kJoyRight;
  }

  // The buttons: the table of the joy to key configuration of the core holds
  // the negated legacy key code of every button, so the same table drives
  // this direction.
  for (int button = 0; button < 16; ++button) {
    const int raw = assignment.buttons[static_cast<std::size_t>(button)];
    if (raw >= 0) continue;
    const int code = -raw;
    if (code < 0 || code > 255) continue;
    if (held(key_held, code)) {
      status |= (1u << (button + 4));
    }
  }
  return status;
}

}  // namespace neo::mac
