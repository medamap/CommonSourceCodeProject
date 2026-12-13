#include "mac_cp_base.hpp"
#include "mac_debugger_reference.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <limits>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace neo::mac {
namespace {

std::string json_escape(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char ch : input) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (ch < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

const char* status_code_name(Status::Code code) {
  switch (code) {
    case Status::Ok: return "ok";
    case Status::InvalidArgument: return "invalid_argument";
    case Status::Unsupported: return "unsupported";
    case Status::StaleGeneration: return "stale_generation";
    case Status::Backpressure: return "backpressure";
    case Status::OutOfMemory: return "out_of_memory";
    case Status::NoSurface: return "no_surface";
    case Status::DeviceLost: return "device_lost";
    case Status::UnsupportedFormat: return "unsupported_format";
    case Status::Cancelled: return "cancelled";
    case Status::NoRenderableBackend: return "no_renderable_backend";
    case Status::UnsupportedComposition: return "unsupported_composition";
    case Status::UnsupportedOrientation: return "unsupported_orientation";
    case Status::Unavailable: return "unavailable";
  }
  return "unavailable";
}

Status::Code parse_status_code(const std::string& name) {
  if (name == "ok") return Status::Ok;
  if (name == "invalid_argument") return Status::InvalidArgument;
  if (name == "unsupported") return Status::Unsupported;
  if (name == "stale_generation") return Status::StaleGeneration;
  if (name == "backpressure") return Status::Backpressure;
  if (name == "out_of_memory") return Status::OutOfMemory;
  if (name == "no_surface") return Status::NoSurface;
  if (name == "device_lost") return Status::DeviceLost;
  if (name == "unsupported_format") return Status::UnsupportedFormat;
  if (name == "cancelled") return Status::Cancelled;
  if (name == "no_renderable_backend") return Status::NoRenderableBackend;
  if (name == "unsupported_composition") return Status::UnsupportedComposition;
  if (name == "unsupported_orientation") return Status::UnsupportedOrientation;
  return Status::Unavailable;
}

std::string trim_copy(const std::string& s) {
  std::size_t start = 0;
  while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
  std::size_t end = s.size();
  while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(start, end - start);
}

std::string lower_copy(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    out.push_back(static_cast<char>(std::tolower(c)));
  }
  return out;
}

// Extracts a string field `"key":"value"` from a flat JSON object.
bool extract_json_string(const std::string& json, const std::string& key, std::string* out) {
  const std::string needle = "\"" + key + "\"";
  const std::size_t pos = json.find(needle);
  if (pos == std::string::npos) return false;
  std::size_t i = pos + needle.size();
  while (i < json.size() && (json[i] == ' ' || json[i] == ':' || json[i] == '\t')) ++i;
  if (i >= json.size() || json[i] != '"') return false;
  ++i;
  std::string result;
  while (i < json.size()) {
    const char c = json[i++];
    if (c == '\\' && i < json.size()) {
      const char esc = json[i++];
      switch (esc) {
        case '"': result.push_back('"'); break;
        case '\\': result.push_back('\\'); break;
        case 'n': result.push_back('\n'); break;
        case 'r': result.push_back('\r'); break;
        case 't': result.push_back('\t'); break;
        default: result.push_back(esc); break;
      }
    } else if (c == '"') {
      *out = result;
      return true;
    } else {
      result.push_back(c);
    }
  }
  return false;
}

// Extracts an unsigned integer field `"key":123` from a flat JSON object.
bool extract_json_u64(const std::string& json, const std::string& key, std::uint64_t* out) {
  const std::string needle = "\"" + key + "\"";
  const std::size_t pos = json.find(needle);
  if (pos == std::string::npos) return false;
  std::size_t i = pos + needle.size();
  while (i < json.size() && (json[i] == ' ' || json[i] == ':' || json[i] == '\t')) ++i;
  if (i >= json.size() || !std::isdigit(static_cast<unsigned char>(json[i]))) return false;
  std::uint64_t val = 0;
  while (i < json.size() && std::isdigit(static_cast<unsigned char>(json[i]))) {
    val = val * 10u + static_cast<std::uint64_t>(json[i] - '0');
    ++i;
  }
  *out = val;
  return true;
}

bool extract_json_bool(const std::string& json, const std::string& key, bool* out) {
  const std::string needle = "\"" + key + "\"";
  const std::size_t pos = json.find(needle);
  if (pos == std::string::npos) return false;
  std::size_t i = pos + needle.size();
  while (i < json.size() && (json[i] == ' ' || json[i] == ':' || json[i] == '\t')) ++i;
  if (json.compare(i, 4, "true") == 0) {
    *out = true;
    return true;
  }
  if (json.compare(i, 5, "false") == 0) {
    *out = false;
    return true;
  }
  return false;
}

// Parses simple `key=value` pairs or flat JSON fields from a command payload.
std::map<std::string, std::string> parse_kv_payload(const std::string& payload) {
  std::map<std::string, std::string> kv;
  const std::string trimmed = trim_copy(payload);
  if (trimmed.empty()) return kv;
  if (trimmed.front() == '{') {
    for (const char* k : {"request_id", "offset", "length", "stem", "address", "id", "frames",
                          "expected_generation", "kind", "mask", "count", "start", "end",
                          "device_key", "check_point", "all", "name", "value", "contents"}) {
      std::string s;
      if (extract_json_string(trimmed, k, &s)) {
        kv[k] = s;
      } else {
        std::uint64_t u = 0;
        if (extract_json_u64(trimmed, k, &u)) {
          kv[k] = std::to_string(u);
        } else {
          bool b = false;
          if (extract_json_bool(trimmed, k, &b)) kv[k] = b ? "true" : "false";
        }
      }
    }
    return kv;
  }
  std::size_t pos = 0;
  while (pos < trimmed.size()) {
    std::size_t next = trimmed.find_first_of(";&,\n", pos);
    if (next == std::string::npos) next = trimmed.size();
    const std::string token = trim_copy(trimmed.substr(pos, next - pos));
    const std::size_t eq = token.find('=');
    if (eq != std::string::npos) {
      kv[trim_copy(token.substr(0, eq))] = trim_copy(token.substr(eq + 1));
    }
    pos = next + 1;
  }
  return kv;
}

std::uint64_t parse_u64_or(const std::map<std::string, std::string>& kv,
                           const std::string& key,
                           std::uint64_t fallback) {
  const auto it = kv.find(key);
  if (it == kv.end() || it->second.empty()) return fallback;
  char* endp = nullptr;
  const unsigned long long val = std::strtoull(it->second.c_str(), &endp, 0);
  if (endp == it->second.c_str()) return fallback;
  return static_cast<std::uint64_t>(val);
}

bool ensure_directory(const std::string& dir) {
  if (dir.empty()) return false;
  struct stat st{};
  if (::stat(dir.c_str(), &st) == 0) {
    return S_ISDIR(st.st_mode);
  }
  return ::mkdir(dir.c_str(), 0755) == 0;
}

std::string sanitize_stem(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (std::isalnum(c) || c == '_' || c == '-' || c == '.') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('_');
    }
  }
  if (out.empty()) out = "dump";
  return out;
}

std::string join_child_path(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
  const char sep = '/';
  if (dir.back() == sep) return dir + name;
  std::string out = dir;
  out.push_back(sep);
  out += name;
  return out;
}

std::string resolve_target_key_for_dump(const IMacVmMemory* vm_memory,
                                        const std::string& requested) {
  if (vm_memory == nullptr) return requested;
  const std::vector<MacVmMemoryTarget> targets = vm_memory->list_memory_targets();
  const std::string want = lower_copy(requested);
  for (const auto& t : targets) {
    if (lower_copy(t.key) == want) return t.key;
  }
  for (const auto& t : targets) {
    const std::string k = lower_copy(t.key);
    const std::string n = lower_copy(t.device_name);
    if (k.find(want) != std::string::npos || n.find(want) != std::string::npos) {
      return t.key;
    }
    if (want == "opm" && (k.find("ym2151") != std::string::npos || n.find("ym2151") != std::string::npos)) {
      return t.key;
    }
    if (want == "psg" && (k.find("ay_3_891") != std::string::npos || n.find("ay-3-891") != std::string::npos)) {
      return t.key;
    }
    if (want == "crtc" && (k.find("hd46505") != std::string::npos || n.find("hd46505") != std::string::npos)) {
      return t.key;
    }
    if (want == "regs" && t.is_cpu) {
      return t.key;
    }
  }
  return requested;
}

// TEM-0204 deliberately keeps the small YAML grammar here.  Alert files are
// app-owned contracts, not arbitrary YAML documents: accepting only scalar
// fields makes validation deterministic and lets us reject malformed input
// without ever losing the pending alert.
std::string yaml_quote(const std::string& value) {
  std::string out = "\"";
  for (char c : value) {
    if (c == '\\' || c == '\"') out.push_back('\\');
    if (c == '\n') out += "\\n"; else out.push_back(c);
  }
  return out + "\"";
}

std::string yaml_unquote(std::string value) {
  value = trim_copy(value);
  if (value.size() >= 2 && value.front() == '\"' && value.back() == '\"') {
    value = value.substr(1, value.size() - 2);
    std::string out;
    bool escaped = false;
    for (char c : value) {
      if (escaped) { out.push_back(c == 'n' ? '\n' : c); escaped = false; }
      else if (c == '\\') escaped = true;
      else out.push_back(c);
    }
    return out;
  }
  return value;
}

std::map<std::string, std::string> read_yaml_scalars(const std::filesystem::path& path) {
  std::map<std::string, std::string> fields;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == ' ' || line[0] == '-' || line[0] == '#') continue;
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    fields[trim_copy(line.substr(0, colon))] = yaml_unquote(line.substr(colon + 1));
  }
  return fields;
}

bool atomic_write_file(const std::filesystem::path& path, const std::string& body) {
  const std::filesystem::path temp = path.parent_path() /
      ("." + path.filename().string() + ".tmp." + std::to_string(::getpid()) + "." +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out << body;
    out.flush();
    if (!out.good()) { std::error_code ignored; std::filesystem::remove(temp, ignored); return false; }
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (ec) { std::filesystem::remove(temp, ec); return false; }
  return true;
}

bool is_alert_filename(const std::string& name) {
  return name.size() == 24 && name.compare(0, 6, "alert_") == 0 &&
      name.compare(19, 5, ".yaml") == 0 &&
      std::all_of(name.begin() + 6, name.begin() + 19,
                  [](char c) { return c >= '0' && c <= '9'; });
}

std::string sequence_from_alert_name(const std::string& name) { return name.substr(6, 13); }

std::uint64_t unix_ms() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count());
}

void append_lifecycle_outbox(const std::filesystem::path& outbox, const std::string& event,
                             const std::string& detail) {
  std::ofstream out(outbox / "replies.jsonl", std::ios::app);
  if (out.is_open()) out << "{\"event\":\"" << json_escape(event)
                         << "\",\"detail\":\"" << json_escape(detail) << "\"}\n";
}

} // namespace

// ---------------------------------------------------------------------------
// Envelope JSON serialization
// ---------------------------------------------------------------------------

std::string serialize_control_envelope_json(const MacControlEnvelope& env) {
  std::ostringstream oss;
  oss << "{"
      << "\"request_id\":\"" << json_escape(env.request_id) << "\","
      << "\"command\":\"" << json_escape(env.command) << "\","
      << "\"sequence\":" << env.sequence << ","
      << "\"frame_index\":" << env.frame_index << ","
      << "\"virtual_time_us\":" << env.virtual_time_us << ","
      << "\"generation\":" << env.generation << ","
      << "\"is_reply\":" << (env.is_reply ? "true" : "false") << ","
      << "\"status\":\"" << status_code_name(env.status_code) << "\","
      << "\"status_detail\":\"" << json_escape(env.status_detail) << "\","
      << "\"payload\":\"" << json_escape(env.payload) << "\""
      << "}";
  return oss.str();
}

bool parse_control_envelope_json(const std::string& json_line, MacControlEnvelope* out) {
  if (out == nullptr) return false;
  const std::string trimmed = trim_copy(json_line);
  if (trimmed.empty() || trimmed.front() != '{') return false;
  MacControlEnvelope env;
  (void)extract_json_string(trimmed, "request_id", &env.request_id);
  if (!extract_json_string(trimmed, "command", &env.command) || env.command.empty()) {
    return false;
  }
  (void)extract_json_u64(trimmed, "sequence", &env.sequence);
  (void)extract_json_u64(trimmed, "frame_index", &env.frame_index);
  (void)extract_json_u64(trimmed, "virtual_time_us", &env.virtual_time_us);
  (void)extract_json_u64(trimmed, "generation", &env.generation);
  (void)extract_json_bool(trimmed, "is_reply", &env.is_reply);
  std::string status_str;
  if (extract_json_string(trimmed, "status", &status_str)) {
    env.status_code = parse_status_code(status_str);
  }
  (void)extract_json_string(trimmed, "status_detail", &env.status_detail);
  (void)extract_json_string(trimmed, "payload", &env.payload);
  *out = std::move(env);
  return true;
}

// ---------------------------------------------------------------------------
// MacInMemoryControlTransport
// ---------------------------------------------------------------------------

Status MacInMemoryControlTransport::poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                                               std::size_t max_messages) {
  if (out_messages == nullptr) {
    return {Status::InvalidArgument, "out_messages is null"};
  }
  std::size_t delivered = 0;
  std::deque<DelayedEntry> remaining;
  while (!inbox_.empty()) {
    DelayedEntry entry = std::move(inbox_.front());
    inbox_.pop_front();
    if (entry.remaining_polls > 0) {
      --entry.remaining_polls;
      remaining.push_back(std::move(entry));
      continue;
    }
    if (delivered < max_messages) {
      out_messages->push_back(std::move(entry.envelope));
      ++delivered;
    } else {
      remaining.push_back(std::move(entry));
    }
  }
  inbox_ = std::move(remaining);
  return Status{};
}

Status MacInMemoryControlTransport::send_outbox(const MacControlEnvelope& reply) {
  outbox_.push_back(reply);
  return Status{};
}

Status MacInMemoryControlTransport::submit_command(MacControlEnvelope command,
                                                   std::uint32_t delay_polls) {
  if (command.command.empty()) {
    return {Status::InvalidArgument, "command must not be empty"};
  }
  inbox_.push_back(DelayedEntry{std::move(command), delay_polls});
  return Status{};
}

bool MacInMemoryControlTransport::pop_reply(MacControlEnvelope* out_reply) {
  if (out_reply == nullptr || outbox_.empty()) return false;
  *out_reply = std::move(outbox_.front());
  outbox_.pop_front();
  return true;
}

void MacInMemoryControlTransport::clear() {
  inbox_.clear();
  outbox_.clear();
}

// ---------------------------------------------------------------------------
// MacFileSpoolControlTransport
// ---------------------------------------------------------------------------

MacFileSpoolControlTransport::MacFileSpoolControlTransport(std::string inbox_path,
                                                           std::string outbox_path)
    : inbox_path_(std::move(inbox_path)), outbox_path_(std::move(outbox_path)) {}

Status MacFileSpoolControlTransport::poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                                                std::size_t max_messages) {
  if (out_messages == nullptr) {
    return {Status::InvalidArgument, "out_messages is null"};
  }
  std::ifstream in(inbox_path_, std::ios::binary);
  if (!in.is_open()) {
    // Missing spool file is normal when no client has written commands yet.
    return Status{};
  }
  in.seekg(0, std::ios::end);
  const std::streamoff total = in.tellg();
  if (total <= 0 || static_cast<std::uint64_t>(total) <= inbox_read_offset_) {
    return Status{};
  }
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
    MacControlEnvelope env;
    if (parse_control_envelope_json(line, &env)) {
      out_messages->push_back(std::move(env));
      ++delivered;
    }
  }
  return Status{};
}

Status MacFileSpoolControlTransport::send_outbox(const MacControlEnvelope& reply) {
  std::ofstream out(outbox_path_, std::ios::binary | std::ios::app);
  if (!out.is_open()) {
    return {Status::Unavailable, "failed to open outbox spool: " + outbox_path_};
  }
  out << serialize_control_envelope_json(reply) << "\n";
  if (!out.good()) {
    return {Status::Unavailable, "failed to write outbox spool: " + outbox_path_};
  }
  return Status{};
}

Status MacFileSpoolControlTransport::append_client_command(const MacControlEnvelope& command) {
  if (command.command.empty()) {
    return {Status::InvalidArgument, "command must not be empty"};
  }
  std::ofstream out(inbox_path_, std::ios::binary | std::ios::app);
  if (!out.is_open()) {
    return {Status::Unavailable, "failed to open inbox spool: " + inbox_path_};
  }
  out << serialize_control_envelope_json(command) << "\n";
  if (!out.good()) {
    return {Status::Unavailable, "failed to write inbox spool: " + inbox_path_};
  }
  return Status{};
}

Result<std::vector<MacControlEnvelope>> MacFileSpoolControlTransport::read_client_replies() const {
  std::vector<MacControlEnvelope> replies;
  std::ifstream in(outbox_path_, std::ios::binary);
  if (!in.is_open()) {
    return Result<std::vector<MacControlEnvelope>>{Status{}, std::move(replies)};
  }
  std::string line;
  while (std::getline(in, line)) {
    MacControlEnvelope env;
    if (parse_control_envelope_json(line, &env)) {
      replies.push_back(std::move(env));
    }
  }
  return Result<std::vector<MacControlEnvelope>>{Status{}, std::move(replies)};
}

// ---------------------------------------------------------------------------
// MacAlertGatedFileSpoolControlTransport
// ---------------------------------------------------------------------------

MacAlertGatedFileSpoolControlTransport::MacAlertGatedFileSpoolControlTransport(
    std::string inbox_path, std::string outbox_path, std::string alert_path)
    : spool_(std::move(inbox_path), std::move(outbox_path)),
      alert_path_(std::move(alert_path)) {}

Status MacAlertGatedFileSpoolControlTransport::raise_alert(
    const std::string& kind, const std::string& target, const std::string& question,
    const AlertChoices& choices) {
  if (kind.empty() || target.empty() || question.empty() || choices.empty()) {
    return {Status::InvalidArgument, "alert requires kind, target, question, and choices"};
  }
  const std::filesystem::path alert(alert_path_);
  const std::filesystem::path mailbox = alert.parent_path();
  std::error_code ec;
  std::filesystem::create_directories(alert, ec);
  if (ec) return {Status::Unavailable, "failed to create alert directory: " + ec.message()};
  // Identity is intentionally checked from durable state, not a process-local
  // set.  This is what prevents a restart (or a repeated condition) from
  // turning one unresolved question into a storm of alerts.
  for (std::filesystem::directory_iterator it(alert, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (!it->is_regular_file(ec) || !is_alert_filename(name)) continue;
    const auto fields = read_yaml_scalars(it->path());
    if (fields.find("kind") != fields.end() && fields.find("target") != fields.end() &&
        fields.at("kind") == kind && fields.at("target") == target) {
      append_lifecycle_outbox(mailbox / "outbox", "alert.deduplicated", kind + ":" + target);
      return Status{};
    }
  }
  std::uint64_t stamp = unix_ms();
  std::filesystem::path file;
  do { file = alert / ("alert_" + std::to_string(stamp++) + ".yaml"); } while (std::filesystem::exists(file, ec));
  const std::string id = file.filename().string();
  std::ostringstream yaml;
  yaml << "schema: tem-0204-alert-v1\n"
       << "id: " << yaml_quote(id) << "\n"
       << "kind: " << yaml_quote(kind) << "\n"
       << "target: " << yaml_quote(target) << "\n"
       << "question: " << yaml_quote(question) << "\n"
       << "input_file: " << yaml_quote("input_" + sequence_from_alert_name(id) + ".yaml") << "\n"
       << "answers:\n";
  for (const auto& choice : choices) {
    if (choice.first.empty()) return {Status::InvalidArgument, "alert choice id is empty"};
    yaml << "  - id: " << yaml_quote(choice.first) << "\n"
         << "    description: " << yaml_quote(choice.second) << "\n";
  }
  yaml << "input_format: \"alert_id: " << id << "; answer: one of the answers.id values\"\n";
  if (!atomic_write_file(file, yaml.str())) {
    return {Status::Unavailable, "failed to atomically publish alert"};
  }
  append_lifecycle_outbox(mailbox / "outbox", "alert.published", id);
  return Status{};
}

Status MacAlertGatedFileSpoolControlTransport::service_alert_lifecycle() {
  const std::filesystem::path alert(alert_path_);
  const std::filesystem::path mailbox = alert.parent_path();
  const std::filesystem::path inbox = mailbox / "inbox";
  const std::filesystem::path outcome = mailbox / "outcome";
  const std::filesystem::path outbox = mailbox / "outbox";
  std::error_code ec;
  std::filesystem::create_directories(outcome, ec);
  for (const char* name : {"accepted", "canceled", "rejected", "interrupted", "archive"}) {
    std::filesystem::create_directories(outcome / name, ec);
  }
  if (ec) return {Status::Unavailable, "failed to create alert outcome directories: " + ec.message()};

  std::vector<std::filesystem::path> alerts;
  for (std::filesystem::directory_iterator it(alert, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec) && is_alert_filename(it->path().filename().string())) alerts.push_back(it->path());
  }
  std::sort(alerts.begin(), alerts.end());
  for (const auto& file : alerts) {
    const auto fields = read_yaml_scalars(file);
    const std::string seq = sequence_from_alert_name(file.filename().string());
    const std::string kind = fields.count("kind") ? fields.at("kind") : "";
    const std::string target = fields.count("target") ? fields.at("target") : "";
    const bool active = !alert_condition_ || alert_condition_(kind, target);
    if (!startup_revalidated_ && !active) {
      const std::filesystem::path destination = outcome / "interrupted" / file.filename();
      std::filesystem::rename(file, destination, ec);
      if (!ec) {
        atomic_write_file(outcome / "interrupted" / ("reason_" + seq + ".yaml"),
                          "reason: \"condition no longer active during startup revalidation\"\n");
        append_lifecycle_outbox(outbox, "alert.interrupted", file.filename().string());
      }
      ec.clear();
      continue;
    }
    const std::filesystem::path input = inbox / ("input_" + seq + ".yaml");
    if (!std::filesystem::exists(input, ec)) continue;
    const auto answer_fields = read_yaml_scalars(input);
    const std::string expected_id = fields.count("id") ? fields.at("id") : file.filename().string();
    const std::string answer_id = answer_fields.count("alert_id") ? answer_fields.at("alert_id") : "";
    const std::string answer = answer_fields.count("answer") ? answer_fields.at("answer") : "";
    bool allowed = false;
    std::ifstream alert_in(file);
    std::string line;
    while (std::getline(alert_in, line)) {
      const std::string needle = "- id:";
      const std::size_t pos = line.find(needle);
      if (pos != std::string::npos && yaml_unquote(line.substr(pos + needle.size())) == answer) allowed = true;
    }
    if (answer_id != expected_id || answer.empty() || !allowed) {
      const std::filesystem::path rejected = inbox / ("input_" + seq + ".rejected." + std::to_string(unix_ms()) + ".yaml");
      std::filesystem::rename(input, rejected, ec);
      atomic_write_file(rejected.string() + ".reason", "reason: \"invalid input: alert_id or answer is invalid\"\n");
      append_lifecycle_outbox(outbox, "alert.input_rejected", file.filename().string());
      ec.clear();
      continue;
    }
    const std::string resolved = (answer == "cancel" || answer == "canceled") ? "canceled" :
        (answer == "reject" || answer == "rejected") ? "rejected" : "accepted";
    const std::filesystem::path accept = outbox / ("accept_" + seq + ".yaml");
    const std::string accept_body = "alert_id: " + yaml_quote(expected_id) + "\nanswer: " +
        yaml_quote(answer) + "\noutcome: " + yaml_quote(resolved) + "\n";
    if (!atomic_write_file(accept, accept_body)) return {Status::Unavailable, "failed to atomically write accept"};
    // Each rename is atomic.  `accept` is the durable transaction record, so
    // startup can finish an interrupted pair move without creating a new alert.
    const std::filesystem::path destination = outcome / resolved;
    std::filesystem::rename(input, destination / input.filename(), ec);
    if (ec) return {Status::Unavailable, "failed to move resolved input: " + ec.message()};
    std::filesystem::rename(file, destination / file.filename(), ec);
    if (ec) return {Status::Unavailable, "failed to move resolved alert: " + ec.message()};
    append_lifecycle_outbox(outbox, "alert.resolved", expected_id + ":" + resolved);
    if (alert_resolved_) alert_resolved_(kind, target, resolved, answer);
  }
  startup_revalidated_ = true;

  // mailbox/alert_lifecycle.ini: outcome_max_items=1000 and
  // outcome_max_days=30. Rotation deletes the oldest terminal records; the
  // outbox record remains as the durable audit trail.
  std::size_t max_items = 1000; std::uint64_t max_days = 30;
  std::ifstream ini(mailbox / "alert_lifecycle.ini"); std::string setting;
  while (std::getline(ini, setting)) {
    const std::size_t eq = setting.find('='); if (eq == std::string::npos) continue;
    const std::string key = trim_copy(setting.substr(0, eq)); const std::string value = trim_copy(setting.substr(eq + 1));
    if (key == "outcome_max_items") max_items = static_cast<std::size_t>(std::strtoull(value.c_str(), nullptr, 10));
    else if (key == "outcome_max_days") max_days = std::strtoull(value.c_str(), nullptr, 10);
  }
  std::vector<std::filesystem::directory_entry> completed;
  for (const char* dir : {"accepted", "canceled", "rejected", "interrupted"}) {
    for (std::filesystem::directory_iterator it(outcome / dir, ec), end; !ec && it != end; it.increment(ec))
      if (it->is_regular_file(ec) && it->path().extension() == ".yaml") completed.push_back(*it);
  }
  std::sort(completed.begin(), completed.end(), [](const auto& a, const auto& b) { return a.last_write_time() < b.last_write_time(); });
  const auto now = std::filesystem::file_time_type::clock::now();
  for (std::size_t i = 0; i < completed.size(); ++i) {
    const bool too_many = completed.size() - i > max_items;
    const bool too_old = max_days == 0 || now - completed[i].last_write_time() > std::chrono::hours(24 * max_days);
    if (!too_many && !too_old) continue;
    const std::filesystem::path from = completed[i].path();
    std::filesystem::remove(from, ec);
    if (!ec) append_lifecycle_outbox(outbox, "alert.outcome_rotated", from.filename().string());
    ec.clear();
  }
  return Status{};
}

bool MacAlertGatedFileSpoolControlTransport::alert_present() const {
  std::error_code ec;
  const std::filesystem::directory_iterator end;
  for (std::filesystem::directory_iterator it(alert_path_, ec); !ec && it != end; it.increment(ec)) {
    const std::filesystem::directory_entry& entry = *it;
    if (!entry.is_regular_file(ec)) continue;
    const std::string name = entry.path().filename().string();
    if (name.size() >= 11 && name.compare(0, 6, "alert_") == 0 &&
        name.compare(name.size() - 5, 5, ".yaml") == 0) {
      return true;
    }
  }
  // A directory that cannot be inspected is fail-safe: it must not cause an
  // inbox command to run while an operator's alert may be hidden from us.
  return static_cast<bool>(ec);
}

Status MacAlertGatedFileSpoolControlTransport::record_gate_state(bool blocked) {
  MacControlEnvelope event;
  event.request_id = "mailbox-alert-gate";
  event.command = "mailbox.alert_gate";
  event.is_reply = true;
  event.status_code = Status::Ok;
  event.virtual_time_us = virtual_time_provider_ ? virtual_time_provider_() : 0;
  event.status_detail = blocked ? "inbox blocked by alert_*.yaml" : "inbox resumed";
  event.payload = blocked
      ? "{\"state\":\"blocked\",\"reason\":\"alert_*.yaml present\"}"
      : "{\"state\":\"resumed\",\"reason\":\"no alert_*.yaml present\"}";
  return spool_.send_outbox(event);
}

Status MacAlertGatedFileSpoolControlTransport::poll_inbox(
    std::vector<MacControlEnvelope>* out_messages, std::size_t max_messages) {
  if (out_messages == nullptr) {
    return {Status::InvalidArgument, "out_messages is null"};
  }
  const Status lifecycle = service_alert_lifecycle();
  if (!lifecycle.ok()) return lifecycle;
  const bool blocked = alert_present();
  if (!gate_known_ || blocked != gate_blocked_) {
    const Status recorded = record_gate_state(blocked);
    if (!recorded.ok()) return recorded;
    gate_known_ = true;
    gate_blocked_ = blocked;
  }
  if (blocked) return Status{};
  return spool_.poll_inbox(out_messages, max_messages);
}

Status MacAlertGatedFileSpoolControlTransport::send_outbox(const MacControlEnvelope& reply) {
  return spool_.send_outbox(reply);
}

Status MacAlertGatedFileSpoolControlTransport::flush() { return spool_.flush(); }

// ---------------------------------------------------------------------------
// MacDebuggerCore
// ---------------------------------------------------------------------------

const char* to_string(MacDebugRunState state) {
  switch (state) {
    case MacDebugRunState::Running: return "running";
    case MacDebugRunState::Paused: return "paused";
    case MacDebugRunState::Stepping: return "stepping";
  }
  return "unknown";
}

void MacDebuggerCore::pause() {
  state_ = MacDebugRunState::Paused;
  step_budget_ = 0;
}

void MacDebuggerCore::resume() {
  state_ = MacDebugRunState::Running;
  step_budget_ = 0;
}

void MacDebuggerCore::request_step(std::uint32_t frames) {
  state_ = MacDebugRunState::Stepping;
  step_budget_ = frames == 0 ? 1u : frames;
}

MacDebugBreakpoint MacDebuggerCore::add_breakpoint(std::uint64_t address) {
  MacDebugBreakpoint bp;
  bp.id = next_bp_id_++;
  bp.address = address;
  bp.enabled = true;
  bp.hit_count = 0;
  breakpoints_.push_back(bp);
  return bp;
}

bool MacDebuggerCore::remove_breakpoint(std::uint32_t id) {
  const auto it = std::find_if(breakpoints_.begin(), breakpoints_.end(),
                               [id](const MacDebugBreakpoint& bp) { return bp.id == id; });
  if (it == breakpoints_.end()) return false;
  breakpoints_.erase(it);
  return true;
}

void MacDebuggerCore::on_frame_boundary(std::uint64_t frame_index) {
  last_frame_index_ = frame_index;
  if (state_ == MacDebugRunState::Stepping) {
    if (step_budget_ > 0) {
      --step_budget_;
    }
    if (step_budget_ == 0) {
      state_ = MacDebugRunState::Paused;
    }
  }
}

std::string MacDebuggerCore::status_json() const {
  std::ostringstream oss;
  oss << "{"
      << "\"state\":\"" << to_string(state_) << "\","
      << "\"step_budget\":" << step_budget_ << ","
      << "\"frame_index\":" << last_frame_index_ << ","
      << "\"breakpoint_count\":" << breakpoints_.size()
      << "}";
  return oss.str();
}

std::string MacDebuggerCore::breakpoints_json() const {
  std::ostringstream oss;
  oss << "{\"breakpoints\":[";
  for (std::size_t i = 0; i < breakpoints_.size(); ++i) {
    if (i > 0) oss << ",";
    const auto& bp = breakpoints_[i];
    oss << "{"
        << "\"id\":" << bp.id << ","
        << "\"address\":" << bp.address << ","
        << "\"enabled\":" << (bp.enabled ? "true" : "false") << ","
        << "\"hit_count\":" << bp.hit_count
        << "}";
  }
  oss << "]}";
  return oss.str();
}

// ---------------------------------------------------------------------------
// 9 ForMerge dump commands
// ---------------------------------------------------------------------------

const std::vector<std::string>& mac_control_plane_dump_commands() {
  static const std::vector<std::string> kCommands = {
      "dump.main",
      "dump.vram",
      "dump.cgrom",
      "dump.ipl",
      "dump.pcg",
      "dump.psg",
      "dump.opm",
      "dump.crtc",
      "dump.regs",
  };
  return kCommands;
}

// ---------------------------------------------------------------------------
// MacControlPlane
// ---------------------------------------------------------------------------

Result<std::unique_ptr<MacControlPlane>> MacControlPlane::create(
    IMacVmMemory* vm_memory,
    const MacControlPlaneOptions& options) {
  std::unique_ptr<MacControlPlane> plane(new MacControlPlane(vm_memory, options));
  return Result<std::unique_ptr<MacControlPlane>>{Status{}, std::move(plane)};
}

MacControlPlane::MacControlPlane(IMacVmMemory* vm_memory,
                                 const MacControlPlaneOptions& options)
    : vm_memory_(vm_memory),
      vm_debugger_(dynamic_cast<IMacVmDebugger*>(vm_memory)),
      options_(options),
      transport_(options.transport) {
  if (vm_debugger_ != nullptr) {
    vm_debugger_->set_debugger_wait_service([this]() { process_debugger_wait(); });
  }
  register_builtin_handlers();
}

MacControlPlane::~MacControlPlane() {
  if (vm_debugger_ != nullptr) vm_debugger_->set_debugger_wait_service({});
}

void MacControlPlane::register_builtin_handlers() {
  // 1. Foundation commands: cp.ping, cp.capabilities
  handlers_["cp.ping"] = [this](const MacControlContext& ctx) {
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    std::ostringstream oss;
    oss << "{\"pong\":true,"
        << "\"transport\":\""
        << json_escape(transport_ != nullptr ? transport_->transport_name() : "queue_only")
        << "\","
        << "\"frame_index\":" << ctx.frame.index << ","
        << "\"sequence\":" << ctx.request.sequence << "}";
    reply.payload = oss.str();
    return reply;
  };

  handlers_["cp.capabilities"] = [this](const MacControlContext& ctx) {
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    std::ostringstream oss;
    oss << "{\"transport\":\""
        << json_escape(transport_ != nullptr ? transport_->transport_name() : "queue_only")
        << "\",\"sync_discipline\":\"contract\","
        << "\"debugger_core\":\"control_plane\","
        << "\"commands\":[";
    bool first = true;
    for (const auto& kv : handlers_) {
      if (!first) oss << ",";
      first = false;
      oss << "\"" << json_escape(kv.first) << "\"";
    }
    oss << "]}";
    reply.payload = oss.str();
    return reply;
  };

  // 2. ForMerge apple_old control_plane 9 dump commands (.bin plus JSON sidecar plus SHA-256)
  struct DumpBinding {
    const char* command;
    const char* target;
  };
  static const DumpBinding kDumpBindings[] = {
      {"dump.main", "main"},
      {"dump.vram", "vram"},
      {"dump.cgrom", "cgrom"},
      {"dump.ipl", "ipl"},
      {"dump.pcg", "pcg"},
      {"dump.psg", "psg"},
      {"dump.opm", "opm"},
      {"dump.crtc", "crtc"},
      {"dump.regs", "regs"},
  };
  for (const auto& binding : kDumpBindings) {
    const std::string cmd = binding.command;
    const std::string target = binding.target;
    handlers_[cmd] = [this, cmd, target](const MacControlContext& ctx) {
      const MacDumpArtifactResult res =
          execute_dump_command(cmd, target, ctx.request, ctx.frame);
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id;
      reply.command = cmd;
      reply.sequence = ctx.request.sequence;
      reply.frame_index = ctx.frame.index;
      reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
      reply.is_reply = true;
      reply.status_code = res.status.code;
      reply.status_detail = res.status.detail;
      reply.payload = res.json_payload;
      return reply;
    };
  }

  // 3. Debugger execution core commands (control-plane side; console is a client)
  handlers_["debug.status"] = [this](const MacControlContext& ctx) {
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    reply.payload = debugger_.status_json();
    return reply;
  };

  handlers_["debug.pause"] = [this](const MacControlContext& ctx) {
    debugger_.pause();
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    reply.payload = debugger_.status_json();
    return reply;
  };

  handlers_["debug.resume"] = [this](const MacControlContext& ctx) {
    debugger_.resume();
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    reply.payload = debugger_.status_json();
    return reply;
  };

  handlers_["debug.step"] = [this](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    const std::uint32_t frames = static_cast<std::uint32_t>(parse_u64_or(kv, "frames", 1));
    debugger_.request_step(frames);
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    reply.payload = debugger_.status_json();
    return reply;
  };

  handlers_["debug.break.add"] = [this](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    const std::uint64_t addr = parse_u64_or(kv, "address", 0);
    const MacDebugBreakpoint bp = debugger_.add_breakpoint(addr);
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    std::ostringstream oss;
    oss << "{\"id\":" << bp.id << ",\"address\":" << bp.address << ",\"enabled\":true}";
    reply.payload = oss.str();
    return reply;
  };

  handlers_["debug.break.remove"] = [this](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    const std::uint32_t id = static_cast<std::uint32_t>(parse_u64_or(kv, "id", 0));
    const bool removed = debugger_.remove_breakpoint(id);
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = removed ? Status::Ok : Status::InvalidArgument;
    reply.status_detail = removed ? "" : "breakpoint not found";
    reply.payload = debugger_.breakpoints_json();
    return reply;
  };

  handlers_["debug.break.list"] = [this](const MacControlContext& ctx) {
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.is_reply = true;
    reply.status_code = Status::Ok;
    reply.payload = debugger_.breakpoints_json();
    return reply;
  };

  auto make_debugger_reply = [this](const MacControlContext& ctx,
                                    const Status& status,
                                    const std::string& payload) {
    MacControlEnvelope reply;
    reply.request_id = ctx.request.request_id;
    reply.command = ctx.request.command;
    reply.sequence = ctx.request.sequence;
    reply.frame_index = ctx.frame.index;
    reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
    reply.is_reply = true;
    reply.status_code = status.code;
    reply.status_detail = status.detail;
    reply.payload = payload;
    return reply;
  };
  auto error_payload = [](const Status& status) {
    return std::string("{\"error\":\"") + status_code_name(status.code) +
        "\",\"detail\":\"" + json_escape(status.detail) + "\"}";
  };
  auto parse_u32_field = [](const std::map<std::string, std::string>& kv,
                            const std::string& key, bool required,
                            std::uint32_t* out) -> Status {
    const auto it = kv.find(key);
    if (it == kv.end()) {
      return required ? Status{Status::InvalidArgument, "missing required field: " + key}
                      : Status{};
    }
    if (out == nullptr || it->second.empty() || it->second[0] == '-') {
      return {Status::InvalidArgument, "invalid unsigned 32-bit field: " + key};
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(it->second.c_str(), &end, 0);
    if (end == it->second.c_str() || *end != '\0' ||
        value > std::numeric_limits<std::uint32_t>::max()) {
      return {Status::InvalidArgument, "invalid unsigned 32-bit field: " + key};
    }
    *out = static_cast<std::uint32_t>(value);
    return {};
  };
  auto parse_bool_field = [](const std::map<std::string, std::string>& kv,
                             const std::string& key, bool fallback,
                             bool* out) -> Status {
    const auto it = kv.find(key);
    if (it == kv.end()) {
      if (out != nullptr) *out = fallback;
      return {};
    }
    const std::string value = lower_copy(it->second);
    if (value == "true" || value == "1") {
      if (out != nullptr) *out = true;
      return {};
    }
    if (value == "false" || value == "0") {
      if (out != nullptr) *out = false;
      return {};
    }
    return {Status::InvalidArgument, "invalid boolean field: " + key};
  };
  auto select_debugger_target = [this](const std::map<std::string, std::string>& kv) {
    if (vm_debugger_ == nullptr) {
      return Status{Status::Unavailable, "live VM debugger is unavailable"};
    }
    const auto it = kv.find("device_key");
    if (it == kv.end()) return Status{};
    if (it->second.empty()) {
      return Status{Status::InvalidArgument, "device_key must not be empty"};
    }
    return vm_debugger_->debugger_set_target(it->second);
  };
  auto parse_kind = [](const std::map<std::string, std::string>& kv,
                       MacDebuggerBreakKind* out) -> Status {
    const auto it = kv.find("kind");
    if (it == kv.end() || !parse_mac_debugger_break_kind(it->second, out)) {
      return {Status::InvalidArgument, "kind must be one of bp, rbp, wbp, ibp, obp"};
    }
    return {};
  };

  handlers_["debugger.status"] = [this, make_debugger_reply, error_payload](
      const MacControlContext& ctx) {
    if (vm_debugger_ == nullptr) {
      const Status st{Status::Unavailable, "live VM debugger is unavailable"};
      return make_debugger_reply(ctx, st, error_payload(st));
    }
    MacVmDebuggerStatus state;
    const Status st = vm_debugger_->debugger_status(&state);
    if (!st.ok()) return make_debugger_reply(ctx, st, error_payload(st));
    std::ostringstream out;
    out << "{\"paused\":" << (state.paused ? "true" : "false")
        << ",\"waiting\":" << (state.waiting ? "true" : "false")
        << ",\"going\":" << (state.going ? "true" : "false")
        << ",\"pc\":" << state.pc << ",\"target_key\":\""
        << json_escape(state.target_key) << "\"}";
    return make_debugger_reply(ctx, st, out.str());
  };

  handlers_["debugger.break.set"] = [this, make_debugger_reply, error_payload,
      parse_u32_field, parse_bool_field, select_debugger_target, parse_kind](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    MacDebuggerBreakKind kind{};
    if (st.ok()) st = parse_kind(kv, &kind);
    std::uint32_t address = 0, mask = 0;
    const bool has_mask = kv.find("mask") != kv.end();
    if (st.ok()) st = parse_u32_field(kv, "address", true, &address);
    if (st.ok() && has_mask) st = parse_u32_field(kv, "mask", true, &mask);
    bool check_point = false;
    if (st.ok()) st = parse_bool_field(kv, "check_point", false, &check_point);
    std::uint32_t id = 0;
    if (st.ok()) st = vm_debugger_->debugger_break_set(kind, address, has_mask, mask,
                                                       check_point, &id);
    const std::string payload = st.ok()
        ? std::string("{\"id\":") + std::to_string(id) + ",\"kind\":\"" +
              to_string(kind) + "\",\"address\":" + std::to_string(address) + "}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };

  auto register_break_mutation = [this, make_debugger_reply, error_payload,
      parse_u32_field, parse_bool_field, select_debugger_target, parse_kind](
          const std::string& command, const std::string& action) {
    handlers_[command] = [this, make_debugger_reply, error_payload, parse_u32_field,
        parse_bool_field, select_debugger_target, parse_kind, action](const MacControlContext& ctx) {
      const auto kv = parse_kv_payload(ctx.request.payload);
      Status st = select_debugger_target(kv);
      MacDebuggerBreakKind kind{};
      if (st.ok()) st = parse_kind(kv, &kind);
      bool all = false;
      if (st.ok()) st = parse_bool_field(kv, "all", false, &all);
      const bool has_id = kv.find("id") != kv.end();
      if (st.ok() && all && has_id) {
        st = {Status::InvalidArgument, "provide either id or all=true, not both"};
      }
      if (st.ok() && !all && !has_id) {
        st = {Status::InvalidArgument, "id is required unless all=true"};
      }
      std::uint32_t id = 0;
      if (st.ok() && has_id) st = parse_u32_field(kv, "id", true, &id);
      if (st.ok()) {
        if (action == "clear") st = vm_debugger_->debugger_break_clear(kind, id, all);
        else st = vm_debugger_->debugger_break_enable(kind, id, all, action == "enable");
      }
      std::ostringstream payload;
      payload << "{\"kind\":\"" << to_string(kind) << "\",\"all\":"
              << (all ? "true" : "false") << ",\"id\":" << id << "}";
      return make_debugger_reply(ctx, st, st.ok() ? payload.str() : error_payload(st));
    };
  };
  register_break_mutation("debugger.break.clear", "clear");
  register_break_mutation("debugger.break.enable", "enable");
  register_break_mutation("debugger.break.disable", "disable");

  handlers_["debugger.break.list"] = [this, make_debugger_reply, error_payload,
      select_debugger_target, parse_kind](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    MacDebuggerBreakKind kind{};
    if (st.ok()) st = parse_kind(kv, &kind);
    std::vector<MacVmDebuggerBreakpoint> items;
    if (st.ok()) st = vm_debugger_->debugger_break_list(kind, &items);
    std::ostringstream out;
    out << "{\"kind\":\"" << to_string(kind) << "\",\"breakpoints\":[";
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (i != 0) out << ",";
      const auto& bp = items[i];
      out << "{\"id\":" << bp.id << ",\"address\":" << bp.address
          << ",\"mask\":" << bp.mask << ",\"enabled\":"
          << (bp.enabled ? "true" : "false") << ",\"check_point\":"
          << (bp.check_point ? "true" : "false") << "}";
    }
    out << "]}";
    return make_debugger_reply(ctx, st, st.ok() ? out.str() : error_payload(st));
  };

  auto register_simple_debugger_command = [this, make_debugger_reply, error_payload](
      const std::string& command, const std::string& action) {
    handlers_[command] = [this, make_debugger_reply, error_payload,
        action](const MacControlContext& ctx) {
      Status st{Status::Unavailable, "live VM debugger is unavailable"};
      if (vm_debugger_ != nullptr) {
        if (action == "halt") st = vm_debugger_->debugger_halt();
        else if (action == "resume") st = vm_debugger_->debugger_resume();
        else st = vm_debugger_->debugger_step_over();
      }
      MacVmDebuggerStatus state;
      if (st.ok()) st = vm_debugger_->debugger_status(&state);
      std::ostringstream out;
      out << "{\"action\":\"" << action << "\",\"paused\":"
          << (state.paused ? "true" : "false") << ",\"waiting\":"
          << (state.waiting ? "true" : "false") << ",\"pc\":" << state.pc << "}";
      return make_debugger_reply(ctx, st, st.ok() ? out.str() : error_payload(st));
    };
  };
  register_simple_debugger_command("debugger.halt", "halt");
  register_simple_debugger_command("debugger.resume", "resume");
  register_simple_debugger_command("debugger.step_over", "step_over");

  handlers_["debugger.step"] = [this, make_debugger_reply, error_payload,
      parse_u32_field](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = vm_debugger_ != nullptr
                    ? Status{}
                    : Status{Status::Unavailable, "live VM debugger is unavailable"};
    std::uint32_t count = 1;
    if (st.ok()) st = parse_u32_field(kv, "count", false, &count);
    if (st.ok() && count == 0) st = {Status::InvalidArgument, "count must be greater than zero"};
    if (st.ok()) st = vm_debugger_->debugger_step(count);
    const std::string payload = st.ok()
        ? std::string("{\"count\":") + std::to_string(count) + "}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };

  handlers_["debugger.registers"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    std::string registers;
    if (st.ok()) st = vm_debugger_->debugger_registers(&registers);
    const std::string payload = st.ok()
        ? std::string("{\"registers\":\"") + json_escape(registers) + "\"}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };
  handlers_["debugger.register.read"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    const auto name = kv.find("name");
    if (st.ok() && (name == kv.end() || name->second.empty()))
      st = {Status::InvalidArgument, "name is required"};
    std::string value;
    if (st.ok()) st = vm_debugger_->debugger_register_read(name->second, &value);
    const std::string payload = st.ok()
        ? std::string("{\"name\":\"") + json_escape(name->second) +
              "\",\"value\":\"" + json_escape(value) + "\"}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };
  handlers_["debugger.register.write"] = [this, make_debugger_reply, error_payload,
      parse_u32_field, select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    const auto name = kv.find("name");
    if (st.ok() && (name == kv.end() || name->second.empty()))
      st = {Status::InvalidArgument, "name is required"};
    std::uint32_t value = 0;
    if (st.ok()) st = parse_u32_field(kv, "value", true, &value);
    if (st.ok()) st = vm_debugger_->debugger_register_write(name->second, value);
    const std::string payload = st.ok()
        ? std::string("{\"name\":\"") + json_escape(name->second) +
              "\",\"value\":" + std::to_string(value) + "}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };

  auto instructions_json = [](const std::vector<MacVmDebuggerInstruction>& instructions) {
    std::ostringstream out;
    out << "{\"instructions\":[";
    for (std::size_t i = 0; i < instructions.size(); ++i) {
      if (i != 0) out << ",";
      const auto& ins = instructions[i];
      out << "{\"address\":" << ins.address << ",\"eip\":" << ins.eip
          << ",\"mode\":" << (ins.mode ? "true" : "false")
          << ",\"bytes\":\"" << json_escape(ins.bytes)
          << "\",\"instruction\":\"" << json_escape(ins.instruction)
          << "\",\"symbol\":\"" << json_escape(ins.symbol) << "\"}";
    }
    out << "]}";
    return out.str();
  };
  handlers_["debugger.disasm"] = [this, make_debugger_reply, error_payload,
      parse_u32_field, select_debugger_target, instructions_json](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    std::uint32_t start = 0, end = 0;
    if (st.ok()) st = parse_u32_field(kv, "start", true, &start);
    if (st.ok()) st = parse_u32_field(kv, "end", true, &end);
    if (st.ok() && end < start) st = {Status::InvalidArgument, "end must be >= start"};
    std::vector<MacVmDebuggerInstruction> instructions;
    if (st.ok()) st = vm_debugger_->debugger_disassemble(start, end, &instructions);
    return make_debugger_reply(ctx, st,
        st.ok() ? instructions_json(instructions) : error_payload(st));
  };
  handlers_["debugger.trace"] = [this, make_debugger_reply, error_payload,
      parse_u32_field, select_debugger_target, instructions_json](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    std::uint32_t count = 64;
    if (st.ok()) st = parse_u32_field(kv, "count", false, &count);
    if (st.ok() && count == 0) st = {Status::InvalidArgument, "count must be greater than zero"};
    std::vector<MacVmDebuggerInstruction> instructions;
    if (st.ok()) st = vm_debugger_->debugger_trace(count, &instructions);
    return make_debugger_reply(ctx, st,
        st.ok() ? instructions_json(instructions) : error_payload(st));
  };

  handlers_["debugger.symbols.load"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    const auto contents = kv.find("contents");
    if (st.ok() && contents == kv.end()) st = {Status::InvalidArgument, "contents is required"};
    std::size_t count = 0;
    if (st.ok()) st = vm_debugger_->debugger_symbols_load(contents->second, &count);
    const std::string payload = st.ok()
        ? std::string("{\"loaded\":") + std::to_string(count) + "}"
        : error_payload(st);
    return make_debugger_reply(ctx, st, payload);
  };
  handlers_["debugger.symbols.list"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    std::vector<MacVmDebuggerSymbol> symbols;
    if (st.ok()) st = vm_debugger_->debugger_symbols_list(&symbols);
    std::ostringstream out;
    out << "{\"symbols\":[";
    for (std::size_t i = 0; i < symbols.size(); ++i) {
      if (i != 0) out << ",";
      out << "{\"address\":" << symbols[i].address << ",\"name\":\""
          << json_escape(symbols[i].name) << "\"}";
    }
    out << "]}";
    return make_debugger_reply(ctx, st, st.ok() ? out.str() : error_payload(st));
  };
  handlers_["debugger.symbols.clear"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    if (st.ok()) st = vm_debugger_->debugger_symbols_clear();
    return make_debugger_reply(ctx, st, st.ok() ? "{\"cleared\":true}" : error_payload(st));
  };

  handlers_["debugger.target"] = [this, make_debugger_reply, error_payload,
      select_debugger_target](const MacControlContext& ctx) {
    const auto kv = parse_kv_payload(ctx.request.payload);
    Status st = select_debugger_target(kv);
    std::vector<MacVmDebuggerTarget> targets;
    MacVmDebuggerStatus state;
    if (st.ok()) {
      targets = vm_debugger_->debugger_targets();
      st = vm_debugger_->debugger_status(&state);
    }
    std::ostringstream out;
    out << "{\"selected\":\"" << json_escape(state.target_key) << "\",\"targets\":[";
    for (std::size_t i = 0; i < targets.size(); ++i) {
      if (i != 0) out << ",";
      out << "{\"device_key\":\"" << json_escape(targets[i].key)
          << "\",\"name\":\"" << json_escape(targets[i].name)
          << "\",\"device_id\":" << targets[i].device_id
          << ",\"is_cpu\":" << (targets[i].is_cpu ? "true" : "false") << "}";
    }
    out << "]}";
    return make_debugger_reply(ctx, st, st.ok() ? out.str() : error_payload(st));
  };
}

Status MacControlPlane::register_handler(const std::string& command,
                                         MacControlCommandHandler handler) {
  if (command.empty() || !handler) {
    return {Status::InvalidArgument, "command and handler must be non-empty"};
  }
  handlers_[command] = std::move(handler);
  return Status{};
}

bool MacControlPlane::has_handler(const std::string& command) const {
  return handlers_.find(command) != handlers_.end();
}

std::vector<std::string> MacControlPlane::registered_commands() const {
  std::vector<std::string> out;
  out.reserve(handlers_.size());
  for (const auto& kv : handlers_) {
    out.push_back(kv.first);
  }
  return out;
}

MacDumpArtifactResult MacControlPlane::execute_dump_command(
    const std::string& command,
    const std::string& target_key,
    const MacControlEnvelope& request,
    const MacStepFrame& frame) {
  MacDumpArtifactResult result;
  result.command = command;
  result.target = target_key;
  result.request_id = request.request_id;
  result.sequence = request.sequence;
  result.frame_index = frame.index;

  const auto kv = parse_kv_payload(request.payload);
  result.offset_bytes = parse_u64_or(kv, "offset", 0);
  std::uint64_t length = parse_u64_or(kv, "length", options_.default_dump_length);
  if (length == 0) length = options_.default_dump_length;
  if (length > options_.max_dump_length) length = options_.max_dump_length;

  ByteBuffer data;
  std::string resolved_target = target_key;
  std::string resolved_device;
  if (vm_memory_ != nullptr) {
    const std::string matched_key = resolve_target_key_for_dump(vm_memory_, target_key);
    const MacVmRawReadResult raw =
        vm_memory_->read_raw_memory(matched_key, result.offset_bytes, length);
    if (raw.status.ok() && !raw.data.empty()) {
      data = raw.data;
      resolved_target = raw.resolved_target_key.empty() ? matched_key : raw.resolved_target_key;
      resolved_device = raw.resolved_device_name;
    } else {
      // Fallback to primary "main" space when a specific chip alias is not
      // separately exposed by the raw memory target table, preserving the
      // requested target label in the sidecar.
      const MacVmRawReadResult main_raw =
          vm_memory_->read_raw_memory("main", result.offset_bytes, length);
      if (main_raw.status.ok()) {
        data = main_raw.data;
        resolved_target = main_raw.resolved_target_key.empty() ? "main" : main_raw.resolved_target_key;
        resolved_device = main_raw.resolved_device_name;
      } else {
        result.status = raw.status.ok() ? main_raw.status : raw.status;
      }
    }
  } else {
    result.status = {Status::Unavailable, "no IMacVmMemory backend attached"};
  }

  result.byte_count = data.size();
  result.sha256 = sha256_hex(Bytes{data.data(), data.size()});

  if (result.status.ok() && !options_.artifact_dir.empty() && ensure_directory(options_.artifact_dir)) {
    std::string stem;
    const auto it = kv.find("stem");
    if (it != kv.end() && !it->second.empty()) {
      stem = sanitize_stem(it->second);
    } else {
      stem = sanitize_stem(command + "_" + request.request_id);
    }
    result.bin_path = join_child_path(options_.artifact_dir, stem + ".bin");
    result.sidecar_path = join_child_path(options_.artifact_dir, stem + ".json");

    std::ofstream bin_out(result.bin_path, std::ios::binary | std::ios::trunc);
    if (!bin_out.is_open()) {
      result.status = {Status::Unavailable, "failed to write dump bin: " + result.bin_path};
    } else {
      if (!data.empty()) {
        bin_out.write(reinterpret_cast<const char*>(data.data()),
                      static_cast<std::streamsize>(data.size()));
      }
      bin_out.close();
    }
  }

  std::ostringstream oss;
  oss << "{"
      << "\"command\":\"" << json_escape(result.command) << "\","
      << "\"target\":\"" << json_escape(result.target) << "\","
      << "\"resolved_target\":\"" << json_escape(resolved_target) << "\","
      << "\"resolved_device\":\"" << json_escape(resolved_device) << "\","
      << "\"request_id\":\"" << json_escape(result.request_id) << "\","
      << "\"sequence\":" << result.sequence << ","
      << "\"frame_index\":" << result.frame_index << ","
      << "\"offset_bytes\":" << result.offset_bytes << ","
      << "\"byte_count\":" << result.byte_count << ","
      << "\"sha256\":\"" << result.sha256 << "\","
      << "\"bin_path\":\"" << json_escape(result.bin_path) << "\","
      << "\"sidecar_path\":\"" << json_escape(result.sidecar_path) << "\","
      << "\"status\":\"" << status_code_name(result.status.code) << "\""
      << "}";
  result.json_payload = oss.str();

  if (result.status.ok() && !result.sidecar_path.empty()) {
    std::ofstream json_out(result.sidecar_path, std::ios::binary | std::ios::trunc);
    if (!json_out.is_open()) {
      result.status = {Status::Unavailable, "failed to write dump sidecar: " + result.sidecar_path};
    } else {
      json_out << result.json_payload << "\n";
      json_out.close();
    }
  }

  return result;
}

MacControlEnvelope MacControlPlane::dispatch(const MacControlEnvelope& request,
                                             const MacStepFrame& frame) {
  MacControlEnvelope normalized = request;
  normalized.sequence = next_sequence_++;
  if (normalized.request_id.empty()) {
    normalized.request_id = "req-" + std::to_string(normalized.sequence);
  }
  normalized.frame_index = frame.index;

  ++processed_count_;

  // Contract-level generation check (independent of transport).
  const Generation live_gen = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
  if (normalized.generation != 0 && live_gen != 0 && normalized.generation != live_gen) {
    MacControlEnvelope err;
    err.request_id = normalized.request_id;
    err.command = normalized.command;
    err.sequence = normalized.sequence;
    err.frame_index = frame.index;
    err.generation = live_gen;
    err.is_reply = true;
    err.status_code = Status::StaleGeneration;
    err.status_detail = "expected generation mismatch";
    err.payload = "{\"error\":\"stale_generation\"}";
    return err;
  }

  const auto it = handlers_.find(normalized.command);
  if (it == handlers_.end()) {
    MacControlEnvelope err;
    err.request_id = normalized.request_id;
    err.command = normalized.command;
    err.sequence = normalized.sequence;
    err.frame_index = frame.index;
    err.generation = live_gen;
    err.is_reply = true;
    err.status_code = Status::Unsupported;
    err.status_detail = "unknown control-plane command: " + normalized.command;
    err.payload = "{\"error\":\"unknown_command\",\"command\":\"" +
                  json_escape(normalized.command) + "\"}";
    return err;
  }

  MacControlContext ctx{frame, normalized, options_};
  MacControlEnvelope reply = it->second(ctx);
  reply.is_reply = true;
  reply.request_id = normalized.request_id;
  reply.sequence = normalized.sequence;
  reply.frame_index = frame.index;
  return reply;
}

void MacControlPlane::on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) {
  active_frame_ = frame;
  debugger_.on_frame_boundary(frame.index);

  // 1. Drain inbound commands from the swappable transport (non-blocking).
  if (transport_ != nullptr) {
    std::vector<MacControlEnvelope> polled;
    const Status poll_status =
        transport_->poll_inbox(&polled, options_.max_commands_per_frame);
    if (poll_status.ok()) {
      for (const auto& req : polled) {
        MacControlEnvelope reply = dispatch(req, frame);
        // TEM-0229: a deferred reply is delivered later by its producer.
        if (!reply.is_deferred) pending_replies_.push_back(std::move(reply));
      }
    }
  }

  // 2. Drain handled commands from MacStepper inbox, preserving unhandled
  //    topics in FIFO order for downstream controllers (observe, catalog, etc.).
  if (inbox != nullptr) {
    std::deque<MacControlMessage> passthrough;
    MacControlMessage msg;
    while (inbox->pop(&msg)) {
      if (has_handler(msg.topic)) {
        MacControlEnvelope req;
        req.command = msg.topic;
        req.payload = msg.payload;
        req.request_id = msg.request_id;
        const auto kv = parse_kv_payload(msg.payload);
        const auto rid_it = kv.find("request_id");
        if (rid_it != kv.end()) req.request_id = rid_it->second;
        req.generation = parse_u64_or(kv, "expected_generation", 0);
        MacControlEnvelope reply = dispatch(req, frame);
        if (!reply.is_deferred) pending_replies_.push_back(std::move(reply));
      } else {
        passthrough.push_back(std::move(msg));
      }
    }
    for (auto& keep : passthrough) {
      inbox->push(std::move(keep));
    }
  }
}

void MacControlPlane::process_debugger_wait() {
  if (transport_ == nullptr) return;
  while (!pending_replies_.empty()) {
    MacControlEnvelope reply = std::move(pending_replies_.front());
    pending_replies_.pop_front();
    reply.frame_index = active_frame_.index;
    reply.virtual_time_us = active_frame_.virtual_us;
    ++reply_count_;
    (void)transport_->send_outbox(reply);
  }

  if (vm_debugger_ != nullptr) {
    MacVmDebuggerHit hit;
    if (vm_debugger_->debugger_take_break_hit(&hit)) {
      MacControlEnvelope event;
      event.request_id = "event-" + std::to_string(next_sequence_);
      event.command = "debugger.break_hit";
      event.sequence = next_sequence_++;
      event.frame_index = active_frame_.index;
      event.virtual_time_us = active_frame_.virtual_us;
      event.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
      event.payload = std::string("{\"device_key\":\"") + json_escape(hit.device_key) +
          "\",\"kind\":\"" + to_string(hit.kind) + "\",\"address\":" +
          std::to_string(hit.address) + ",\"pc\":" + std::to_string(hit.pc) + "}";
      (void)transport_->send_outbox(event);
    }
  }

  std::vector<MacControlEnvelope> requests;
  const Status polled = transport_->poll_inbox(&requests, options_.max_commands_per_frame);
  if (polled.ok()) {
    for (const auto& request : requests) {
      MacControlEnvelope reply = dispatch(request, active_frame_);
      if (reply.is_deferred) continue;
      reply.frame_index = active_frame_.index;
      reply.virtual_time_us = active_frame_.virtual_us;
      ++reply_count_;
      (void)transport_->send_outbox(reply);
    }
  }
  (void)transport_->flush();
}

void MacControlPlane::deliver_deferred_reply(MacControlEnvelope reply) {
  reply.is_reply = true;
  reply.is_deferred = false;
  // The reply carries its own sequence number: a deferred reply is produced
  // after the reply of the frame it belongs to, so it takes the next number
  // of the contract and the sequence of the replies stays increasing.
  reply.sequence = next_sequence_++;
  pending_replies_.push_back(std::move(reply));
}

void MacControlPlane::on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) {
  while (!pending_replies_.empty()) {
    MacControlEnvelope reply = std::move(pending_replies_.front());
    pending_replies_.pop_front();
    reply.frame_index = frame.index;
    reply.virtual_time_us = frame.virtual_us;
    ++reply_count_;

    if (outbox != nullptr) {
      MacControlMessage out_msg;
      out_msg.topic = reply.command + ".reply";
      out_msg.payload = serialize_control_envelope_json(reply);
      outbox->push(std::move(out_msg));
    }
    if (transport_ != nullptr) {
      (void)transport_->send_outbox(reply);
    }
  }
  if (transport_ != nullptr) {
    (void)transport_->flush();
  }
}

// ---------------------------------------------------------------------------
// MacConsoleDebugClient
// ---------------------------------------------------------------------------

MacConsoleDebugClient::MacConsoleDebugClient(MacInMemoryControlTransport* transport)
    : transport_(transport) {}

Status MacConsoleDebugClient::send_line(const std::string& request_id,
                                        const std::string& command,
                                        const std::string& payload,
                                        std::uint32_t delay_polls) {
  if (transport_ == nullptr) {
    return {Status::Unavailable, "console client has no transport"};
  }
  MacControlEnvelope env;
  env.request_id = request_id;
  env.command = command;
  env.payload = payload;
  return transport_->submit_command(std::move(env), delay_polls);
}

bool MacConsoleDebugClient::poll_reply(MacControlEnvelope* out_reply) {
  if (transport_ == nullptr) return false;
  return transport_->pop_reply(out_reply);
}

} // namespace neo::mac
