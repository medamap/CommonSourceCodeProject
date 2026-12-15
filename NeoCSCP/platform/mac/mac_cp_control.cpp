#include "mac_cp_control.hpp"
#include "mac_autokey_text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace neo::mac {
namespace {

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

bool parse_u64(const std::string& raw, std::uint64_t* out) {
  if (out == nullptr) return false;
  const std::string s = trim_ascii(raw);
  if (s.empty() || s[0] == '-') return false;
  char* end = nullptr;
  const int base = (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
  const unsigned long long val = std::strtoull(s.c_str(), &end, base);
  if (end == s.c_str() || *end != '\0') return false;
  *out = static_cast<std::uint64_t>(val);
  return true;
}

bool parse_bool_flag(const std::string& raw, bool* out) {
  if (out == nullptr) return false;
  const std::string s = to_lower_ascii(trim_ascii(raw));
  if (s == "1" || s == "true" || s == "yes" || s == "on") {
    *out = true;
    return true;
  }
  if (s == "0" || s == "false" || s == "no" || s == "off") {
    *out = false;
    return true;
  }
  return false;
}

// Parses either whitespace-separated `key=value` pairs or a flat JSON object,
// matching `MacObserveController` wire payload parsing semantics.
Status parse_command_params(const std::string& payload,
                            std::map<std::string, std::string>* out) {
  if (out == nullptr) return invalid("parameter destination is null");
  out->clear();
  const std::string trimmed = trim_ascii(payload);
  if (trimmed.empty()) return Status{};

  if (trimmed.front() == '{') {
    if (trimmed.back() != '}') {
      return invalid("malformed JSON payload: missing closing brace");
    }
    std::size_t pos = 1;
    const std::size_t end = trimmed.size() - 1;
    auto skip_ws = [&]() {
      while (pos < end && std::isspace(static_cast<unsigned char>(trimmed[pos])) != 0) {
        ++pos;
      }
    };
    auto parse_jstr = [&](std::string* str_out) -> bool {
      if (pos >= end || trimmed[pos] != '"') return false;
      ++pos;
      std::string acc;
      while (pos < end) {
        const char ch = trimmed[pos++];
        if (ch == '"') {
          *str_out = std::move(acc);
          return true;
        }
        if (ch == '\\') {
          if (pos >= end) return false;
          const char esc = trimmed[pos++];
          switch (esc) {
            case '"': acc.push_back('"'); break;
            case '\\': acc.push_back('\\'); break;
            case '/': acc.push_back('/'); break;
            case 'n': acc.push_back('\n'); break;
            case 'r': acc.push_back('\r'); break;
            case 't': acc.push_back('\t'); break;
            default: acc.push_back(esc); break;
          }
        } else {
          acc.push_back(ch);
        }
      }
      return false;
    };

    skip_ws();
    while (pos < end) {
      std::string key;
      if (!parse_jstr(&key)) {
        return invalid("malformed JSON payload: expected string key");
      }
      skip_ws();
      if (pos >= end || trimmed[pos] != ':') {
        return invalid("malformed JSON payload: expected ':' after key");
      }
      ++pos;
      skip_ws();
      std::string value;
      if (pos < end && trimmed[pos] == '"') {
        if (!parse_jstr(&value)) {
          return invalid("malformed JSON payload: unterminated string value");
        }
      } else {
        const std::size_t val_start = pos;
        while (pos < end && trimmed[pos] != ',' &&
               std::isspace(static_cast<unsigned char>(trimmed[pos])) == 0) {
          ++pos;
        }
        value = trimmed.substr(val_start, pos - val_start);
        if (value == "null") value.clear();
      }
      (*out)[to_lower_ascii(key)] = std::move(value);
      skip_ws();
      if (pos < end) {
        if (trimmed[pos] != ',') {
          return invalid("malformed JSON payload: expected ','");
        }
        ++pos;
        skip_ws();
      }
    }
    return Status{};
  }

  std::size_t pos = 0;
  const std::size_t n = trimmed.size();
  while (pos < n) {
    while (pos < n && std::isspace(static_cast<unsigned char>(trimmed[pos])) != 0) ++pos;
    if (pos >= n) break;
    const std::size_t eq = trimmed.find('=', pos);
    if (eq == std::string::npos) {
      return invalid("malformed key=value payload token near: " + trimmed.substr(pos));
    }
    const std::string key = to_lower_ascii(trim_ascii(trimmed.substr(pos, eq - pos)));
    pos = eq + 1;
    std::string value;
    if (pos < n && trimmed[pos] == '"') {
      ++pos;
      while (pos < n && trimmed[pos] != '"') {
        if (trimmed[pos] == '\\' && pos + 1 < n) ++pos;
        value.push_back(trimmed[pos++]);
      }
      if (pos >= n || trimmed[pos] != '"') {
        return invalid("unterminated quoted value in payload");
      }
      ++pos;
    } else {
      const std::size_t val_start = pos;
      while (pos < n && std::isspace(static_cast<unsigned char>(trimmed[pos])) == 0) {
        ++pos;
      }
      value = trimmed.substr(val_start, pos - val_start);
    }
    if (key.empty()) return invalid("empty parameter key in payload");
    (*out)[key] = std::move(value);
  }
  return Status{};
}

std::string format_key_reply_json(const MacKeyCommandReply& r) {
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
  os << "\"input_path\":\"osd_input/input_router\",";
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

std::string format_reset_reply_json(const MacResetCommandReply& r) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"control.reset\",";
  os << "\"request_id\":" << json_string(r.request_id) << ",";
  os << "\"status\":" << json_string(r.status.ok() ? "ok" : "error") << ",";
  os << "\"reset_kind\":" << json_string(to_string(r.kind)) << ",";
  os << "\"reset_count\":" << r.reset_count << ",";
  os << "\"memory_generation\":" << r.memory_generation << ",";
  os << "\"released_keys\":" << r.released_keys << ",";
  os << "\"frame_index\":" << r.frame_index << ",";
  if (!r.status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(r.status.code))
       << ",\"detail\":" << json_string(r.status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

// TEM-0233: the axis value of a direction of a pad.
//
// The input layer of the port reads the axes of a pad in the raw HID range
// (-32768 .. 32767) and applies a dead zone to them, so the value of a
// direction is outside of the dead zone.
constexpr std::int32_t kJoystickAxisFull = 32768;

// TEM-0233: parses the direction of a pad event.
//
// The value is a comma separated list of the directions ("up", "down",
// "left", "right") or "none".  The directions are folded into the axes of
// the event, so the injection of a direction and the injection of the axes
// are the same thing for the core.
bool parse_joystick_direction(const std::string& raw, std::int32_t* axis_x,
                              std::int32_t* axis_y) {
  if (axis_x == nullptr || axis_y == nullptr) return false;
  const std::string text = trim_ascii(to_lower_ascii(raw));
  if (text.empty()) return false;
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t end = text.find(',', begin);
    const std::string token = trim_ascii(
        text.substr(begin, end == std::string::npos ? std::string::npos
                                                      : end - begin));
    if (!token.empty()) {
      if (token == "up") {
        y = -kJoystickAxisFull;
      } else if (token == "down") {
        y = kJoystickAxisFull;
      } else if (token == "left") {
        x = -kJoystickAxisFull;
      } else if (token == "right") {
        x = kJoystickAxisFull;
      } else if (token == "none" || token == "center" || token == "neutral") {
        x = 0;
        y = 0;
      } else {
        return false;
      }
    }
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  *axis_x = x;
  *axis_y = y;
  return true;
}

// TEM-0233: the reply of the mouse commands.
std::string format_mouse_reply_json(const std::string& command,
                                    const std::string& request_id,
                                    const Status& status,
                                    const MacVmMouseState& state) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":" << json_string(command) << ",";
  os << "\"request_id\":" << json_string(request_id) << ",";
  os << "\"status\":" << json_string(status.ok() ? "ok" : "error") << ",";
  os << "\"x\":" << state.x << ",";
  os << "\"y\":" << state.y << ",";
  os << "\"buttons\":" << state.buttons << ",";
  os << "\"enabled\":" << (state.enabled ? "true" : "false") << ",";
  os << "\"captured\":" << (state.captured ? "true" : "false") << ",";
  os << "\"packets\":" << state.packets << ",";
  os << "\"packet\":[" << static_cast<unsigned>(state.packet[0]) << ","
     << static_cast<unsigned>(state.packet[1]) << ","
     << static_cast<unsigned>(state.packet[2]) << "],";
  if (!status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(status.code))
       << ",\"detail\":" << json_string(status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

// TEM-0233: the reply of the PSG port state command.
std::string format_psg_port_reply_json(const std::string& command,
                                       const std::string& request_id,
                                       const Status& status,
                                       const std::vector<MacVmPsgPortState>& ports) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":" << json_string(command) << ",";
  os << "\"request_id\":" << json_string(request_id) << ",";
  os << "\"status\":" << json_string(status.ok() ? "ok" : "error") << ",";
  os << "\"ports\":[";
  for (std::size_t i = 0; i < ports.size(); ++i) {
    const MacVmPsgPortState& port = ports[i];
    if (i != 0) os << ",";
    os << "{\"port\":" << json_string(port.name) << ",";
    os << "\"register\":" << port.reg << ",";
    os << "\"direction\":" << json_string(port.direction) << ",";
    os << "\"direction_bit\":" << json_string(port.reg == 14 ? "D6" : "D7") << ",";
    os << "\"mode\":" << port.mode << ",";
    os << "\"value\":" << port.value << ",";
    os << "\"input_value\":" << port.input_value << ",";
    os << "\"output_value\":" << port.output_value << ",";
    os << "\"joy_word\":" << port.joy_word << ",";
    os << "\"core_joy_word\":" << port.core_joy_word << "}";
  }
  os << "],";
  if (!status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(status.code))
       << ",\"detail\":" << json_string(status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

} // namespace

// ---------------------------------------------------------------------------
// LegacySink adapter delivering osd_input / input_router output to IMacVmControl
// ---------------------------------------------------------------------------

class MacControlController::VmLegacySink final : public neo::LegacySink {
 public:
  explicit VmLegacySink(IMacVmControl* vm_control) : vm_control_(vm_control) {}

  void clear_error() { last_error_ = Status{}; }
  const Status& last_error() const { return last_error_; }

  void key_down(int code, bool repeat) override {
    if (vm_control_ == nullptr) return;
    const Status s = vm_control_->vm_key_down(code, repeat);
    if (!s.ok() && last_error_.ok()) {
      last_error_ = s;
    }
  }

  void key_up(int code) override {
    if (vm_control_ == nullptr) return;
    const Status s = vm_control_->vm_key_up(code);
    if (!s.ok() && last_error_.ok()) {
      last_error_ = s;
    }
  }

 private:
  IMacVmControl* vm_control_ = nullptr;
  Status last_error_{};
};

// ---------------------------------------------------------------------------
// Enum & VirtualKey helpers
// ---------------------------------------------------------------------------

const char* to_string(MacKeyAction action) {
  switch (action) {
    case MacKeyAction::Down: return "down";
    case MacKeyAction::Up: return "up";
    case MacKeyAction::Tap: return "tap";
    case MacKeyAction::ReleaseAll: return "release_all";
  }
  return "tap";
}

std::optional<MacKeyAction> parse_key_action(const std::string& text) {
  const std::string s = to_lower_ascii(trim_ascii(text));
  if (s.empty() || s == "tap" || s == "press" || s == "click") {
    return MacKeyAction::Tap;
  }
  if (s == "down" || s == "hold") {
    return MacKeyAction::Down;
  }
  if (s == "up" || s == "release") {
    return MacKeyAction::Up;
  }
  if (s == "release_all" || s == "release-all" || s == "clear") {
    return MacKeyAction::ReleaseAll;
  }
  return std::nullopt;
}

const char* to_string(MacResetKind kind) {
  switch (kind) {
    case MacResetKind::Hard: return "hard";
    case MacResetKind::Special: return "special";
  }
  return "hard";
}

std::optional<MacResetKind> parse_reset_kind(const std::string& text) {
  const std::string s = to_lower_ascii(trim_ascii(text));
  if (s.empty() || s == "hard" || s == "normal" || s == "cold" || s == "reset") {
    return MacResetKind::Hard;
  }
  if (s == "special" || s == "nmi" || s == "soft") {
    return MacResetKind::Special;
  }
  return std::nullopt;
}

neo::VirtualKey normalize_virtual_key_name(const std::string& raw) {
  const std::string trimmed = trim_ascii(raw);
  if (trimmed.empty()) return neo::VirtualKey{""};
  // Preserve already-namespaced virtual keys (e.g. "Keyboard.Legacy.VK_A").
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

// ---------------------------------------------------------------------------
// MacControlController lifecycle
// ---------------------------------------------------------------------------

MacControlController::MacControlController(
    IMacVmControl* vm_control,
    const IMacVmMemory* vm_memory,
    std::shared_ptr<const neo::ImmutableKeyProfile> profile,
    std::shared_ptr<const neo::IKeyMapper> mapper,
    Generation profile_generation)
    : vm_control_(vm_control),
      vm_memory_(vm_memory),
      profile_(std::move(profile)),
      mapper_(std::move(mapper)),
      profile_generation_(profile_generation) {}

MacControlController::~MacControlController() {
  if (input_ != nullptr && input_->initialized()) {
    (void)release_all_keys();
  }
  if (owned_input_ != nullptr) {
    (void)owned_input_->release();
  }
}

Result<std::unique_ptr<MacControlController>> MacControlController::create(
    IMacVmControl* vm_control,
    const IMacVmMemory* vm_memory,
    const MacControlOptions& options) {
  if (vm_control == nullptr) {
    return {invalid("IMacVmControl is required for MacControlController"), std::nullopt};
  }
  if (options.shared_input != nullptr && !options.shared_input->initialized()) {
    return {invalid("shared MacInput must be initialized before attaching"), std::nullopt};
  }

  std::shared_ptr<const neo::ImmutableKeyProfile> profile =
      options.profile ? options.profile : MacInput::default_profile();
  if (!profile) {
    return {invalid("failed to construct ImmutableKeyProfile"), std::nullopt};
  }
  std::shared_ptr<const neo::IKeyMapper> mapper =
      options.mapper
          ? options.mapper
          : std::shared_ptr<const neo::IKeyMapper>(
                std::make_shared<neo::ProfileKeyMapper>(profile, options.profile_generation));

  std::unique_ptr<MacControlController> ctrl(new MacControlController(
      vm_control, vm_memory, std::move(profile), std::move(mapper),
      options.profile_generation));

  if (options.shared_input != nullptr) {
    ctrl->input_ = options.shared_input;
  } else {
    ctrl->vm_sink_ = std::make_unique<VmLegacySink>(vm_control);
    ctrl->owned_input_ = std::make_unique<MacInput>();
    MacInputConfig input_cfg;
    input_cfg.profile = ctrl->profile_;
    input_cfg.mapper = ctrl->mapper_;
    input_cfg.gui = options.gui;
    input_cfg.text = options.text;
    input_cfg.vm = ctrl->vm_sink_.get();
    input_cfg.queue_capacity = options.queue_capacity;
    input_cfg.generation = options.profile_generation;
    // TEM-0291: the joystick to key configuration of the machine reaches the
    // input layer here, so the conversion of the joypad into key input is
    // live from the first frame.
    input_cfg.joy_to_key = options.joy_to_key;
    const Status init_status = ctrl->owned_input_->initialize(input_cfg);
    if (!init_status.ok()) {
      return {init_status, std::nullopt};
    }
    ctrl->input_ = ctrl->owned_input_.get();
  }

  return {Status{}, std::move(ctrl)};
}

// ---------------------------------------------------------------------------
// Virtual key resolution (shared ImmutableKeyProfile / IKeyMapper semantics)
// ---------------------------------------------------------------------------

Result<MacControlController::ResolvedKey> MacControlController::resolve_virtual_key(
    const std::string& raw_name,
    Generation expected_generation) const {
  const neo::VirtualKey vk = normalize_virtual_key_name(raw_name);
  if (vk.name.empty()) {
    return {invalid("virtual key name is empty"), std::nullopt};
  }
  if (!profile_) {
    return {invalid("control controller has no key profile"), std::nullopt};
  }

  const std::vector<neo::HostKey> candidates = profile_->host_candidates(vk);
  if (candidates.empty()) {
    return {Status{Status::Unsupported, "unknown virtual key: " + vk.name}, std::nullopt};
  }

  std::optional<neo::Mapping> selected;
  neo::HostKey selected_host{};
  bool have_standard = false;
  for (const neo::HostKey& candidate : candidates) {
    const std::optional<neo::Mapping> mapped = profile_->map(candidate);
    if (!mapped.has_value()) {
      return {Status{Status::Unsupported, "ambiguous or invalid virtual key binding: " + vk.name},
              std::nullopt};
    }
    const Generation effective =
        mapper_ ? mapper_->effective_generation(mapped->generation)
                : (mapped->generation != 0 ? mapped->generation : profile_generation_);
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
  resolved.native_code = selected_host.code;
  resolved.legacy_vk = selected->legacy_vk;
  resolved.effective_generation = selected->generation;
  return {Status{}, resolved};
}

// ---------------------------------------------------------------------------
// Operation commands: key send & reset
// ---------------------------------------------------------------------------

// TEM-0291: replaces the joystick to key configuration of the input layer.
Status MacControlController::set_joy_to_key(const JoyToKeyConfig& config) {
  if (input_ == nullptr || !input_->initialized()) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  input_->set_joy_to_key(config);
  return Status{};
}

// TEM-0291: injects a joypad event into the input layer.
//
// The port has no host pad reading layer yet (the pad reading layer of
// TEM-0257 replaces this seam), so the injection is the surface the tests
// use.  The conversion is applied right away, so the effect of a pad event
// is observable without waiting for a frame.
//
// TEM-0233: the state of the pad is handed to the core as well.  The core
// reads the joy buffer of the OSD (EMU::update_joystick) and the joystick
// interface of the machine drives the value into the PSG ports of the
// machine, so the guest reads the injected state through the ports.
Status MacControlController::inject_joystick(std::uint32_t device_index, bool connected,
                                             std::int32_t axis_x, std::int32_t axis_y,
                                             std::uint32_t buttons) {
  if (input_ == nullptr || !input_->initialized()) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  MacJoystickEvent event;
  event.device_index = device_index;
  event.connected = connected;
  event.axis_x = axis_x;
  event.axis_y = axis_y;
  event.buttons = buttons;
  const Status routed = input_->host_joystick(event);
  if (!routed.ok()) return routed;
  const Status updated = input_->update_input();
  if (!updated.ok()) return updated;
  if (vm_control_ == nullptr) {
    return Status{Status::Unavailable, "the control plane has no VM control"};
  }
  const std::uint32_t word = input_->joy_status(static_cast<int>(device_index));
  return vm_control_->vm_set_joystick_input(static_cast<int>(device_index), word);
}

// TEM-0233: injects a mouse event.
//
// The event goes into the input layer of the port (the state of the mouse
// icon and of the port follow it) and into the mouse buffer of the core OSD,
// which is the buffer the mouse device of the machine reads
// (src/vm/x1/mouse.cpp).
Status MacControlController::inject_mouse(std::int32_t dx, std::int32_t dy,
                                          std::uint32_t buttons) {
  if (input_ == nullptr || !input_->initialized()) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  MacMouseEvent event;
  event.dx = dx;
  event.dy = dy;
  event.buttons = buttons;
  const Status routed = input_->host_mouse(event);
  if (!routed.ok()) return routed;
  if (vm_control_ == nullptr) {
    return Status{Status::Unavailable, "the control plane has no VM control"};
  }
  return vm_control_->vm_set_mouse_input(dx, dy, buttons);
}

// TEM-0309: routes a physical host keyboard event through MacInput (M4
// InputRouter / ProfileKeyMapper / LegacyKeyBridge / AggregateSink) and
// drains the bridge into the VM.
Status MacControlController::inject_host_key(const MacHostKeyEvent& event) {
  if (input_ == nullptr || !input_->initialized()) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  MacKeyEvent key_event;
  key_event.native_code = event.native_code;
  key_event.phase = event.phase;
  key_event.repeat = event.repeat;
  key_event.modifiers = event.modifiers;
  key_event.source_id = event.source_id;
  const Status routed = input_->host_key(key_event);
  if (!routed.ok()) return routed;
  if (vm_sink_ != nullptr) vm_sink_->clear_error();
  const Status drained = input_->update_input();
  if (!drained.ok()) return drained;
  if (vm_sink_ != nullptr && !vm_sink_->last_error().ok()) {
    return vm_sink_->last_error();
  }
  return Status{};
}

Status MacControlController::release_host_keys() {
  if (input_ == nullptr || !input_->initialized()) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  const Status lost = input_->key_lost_focus();
  if (!lost.ok()) return lost;
  if (vm_sink_ != nullptr) vm_sink_->clear_error();
  const Status drained = input_->update_input();
  if (!drained.ok()) return drained;
  if (vm_sink_ != nullptr && !vm_sink_->last_error().ok()) {
    return vm_sink_->last_error();
  }
  return Status{};
}

// TEM-0233: the mouse state of the core (the state the guest reads).
Status MacControlController::mouse_state(MacVmMouseState* out) const {
  if (vm_control_ == nullptr) {
    return Status{Status::Unavailable, "the control plane has no VM control"};
  }
  const Status st = vm_control_->vm_mouse_state(out);
  if (st.ok() && out != nullptr && input_ != nullptr) {
    out->captured = input_->mouse_captured();
  }
  return st;
}

// TEM-0233: the state of the two I/O ports of the PSG.
Status MacControlController::psg_port_state(std::vector<MacVmPsgPortState>* out) const {
  if (vm_control_ == nullptr) {
    return Status{Status::Unavailable, "the control plane has no VM control"};
  }
  return vm_control_->vm_psg_port_state(out);
}

std::uint64_t MacControlController::release_all_keys() {
  for (const auto& entry : ui_held_keys_) if (ui_key_handler_) {
    MacHostKeyEvent ev; ev.native_code=entry.second.native_code; ev.phase=neo::KeyPhase::Up; ev.source_id=entry.second.source_id;
    (void)ui_key_handler_(ev);
  }
  const std::uint64_t ui_released=ui_held_keys_.size(); ui_held_keys_.clear();
  if (input_==nullptr || !input_->initialized() || held_keys_.empty()) { held_keys_.clear(); return ui_released; }
  std::uint64_t released=0;
  for (const auto& entry:held_keys_) { const auto& held=entry.second; MacKeyEvent ev; ev.native_code=held.native_code; ev.phase=neo::KeyPhase::Up; ev.source_id=held.source_id; (void)input_->host_key(ev); ++released; }
  held_keys_.clear(); (void)input_->update_input(); return released+ui_released;
}
void MacControlController::process_scheduled_releases(std::uint64_t frame_index) {
  std::vector<std::string> due;
  for (const auto& e:ui_held_keys_) if (e.second.release_at_frame && frame_index>=e.second.release_at_frame) due.push_back(e.first);
  for (const auto& name:due) { auto it=ui_held_keys_.find(name); if(it==ui_held_keys_.end()) continue; if(ui_key_handler_){MacHostKeyEvent ev; ev.native_code=it->second.native_code; ev.phase=neo::KeyPhase::Up; ev.source_id=it->second.source_id; (void)ui_key_handler_(ev);} ui_held_keys_.erase(it); ++auto_released_keys_; }
  if(input_==nullptr || !input_->initialized() || held_keys_.empty()) return;
  due.clear(); for(const auto& e:held_keys_) if(e.second.release_at_frame && frame_index>=e.second.release_at_frame) due.push_back(e.first);
  for(const auto& name:due){auto it=held_keys_.find(name); if(it==held_keys_.end()) continue; MacKeyEvent ev; ev.native_code=it->second.native_code; ev.phase=neo::KeyPhase::Up; ev.source_id=it->second.source_id; (void)input_->host_key(ev); held_keys_.erase(it); ++auto_released_keys_;}
  (void)input_->update_input();
}
MacKeyCommandReply MacControlController::send_key(const MacKeyCommandRequest& request,
                                                  std::uint64_t frame_index,
                                                  bool defer_tap_release) {
  // Kept only for source compatibility with pre-TEM-0216 adapters.  A
  // positive hold_frames must never be collapsed into a down/up pair in one
  // dispatch; release is tied to frame progression below.
  (void)defer_tap_release;
  ++handled_key_commands_;
  MacKeyCommandReply reply;
  reply.request_id = request.request_id;
  reply.action = request.action;
  reply.repeat = request.repeat;
  reply.hold_frames = request.hold_frames;
  reply.frame_index = frame_index;

  auto finalize = [&]() -> MacKeyCommandReply {
    reply.json_payload = format_key_reply_json(reply);
    return reply;
  };

  if (input_ == nullptr || !input_->initialized()) {
    reply.status = Status{Status::Unavailable, "MacInput layer is not initialized"};
    return finalize();
  }

  if (request.action == MacKeyAction::ReleaseAll) {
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
  reply.native_code = key.native_code;
  reply.has_native_code = true;
  reply.legacy_vk = key.legacy_vk;
  reply.binding_generation = key.effective_generation;

  auto make_ui_event = [&](neo::KeyPhase phase, bool repeat, std::uint64_t source) { MacHostKeyEvent ev; ev.native_code=key.native_code; ev.phase=phase; ev.repeat=repeat; ev.modifiers=phase==neo::KeyPhase::Down?request.modifiers:0; ev.source_id=source; return ev; };
  auto ui=ui_held_keys_.find(key.virtual_key.name);
  if(ui!=ui_held_keys_.end()) {
    const auto source=ui->second.source_id;
    if(request.action==MacKeyAction::Up){if(ui_key_handler_)(void)ui_key_handler_(make_ui_event(neo::KeyPhase::Up,false,source)); ui_held_keys_.erase(ui); reply.source_id=source; reply.released_count=1; reply.status=Status{}; return finalize();}
    if(request.action==MacKeyAction::Down){if(ui_key_handler_)(void)ui_key_handler_(make_ui_event(neo::KeyPhase::Down,true,source)); ui->second.release_at_frame=0; reply.source_id=source; reply.repeat=true; reply.status=Status{}; return finalize();}
    if (ui_key_handler_) {
      (void)ui_key_handler_(make_ui_event(neo::KeyPhase::Up, false, source));
    }
    ui_held_keys_.erase(ui);
  }
  const bool vm_owns=held_keys_.find(key.virtual_key.name)!=held_keys_.end();
  if(!vm_owns && ui_key_handler_ && (request.action==MacKeyAction::Down || request.action==MacKeyAction::Tap)) {
    const auto source=next_source_id_++;
    if(ui_key_handler_(make_ui_event(neo::KeyPhase::Down,request.action==MacKeyAction::Down && request.repeat,source))) {
      reply.source_id=source; reply.repeat=request.action==MacKeyAction::Down && request.repeat;
      if(request.action==MacKeyAction::Down || request.hold_frames>0){HeldKeyState state; state.virtual_key=key.virtual_key.name; state.native_code=key.native_code; state.legacy_vk=key.legacy_vk; state.source_id=source; state.release_at_frame=request.action==MacKeyAction::Tap?frame_index+request.hold_frames:0; ui_held_keys_[key.virtual_key.name]=std::move(state);}
      else {(void)ui_key_handler_(make_ui_event(neo::KeyPhase::Up,false,source)); reply.released_count=1;}
      reply.status=Status{}; return finalize();
    }
  }
  auto flush_input = [&]() -> Status {
    if (vm_sink_ != nullptr) vm_sink_->clear_error();
    const Status drained = input_->update_input();
    if (!drained.ok()) return drained;
    if (vm_sink_ != nullptr && !vm_sink_->last_error().ok()) {
      return vm_sink_->last_error();
    }
    return Status{};
  };

  if (request.action == MacKeyAction::Down) {
    auto existing = held_keys_.find(key.virtual_key.name);
    std::uint64_t source_id = 0;
    bool effective_repeat = request.repeat;
    if (existing != held_keys_.end()) {
      source_id = existing->second.source_id;
      effective_repeat = true;
      existing->second.release_at_frame = 0;
    } else {
      source_id = next_source_id_++;
    }
    MacKeyEvent ev;
    ev.native_code = key.native_code;
    ev.phase = neo::KeyPhase::Down;
    ev.repeat = effective_repeat;
    ev.modifiers = request.modifiers;
    ev.source_id = source_id;

    const Status routed = input_->host_key(ev);
    if (!routed.ok()) {
      reply.status = routed;
      return finalize();
    }
    const Status flushed = flush_input();
    if (!flushed.ok()) {
      reply.status = flushed;
      return finalize();
    }
    if (existing == held_keys_.end()) {
      HeldKeyState state;
      state.virtual_key = key.virtual_key.name;
      state.native_code = key.native_code;
      state.legacy_vk = key.legacy_vk;
      state.source_id = source_id;
      state.release_at_frame = 0;
      held_keys_.emplace(key.virtual_key.name, std::move(state));
    }
    reply.source_id = source_id;
    reply.repeat = effective_repeat;
    reply.key_pressed = vm_control_->vm_key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }

  if (request.action == MacKeyAction::Up) {
    auto existing = held_keys_.find(key.virtual_key.name);
    if (existing == held_keys_.end()) {
      reply.status = Status{Status::Unsupported,
                            "virtual key is not currently held: " + key.virtual_key.name};
      reply.key_pressed = vm_control_->vm_key_pressed(key.legacy_vk);
      return finalize();
    }
    const std::uint64_t source_id = existing->second.source_id;
    MacKeyEvent ev;
    ev.native_code = existing->second.native_code;
    ev.phase = neo::KeyPhase::Up;
    ev.repeat = false;
    ev.modifiers = 0;
    ev.source_id = source_id;

    const Status routed = input_->host_key(ev);
    if (!routed.ok()) {
      reply.status = routed;
      return finalize();
    }
    const Status flushed = flush_input();
    if (!flushed.ok()) {
      reply.status = flushed;
      return finalize();
    }
    held_keys_.erase(existing);
    reply.source_id = source_id;
    reply.released_count = 1;
    reply.key_pressed = vm_control_->vm_key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }

  // MacKeyAction::Tap: press down now.  A positive hold is released only on a
  // future frame boundary; hold_frames=0 is the sole immediate-tap form.
  auto existing = held_keys_.find(key.virtual_key.name);
  if (existing != held_keys_.end()) {
    MacKeyEvent release_ev;
    release_ev.native_code = existing->second.native_code;
    release_ev.phase = neo::KeyPhase::Up;
    release_ev.repeat = false;
    release_ev.modifiers = 0;
    release_ev.source_id = existing->second.source_id;
    (void)input_->host_key(release_ev);
    held_keys_.erase(existing);
    (void)flush_input();
  }

  const std::uint64_t source_id = next_source_id_++;
  MacKeyEvent down_ev;
  down_ev.native_code = key.native_code;
  down_ev.phase = neo::KeyPhase::Down;
  down_ev.repeat = false;
  down_ev.modifiers = request.modifiers;
  down_ev.source_id = source_id;

  const Status routed_down = input_->host_key(down_ev);
  if (!routed_down.ok()) {
    reply.status = routed_down;
    return finalize();
  }
  const Status flushed_down = flush_input();
  if (!flushed_down.ok()) {
    reply.status = flushed_down;
    return finalize();
  }

  reply.source_id = source_id;
  if (request.hold_frames > 0) {
    HeldKeyState state;
    state.virtual_key = key.virtual_key.name;
    state.native_code = key.native_code;
    state.legacy_vk = key.legacy_vk;
    state.source_id = source_id;
    state.release_at_frame = frame_index + request.hold_frames;
    held_keys_.emplace(key.virtual_key.name, std::move(state));
    reply.key_pressed = vm_control_->vm_key_pressed(key.legacy_vk);
    reply.status = Status{};
    return finalize();
  }

  MacKeyEvent up_ev;
  up_ev.native_code = key.native_code;
  up_ev.phase = neo::KeyPhase::Up;
  up_ev.repeat = false;
  up_ev.modifiers = 0;
  up_ev.source_id = source_id;
  const Status routed_up = input_->host_key(up_ev);
  if (!routed_up.ok()) {
    reply.status = routed_up;
    return finalize();
  }
  const Status flushed_up = flush_input();
  if (!flushed_up.ok()) {
    reply.status = flushed_up;
    return finalize();
  }
  reply.released_count = 1;
  reply.key_pressed = vm_control_->vm_key_pressed(key.legacy_vk);
  reply.status = Status{};
  return finalize();
}

MacResetCommandReply MacControlController::reset_vm(const MacResetCommandRequest& request,
                                                    std::uint64_t frame_index) {
  ++handled_reset_commands_;
  MacResetCommandReply reply;
  reply.request_id = request.request_id;
  reply.kind = request.kind;
  reply.frame_index = frame_index;

  if (request.kind == MacResetKind::Hard) {
    reply.released_keys = release_all_keys();
    reply.status = vm_control_->vm_reset();
  } else {
    reply.status = vm_control_->vm_special_reset();
  }
  reply.reset_count = vm_control_->vm_reset_count();
  reply.memory_generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
  reply.json_payload = format_reset_reply_json(reply);
  return reply;
}

// ---------------------------------------------------------------------------
// Message dispatch & IMacStepHooks frame-boundary integration
// ---------------------------------------------------------------------------

bool MacControlController::is_control_topic(const std::string& topic) {
  return topic == "control.key" || topic == "key.send" || topic == "control.key_send" ||
         topic == "control.text_send" || topic == "control.text_stop" ||
         topic == "control.text_status" ||
         topic == "control.reset" || topic == "vm.reset" ||
         // TEM-0291: the injection of a pad event.
         topic == "control.joystick" || topic == "joystick.inject" ||
         // TEM-0233: the injection of a mouse event and the state queries.
         topic == "control.mouse" || topic == "mouse.inject" ||
         topic == "control.mouse.state" || topic == "mouse.state" ||
         // TEM-0232: mouse on/off toggle and capture start/release.
         topic == "control.mouse.toggle" || topic == "mouse.toggle" ||
         topic == "control.mouse.capture" || topic == "mouse.capture" ||
         topic == "control.psg.port" || topic == "psg.port.state";
}

MacControlMessage MacControlController::dispatch_message(const MacControlMessage& message,
                                                         std::uint64_t frame_index,
                                                         bool defer_tap_release) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(message.payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };

  if (message.topic == "control.key" || message.topic == "key.send" ||
      message.topic == "control.key_send") {
    MacKeyCommandRequest req;
    req.request_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      MacKeyCommandReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = parsed;
      err.json_payload = format_key_reply_json(err);
      return MacControlMessage{"control.key.reply", err.json_payload};
    }
    const std::string action_str = get_param("action", "phase");
    const auto parsed_action = parse_key_action(action_str);
    if (!parsed_action.has_value()) {
      MacKeyCommandReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = invalid("unsupported key action (expected down, up, tap, or release_all): " +
                           action_str);
      err.json_payload = format_key_reply_json(err);
      return MacControlMessage{"control.key.reply", err.json_payload};
    }
    req.action = *parsed_action;
    req.virtual_key = get_param("virtual_key", "key");
    if (req.virtual_key.empty()) {
      req.virtual_key = get_param("vk");
    }
    const std::string repeat_str = get_param("repeat");
    if (!repeat_str.empty() && !parse_bool_flag(repeat_str, &req.repeat)) {
      MacKeyCommandReply err;
      err.request_id = req.request_id;
      err.action = req.action;
      err.frame_index = frame_index;
      err.status = invalid("invalid repeat flag: " + repeat_str);
      err.json_payload = format_key_reply_json(err);
      return MacControlMessage{"control.key.reply", err.json_payload};
    }
    const std::string hold_str = get_param("hold_frames", "frames");
    if (!hold_str.empty()) {
      std::uint64_t hold_val = 0;
      if (!parse_u64(hold_str, &hold_val) || hold_val > 600u) {
        MacKeyCommandReply err;
        err.request_id = req.request_id;
        err.action = req.action;
        err.frame_index = frame_index;
        err.status = invalid("invalid hold_frames value (expected 0..600): " + hold_str);
        err.json_payload = format_key_reply_json(err);
        return MacControlMessage{"control.key.reply", err.json_payload};
      }
      req.hold_frames = static_cast<std::uint32_t>(hold_val);
    }
    const std::string mod_str = get_param("modifiers");
    if (!mod_str.empty()) {
      std::uint64_t mod_val = 0;
      if (!parse_u64(mod_str, &mod_val)) {
        MacKeyCommandReply err;
        err.request_id = req.request_id;
        err.action = req.action;
        err.frame_index = frame_index;
        err.status = invalid("invalid modifiers value: " + mod_str);
        err.json_payload = format_key_reply_json(err);
        return MacControlMessage{"control.key.reply", err.json_payload};
      }
      req.modifiers = static_cast<std::uint32_t>(mod_val);
    }
    const std::string gen_str = get_param("generation", "binding_generation");
    if (!gen_str.empty() && !parse_u64(gen_str, &req.expected_generation)) {
      MacKeyCommandReply err;
      err.request_id = req.request_id;
      err.action = req.action;
      err.frame_index = frame_index;
      err.status = invalid("invalid generation value: " + gen_str);
      err.json_payload = format_key_reply_json(err);
      return MacControlMessage{"control.key.reply", err.json_payload};
    }

    const MacKeyCommandReply reply = send_key(req, frame_index, defer_tap_release);
    return MacControlMessage{"control.key.reply", reply.json_payload};
  }

  if (message.topic == "control.text_send") {
    const std::string request_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      return MacControlMessage{
          "control.text_send.reply",
          format_auto_key_reply_json(request_id, parsed, false, 0, false, false, 0)};
    }
    std::string normalized;
    std::string error;
    if (!normalize_auto_key_text(get_param("text"), &normalized, &error)) {
      const Status invalid_text = invalid(error);
      return MacControlMessage{
          "control.text_send.reply",
          format_auto_key_reply_json(request_id, invalid_text, false, 0,
                                     false, false, 0)};
    }
    const Status sent = vm_control_->vm_auto_key_send(normalized);
    return MacControlMessage{
        "control.text_send.reply",
        format_auto_key_reply_json(request_id, sent, sent.ok(), normalized.size(),
                                   false, false, 0)};
  }

  if (message.topic == "control.text_stop") {
    const std::string request_id = get_param("request_id", "id");
    const Status stopped = parsed.ok() ? vm_control_->vm_auto_key_stop() : parsed;
    bool running = false;
    std::uint32_t pending_events = 0;
    const Status queried = stopped.ok()
                               ? vm_control_->vm_auto_key_status(&running, &pending_events)
                               : stopped;
    return MacControlMessage{
        "control.text_stop.reply",
        format_auto_key_reply_json(request_id, stopped, false, 0, queried.ok(),
                                   running, pending_events)};
  }

  if (message.topic == "control.text_status") {
    const std::string request_id = get_param("request_id", "id");
    bool running = false;
    std::uint32_t pending_events = 0;
    const Status queried = parsed.ok()
                              ? vm_control_->vm_auto_key_status(&running, &pending_events)
                              : parsed;
    return MacControlMessage{
        "control.text_status.reply",
        format_auto_key_reply_json(request_id, queried, false, 0, queried.ok(),
                                   running, pending_events)};
  }

  if (message.topic == "control.joystick" || message.topic == "joystick.inject") {
    // TEM-0291: the injection of a pad event.
    //
    // The parameters mirror the normalized joypad event of the input layer
    // (src/../platform/mac/osd_input.hpp, MacJoystickEvent): the device
    // index, the connection state, the two axes and the buttons.
    //
    // TEM-0233: the "direction" parameter names the directions of the pad
    // ("up", "down", "left", "right", "none") instead of the axes, so the
    // injection of a direction is explicit.
    std::uint32_t device = 0;
    bool connected = true;
    std::int32_t axis_x = 0;
    std::int32_t axis_y = 0;
    std::uint32_t buttons = 0;
    auto read_u32 = [&](const char* name, std::uint32_t* out) -> bool {
      const std::string raw = get_param(name);
      if (raw.empty()) return true;
      std::uint64_t value = 0;
      if (!parse_u64(raw, &value)) return false;
      *out = static_cast<std::uint32_t>(value);
      return true;
    };
    auto read_i32 = [&](const char* name, std::int32_t* out) -> bool {
      const std::string raw = get_param(name);
      if (raw.empty()) return true;
      char* end = nullptr;
      const long long value = std::strtoll(raw.c_str(), &end, 10);
      if (end == nullptr || *end != '\0') return false;
      *out = static_cast<std::int32_t>(value);
      return true;
    };
    bool ok = parsed.ok() && read_u32("device", &device) &&
              read_u32("buttons", &buttons) && read_i32("axis_x", &axis_x) &&
              read_i32("axis_y", &axis_y);
    const std::string connected_raw = get_param("connected");
    if (ok && !connected_raw.empty() && !parse_bool_flag(connected_raw, &connected)) {
      ok = false;
    }
    const std::string direction_raw = get_param("direction");
    if (ok && !direction_raw.empty()) {
      std::int32_t direction_x = 0;
      std::int32_t direction_y = 0;
      if (!parse_joystick_direction(direction_raw, &direction_x, &direction_y)) {
        ok = false;
      } else {
        axis_x = direction_x;
        axis_y = direction_y;
      }
    }
    if (!ok) {
      return MacControlMessage{
          "control.joystick.reply",
          "{\"status\":\"error\",\"detail\":\"invalid joypad injection parameters\"}"};
    }
    const Status injected = inject_joystick(device, connected, axis_x, axis_y, buttons);
    if (!injected.ok()) {
      return MacControlMessage{
          "control.joystick.reply",
          "{\"status\":\"error\",\"detail\":" + json_string(injected.detail) + "}"};
    }
    const std::uint32_t status = input_ != nullptr ? input_->joy_status(static_cast<int>(device)) : 0u;
    std::string payload = "{\"status\":\"ok\",\"device\":" + std::to_string(device) +
                          ",\"buttons\":" + std::to_string(buttons) +
                          ",\"joy_status\":" + std::to_string(status) +
                          ",\"joy_word\":" + std::to_string(status) + "}";
    return MacControlMessage{"control.joystick.reply", payload};
  }

  if (message.topic == "control.mouse" || message.topic == "mouse.inject") {
    // TEM-0233: the injection of a mouse event.
    //
    // The motion is relative (dx, dy) and the buttons are absolute (bit0
    // left, bit1 right, bit2 middle), the convention of the host mouse path
    // of the port.
    std::int32_t dx = 0;
    std::int32_t dy = 0;
    std::uint32_t buttons = 0;
    auto read_u32 = [&](const char* name, std::uint32_t* out) -> bool {
      const std::string raw = get_param(name);
      if (raw.empty()) return true;
      std::uint64_t value = 0;
      if (!parse_u64(raw, &value)) return false;
      *out = static_cast<std::uint32_t>(value);
      return true;
    };
    auto read_i32 = [&](const char* name, std::int32_t* out) -> bool {
      const std::string raw = get_param(name);
      if (raw.empty()) return true;
      char* end = nullptr;
      const long long value = std::strtoll(raw.c_str(), &end, 10);
      if (end == nullptr || *end != '\0') return false;
      *out = static_cast<std::int32_t>(value);
      return true;
    };
    if (!parsed.ok() || !read_u32("buttons", &buttons) ||
        !read_i32("dx", &dx) || !read_i32("dy", &dy)) {
      return MacControlMessage{
          "control.mouse.reply",
          "{\"status\":\"error\",\"detail\":\"invalid mouse injection parameters\"}"};
    }
    const Status injected = inject_mouse(dx, dy, buttons);
    MacVmMouseState state;
    const Status queried = mouse_state(&state);
    if (!injected.ok()) {
      return MacControlMessage{
          "control.mouse.reply",
          format_mouse_reply_json("control.mouse", get_param("request_id", "id"),
                                  injected, state)};
    }
    return MacControlMessage{
        "control.mouse.reply",
        format_mouse_reply_json("control.mouse", get_param("request_id", "id"),
                                queried.ok() ? queried : injected, state)};
  }

  if (message.topic == "control.mouse.state" || message.topic == "mouse.state") {
    // TEM-0233: the state of the mouse of the core (the state the guest
    // reads through the mouse interface of the machine).
    MacVmMouseState state;
    const Status queried = mouse_state(&state);
    return MacControlMessage{
        "control.mouse.state.reply",
        format_mouse_reply_json("control.mouse.state", get_param("request_id", "id"),
                                queried, state)};
  }

  if (message.topic == "control.mouse.toggle" || message.topic == "mouse.toggle") {
    // TEM-0232: toggles or sets mouse enabled state.
    const std::string enabled_raw = get_param("enabled", "state");
    bool has_value = false;
    bool enabled = false;
    if (!enabled_raw.empty()) {
      has_value = true;
      if (enabled_raw == "true" || enabled_raw == "1" || enabled_raw == "on") {
        enabled = true;
      } else if (enabled_raw == "false" || enabled_raw == "0" || enabled_raw == "off") {
        enabled = false;
      } else {
        MacVmMouseState state;
        (void)mouse_state(&state);
        return MacControlMessage{
            "control.mouse.toggle.reply",
            format_mouse_reply_json(
                "control.mouse.toggle", get_param("request_id", "id"),
                Status{Status::InvalidArgument, "invalid enabled parameter"},
                state)};
      }
    }
    Status result;
    if (mouse_toggle_handler_) {
      result = mouse_toggle_handler_(has_value, enabled);
    } else if (input_ != nullptr && input_->initialized()) {
      result = has_value ? (enabled ? input_->enable_mouse() : input_->disable_mouse())
                         : input_->toggle_mouse();
      if (result.ok() && vm_control_ != nullptr) {
        (void)vm_control_->vm_set_mouse_enabled(input_->mouse_enabled());
      }
    } else {
      result = Status{Status::Unavailable, "MacInput layer is not initialized"};
    }
    MacVmMouseState state;
    const Status queried = mouse_state(&state);
    return MacControlMessage{
        "control.mouse.toggle.reply",
        format_mouse_reply_json("control.mouse.toggle", get_param("request_id", "id"),
                                result.ok() ? queried : result, state)};
  }

  if (message.topic == "control.mouse.capture" || message.topic == "mouse.capture") {
    // TEM-0232: starts, releases, or toggles mouse capture.
    const std::string captured_raw = get_param("captured", "action");
    bool has_value = false;
    bool captured = false;
    if (!captured_raw.empty()) {
      if (captured_raw == "true" || captured_raw == "1" || captured_raw == "start" ||
          captured_raw == "on") {
        has_value = true;
        captured = true;
      } else if (captured_raw == "false" || captured_raw == "0" ||
                 captured_raw == "release" || captured_raw == "off" ||
                 captured_raw == "stop") {
        has_value = true;
        captured = false;
      } else if (captured_raw == "toggle") {
        has_value = false;
      } else {
        MacVmMouseState state;
        (void)mouse_state(&state);
        return MacControlMessage{
            "control.mouse.capture.reply",
            format_mouse_reply_json(
                "control.mouse.capture", get_param("request_id", "id"),
                Status{Status::InvalidArgument, "invalid captured/action parameter"},
                state)};
      }
    }
    Status result;
    if (mouse_capture_handler_) {
      result = mouse_capture_handler_(has_value, captured);
    } else if (input_ != nullptr && input_->initialized()) {
      const bool target = has_value ? captured : !input_->mouse_captured();
      result = input_->set_mouse_captured(target);
    } else {
      result = Status{Status::Unavailable, "MacInput layer is not initialized"};
    }
    MacVmMouseState state;
    const Status queried = mouse_state(&state);
    return MacControlMessage{
        "control.mouse.capture.reply",
        format_mouse_reply_json("control.mouse.capture", get_param("request_id", "id"),
                                result.ok() ? queried : result, state)};
  }

  if (message.topic == "control.psg.port" || message.topic == "psg.port.state") {
    // TEM-0233: the state of the two I/O ports of the PSG (the direction,
    // the input value and the output value of every port).
    std::vector<MacVmPsgPortState> ports;
    const Status queried = psg_port_state(&ports);
    return MacControlMessage{
        "control.psg.port.reply",
        format_psg_port_reply_json("control.psg.port", get_param("request_id", "id"),
                                    queried, ports)};
  }

  if (message.topic == "control.reset" || message.topic == "vm.reset") {
    MacResetCommandRequest req;
    req.request_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      MacResetCommandReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = parsed;
      err.json_payload = format_reset_reply_json(err);
      return MacControlMessage{"control.reset.reply", err.json_payload};
    }
    const std::string kind_str = get_param("kind", "mode");
    const auto parsed_kind = parse_reset_kind(kind_str);
    if (!parsed_kind.has_value()) {
      MacResetCommandReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = invalid("unsupported reset kind (expected hard or special): " + kind_str);
      err.json_payload = format_reset_reply_json(err);
      return MacControlMessage{"control.reset.reply", err.json_payload};
    }
    req.kind = *parsed_kind;
    const MacResetCommandReply reply = reset_vm(req, frame_index);
    return MacControlMessage{"control.reset.reply", reply.json_payload};
  }

  return MacControlMessage{
      "control.error",
      "{\"protocol_version\":1,\"status\":\"error\",\"error\":{\"code\":\"Unsupported\","
      "\"detail\":\"unknown control topic: " + json_escape(message.topic) + "\"}}"};
}

void MacControlController::on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) {
  process_scheduled_releases(frame.index);
  // TEM-0291: the joystick to key conversion follows the state of the pad,
  // so the input layer is updated every frame while the conversion is on.
  // The update is skipped while the conversion is off, so the behavior of
  // the frames does not change for a machine that does not use it.
  if (input_ != nullptr && input_->initialized() && input_->joy_to_key().enabled) {
    (void)input_->update_input();
  }
  if (inbox == nullptr || inbox->empty()) return;

  std::deque<MacControlMessage> control_messages;
  std::deque<MacControlMessage> passthrough;
  MacControlMessage msg;
  while (inbox->pop(&msg)) {
    if (is_control_topic(msg.topic)) {
      control_messages.push_back(std::move(msg));
    } else {
      passthrough.push_back(std::move(msg));
    }
  }
  while (!passthrough.empty()) {
    inbox->push(std::move(passthrough.front()));
    passthrough.pop_front();
  }

  // Inject control operations at frame start so the VM runs this frame with
  // the injected key/reset state already applied; replies are emitted to
  // outbox at frame end.
  while (!control_messages.empty()) {
    MacControlMessage current = std::move(control_messages.front());
    control_messages.pop_front();
    pending_replies_.push_back(
        dispatch_message(current, frame.index, /*defer_tap_release=*/true));
  }
}

void MacControlController::on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) {
  (void)frame;
  if (pending_replies_.empty()) return;
  while (!pending_replies_.empty()) {
    MacControlMessage reply = std::move(pending_replies_.front());
    pending_replies_.pop_front();
    if (outbox != nullptr) {
      outbox->push(std::move(reply));
    }
  }
}

} // namespace neo::mac
