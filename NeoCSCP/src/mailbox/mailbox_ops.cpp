#include "neo/mailbox_ops.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <map>
#include <sstream>

namespace neo::mailbox {
namespace {

const char* status_code_name(Status::Code code) {
  switch (code) {
    case Status::Ok:
      return "Ok";
    case Status::InvalidArgument:
      return "InvalidArgument";
    case Status::Unsupported:
      return "Unsupported";
    case Status::StaleGeneration:
      return "StaleGeneration";
    case Status::Backpressure:
      return "Backpressure";
    case Status::OutOfMemory:
      return "OutOfMemory";
    case Status::NoSurface:
      return "NoSurface";
    case Status::DeviceLost:
      return "DeviceLost";
    case Status::UnsupportedFormat:
      return "UnsupportedFormat";
    case Status::Cancelled:
      return "Cancelled";
    case Status::NoRenderableBackend:
      return "NoRenderableBackend";
    case Status::UnsupportedComposition:
      return "UnsupportedComposition";
    case Status::UnsupportedOrientation:
      return "UnsupportedOrientation";
    case Status::Unavailable:
      return "Unavailable";
  }
  return "Unknown";
}

std::string json_escape(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char ch : input) {
    switch (ch) {
      case '\"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20) {
          static const char kHex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(kHex[(ch >> 4) & 0x0f]);
          out.push_back(kHex[ch & 0x0f]);
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

std::string to_lower_ascii(std::string text) {
  for (char& ch : text) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return text;
}

std::string trim_ascii(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

// Parses a JSON string token starting at `pos` (which must point to '\"').
bool parse_json_string(const std::string& text, std::size_t* pos, std::string* out) {
  if (*pos >= text.size() || text[*pos] != '\"') return false;
  ++(*pos);
  std::string result;
  while (*pos < text.size()) {
    const char ch = text[(*pos)++];
    if (ch == '\"') {
      *out = std::move(result);
      return true;
    }
    if (ch == '\\') {
      if (*pos >= text.size()) return false;
      const char esc = text[(*pos)++];
      switch (esc) {
        case '\"':
          result.push_back('\"');
          break;
        case '\\':
          result.push_back('\\');
          break;
        case '/':
          result.push_back('/');
          break;
        case 'b':
          result.push_back('\b');
          break;
        case 'f':
          result.push_back('\f');
          break;
        case 'n':
          result.push_back('\n');
          break;
        case 'r':
          result.push_back('\r');
          break;
        case 't':
          result.push_back('\t');
          break;
        default:
          result.push_back(esc);
          break;
      }
    } else {
      result.push_back(ch);
    }
  }
  return false;
}

// Parses either a flat JSON object (`{"k":"v","n":2}`) or whitespace-separated
// `key=value` pairs (with optional `"..."` quoting for values containing spaces).
std::map<std::string, std::string> parse_payload_fields(const std::string& raw) {
  std::map<std::string, std::string> fields;
  const std::string text = trim_ascii(raw);
  if (text.empty()) return fields;

  if (text.front() == '{') {
    std::size_t pos = 1;
    const auto skip_ws = [&]() {
      while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
        ++pos;
      }
    };
    while (pos < text.size()) {
      skip_ws();
      if (pos >= text.size() || text[pos] == '}') break;
      if (text[pos] == ',') {
        ++pos;
        continue;
      }
      std::string key;
      if (!parse_json_string(text, &pos, &key)) break;
      skip_ws();
      if (pos >= text.size() || text[pos] != ':') break;
      ++pos;
      skip_ws();
      if (pos >= text.size()) break;
      std::string value;
      if (text[pos] == '\"') {
        if (!parse_json_string(text, &pos, &value)) break;
      } else {
        const std::size_t start = pos;
        while (pos < text.size() && text[pos] != ',' && text[pos] != '}') {
          ++pos;
        }
        value = trim_ascii(text.substr(start, pos - start));
      }
      fields[to_lower_ascii(key)] = value;
    }
    return fields;
  }

  // key=value parser with double-quoted value support.
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
      ++pos;
    }
    if (pos >= text.size()) break;
    const std::size_t eq = text.find('=', pos);
    if (eq == std::string::npos) break;
    const std::string key = to_lower_ascii(trim_ascii(text.substr(pos, eq - pos)));
    pos = eq + 1;
    std::string value;
    if (pos < text.size() && text[pos] == '\"') {
      if (!parse_json_string(text, &pos, &value)) {
        value = text.substr(pos);
        pos = text.size();
      }
    } else {
      const std::size_t start = pos;
      while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) == 0) {
        ++pos;
      }
      value = text.substr(start, pos - start);
    }
    if (!key.empty()) {
      fields[key] = value;
    }
  }
  return fields;
}

std::optional<std::string> get_any(const std::map<std::string, std::string>& fields,
                                   std::initializer_list<const char*> keys) {
  for (const char* k : keys) {
    const auto it = fields.find(k);
    if (it != fields.end()) return it->second;
  }
  return std::nullopt;
}

bool parse_int32(const std::string& raw, std::int32_t* out) {
  if (raw.empty() || out == nullptr) return false;
  char* end = nullptr;
  const long val = std::strtol(raw.c_str(), &end, 10);
  if (end == nullptr || *end != '\0') return false;
  if (val < INT32_MIN || val > INT32_MAX) return false;
  *out = static_cast<std::int32_t>(val);
  return true;
}

bool parse_uint32(const std::string& raw, std::uint32_t* out) {
  if (raw.empty() || out == nullptr) return false;
  if (raw.front() == '-') return false;
  char* end = nullptr;
  const unsigned long val = std::strtoul(raw.c_str(), &end, 10);
  if (end == nullptr || *end != '\0') return false;
  if (val > UINT32_MAX) return false;
  *out = static_cast<std::uint32_t>(val);
  return true;
}

bool parse_bool(const std::string& raw, bool* out) {
  if (out == nullptr) return false;
  const std::string lower = to_lower_ascii(trim_ascii(raw));
  if (lower == "1" || lower == "true" || lower == "on" || lower == "yes") {
    *out = true;
    return true;
  }
  if (lower == "0" || lower == "false" || lower == "off" || lower == "no") {
    *out = false;
    return true;
  }
  return false;
}

std::string canonical_menu_topic(const std::string& raw) {
  const std::string t = to_lower_ascii(trim_ascii(raw));
  if (t == "menu.invoke" || t == "menu.click" || t == "menu.command" ||
      t == "control.menu.invoke") {
    return "menu.invoke";
  }
  if (t == "menu.query" || t == "menu.state" || t == "menu.status") {
    return "menu.query";
  }
  return "";
}

std::string canonical_param_topic(const std::string& raw) {
  const std::string t = to_lower_ascii(trim_ascii(raw));
  if (t == "param.get" || t == "config.get" || t == "control.param.get") {
    return "param.get";
  }
  if (t == "param.set" || t == "config.set" || t == "control.param.set") {
    return "param.set";
  }
  if (t == "param.list" || t == "config.list" || t == "control.param.list") {
    return "param.list";
  }
  return "";
}

std::string canonical_media_topic(const std::string& raw) {
  const std::string t = to_lower_ascii(trim_ascii(raw));
  if (t == "media.mount" || t == "media.open" || t == "media.insert" ||
      t == "control.media.mount") {
    return "media.mount";
  }
  if (t == "media.eject" || t == "media.close" || t == "media.unmount" ||
      t == "control.media.eject") {
    return "media.eject";
  }
  if (t == "media.status" || t == "media.query" || t == "media.state") {
    return "media.status";
  }
  if (t == "media.list" || t == "media.slots" || t == "media.recent") {
    return "media.list";
  }
  return "";
}

std::string format_string_array(const std::vector<std::string>& items) {
  std::ostringstream oss;
  oss << "[";
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) oss << ",";
    oss << "\"" << json_escape(items[i]) << "\"";
  }
  oss << "]";
  return oss.str();
}

std::string format_media_slot_reply(const std::string& command,
                                    const std::string& request_id,
                                    const MediaSlotStatus& slot,
                                    std::uint64_t frame_index,
                                    bool include_recent) {
  std::ostringstream oss;
  oss << "{"
      << "\"protocol_version\":1"
      << ",\"command\":\"" << json_escape(command) << "\""
      << ",\"request_id\":\"" << json_escape(request_id) << "\""
      << ",\"status\":\"" << (slot.status.ok() ? "ok" : "error") << "\""
      << ",\"error_code\":\"" << status_code_name(slot.status.code) << "\""
      << ",\"error\":\"" << json_escape(slot.status.detail) << "\""
      << ",\"kind\":\"" << media_kind_canonical_id(slot.kind) << "\""
      << ",\"slot\":" << slot.slot
      << ",\"bank\":" << slot.bank
      << ",\"occupied\":" << (slot.occupied ? "true" : "false")
      << ",\"vm_inserted\":" << (slot.vm_inserted ? "true" : "false")
      << ",\"path\":\"" << json_escape(slot.path) << "\""
      << ",\"label\":\"" << json_escape(slot.label) << "\"";
  if (include_recent) {
    oss << ",\"recent\":" << format_string_array(slot.recent);
  }
  oss << ",\"operation_layer\":\"neo.mailbox.common_ops\""
      << ",\"frame_index\":" << frame_index
      << "}";
  return oss.str();
}

}  // namespace

const char* to_string(ParamValueType type) {
  switch (type) {
    case ParamValueType::Int:
      return "int";
    case ParamValueType::Bool:
      return "bool";
    case ParamValueType::String:
      return "string";
  }
  return "int";
}

std::optional<media::MediaKind> parse_media_kind_token(const std::string& raw) {
  const std::string token = to_lower_ascii(trim_ascii(raw));
  if (token == "floppy" || token == "fd" || token == "fdd" || token == "floppy_disk") {
    return media::MediaKind::Floppy;
  }
  if (token == "hard_disk" || token == "hd" || token == "hdd" || token == "harddisk") {
    return media::MediaKind::HardDisk;
  }
  if (token == "tape" || token == "cmt" || token == "cassette") {
    return media::MediaKind::Tape;
  }
  if (token == "compact_disc" || token == "cd" || token == "cdrom") {
    return media::MediaKind::CompactDisc;
  }
  if (token == "quick_disk" || token == "qd" || token == "quickdisk") {
    return media::MediaKind::QuickDisk;
  }
  if (token == "cartridge" || token == "cart" || token == "rom") {
    return media::MediaKind::Cartridge;
  }
  if (token == "memory_card" || token == "memcard" || token == "binary" || token == "bin") {
    return media::MediaKind::MemoryCard;
  }
  if (token == "laser_disc" || token == "ld" || token == "laserdisc") {
    return media::MediaKind::LaserDisc;
  }
  if (token == "bubble" || token == "bubble_casette") {
    return media::MediaKind::Bubble;
  }
  return std::nullopt;
}

const char* media_kind_canonical_id(media::MediaKind kind) {
  switch (kind) {
    case media::MediaKind::Floppy:
      return "floppy";
    case media::MediaKind::HardDisk:
      return "hard_disk";
    case media::MediaKind::Tape:
      return "tape";
    case media::MediaKind::CompactDisc:
      return "compact_disc";
    case media::MediaKind::QuickDisk:
      return "quick_disk";
    case media::MediaKind::Cartridge:
      return "cartridge";
    case media::MediaKind::MemoryCard:
      return "memory_card";
    case media::MediaKind::LaserDisc:
      return "laser_disc";
    case media::MediaKind::Bubble:
      return "bubble";
  }
  return "floppy";
}

MailboxOpsDispatcher::MailboxOpsDispatcher(IMenuCommandPort* menu_port,
                                           IParameterPort* param_port,
                                           IMediaOpsPort* media_port)
    : menu_port_(menu_port), param_port_(param_port), media_port_(media_port) {}

bool MailboxOpsDispatcher::is_menu_topic(const std::string& topic) {
  return !canonical_menu_topic(topic).empty();
}

bool MailboxOpsDispatcher::is_param_topic(const std::string& topic) {
  return !canonical_param_topic(topic).empty();
}

bool MailboxOpsDispatcher::is_media_topic(const std::string& topic) {
  return !canonical_media_topic(topic).empty();
}

bool MailboxOpsDispatcher::is_supported_topic(const std::string& topic) {
  return is_menu_topic(topic) || is_param_topic(topic) || is_media_topic(topic);
}

MailboxMessage MailboxOpsDispatcher::dispatch(const MailboxMessage& message,
                                              std::uint64_t frame_index) {
  if (is_menu_topic(message.topic)) {
    return dispatch_menu(message.topic, message.payload, frame_index);
  }
  if (is_param_topic(message.topic)) {
    return dispatch_param(message.topic, message.payload, frame_index);
  }
  if (is_media_topic(message.topic)) {
    return dispatch_media(message.topic, message.payload, frame_index);
  }

  std::ostringstream oss;
  oss << "{"
      << "\"protocol_version\":1"
      << ",\"command\":\"" << json_escape(message.topic) << "\""
      << ",\"request_id\":\"\""
      << ",\"status\":\"error\""
      << ",\"error_code\":\"Unsupported\""
      << ",\"error\":\"unsupported mailbox common operation topic\""
      << ",\"operation_layer\":\"neo.mailbox.common_ops\""
      << ",\"frame_index\":" << frame_index
      << "}";
  return MailboxMessage{message.topic + ".reply", oss.str()};
}

MailboxMessage MailboxOpsDispatcher::dispatch_menu(const std::string& topic,
                                                   const std::string& payload,
                                                   std::uint64_t frame_index) {
  const std::string canonical = canonical_menu_topic(topic);
  const auto fields = parse_payload_fields(payload);
  const std::string request_id =
      get_any(fields, {"request_id", "id"}).value_or("");

  MenuInvokeResult res;
  if (menu_port_ == nullptr) {
    res.status = Status{Status::Unavailable, "menu command port is not attached"};
  } else {
    const auto cmd_name_opt = get_any(fields, {"command", "cmd", "menu_command"});
    const auto cmd_id_opt = get_any(fields, {"command_id", "numeric_id", "menu_id"});

    std::int32_t numeric_id = 0;
    bool use_numeric = false;
    std::string cmd_name;

    if (cmd_id_opt.has_value() && !cmd_id_opt->empty()) {
      if (!parse_int32(*cmd_id_opt, &numeric_id)) {
        res.status = Status{Status::InvalidArgument,
                            "invalid numeric command_id: " + *cmd_id_opt};
      } else {
        use_numeric = true;
      }
    } else if (cmd_name_opt.has_value() && !cmd_name_opt->empty()) {
      cmd_name = *cmd_name_opt;
      if (parse_int32(cmd_name, &numeric_id)) {
        use_numeric = true;
      }
    } else {
      res.status = Status{Status::InvalidArgument,
                          "missing required parameter: command or command_id"};
    }

    if (res.status.ok()) {
      ++handled_menu_;
      if (canonical == "menu.invoke") {
        res = use_numeric ? menu_port_->invoke_by_id(numeric_id)
                          : menu_port_->invoke_by_name(cmd_name);
      } else {
        res = use_numeric ? menu_port_->query_by_id(numeric_id)
                          : menu_port_->query_by_name(cmd_name);
      }
    }
  }

  std::ostringstream oss;
  oss << "{"
      << "\"protocol_version\":1"
      << ",\"command\":\"" << canonical << "\""
      << ",\"request_id\":\"" << json_escape(request_id) << "\""
      << ",\"status\":\"" << (res.status.ok() ? "ok" : "error") << "\""
      << ",\"error_code\":\"" << status_code_name(res.status.code) << "\""
      << ",\"error\":\"" << json_escape(res.status.detail) << "\""
      << ",\"menu_command\":\"" << json_escape(res.command) << "\""
      << ",\"menu_id\":" << res.command_id
      << ",\"exists\":" << (res.exists ? "true" : "false")
      << ",\"checked\":" << (res.checked ? "true" : "false")
      << ",\"config_changed\":" << (res.config_changed ? "true" : "false")
      << ",\"operation_layer\":\"neo.mailbox.common_ops\""
      << ",\"frame_index\":" << frame_index
      << "}";
  return MailboxMessage{canonical + ".reply", oss.str()};
}

MailboxMessage MailboxOpsDispatcher::dispatch_param(const std::string& topic,
                                                    const std::string& payload,
                                                    std::uint64_t frame_index) {
  const std::string canonical = canonical_param_topic(topic);
  const auto fields = parse_payload_fields(payload);
  const std::string request_id =
      get_any(fields, {"request_id", "id"}).value_or("");

  if (param_port_ == nullptr) {
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"" << canonical << "\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"error\""
        << ",\"error_code\":\"Unavailable\""
        << ",\"error\":\"parameter port is not attached\""
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{canonical + ".reply", oss.str()};
  }

  ++handled_param_;

  if (canonical == "param.list") {
    const std::string scope_filter =
        to_lower_ascii(get_any(fields, {"scope"}).value_or(""));
    const std::vector<ParamDescriptor> params = param_port_->list_parameters();
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"param.list\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"ok\""
        << ",\"error_code\":\"Ok\""
        << ",\"error\":\"\""
        << ",\"parameters\":[";
    bool first = true;
    for (const ParamDescriptor& desc : params) {
      if (!scope_filter.empty() && to_lower_ascii(desc.scope) != scope_filter) {
        continue;
      }
      if (!first) oss << ",";
      first = false;
      oss << "{"
          << "\"key\":\"" << json_escape(desc.key) << "\""
          << ",\"scope\":\"" << json_escape(desc.scope) << "\""
          << ",\"type\":\"" << to_string(desc.type) << "\""
          << ",\"writable\":" << (desc.writable ? "true" : "false")
          << ",\"persisted\":" << (desc.persisted ? "true" : "false")
          << ",\"description\":\"" << json_escape(desc.description) << "\""
          << "}";
    }
    oss << "]"
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{"param.list.reply", oss.str()};
  }

  const auto key_opt = get_any(fields, {"key", "name", "param"});
  if (!key_opt.has_value() || key_opt->empty()) {
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"" << canonical << "\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"error\""
        << ",\"error_code\":\"InvalidArgument\""
        << ",\"error\":\"missing required parameter: key\""
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{canonical + ".reply", oss.str()};
  }
  const std::string key = *key_opt;

  if (canonical == "param.get") {
    const ParamReadResult res = param_port_->get_parameter(key);
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"param.get\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"" << (res.status.ok() ? "ok" : "error") << "\""
        << ",\"error_code\":\"" << status_code_name(res.status.code) << "\""
        << ",\"error\":\"" << json_escape(res.status.detail) << "\""
        << ",\"key\":\"" << json_escape(res.descriptor.key.empty() ? key : res.descriptor.key) << "\""
        << ",\"scope\":\"" << json_escape(res.descriptor.scope) << "\""
        << ",\"type\":\"" << to_string(res.descriptor.type) << "\""
        << ",\"value\":\"" << json_escape(res.value) << "\""
        << ",\"writable\":" << (res.descriptor.writable ? "true" : "false")
        << ",\"persisted\":" << (res.descriptor.persisted ? "true" : "false")
        << ",\"found\":" << (res.found ? "true" : "false")
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{"param.get.reply", oss.str()};
  }

  // param.set
  const auto val_opt = get_any(fields, {"value", "val"});
  if (!val_opt.has_value()) {
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"param.set\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"error\""
        << ",\"error_code\":\"InvalidArgument\""
        << ",\"error\":\"missing required parameter: value\""
        << ",\"key\":\"" << json_escape(key) << "\""
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{"param.set.reply", oss.str()};
  }

  bool persist = true;
  if (const auto persist_opt = get_any(fields, {"persist"}); persist_opt.has_value()) {
    if (!parse_bool(*persist_opt, &persist)) {
      std::ostringstream oss;
      oss << "{"
          << "\"protocol_version\":1"
          << ",\"command\":\"param.set\""
          << ",\"request_id\":\"" << json_escape(request_id) << "\""
          << ",\"status\":\"error\""
          << ",\"error_code\":\"InvalidArgument\""
          << ",\"error\":\"invalid boolean for persist: " << json_escape(*persist_opt) << "\""
          << ",\"key\":\"" << json_escape(key) << "\""
          << ",\"operation_layer\":\"neo.mailbox.common_ops\""
          << ",\"frame_index\":" << frame_index
          << "}";
      return MailboxMessage{"param.set.reply", oss.str()};
    }
  }

  bool apply = true;
  if (const auto apply_opt = get_any(fields, {"apply"}); apply_opt.has_value()) {
    if (!parse_bool(*apply_opt, &apply)) {
      std::ostringstream oss;
      oss << "{"
          << "\"protocol_version\":1"
          << ",\"command\":\"param.set\""
          << ",\"request_id\":\"" << json_escape(request_id) << "\""
          << ",\"status\":\"error\""
          << ",\"error_code\":\"InvalidArgument\""
          << ",\"error\":\"invalid boolean for apply: " << json_escape(*apply_opt) << "\""
          << ",\"key\":\"" << json_escape(key) << "\""
          << ",\"operation_layer\":\"neo.mailbox.common_ops\""
          << ",\"frame_index\":" << frame_index
          << "}";
      return MailboxMessage{"param.set.reply", oss.str()};
    }
  }

  const ParamWriteResult res =
      param_port_->set_parameter(key, *val_opt, persist, apply);
  std::ostringstream oss;
  oss << "{"
      << "\"protocol_version\":1"
      << ",\"command\":\"param.set\""
      << ",\"request_id\":\"" << json_escape(request_id) << "\""
      << ",\"status\":\"" << (res.status.ok() ? "ok" : "error") << "\""
      << ",\"error_code\":\"" << status_code_name(res.status.code) << "\""
      << ",\"error\":\"" << json_escape(res.status.detail) << "\""
      << ",\"key\":\"" << json_escape(res.descriptor.key.empty() ? key : res.descriptor.key) << "\""
      << ",\"scope\":\"" << json_escape(res.descriptor.scope) << "\""
      << ",\"type\":\"" << to_string(res.descriptor.type) << "\""
      << ",\"value\":\"" << json_escape(res.value) << "\""
      << ",\"writable\":" << (res.descriptor.writable ? "true" : "false")
      << ",\"persisted\":" << (res.persisted ? "true" : "false")
      << ",\"applied\":" << (res.applied ? "true" : "false")
      << ",\"operation_layer\":\"neo.mailbox.common_ops\""
      << ",\"frame_index\":" << frame_index
      << "}";
  return MailboxMessage{"param.set.reply", oss.str()};
}

MailboxMessage MailboxOpsDispatcher::dispatch_media(const std::string& topic,
                                                    const std::string& payload,
                                                    std::uint64_t frame_index) {
  const std::string canonical = canonical_media_topic(topic);
  const auto fields = parse_payload_fields(payload);
  const std::string request_id =
      get_any(fields, {"request_id", "id"}).value_or("");

  if (media_port_ == nullptr) {
    MediaSlotStatus err;
    err.status = Status{Status::Unavailable, "media operations port is not attached"};
    return MailboxMessage{
        canonical + ".reply",
        format_media_slot_reply(canonical, request_id, err, frame_index, false)};
  }

  ++handled_media_;

  if (canonical == "media.list") {
    std::optional<media::MediaKind> kind_filter;
    if (const auto kind_opt = get_any(fields, {"kind", "media", "type"});
        kind_opt.has_value() && !kind_opt->empty()) {
      kind_filter = parse_media_kind_token(*kind_opt);
      if (!kind_filter.has_value()) {
        std::ostringstream oss;
        oss << "{"
            << "\"protocol_version\":1"
            << ",\"command\":\"media.list\""
            << ",\"request_id\":\"" << json_escape(request_id) << "\""
            << ",\"status\":\"error\""
            << ",\"error_code\":\"InvalidArgument\""
            << ",\"error\":\"unknown media kind: " << json_escape(*kind_opt) << "\""
            << ",\"operation_layer\":\"neo.mailbox.common_ops\""
            << ",\"frame_index\":" << frame_index
            << "}";
        return MailboxMessage{"media.list.reply", oss.str()};
      }
    }
    const MediaListResult list = media_port_->list_media(kind_filter);
    std::ostringstream oss;
    oss << "{"
        << "\"protocol_version\":1"
        << ",\"command\":\"media.list\""
        << ",\"request_id\":\"" << json_escape(request_id) << "\""
        << ",\"status\":\"" << (list.status.ok() ? "ok" : "error") << "\""
        << ",\"error_code\":\"" << status_code_name(list.status.code) << "\""
        << ",\"error\":\"" << json_escape(list.status.detail) << "\""
        << ",\"machine_id\":\"" << json_escape(list.machine_id) << "\""
        << ",\"slots\":[";
    for (std::size_t i = 0; i < list.slots.size(); ++i) {
      if (i > 0) oss << ",";
      const MediaSlotStatus& s = list.slots[i];
      oss << "{"
          << "\"kind\":\"" << media_kind_canonical_id(s.kind) << "\""
          << ",\"slot\":" << s.slot
          << ",\"occupied\":" << (s.occupied ? "true" : "false")
          << ",\"vm_inserted\":" << (s.vm_inserted ? "true" : "false")
          << ",\"bank\":" << s.bank
          << ",\"path\":\"" << json_escape(s.path) << "\""
          << ",\"label\":\"" << json_escape(s.label) << "\""
          << ",\"recent\":" << format_string_array(s.recent)
          << "}";
    }
    oss << "]"
        << ",\"operation_layer\":\"neo.mailbox.common_ops\""
        << ",\"frame_index\":" << frame_index
        << "}";
    return MailboxMessage{"media.list.reply", oss.str()};
  }

  // Parse kind (default Floppy if omitted for convenience, error if invalid token)
  media::MediaKind kind = media::MediaKind::Floppy;
  if (const auto kind_opt = get_any(fields, {"kind", "media", "type"});
      kind_opt.has_value() && !kind_opt->empty()) {
    const auto parsed = parse_media_kind_token(*kind_opt);
    if (!parsed.has_value()) {
      MediaSlotStatus err;
      err.status = Status{Status::InvalidArgument, "unknown media kind: " + *kind_opt};
      return MailboxMessage{
          canonical + ".reply",
          format_media_slot_reply(canonical, request_id, err, frame_index, false)};
    }
    kind = *parsed;
  }

  // Parse slot (default 0)
  std::uint32_t slot = 0;
  if (const auto slot_opt = get_any(fields, {"slot", "drive", "drv", "index"});
      slot_opt.has_value() && !slot_opt->empty()) {
    if (!parse_uint32(*slot_opt, &slot)) {
      MediaSlotStatus err;
      err.kind = kind;
      err.status = Status{Status::InvalidArgument, "invalid media slot: " + *slot_opt};
      return MailboxMessage{
          canonical + ".reply",
          format_media_slot_reply(canonical, request_id, err, frame_index, false)};
    }
  }

  if (canonical == "media.mount") {
    const auto path_opt = get_any(fields, {"path", "file"});
    if (!path_opt.has_value() || path_opt->empty()) {
      MediaSlotStatus err;
      err.kind = kind;
      err.slot = slot;
      err.status = Status{Status::InvalidArgument, "missing required parameter: path"};
      return MailboxMessage{
          "media.mount.reply",
          format_media_slot_reply(canonical, request_id, err, frame_index, false)};
    }
    std::uint32_t bank = 0;
    if (const auto bank_opt = get_any(fields, {"bank"});
        bank_opt.has_value() && !bank_opt->empty()) {
      if (!parse_uint32(*bank_opt, &bank)) {
        MediaSlotStatus err;
        err.kind = kind;
        err.slot = slot;
        err.status = Status{Status::InvalidArgument, "invalid media bank: " + *bank_opt};
        return MailboxMessage{
            "media.mount.reply",
            format_media_slot_reply(canonical, request_id, err, frame_index, false)};
      }
    }
    const MediaSlotStatus res = media_port_->mount_media(kind, slot, *path_opt, bank);
    return MailboxMessage{
        "media.mount.reply",
        format_media_slot_reply(canonical, request_id, res, frame_index, false)};
  }

  if (canonical == "media.eject") {
    const MediaSlotStatus res = media_port_->eject_media(kind, slot);
    return MailboxMessage{
        "media.eject.reply",
        format_media_slot_reply(canonical, request_id, res, frame_index, false)};
  }

  // media.status
  const MediaSlotStatus res = media_port_->query_media(kind, slot);
  return MailboxMessage{
      "media.status.reply",
      format_media_slot_reply(canonical, request_id, res, frame_index, true)};
}

}  // namespace neo::mailbox
