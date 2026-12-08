#pragma once

// The aggregate modifier keys of the core, reproduced for the paths
// that enter through MacX1Vm::vm_key_down / vm_key_up (TEM-0152).
//
// The core's key matrix reads the aggregate codes VK_SHIFT, VK_CONTROL
// and VK_MENU, not the left/right codes. The Win32 original keeps each
// aggregate in step with its sides inside the OSD
// (src/win32/osd_input.cpp): the aggregate goes down before the side
// key and comes up after it. MacInput applies the same rule on the
// control plane path with its AggregateSink; this tracker gives the
// rule to the VM entry points, which the physical keyboard handler
// (mac_main.mm) and the control plane's direct key calls both use.
//
// feed() takes one legacy key event and writes the events to deliver,
// in order, into `out` (at most 2) and returns their count. The side
// states are booleans, so a repeated press cannot unbalance the
// release, and the aggregate is held exactly while either side is held.

#include "osd_input.hpp"

namespace neo::mac {

class MacKeyAggregator {
 public:
  struct Emission {
    int code = 0;
    bool down = false;
    bool repeat = false;
  };

  int feed(int code, bool down, bool repeat, Emission out[2]) {
    bool* side = nullptr;
    bool* other = nullptr;
    int aggregate = 0;
    switch (code) {
      case legacy::kLShift:
        side = &shift_left_; other = &shift_right_; aggregate = legacy::kShift;
        break;
      case legacy::kRShift:
        side = &shift_right_; other = &shift_left_; aggregate = legacy::kShift;
        break;
      case legacy::kLControl:
        side = &control_left_; other = &control_right_; aggregate = legacy::kControl;
        break;
      case legacy::kRControl:
        side = &control_right_; other = &control_left_; aggregate = legacy::kControl;
        break;
      case legacy::kLMenu:
        side = &menu_left_; other = &menu_right_; aggregate = legacy::kMenu;
        break;
      case legacy::kRMenu:
        side = &menu_right_; other = &menu_left_; aggregate = legacy::kMenu;
        break;
      default:
        break;
    }
    if (side == nullptr) {
      out[0] = Emission{code, down, repeat};
      return 1;
    }
    int count = 0;
    if (down) {
      const bool was_held = *side || *other;
      *side = true;
      if (!was_held) out[count++] = Emission{aggregate, true, repeat};
      out[count++] = Emission{code, true, repeat};
    } else {
      out[count++] = Emission{code, false, false};
      *side = false;
      if (!*other) out[count++] = Emission{aggregate, false, false};
    }
    return count;
  }

  void reset() {
    shift_left_ = shift_right_ = false;
    control_left_ = control_right_ = false;
    menu_left_ = menu_right_ = false;
  }

 private:
  bool shift_left_ = false;
  bool shift_right_ = false;
  bool control_left_ = false;
  bool control_right_ = false;
  bool menu_left_ = false;
  bool menu_right_ = false;
};


// The device dependent flag bit of a modifier key, in the raw modifier
// flags of a flagsChanged event (the IOKit NX_DEVICE* masks). macOS
// reports a change of a modifier key only through flagsChanged, and
// which bit belongs to the key that changed is device dependent. The
// caps lock and function bits are the device independent modifier
// flags. Returns 0 for a key that is not a modifier key. The AppKit
// event layer consults this table for the phase of a modifier change.
inline std::uint32_t modifier_device_mask(std::uint32_t native_code) {
  switch (native_code) {
    case mac_key::kControl: return 0x00000001u;
    case mac_key::kShift: return 0x00000002u;
    case mac_key::kRightShift: return 0x00000004u;
    case mac_key::kCommand: return 0x00000008u;
    case mac_key::kRightCommand: return 0x00000010u;
    case mac_key::kOption: return 0x00000020u;
    case mac_key::kRightOption: return 0x00000040u;
    case mac_key::kRightControl: return 0x00002000u;
    case mac_key::kCapsLock: return static_cast<std::uint32_t>(mac_modifier::kCapsLock);
    case mac_key::kFunction: return static_cast<std::uint32_t>(mac_modifier::kFunction);
    default: return 0;
  }
}

}  // namespace neo::mac
