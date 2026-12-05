#pragma once

// The joystick state of the system icon (TEM-0255).
//
// The joystick icon of the original (src/Android/android_main.cpp) is the
// enable/disable of the Bluetooth joypad, and this port keeps that meaning.
// The icon therefore carries two things:
//
//   - a mode (not permitted / permitted / JoyKey), and
//   - the connection state of the host joypad.
//
// The mode is rotated by a click of the icon; the connection state is read
// through a replaceable boundary (IMacJoystickConnection), so the detection
// layer of the follow-up ticket (the multiple joypads and their assignment)
// is plugged in without touching the icon logic.  Until that layer exists the
// boundary reports "no connection".
//
// The colors of the icon follow the mode and the connection state:
//
//   mode           no connection   connected
//   not permitted  gray            cyan        (#00C0C0)
//   permitted      white           light cyan  (#80FFFF)
//   JoyKey         green           green       (#00FF00)

#include "mac_vm.hpp"
#include "neo/render.hpp"

#include <array>
#include <cstdint>

namespace neo::mac {

// The colors of the joystick icon (premultiplied RGBA8, 0xRRGGBBAA).
//
// The gray is the dim gray of the GUI layer (the color of a toggle that is
// off), so the icon looks the same as the other inactive icons.
constexpr PackedRgba8 kMacJoystickColorNotPermitted{0x4D4D4DFFu};
constexpr PackedRgba8 kMacJoystickColorNotPermittedConnected{0x00C0C0FFu};
constexpr PackedRgba8 kMacJoystickColorPermitted{0xFFFFFFFFu};
constexpr PackedRgba8 kMacJoystickColorPermittedConnected{0x80FFFFFFu};
constexpr PackedRgba8 kMacJoystickColorJoyKey{0x00FF00FFu};

// The name of a mode in the vocabulary of the mailbox.
const char* to_string(MacJoystickMode mode);

// The color of the joystick icon for a mode and a connection state.
PackedRgba8 mac_joystick_icon_color(MacJoystickMode mode, bool connected);

// The mode a click of the icon rotates to.
//
// The rotation is (not permitted) -> (permitted) -> (JoyKey) -> (not
// permitted).  The connection state never changes the rotation.
MacJoystickMode mac_joystick_next_mode(MacJoystickMode mode);

// The connection state of the host joypad (the replaceable boundary).
//
// The port never talks to a host pad API itself: it asks the boundary.  The
// detection layer of the follow-up ticket replaces the boundary and the
// state becomes observable.
class IMacJoystickConnection {
 public:
  virtual ~IMacJoystickConnection() = default;

  // True when a host joypad is connected.
  virtual bool connected() const = 0;
};

// The boundary of this ticket: no host joypad is detected yet, so the state
// is "no connection" (the detection layer of the follow-up ticket replaces
// it).
class MacJoystickConnectionNone final : public IMacJoystickConnection {
 public:
  bool connected() const override { return false; }
};

// The assignment of the JoyKey mode: which keyboard key produces which
// joypad button.
//
// The shape is the one of the core config (src/config.h): the button table
// holds the negated legacy key code, exactly like the joy to key table of
// the core, so the same configuration drives both directions.
struct MacJoyKeyAssignment {
  // 0: cursor keys, 1: numpad four directions, 2: numpad eight directions.
  int type = 0;
  // The center key of the numpad (the core uses it as the neutral key).
  bool numpad5 = false;
  // The negated legacy key code of every joypad button.
  std::array<int, 16> buttons{};
};

// The status word of the joypad in the JoyKey mode.
//
// The word has the shape the core reads (src/win32/osd_input.cpp): bit 0 up,
// bit 1 down, bit 2 left, bit 3 right, bit 4 and up the buttons.  `key_held`
// is the buffer of the 256 legacy key codes (a non-zero entry means the key
// is held).
std::uint32_t mac_joykey_status(const MacJoyKeyAssignment& assignment,
                                 const std::uint8_t* key_held);

}  // namespace neo::mac
