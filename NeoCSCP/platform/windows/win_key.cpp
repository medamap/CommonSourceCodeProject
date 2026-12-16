// Control-plane key + AutoKey text input of the Windows port (TEM-0420 slice 4).
// See win_key.hpp for the design.
//
// Neutral translation unit (through `win_core_bridge.hpp`).

#include "win_key.hpp"

#include "win_autokey_text.hpp"
#include "win_core_bridge.hpp"

#include "fifo.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace neo::win {
namespace {

// Legacy (Win32-compatible) codes used by the profile and the aggregate
// tracker. Numeric literals on purpose: the neutral TU must not depend on
// SDK `VK_*` macros (see win_core_bridge.hpp).
constexpr int kShift = 0x10;
constexpr int kControl = 0x11;
constexpr int kMenu = 0x12;
constexpr int kLShift = 0xA0;
constexpr int kRShift = 0xA1;
constexpr int kLControl = 0xA2;
constexpr int kRControl = 0xA3;
constexpr int kLMenu = 0xA4;
constexpr int kRMenu = 0xA5;

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

const char* status_code_name(Status::Code code) {
  switch (code) {
    case Status::Ok: return "Ok";
    case Status::InvalidArgument: return "InvalidArgument";
    case Status::Unsupported: return "Unsupported";
    case Status::StaleGeneration: return "StaleGeneration";
    case Status::Backpressure: return "Backpressure";
    case Status::OutOfMemory: return "OutOfMemory";
    case Status::NoSurface: return "NoSurface";
    case Status::DeviceLost: return "DeviceLost";
    case Status::UnsupportedFormat: return "UnsupportedFormat";
    case Status::Cancelled: return "Cancelled";
    case Status::NoRenderableBackend: return "NoRenderableBackend";
    case Status::UnsupportedComposition: return "UnsupportedComposition";
    case Status::UnsupportedOrientation: return "UnsupportedOrientation";
    case Status::Unavailable: return "Unavailable";
  }
  return "Unknown";
}

std::string to_lower_ascii(const std::string& text) {
  std::string out = text;
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
}

std::string to_upper_ascii(const std::string& text) {
  std::string out = text;
  for (char& ch : out) {
    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  }
  return out;
}

std::string trim_ascii(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  std::size_t end = text.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

std::string json_escape(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char c : input) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

std::string json_string(const std::string& value) {
  return "\"" + json_escape(value) + "\"";
}

// One profile row: the virtual name, the legacy code the core speaks, and
// the key location. Names, codes, and locations are the mac binding table
// (`osd_input.cpp` kBindings) minus the macOS native codes; the Windows
// host key is the identity (platform "windows", native == legacy).
// Deduped by virtual name (the mac table lists VK_RETURN and VK_OEM_PLUS
// twice with different locations; the Standard row is kept so every host
// key stays unique for `ImmutableKeyProfile::map`). Aggregate modifiers
// (VK_SHIFT/VK_CONTROL/VK_MENU) and VK_F17 have no rows, same as mac.
struct KeyBinding {
  const char* name;
  int legacy;
  neo::KeyLocation location;
};

constexpr KeyBinding kBindings[] = {
    {"Keyboard.Legacy.VK_A", 0x41, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_S", 0x53, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_D", 0x44, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F", 0x46, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_H", 0x48, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_G", 0x47, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_Z", 0x5A, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_X", 0x58, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_C", 0x43, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_V", 0x56, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_B", 0x42, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_Q", 0x51, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_W", 0x57, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_E", 0x45, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_R", 0x52, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_Y", 0x59, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_T", 0x54, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_1", 0x31, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_2", 0x32, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_3", 0x33, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_4", 0x34, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_5", 0x35, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_6", 0x36, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_7", 0x37, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_8", 0x38, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_9", 0x39, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_0", 0x30, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_7", 0xDE, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_MINUS", 0xBD, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_4", 0xDB, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_3", 0xC0, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_1", 0xBA, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_PLUS", 0xBB, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_6", 0xDD, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_COMMA", 0xBC, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_2", 0xBF, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_PERIOD", 0xBE, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_KANJI", 0x19, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_O", 0x4F, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_U", 0x55, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_I", 0x49, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_P", 0x50, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_L", 0x4C, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_J", 0x4A, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_K", 0x4B, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_N", 0x4E, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_M", 0x4D, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_5", 0xDC, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_OEM_102", 0xE2, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_RETURN", 0x0D, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_TAB", 0x09, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_SPACE", 0x20, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_BACK", 0x08, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_ESCAPE", 0x1B, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_HELP", 0x2F, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_HOME", 0x24, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_END", 0x23, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_PRIOR", 0x21, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_NEXT", 0x22, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_DELETE", 0x2E, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_LEFT", 0x25, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_RIGHT", 0x27, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_DOWN", 0x28, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_UP", 0x26, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_LSHIFT", 0xA0, neo::KeyLocation::Left},
    {"Keyboard.Legacy.VK_RSHIFT", 0xA1, neo::KeyLocation::Right},
    {"Keyboard.Legacy.VK_LCONTROL", 0xA2, neo::KeyLocation::Left},
    {"Keyboard.Legacy.VK_RCONTROL", 0xA3, neo::KeyLocation::Right},
    {"Keyboard.Legacy.VK_LMENU", 0xA4, neo::KeyLocation::Left},
    {"Keyboard.Legacy.VK_RMENU", 0xA5, neo::KeyLocation::Right},
    {"Keyboard.Legacy.VK_LWIN", 0x5B, neo::KeyLocation::Left},
    {"Keyboard.Legacy.VK_RWIN", 0x5C, neo::KeyLocation::Right},
    {"Keyboard.Legacy.VK_CAPITAL", 0x14, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F1", 0x70, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F2", 0x71, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F3", 0x72, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F4", 0x73, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F5", 0x74, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F6", 0x75, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F7", 0x76, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F8", 0x77, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F9", 0x78, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F10", 0x79, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F11", 0x7A, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F12", 0x7B, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F13", 0x7C, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F14", 0x7D, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F15", 0x7E, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F16", 0x7F, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_NUMPAD0", 0x60, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD1", 0x61, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD2", 0x62, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD3", 0x63, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD4", 0x64, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD5", 0x65, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD6", 0x66, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD7", 0x67, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD8", 0x68, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_NUMPAD9", 0x69, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_ADD", 0x6B, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_SUBTRACT", 0x6D, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_MULTIPLY", 0x6A, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_DIVIDE", 0x6F, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_DECIMAL", 0x6E, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_CLEAR", 0x0C, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_PAUSE", 0x13, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_KANA", 0x15, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_INSERT", 0x2D, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_SEPARATOR", 0x6C, neo::KeyLocation::Numpad},
    {"Keyboard.Legacy.VK_F18", 0x81, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F19", 0x82, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_F20", 0x83, neo::KeyLocation::Standard},
    {"Keyboard.Legacy.VK_NUMLOCK", 0x90, neo::KeyLocation::Numpad},
};

constexpr std::size_t kBindingCount = sizeof(kBindings) / sizeof(kBindings[0]);

}  // namespace

const char* to_string(WinKeyAction action) {
  switch (action) {
    case WinKeyAction::Down: return "down";
    case WinKeyAction::Up: return "up";
    case WinKeyAction::Tap: return "tap";
    case WinKeyAction::ReleaseAll: return "release_all";
  }
  return "tap";
}

std::optional<WinKeyAction> parse_key_action(const std::string& text) {
  const std::string s = to_lower_ascii(trim_ascii(text));
  if (s.empty() || s == "tap" || s == "press" || s == "click") {
    return WinKeyAction::Tap;
  }
  if (s == "down" || s == "hold") {
    return WinKeyAction::Down;
  }
  if (s == "up" || s == "release") {
    return WinKeyAction::Up;
  }
  if (s == "release_all" || s == "release-all" || s == "clear") {
    return WinKeyAction::ReleaseAll;
  }
  return std::nullopt;
}

neo::VirtualKey normalize_virtual_key_name(const std::string& raw) {
  const std::string trimmed = trim_ascii(raw);
  if (trimmed.empty()) return neo::VirtualKey{""};
  if (trimmed.find('.') != std::string::npos) {
    return neo::VirtualKey{trimmed};
  }
  const std::string upper = to_upper_ascii(trimmed);
  if (upper.compare(0, 3, "VK_") == 0) {
    return neo::VirtualKey{"Keyboard.Legacy." + upper};
  }
  if (upper == "ENTER" || upper == "RET" || upper == "RETURN") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_RETURN"};
  }
  if (upper == "ESC" || upper == "ESCAPE") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_ESCAPE"};
  }
  if (upper == "SPACE" || upper == "SPC") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_SPACE"};
  }
  if (upper == "BACKSPACE" || upper == "BS" || upper == "BACK") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_BACK"};
  }
  if (upper == "DEL" || upper == "DELETE") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_DELETE"};
  }
  if (upper == "SHIFT" || upper == "LSHIFT") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_LSHIFT"};
  }
  if (upper == "RSHIFT") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_RSHIFT"};
  }
  if (upper == "CTRL" || upper == "CONTROL" || upper == "LCTRL" || upper == "LCONTROL") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_LCONTROL"};
  }
  if (upper == "RCTRL" || upper == "RCONTROL") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_RCONTROL"};
  }
  if (upper == "ALT" || upper == "OPTION" || upper == "MENU" ||
      upper == "LALT" || upper == "LMENU") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_LMENU"};
  }
  if (upper == "RALT" || upper == "RMENU") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_RMENU"};
  }
  if (upper == "CAPS" || upper == "CAPSLOCK" || upper == "CAPITAL") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_CAPITAL"};
  }
  if (upper == "PAGEUP" || upper == "PGUP") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_PRIOR"};
  }
  if (upper == "PAGEDOWN" || upper == "PGDN") {
    return neo::VirtualKey{"Keyboard.Legacy.VK_NEXT"};
  }
  return neo::VirtualKey{"Keyboard.Legacy.VK_" + upper};
}

bool is_key_topic(const std::string& topic) {
  return topic == "control.key" || topic == "key.send" ||
         topic == "control.key_send";
}

std::string format_key_reply_json(const WinKeyCommandReply& r) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"control.key\",";
  os << "\"request_id\":" << json_string(r.request_id) << ",";
  os << "\"status\":" << json_string(r.status.ok() ? "ok" : "error") << ",";
  os << "\"action\":" << json_string(to_string(r.action)) << ",";
  os << "\"virtual_key\":"
     << (r.virtual_key.empty() ? "null" : json_string(r.virtual_key)) << ",";
  if (r.has_native_code) {
    os << "\"native_code\":" << r.native_code << ",";
  } else {
    os << "\"native_code\":null,";
  }
  if (r.legacy_vk >= 0) {
    os << "\"legacy_vk\":" << r.legacy_vk << ",";
  } else {
    os << "\"legacy_vk\":null,";
  }
  os << "\"repeat\":" << (r.repeat ? "true" : "false") << ",";
  os << "\"hold_frames\":" << r.hold_frames << ",";
  os << "\"source_id\":" << r.source_id << ",";
  os << "\"binding_generation\":" << r.binding_generation << ",";
  os << "\"frame_index\":" << r.frame_index << ",";
  os << "\"input_path\":\"win_input/legacy_bridge\",";
  os << "\"key_pressed\":" << (r.key_pressed ? "true" : "false") << ",";
  os << "\"released_count\":" << r.released_count << ",";
  if (!r.status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(r.status.code))
       << ",\"detail\":" << json_string(r.status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

std::string format_auto_key_reply_json(const std::string& request_id,
                                       const Status& status,
                                       bool has_queued_bytes,
                                       std::size_t queued_bytes,
                                       bool has_state,
                                       bool running,
                                       std::uint32_t pending_events) {
  std::ostringstream out;
  out << "{\"status\":\"" << (status.ok() ? "ok" : "error")
      << "\",\"request_id\":" << json_string(request_id);
  if (!status.ok()) {
    out << ",\"error\":" << json_string(status.detail);
  } else {
    if (has_queued_bytes) out << ",\"queued_bytes\":" << queued_bytes;
    if (has_state) {
      out << ",\"running\":" << (running ? "true" : "false")
          << ",\"pending_events\":" << pending_events;
    }
  }
  out << "}";
  return out.str();
}

// ---------------------------------------------------------------------------
// WinLegacySink: bridge drain target delivering legacy codes to the core.
// ---------------------------------------------------------------------------

class WinKeyController::WinLegacySink final : public neo::LegacySink {
 public:
  explicit WinLegacySink(EMU* emu) : emu_(emu) {}

  void key_down(int code, bool repeat) override { deliver(code, true, repeat); }
  void key_up(int code) override { deliver(code, false, false); }

  // Re-asserts bridge-held codes whose OSD bit is clear. Only ever sets.
  void reassert(const std::vector<int>& codes) {
    OSD* osd = osd_ptr();
    VM_TEMPLATE* vm = vm_ptr();
    if (osd == nullptr) return;
    uint8_t* buffer = osd->get_key_buffer();
    if (buffer == nullptr) return;
    for (int code : codes) {
      if (code <= 0 || code >= 256) continue;
      if (buffer[static_cast<std::size_t>(code)] != 0) continue;
      Emission emissions[2];
      const int count = feed(code, true, true, emissions);
      for (int i = 0; i < count; ++i) {
        const int out = emissions[i].code;
        if (out <= 0 || out >= 256) continue;
        buffer[static_cast<std::size_t>(out)] = 0x80;
        if (vm != nullptr) vm->key_down(out, true);
      }
    }
    // Repair aggregate bits the AutoKey delivery may have cleared alongside
    // a held side (the side tracker still reports held, so feed() would not
    // re-emit the aggregate; inspect the buffer instead). Only ever sets.
    static constexpr int kPairs[3][3] = {
        {kLShift, kRShift, kShift},
        {kLControl, kRControl, kControl},
        {kLMenu, kRMenu, kMenu},
    };
    for (const auto& pair : kPairs) {
      const bool side_held = buffer[static_cast<std::size_t>(pair[0])] != 0 ||
                             buffer[static_cast<std::size_t>(pair[1])] != 0;
      if (side_held && buffer[static_cast<std::size_t>(pair[2])] == 0) {
        buffer[static_cast<std::size_t>(pair[2])] = 0x80;
        if (vm != nullptr) vm->key_down(pair[2], true);
      }
    }
  }

 private:
  struct Emission {
    int code = 0;
    bool down = false;
    bool repeat = false;
  };

  OSD* osd_ptr() const {
    if (emu_ == nullptr) return nullptr;
    return emu_->get_osd();
  }
  VM_TEMPLATE* vm_ptr() const {
    if (emu_ == nullptr) return nullptr;
    return emu_->get_vm();
  }

  // The Win32 aggregate-modifier rule (src/win32/osd_input.cpp, mirrored by
  // the mac `MacKeyAggregator`): the aggregate goes down before the side key
  // and comes up after it. Side states are booleans, so a repeated press
  // cannot unbalance the release.
  int feed(int code, bool down, bool repeat, Emission out[2]) {
    bool* side = nullptr;
    bool* other = nullptr;
    int aggregate = 0;
    switch (code) {
      case kLShift:
        side = &shift_left_; other = &shift_right_; aggregate = kShift;
        break;
      case kRShift:
        side = &shift_right_; other = &shift_left_; aggregate = kShift;
        break;
      case kLControl:
        side = &control_left_; other = &control_right_; aggregate = kControl;
        break;
      case kRControl:
        side = &control_right_; other = &control_left_; aggregate = kControl;
        break;
      case kLMenu:
        side = &menu_left_; other = &menu_right_; aggregate = kMenu;
        break;
      case kRMenu:
        side = &menu_right_; other = &menu_left_; aggregate = kMenu;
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

  void deliver(int code, bool down, bool repeat) {
    if (code <= 0 || code >= 256) return;
    OSD* osd = osd_ptr();
    VM_TEMPLATE* vm = vm_ptr();
    if (osd == nullptr) return;
    uint8_t* buffer = osd->get_key_buffer();
    Emission emissions[2];
    const int count = feed(code, down, repeat, emissions);
    for (int i = 0; i < count; ++i) {
      const int out = emissions[i].code;
      if (out <= 0 || out >= 256) continue;
      if (buffer != nullptr) {
        if (emissions[i].down) {
          buffer[static_cast<std::size_t>(out)] = 0x80;
        } else {
          buffer[static_cast<std::size_t>(out)] =
              static_cast<uint8_t>(buffer[static_cast<std::size_t>(out)] & 0x7f);
        }
      }
      if (vm != nullptr) {
        if (emissions[i].down) {
          vm->key_down(out, emissions[i].repeat);
        } else {
          vm->key_up(out);
        }
      }
    }
  }

  EMU* emu_ = nullptr;
  bool shift_left_ = false;
  bool shift_right_ = false;
  bool control_left_ = false;
  bool control_right_ = false;
  bool menu_left_ = false;
  bool menu_right_ = false;
};

// ---------------------------------------------------------------------------
// WinKeyController
// ---------------------------------------------------------------------------

WinKeyController::WinKeyController(EMU* emu) : emu_(emu) {}

WinKeyController::~WinKeyController() {
  if (bridge_ != nullptr && sink_ != nullptr && !held_keys_.empty()) {
    (void)release_all_keys();
  }
}

std::shared_ptr<const neo::ImmutableKeyProfile> WinKeyController::default_profile() {
  std::vector<neo::Mapping> rows;
  rows.reserve(kBindingCount);
  for (std::size_t i = 0; i < kBindingCount; ++i) {
    const KeyBinding& binding = kBindings[i];
    neo::HostKey host;
    host.platform = "windows";
    host.code = static_cast<std::uint32_t>(binding.legacy);
    host.scan = 0;
    host.location = binding.location;
    rows.push_back(
        neo::Mapping{host, neo::VirtualKey{binding.name}, binding.legacy, 1});
  }
  return std::make_shared<const neo::ImmutableKeyProfile>(std::move(rows));
}

Result<std::unique_ptr<WinKeyController>> WinKeyController::create(EMU* emu) {
  if (emu == nullptr) {
    return {invalid("WinKeyController requires the core EMU"), std::nullopt};
  }
  std::unique_ptr<WinKeyController> ctrl(new WinKeyController(emu));
  ctrl->profile_ = default_profile();
  if (!ctrl->profile_) {
    return {invalid("failed to construct ImmutableKeyProfile"), std::nullopt};
  }
  ctrl->mapper_ = std::make_shared<neo::ProfileKeyMapper>(
      ctrl->profile_, ctrl->profile_generation_);
  ctrl->bridge_ = std::make_unique<neo::LegacyKeyBridge>(64u);
  ctrl->sink_ = std::make_unique<WinLegacySink>(emu);
  const Status input_owner = ctrl->bridge_->bind_input_owner();
  if (!input_owner.ok()) return {input_owner, std::nullopt};
  const Status drain_owner = ctrl->bridge_->bind_drain_owner();
  if (!drain_owner.ok()) return {drain_owner, std::nullopt};
  return {Status{}, std::move(ctrl)};
}

Result<WinKeyController::ResolvedKey> WinKeyController::resolve_virtual_key(
    const std::string& raw_name, Generation expected_generation) const {
  const neo::VirtualKey vk = normalize_virtual_key_name(raw_name);
  if (vk.name.empty()) {
    return {invalid("virtual key name is empty"), std::nullopt};
  }
  if (!profile_) {
    return {invalid("key controller has no key profile"), std::nullopt};
  }
  const std::vector<neo::HostKey> candidates = profile_->host_candidates(vk);
  if (candidates.empty()) {
    return {Status{Status::Unsupported, "unknown virtual key: " + vk.name},
            std::nullopt};
  }
  std::optional<neo::Mapping> selected;
  neo::HostKey selected_host{};
  bool have_standard = false;
  for (const neo::HostKey& candidate : candidates) {
    const std::optional<neo::Mapping> mapped = profile_->map(candidate);
    if (!mapped.has_value()) {
      return {Status{Status::Unsupported,
                     "ambiguous or invalid virtual key binding: " + vk.name},
              std::nullopt};
    }
    const Generation effective =
        mapper_ ? mapper_->effective_generation(mapped->generation)
                : (mapped->generation != 0 ? mapped->generation
                                           : profile_generation_);
    if (expected_generation != 0 && effective != expected_generation) {
      return {Status{Status::StaleGeneration,
                     "virtual key binding generation differs from profile"},
              std::nullopt};
    }
    if (selected.has_value() && selected->legacy_vk != mapped->legacy_vk) {
      return {Status{Status::Unsupported,
                     "virtual key maps to multiple legacy keys: " + vk.name},
              std::nullopt};
    }
    if (!selected.has_value() ||
        (!have_standard && candidate.location == neo::KeyLocation::Standard)) {
      selected = *mapped;
      selected->generation = effective;
      selected_host = candidate;
      if (candidate.location == neo::KeyLocation::Standard) {
        have_standard = true;
      }
    }
  }
  ResolvedKey resolved;
  resolved.virtual_key = vk;
  resolved.host = selected_host;
  resolved.legacy_vk = selected->legacy_vk;
  resolved.effective_generation = selected->generation;
  return {Status{}, resolved};
}

Status WinKeyController::drain_bridge() {
  if (bridge_ == nullptr || sink_ == nullptr) {
    return Status{Status::Unavailable, "key bridge is not initialized"};
  }
  return bridge_->drain(*sink_);
}

bool WinKeyController::key_pressed(int legacy_code) const {
  if (emu_ == nullptr || legacy_code <= 0 || legacy_code >= 256) return false;
  const uint8_t* buffer = emu_->get_key_buffer();
  return buffer != nullptr && buffer[legacy_code] != 0;
}

std::uint64_t WinKeyController::release_all_keys() {
  if (bridge_ == nullptr || profile_ == nullptr || held_keys_.empty()) {
    held_keys_.clear();
    return 0;
  }
  std::uint64_t released = 0;
  for (const auto& entry : held_keys_) {
    const HeldKeyState& held = entry.second;
    neo::HostKeyEvent event;
    event.key.platform = "windows";
    event.key.code = held.native_code;
    event.key.scan = 0;
    event.phase = neo::KeyPhase::Up;
    event.source_id = held.source_id;
    (void)bridge_->submit(*profile_, event, false);
    ++released;
  }
  held_keys_.clear();
  (void)drain_bridge();
  return released;
}

// ---------------------------------------------------------------------------
// Physical window keys (slice 5): the same bridge, the "physical" domain.
// ---------------------------------------------------------------------------

namespace {

constexpr char kPhysicalDomain[] = "physical";

// Reverse lookup of the profile table: the native window backend hands over
// resolved Win32 virtual-key codes, and the profile is the identity
// (native == legacy), so the code selects the row directly. Returns null
// for codes the profile does not model (browser keys and friends).
const KeyBinding* binding_for_legacy(int legacy) {
  if (legacy <= 0 || legacy >= 256) return nullptr;
  for (std::size_t i = 0; i < kBindingCount; ++i) {
    if (kBindings[i].legacy == legacy) return &kBindings[i];
  }
  return nullptr;
}

}  // namespace

Status WinKeyController::physical_key_down(int code, bool extended,
                                          bool repeat) {
  (void)extended;
  if (bridge_ == nullptr || profile_ == nullptr || sink_ == nullptr) {
    return Status{Status::Unavailable, "key bridge is not initialized"};
  }
  const KeyBinding* binding = binding_for_legacy(code);
  if (binding == nullptr) {
    ++physical_unknown_keys_;
    return Status{};
  }
  const HeldKey held_id{kPhysicalDomain, binding->name};
  const auto existing = held_keys_.find(held_id);
  std::uint64_t source_id = 0;
  bool effective_repeat = repeat;
  if (existing != held_keys_.end()) {
    source_id = existing->second.source_id;
    effective_repeat = true;
    existing->second.release_at_frame = 0;
  } else {
    source_id = next_physical_source_id_++;
  }
  neo::HostKeyEvent event;
  event.key.platform = "windows";
  event.key.code = static_cast<std::uint32_t>(binding->legacy);
  event.key.scan = 0;
  event.key.location = binding->location;
  event.phase = neo::KeyPhase::Down;
  event.repeat = effective_repeat;
  event.source_id = source_id;
  const Status routed = bridge_->submit(*profile_, event, false);
  if (!routed.ok()) return routed;
  const Status flushed = drain_bridge();
  if (!flushed.ok()) return flushed;
  if (existing == held_keys_.end()) {
    HeldKeyState state;
    state.virtual_key = binding->name;
    state.native_code = static_cast<std::uint32_t>(binding->legacy);
    state.legacy_vk = binding->legacy;
    state.source_id = source_id;
    state.release_at_frame = 0;
    held_keys_.emplace(held_id, std::move(state));
  }
  return Status{};
}

Status WinKeyController::physical_key_up(int code, bool extended) {
  (void)extended;
  if (bridge_ == nullptr || profile_ == nullptr || sink_ == nullptr) {
    return Status{Status::Unavailable, "key bridge is not initialized"};
  }
  const KeyBinding* binding = binding_for_legacy(code);
  if (binding == nullptr) {
    ++physical_unknown_keys_;
    return Status{};
  }
  const HeldKey held_id{kPhysicalDomain, binding->name};
  const auto existing = held_keys_.find(held_id);
  if (existing == held_keys_.end()) {
    // A stray Up (the key went down before the window owned the focus).
    // Real input does this; it is counted, not an error.
    ++physical_stray_ups_;
    return Status{};
  }
  const std::uint64_t source_id = existing->second.source_id;
  neo::HostKeyEvent event;
  event.key.platform = "windows";
  event.key.code = static_cast<std::uint32_t>(binding->legacy);
  event.key.scan = 0;
  event.key.location = binding->location;
  event.phase = neo::KeyPhase::Up;
  event.source_id = source_id;
  const Status routed = bridge_->submit(*profile_, event, false);
  if (!routed.ok()) return routed;
  const Status flushed = drain_bridge();
  if (!flushed.ok()) return flushed;
  held_keys_.erase(existing);
  return Status{};
}

std::uint64_t WinKeyController::release_physical_keys() {
  if (bridge_ == nullptr || profile_ == nullptr || held_keys_.empty()) {
    return 0;
  }
  std::uint64_t released = 0;
  for (auto it = held_keys_.begin(); it != held_keys_.end();) {
    if (it->first.first != kPhysicalDomain) {
      ++it;
      continue;
    }
    neo::HostKeyEvent event;
    event.key.platform = "windows";
    event.key.code = it->second.native_code;
    event.key.scan = 0;
    event.phase = neo::KeyPhase::Up;
    event.source_id = it->second.source_id;
    (void)bridge_->submit(*profile_, event, false);
    it = held_keys_.erase(it);
    ++released;
  }
  if (released > 0) (void)drain_bridge();
  return released;
}

std::vector<std::string> WinKeyController::physical_held_keys() const {
  std::vector<std::string> names;
  for (const auto& entry : held_keys_) {
    if (entry.first.first == kPhysicalDomain) {
      names.push_back(entry.second.virtual_key);
    }
  }
  return names;
}

void WinKeyController::process_scheduled_releases(std::uint64_t frame_index) {
  if (bridge_ == nullptr || profile_ == nullptr || held_keys_.empty()) return;
  std::vector<HeldKey> due;
  for (const auto& entry : held_keys_) {
    if (entry.second.release_at_frame != 0 &&
        frame_index >= entry.second.release_at_frame) {
      due.push_back(entry.first);
    }
  }
  for (const HeldKey& key : due) {
    const auto it = held_keys_.find(key);
    if (it == held_keys_.end()) continue;
    neo::HostKeyEvent event;
    event.key.platform = "windows";
    event.key.code = it->second.native_code;
    event.key.scan = 0;
    event.phase = neo::KeyPhase::Up;
    event.source_id = it->second.source_id;
    (void)bridge_->submit(*profile_, event, false);
    held_keys_.erase(it);
    ++auto_released_keys_;
  }
  if (!due.empty()) (void)drain_bridge();
}

void WinKeyController::reassert_held_keys() {
  if (bridge_ == nullptr || sink_ == nullptr || held_keys_.empty()) return;
  if (emu_ == nullptr) return;
  std::vector<int> codes;
  codes.reserve(held_keys_.size());
  for (const auto& entry : held_keys_) {
    const int code = entry.second.legacy_vk;
    if (std::find(codes.begin(), codes.end(), code) == codes.end()) {
      codes.push_back(code);
    }
  }
  sink_->reassert(codes);
}

WinKeyCommandReply WinKeyController::send_key(const std::string& topic,
                                              const WinKeyCommandRequest& request,
                                              std::uint64_t frame_index) {
  ++handled_key_commands_;
  WinKeyCommandReply reply;
  reply.request_id = request.request_id;
  reply.action = request.action;
  reply.repeat = request.repeat;
  reply.hold_frames = request.hold_frames;
  reply.frame_index = frame_index;

  auto finalize = [&]() -> WinKeyCommandReply {
    reply.json_payload = format_key_reply_json(reply);
    return reply;
  };

  if (bridge_ == nullptr || profile_ == nullptr || sink_ == nullptr) {
    reply.status = Status{Status::Unavailable, "key bridge is not initialized"};
    return finalize();
  }
  if (!is_key_topic(topic)) {
    reply.status = invalid("unknown key topic (expected control.key, key.send, or control.key_send): " + topic);
    return finalize();
  }

  if (request.action == WinKeyAction::ReleaseAll) {
    reply.released_count = release_all_keys();
    reply.status = Status{};
    return finalize();
  }

  const Result<ResolvedKey> resolved =
      resolve_virtual_key(request.virtual_key, request.expected_generation);
  if (!resolved.status.ok() || !resolved.value.has_value()) {
    reply.virtual_key = normalize_virtual_key_name(request.virtual_key).name;
    reply.status = resolved.status;
    return finalize();
  }
  const ResolvedKey& key = *resolved.value;
  reply.virtual_key = key.virtual_key.name;
  reply.native_code = key.host.code;
  reply.has_native_code = true;
  reply.legacy_vk = key.legacy_vk;
  reply.binding_generation = key.effective_generation;

  const HeldKey held_id{topic, key.virtual_key.name};

  if (request.action == WinKeyAction::Down) {
    const auto existing = held_keys_.find(held_id);
    std::uint64_t source_id = 0;
    bool effective_repeat = request.repeat;
    if (existing != held_keys_.end()) {
      source_id = existing->second.source_id;
      effective_repeat = true;
      existing->second.release_at_frame = 0;
    } else {
      source_id = next_source_id_++;
    }
    neo::HostKeyEvent event;
    event.key = key.host;
    event.phase = neo::KeyPhase::Down;
    event.repeat = effective_repeat;
    event.modifiers = request.modifiers;
    event.source_id = source_id;
    const Status routed = bridge_->submit(*profile_, event, false);
    if (!routed.ok()) {
      reply.status = routed;
      return finalize();
    }
    const Status flushed = drain_bridge();
    if (!flushed.ok()) {
      reply.status = flushed;
      return finalize();
    }
    if (existing == held_keys_.end()) {
      HeldKeyState state;
      state.virtual_key = key.virtual_key.name;
      state.native_code = key.host.code;
      state.legacy_vk = key.legacy_vk;
      state.source_id = source_id;
      state.release_at_frame = 0;
      held_keys_.emplace(held_id, std::move(state));
    }
    reply.source_id = source_id;
    reply.repeat = effective_repeat;
    reply.key_pressed = key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }

  if (request.action == WinKeyAction::Up) {
    const auto existing = held_keys_.find(held_id);
    if (existing == held_keys_.end()) {
      reply.status = Status{Status::Unsupported,
                            "virtual key is not currently held: " + key.virtual_key.name};
      reply.key_pressed = key_pressed(key.legacy_vk);
      return finalize();
    }
    const std::uint64_t source_id = existing->second.source_id;
    neo::HostKeyEvent event;
    event.key = key.host;
    event.phase = neo::KeyPhase::Up;
    event.repeat = false;
    event.modifiers = 0;
    event.source_id = source_id;
    const Status routed = bridge_->submit(*profile_, event, false);
    if (!routed.ok()) {
      reply.status = routed;
      return finalize();
    }
    const Status flushed = drain_bridge();
    if (!flushed.ok()) {
      reply.status = flushed;
      return finalize();
    }
    held_keys_.erase(existing);
    reply.source_id = source_id;
    reply.released_count = 1;
    reply.key_pressed = key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }

  // WinKeyAction::Tap: press down now. A positive hold is released only on a
  // future frame boundary; hold_frames=0 is the sole immediate-tap form.
  const auto tapped = held_keys_.find(held_id);
  if (tapped != held_keys_.end()) {
    neo::HostKeyEvent release_event;
    release_event.key = key.host;
    release_event.phase = neo::KeyPhase::Up;
    release_event.repeat = false;
    release_event.modifiers = 0;
    release_event.source_id = tapped->second.source_id;
    (void)bridge_->submit(*profile_, release_event, false);
    held_keys_.erase(tapped);
    (void)drain_bridge();
  }
  const std::uint64_t source_id = next_source_id_++;
  neo::HostKeyEvent down_event;
  down_event.key = key.host;
  down_event.phase = neo::KeyPhase::Down;
  down_event.repeat = false;
  down_event.modifiers = request.modifiers;
  down_event.source_id = source_id;
  const Status routed_down = bridge_->submit(*profile_, down_event, false);
  if (!routed_down.ok()) {
    reply.status = routed_down;
    return finalize();
  }
  const Status flushed_down = drain_bridge();
  if (!flushed_down.ok()) {
    reply.status = flushed_down;
    return finalize();
  }
  reply.source_id = source_id;
  if (request.hold_frames > 0) {
    HeldKeyState state;
    state.virtual_key = key.virtual_key.name;
    state.native_code = key.host.code;
    state.legacy_vk = key.legacy_vk;
    state.source_id = source_id;
    state.release_at_frame = frame_index + request.hold_frames;
    held_keys_.emplace(held_id, std::move(state));
    reply.key_pressed = key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }
  neo::HostKeyEvent up_event;
  up_event.key = key.host;
  up_event.phase = neo::KeyPhase::Up;
  up_event.repeat = false;
  up_event.modifiers = 0;
  up_event.source_id = source_id;
  const Status routed_up = bridge_->submit(*profile_, up_event, false);
  if (!routed_up.ok()) {
    reply.status = routed_up;
    return finalize();
  }
  const Status flushed_up = drain_bridge();
  if (!flushed_up.ok()) {
    reply.status = flushed_up;
    return finalize();
  }
  reply.released_count = 1;
  reply.key_pressed = key_pressed(key.legacy_vk);
  reply.status = Status{};
  return finalize();
}

Status WinKeyController::auto_key_send(const std::string& text) {
#ifdef USE_AUTO_KEY
  if (emu_ == nullptr) return invalid("the core VM is not built");
  std::string normalized;
  std::string error;
  if (!normalize_auto_key_text(text, &normalized, &error)) {
    return invalid(error.c_str());
  }
  std::string mutable_text = normalized;
  emu_->stop_auto_key();
  emu_->set_auto_key_list(mutable_text.data(),
                          static_cast<int>(mutable_text.size()));
  emu_->start_auto_key();
  return Status{};
#else
  (void)text;
  return Status{Status::Unsupported, "the core build has no AutoKey support"};
#endif
}

Status WinKeyController::auto_key_stop() {
#ifdef USE_AUTO_KEY
  if (emu_ == nullptr) return invalid("the core VM is not built");
  emu_->stop_auto_key();
  return Status{};
#else
  return Status{Status::Unsupported, "the core build has no AutoKey support"};
#endif
}

Status WinKeyController::auto_key_status(bool* running,
                                         std::uint32_t* pending_events) const {
  if (running == nullptr || pending_events == nullptr) {
    return invalid("AutoKey status needs running and pending-event outputs");
  }
#ifdef USE_AUTO_KEY
  if (emu_ == nullptr) return invalid("the core VM is not built");
  FIFO* buffer = emu_->get_auto_key_buffer();
  if (buffer == nullptr) return invalid("the core VM has no AutoKey FIFO");
  *running = emu_->is_auto_key_running();
  *pending_events = static_cast<std::uint32_t>(std::max(0, buffer->count()));
  return Status{};
#else
  return Status{Status::Unsupported, "the core build has no AutoKey support"};
#endif
}

}  // namespace neo::win
