// Minimal file-spool mailbox of the Windows port (TEM-0420 slice 2).
// See win_mailbox.hpp for the contract.

#include "win_mailbox.hpp"

#include <cctype>
#include <cstdio>
#include <fstream>

namespace neo::win {
namespace {

std::string trim_copy(const std::string& value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
    ++begin;
  }
  std::size_t end = value.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
    --end;
  }
  return value.substr(begin, end - begin);
}

// Finds `"key"` and returns the position just past the `:` that follows it,
// or npos.  Nested objects before the key are not supported; the envelope
// is flat, so a plain search is exact.
std::size_t value_pos(const std::string& json, const std::string& key) {
  const std::string quoted = "\"" + key + "\"";
  std::size_t at = json.find(quoted);
  if (at == std::string::npos) return std::string::npos;
  at = json.find(':', at + quoted.size());
  if (at == std::string::npos) return std::string::npos;
  return at + 1;
}

bool extract_json_string(const std::string& json, const std::string& key,
                         std::string* out) {
  std::size_t at = value_pos(json, key);
  if (at == std::string::npos) return false;
  while (at < json.size() &&
         std::isspace(static_cast<unsigned char>(json[at])) != 0) {
    ++at;
  }
  if (at >= json.size() || json[at] != '"') return false;
  ++at;
  std::string value;
  while (at < json.size()) {
    const char c = json[at++];
    if (c == '"') {
      if (out != nullptr) *out = value;
      return true;
    }
    if (c != '\\' || at >= json.size()) {
      value.push_back(c);
      continue;
    }
    const char e = json[at++];
    switch (e) {
      case '"': value.push_back('"'); break;
      case '\\': value.push_back('\\'); break;
      case '/': value.push_back('/'); break;
      case 'b': value.push_back('\b'); break;
      case 'f': value.push_back('\f'); break;
      case 'n': value.push_back('\n'); break;
      case 'r': value.push_back('\r'); break;
      case 't': value.push_back('\t'); break;
      case 'u': {
        // \uXXXX: the BMP subset the mac serializer emits.  ASCII maps
        // directly; anything else degrades to '?', which only affects
        // human-readable details, never the dispatch keys.
        if (at + 4 > json.size()) return false;
        unsigned code = 0;
        for (int i = 0; i < 4; ++i) {
          const char h = json[at++];
          code <<= 4;
          if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
          else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
          else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
          else return false;
        }
        value.push_back(code < 0x80 ? static_cast<char>(code) : '?');
        break;
      }
      default: value.push_back(e); break;
    }
  }
  return false;
}

bool extract_json_u64(const std::string& json, const std::string& key,
                      std::uint64_t* out) {
  std::size_t at = value_pos(json, key);
  if (at == std::string::npos) return false;
  while (at < json.size() &&
         std::isspace(static_cast<unsigned char>(json[at])) != 0) {
    ++at;
  }
  std::uint64_t value = 0;
  bool any = false;
  while (at < json.size() &&
         std::isdigit(static_cast<unsigned char>(json[at])) != 0) {
    any = true;
    value = value * 10 + static_cast<std::uint64_t>(json[at++] - '0');
  }
  if (!any) return false;
  if (out != nullptr) *out = value;
  return true;
}

bool extract_json_bool(const std::string& json, const std::string& key,
                       bool* out) {
  std::size_t at = value_pos(json, key);
  if (at == std::string::npos) return false;
  while (at < json.size() &&
         std::isspace(static_cast<unsigned char>(json[at])) != 0) {
    ++at;
  }
  if (json.compare(at, 4, "true") == 0) {
    if (out != nullptr) *out = true;
    return true;
  }
  if (json.compare(at, 5, "false") == 0) {
    if (out != nullptr) *out = false;
    return true;
  }
  return false;
}

}  // namespace

const char* mail_status_name(MailStatus code) {
  // TEM-0420 slice6: the wire names are the mac `status_code_name` names
  // verbatim (lowercase snake_case), as win_mailbox.hpp always documented.
  // The pre-slice6 CamelCase spellings ("Ok", "InvalidArgument") broke the
  // TEM-0419 suite's envelope check (`env.status == "ok"` in F2 "send").
  switch (code) {
    case MailStatus::Ok: return "ok";
    case MailStatus::InvalidArgument: return "invalid_argument";
    case MailStatus::Unsupported: return "unsupported";
    case MailStatus::StaleGeneration: return "stale_generation";
    case MailStatus::Unavailable: return "unavailable";
  }
  return "unavailable";
}

MailStatus mail_status_from_name(const std::string& name) {
  if (name == "ok" || name == "Ok") return MailStatus::Ok;
  if (name == "invalid_argument" || name == "InvalidArgument") {
    return MailStatus::InvalidArgument;
  }
  if (name == "unsupported" || name == "Unsupported") {
    return MailStatus::Unsupported;
  }
  if (name == "stale_generation" || name == "StaleGeneration") {
    return MailStatus::StaleGeneration;
  }
  if (name == "unavailable" || name == "Unavailable") {
    return MailStatus::Unavailable;
  }
  return MailStatus::Unavailable;
}

std::string json_escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (unsigned char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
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

std::string serialize_envelope(const MailEnvelope& env) {
  std::string out = "{";
  out += "\"request_id\":\"" + json_escape(env.request_id) + "\",";
  out += "\"command\":\"" + json_escape(env.command) + "\",";
  out += "\"sequence\":" + std::to_string(env.sequence) + ",";
  out += "\"frame_index\":" + std::to_string(env.frame_index) + ",";
  out += "\"virtual_time_us\":" + std::to_string(env.virtual_time_us) + ",";
  out += "\"generation\":" + std::to_string(env.generation) + ",";
  out += std::string("\"is_reply\":") + (env.is_reply ? "true" : "false") + ",";
  out += "\"status\":\"" + std::string(mail_status_name(env.status)) + "\",";
  out += "\"status_detail\":\"" + json_escape(env.status_detail) + "\",";
  out += "\"payload\":\"" + json_escape(env.payload) + "\"";
  out += "}";
  return out;
}

bool parse_envelope(const std::string& json_line, MailEnvelope* out) {
  if (out == nullptr) return false;
  const std::string trimmed = trim_copy(json_line);
  if (trimmed.empty() || trimmed.front() != '{') return false;
  MailEnvelope env;
  (void)extract_json_string(trimmed, "request_id", &env.request_id);
  if (!extract_json_string(trimmed, "command", &env.command) ||
      env.command.empty()) {
    return false;
  }
  (void)extract_json_u64(trimmed, "sequence", &env.sequence);
  (void)extract_json_u64(trimmed, "frame_index", &env.frame_index);
  (void)extract_json_u64(trimmed, "virtual_time_us", &env.virtual_time_us);
  (void)extract_json_u64(trimmed, "generation", &env.generation);
  (void)extract_json_bool(trimmed, "is_reply", &env.is_reply);
  std::string status_str;
  if (extract_json_string(trimmed, "status", &status_str)) {
    env.status = mail_status_from_name(status_str);
  }
  (void)extract_json_string(trimmed, "status_detail", &env.status_detail);
  (void)extract_json_string(trimmed, "payload", &env.payload);
  *out = std::move(env);
  return true;
}

FileSpool::FileSpool(std::string inbox_path, std::string outbox_path)
    : inbox_path_(std::move(inbox_path)),
      outbox_path_(std::move(outbox_path)) {}

bool FileSpool::poll(std::vector<MailEnvelope>* out_messages,
                     std::size_t max_messages, std::string* error) {
  if (out_messages == nullptr) {
    if (error != nullptr) *error = "out_messages is null";
    return false;
  }
  std::ifstream in(inbox_path_, std::ios::binary);
  if (!in.is_open()) return true;  // No client has written commands yet.
  in.seekg(0, std::ios::end);
  const std::streamoff total = in.tellg();
  if (total <= 0 || static_cast<std::uint64_t>(total) <= inbox_read_offset_) {
    return true;
  }
  in.clear();
  in.seekg(static_cast<std::streamoff>(inbox_read_offset_), std::ios::beg);
  std::size_t delivered = 0;
  std::string line;
  while (delivered < max_messages && std::getline(in, line)) {
    const std::streamoff pos = in.tellg();
    if (pos >= 0) {
      inbox_read_offset_ = static_cast<std::uint64_t>(pos);
    } else {
      inbox_read_offset_ = static_cast<std::uint64_t>(total);
    }
    MailEnvelope env;
    if (parse_envelope(line, &env)) {
      out_messages->push_back(std::move(env));
      ++delivered;
    }
  }
  return true;
}

bool FileSpool::send(const MailEnvelope& reply, std::string* error) {
  std::ofstream out(outbox_path_, std::ios::binary | std::ios::app);
  if (!out.is_open()) {
    if (error != nullptr) *error = "failed to open outbox spool: " + outbox_path_;
    return false;
  }
  out << serialize_envelope(reply) << "\n";
  if (!out.good()) {
    if (error != nullptr) *error = "failed to write outbox spool: " + outbox_path_;
    return false;
  }
  return true;
}

}  // namespace neo::win
