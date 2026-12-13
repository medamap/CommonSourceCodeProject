#include "mac_cp_device_catalog.hpp"
#include "mac_cp_observe.hpp"
#include "mac_debugger_reference.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace neo::mac {
namespace {

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

Status io_err(const std::string& detail) {
  return Status{Status::Unavailable, detail};
}

std::string to_lower_ascii(const std::string& text) {
  std::string out = text;
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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

std::string serialize_catalog_with_debugger(const SemanticCatalog& catalog) {
  std::string json = serialize_semantic_catalog_json(catalog);
  if (json.empty() || json.back() != '}') return json;
  json.pop_back();
  json += ",\"debugger\":" + mac_debugger_reference_json() + "}";
  return json;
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

std::string normalize_dir(std::string dir) {
  while (dir.size() > 1 && dir.back() == '/') {
    dir.pop_back();
  }
  return dir;
}

std::string join_path(const std::string& dir, const std::string& leaf) {
  if (dir.empty()) return leaf;
  if (dir.back() == '/') return dir + leaf;
  return dir + "/" + leaf;
}

bool is_safe_artifact_stem(const std::string& stem) {
  if (stem.empty() || stem.size() > 128) return false;
  if (stem.find("..") != std::string::npos) return false;
  for (unsigned char c : stem) {
    const bool ok = (std::isalnum(c) != 0) || c == '_' || c == '-' || c == '.';
    if (!ok) return false;
  }
  if (stem[0] == '.') return false;
  return true;
}

std::string sanitize_stem_token(const std::string& raw) {
  std::string out;
  out.reserve(std::min<std::size_t>(raw.size(), 48u));
  for (unsigned char c : raw) {
    if (out.size() >= 48u) break;
    if (std::isalnum(c) != 0 || c == '_' || c == '-') {
      out.push_back(static_cast<char>(c));
    } else if (c == '.' || c == ':' || c == '/') {
      out.push_back('_');
    }
  }
  if (out.empty()) out = "dump";
  return out;
}

Status write_file_bytes(const std::string& path, Bytes data) {
  if (path.empty()) return invalid("output file path is empty");
  std::FILE* fp = std::fopen(path.c_str(), "wb");
  if (fp == nullptr) {
    return io_err("failed to open artifact file for writing: " + path);
  }
  std::size_t written = 0;
  if (data.size > 0u && data.data != nullptr) {
    written = std::fwrite(data.data, 1, data.size, fp);
  }
  const int closed = std::fclose(fp);
  if (written != data.size || closed != 0) {
    return io_err("failed to write artifact file: " + path);
  }
  return Status{};
}

Status write_file_string(const std::string& path, const std::string& content) {
  return write_file_bytes(
      path,
      Bytes{reinterpret_cast<const std::uint8_t*>(content.data()), content.size()});
}

bool parse_u64(const std::string& raw, std::uint64_t* out) {
  if (out == nullptr) return false;
  const std::string s = trim_ascii(raw);
  if (s.empty() || s[0] == '-') return false;
  char* end = nullptr;
  const int base = (s.size() > 2u && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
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

std::string build_error_json(const std::string& command,
                             const std::string& request_id,
                             const Status& st) {
  std::ostringstream os;
  os << "{\"protocol_version\":1"
     << ",\"command\":" << json_string(command)
     << ",\"request_id\":" << json_string(request_id)
     << ",\"status\":\"error\""
     << ",\"error\":{\"code\":" << json_string(status_code_name(st.code))
     << ",\"detail\":" << json_string(st.detail) << "}}";
  return os.str();
}

bool validate_read_outcome_contract(const ReadOutcome& outcome,
                                    std::uint64_t logical_length_bytes) {
  std::uint64_t sum_len = 0;
  std::uint64_t prev_end = 0;
  if (outcome.byte_count > logical_length_bytes) return false;
  for (const ValidRange& range : outcome.valid_ranges) {
    if (range.length == 0u ||
        range.offset > logical_length_bytes ||
        range.length > logical_length_bytes - range.offset ||
        range.offset < prev_end) {
      return false;
    }
    prev_end = range.offset + range.length;
    sum_len += range.length;
  }
  if (sum_len != outcome.byte_count) return false;
  if (outcome.status.ok() && outcome.byte_count != logical_length_bytes) return false;
  return true;
}

} // namespace

MacDeviceCatalogController::MacDeviceCatalogController(
    IMacVmSemantic* vm_semantic,
    const MacDeviceCatalogOptions& options)
    : vm_semantic_(vm_semantic),
      vm_memory_(dynamic_cast<const IMacVmMemory*>(vm_semantic)),
      explicit_provider_(options.provider != nullptr ? options.provider
                                                     : options.mutable_provider),
      explicit_mutable_provider_(options.mutable_provider),
      fallback_machine_(options.machine_key),
      fallback_generation_(options.generation > 0u ? options.generation : 1u),
      auto_publish_on_change_(options.auto_publish_on_change),
      artifact_dir_(normalize_dir(options.artifact_dir)),
      max_read_bytes_(options.max_read_bytes > 0u ? options.max_read_bytes : (256u * 1024u)),
      max_decoded_entries_(options.max_decoded_entries > 0u ? options.max_decoded_entries : 4096u) {}

Result<std::unique_ptr<MacDeviceCatalogController>> MacDeviceCatalogController::create(
    IMacVmSemantic* vm_semantic,
    const MacDeviceCatalogOptions& options) {
  if (vm_semantic == nullptr && options.provider == nullptr &&
      options.mutable_provider == nullptr) {
    return {invalid("device catalog controller requires IMacVmSemantic or ISemanticProvider"),
            std::nullopt};
  }
  auto ctrl = std::unique_ptr<MacDeviceCatalogController>(
      new MacDeviceCatalogController(vm_semantic, options));
  const Status st = ctrl->refresh_catalog();
  if (!st.ok() && ctrl->vm_memory_ == nullptr) {
    return {st, std::nullopt};
  }
  return {Status{}, std::move(ctrl)};
}

const ISemanticProvider* MacDeviceCatalogController::active_provider() const {
  if (explicit_provider_ != nullptr) return explicit_provider_;
  return vm_semantic_ != nullptr ? vm_semantic_->semantic_provider() : nullptr;
}

ISemanticProvider* MacDeviceCatalogController::active_mutable_provider() const {
  if (explicit_provider_ != nullptr) return explicit_mutable_provider_;
  return vm_semantic_ != nullptr ? vm_semantic_->mutable_semantic_provider() : nullptr;
}

Generation MacDeviceCatalogController::effective_generation() const {
  if (explicit_provider_ != nullptr) {
    return fallback_generation_ > 0u ? fallback_generation_ : 1u;
  }
  if (vm_semantic_ != nullptr) {
    const Generation g = vm_semantic_->semantic_generation();
    return g > 0u ? g : 1u;
  }
  return fallback_generation_ > 0u ? fallback_generation_ : 1u;
}

MachineKey MacDeviceCatalogController::effective_machine_key() const {
  if (explicit_provider_ == nullptr && vm_semantic_ != nullptr) {
    return vm_semantic_->semantic_machine_key();
  }
  return fallback_machine_;
}

Status MacDeviceCatalogController::refresh_catalog() {
  const ISemanticProvider* prov = active_provider();
  if (prov == nullptr) {
    catalog_.reset();
    return Status{Status::Unavailable, "no active semantic declaration provider"};
  }
  SemanticCatalogBuilder builder(effective_machine_key(), effective_generation());
  const Status described = prov->describe(builder);
  if (!described.ok()) {
    return described;
  }
  if (explicit_provider_ == nullptr && vm_semantic_ != nullptr) {
    for (const std::string& label : vm_semantic_->unsupported_semantic_devices()) {
      builder.record_unsupported_device(label);
    }
  }
  catalog_ = builder.build();
  return Status{};
}

Status MacDeviceCatalogController::set_provider(const ISemanticProvider* provider,
                                                ISemanticProvider* mutable_provider,
                                                const MachineKey& machine,
                                                Generation generation) {
  explicit_provider_ = (provider != nullptr) ? provider : mutable_provider;
  explicit_mutable_provider_ = mutable_provider;
  fallback_machine_ = machine;
  fallback_generation_ = generation > 0u ? generation : 1u;
  return refresh_catalog();
}

void MacDeviceCatalogController::set_artifact_dir(const std::string& dir) {
  artifact_dir_ = normalize_dir(dir);
}

Result<std::shared_ptr<const SemanticCatalog>> MacDeviceCatalogController::catalog() const {
  if (catalog_ == nullptr) {
    return {Status{Status::Unavailable, "semantic catalog not collected"}, std::nullopt};
  }
  return {Status{}, catalog_};
}

Status MacDeviceCatalogController::enqueue_read(const ReadRequest& request) {
  if (catalog_ == nullptr) {
    return Status{Status::Unavailable, "semantic catalog not collected"};
  }
  if (request.target.device_key.empty() || request.target.target_key.empty()) {
    return invalid("read request requires device_key and target_key");
  }
  bridge_reads_.push_back(request);
  return Status{};
}

Status MacDeviceCatalogController::enqueue_write(const WriteRequest& request) {
  if (catalog_ == nullptr) {
    return Status{Status::Unavailable, "semantic catalog not collected"};
  }
  if (request.target.device_key.empty() || request.target.target_key.empty()) {
    return invalid("write request requires device_key and target_key");
  }
  bridge_writes_.push_back(request);
  return Status{};
}

Result<std::optional<Snapshot>> MacDeviceCatalogController::poll_reply() {
  if (bridge_replies_.empty()) {
    return {Status{}, std::optional<Snapshot>{std::nullopt}};
  }
  Snapshot snap = std::move(bridge_replies_.front());
  bridge_replies_.pop_front();
  return {Status{}, std::optional<Snapshot>{std::move(snap)}};
}

MacCatalogDumpReply MacDeviceCatalogController::dump_and_decode(
    const MacCatalogDumpRequest& request) {
  ++handled_dump_commands_;
  MacCatalogDumpReply reply;
  reply.request_id = request.request_id;

  auto raw_fallback = [&]() -> MacCatalogDumpReply {
    MacCatalogDumpReply raw_reply;
    raw_reply.request_id = request.request_id;
    raw_reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0u;
    raw_reply.catalog_digest = catalog_ != nullptr ? catalog_->digest : std::string();
    auto fail = [&](const Status& status) {
      raw_reply.status = status;
      raw_reply.decoded.status = status;
      raw_reply.json_payload = build_error_json("device.dump", request.request_id, status);
    };
    if (vm_memory_ == nullptr) {
      fail(Status{Status::Unavailable,
                  "no IMacVmMemory backend is available for raw device dump"});
      return raw_reply;
    }
    if (request.expected_generation != 0u &&
        request.expected_generation != raw_reply.generation) {
      fail(Status{Status::StaleGeneration, "VM memory generation mismatch"});
      return raw_reply;
    }

    if (request.named_state_value) {
      const MacVmNamedStateReadResult state = vm_memory_->read_named_state_value(
          request.device_key, request.target_key);
      raw_reply.generation = state.generation;
      raw_reply.status = state.status;
      raw_reply.decoded.status = state.status;
      std::ostringstream os;
      os << "{\"protocol_version\":1,\"command\":\"device.dump\""
         << ",\"request_id\":" << json_string(request.request_id)
         << ",\"status\":" << json_string(state.status.ok() ? "ok" : "error")
         << ",\"source\":\"raw_named_state\",\"semantic_declared\":false"
         << ",\"device_key\":" << json_string(state.device_key)
         << ",\"device_name\":" << json_string(state.device_name)
         << ",\"variable_name\":" << json_string(state.variable_name)
         << ",\"value\":" << json_string(state.value)
         << ",\"generation\":" << state.generation
         << ",\"catalog_digest\":"
         << (raw_reply.catalog_digest.empty() ? "null" : json_string(raw_reply.catalog_digest))
         << ",\"error\":";
      if (state.status.ok()) {
        os << "null";
      } else {
        os << "{\"code\":" << json_string(status_code_name(state.status.code))
           << ",\"detail\":" << json_string(state.status.detail) << "}";
      }
      os << "}";
      raw_reply.json_payload = os.str();
      return raw_reply;
    }

    const std::vector<MacVmMemoryTarget> targets = vm_memory_->list_memory_targets();
    auto find_target = [&](const std::string& key) -> const MacVmMemoryTarget* {
      for (const MacVmMemoryTarget& target : targets) {
        if (target.key == key) return &target;
      }
      return nullptr;
    };
    std::string raw_target_key;
    const std::string target_lower = to_lower_ascii(request.target_key);
    const std::string device_lower = to_lower_ascii(request.device_key);
    if ((target_lower == "io" || target_lower == "state") &&
        !request.device_key.empty()) {
      raw_target_key = request.device_key + "." + target_lower;
    } else if (!request.target_key.empty() && find_target(request.target_key) != nullptr) {
      raw_target_key = request.target_key;
    } else if (find_target(request.device_key) != nullptr) {
      raw_target_key = request.device_key;
    } else if (request.target_key.empty() && device_lower.rfind("dev:", 0) == 0) {
      const char* id_text = request.device_key.c_str() + 4;
      char* end = nullptr;
      const long id = std::strtol(id_text, &end, 10);
      if (end != id_text && *end == '\0') {
        const MacVmMemoryTarget* only_target = nullptr;
        for (const MacVmMemoryTarget& target : targets) {
          if (target.device_id == id) {
            if (only_target != nullptr) {
              only_target = nullptr;
              break;
            }
            only_target = &target;
          }
        }
        if (only_target != nullptr) raw_target_key = only_target->key;
      }
    }
    if (raw_target_key.empty()) {
      fail(Status{Status::Unavailable,
                  "raw device dump requires a known raw target key"});
      return raw_reply;
    }

    const MacVmMemoryTarget* target = find_target(raw_target_key);
    std::uint64_t length = request.length_bytes;
    if (length == 0u) {
      if (target == nullptr || request.offset_bytes >= target->size_bytes) {
        fail(invalid("raw device dump requires a valid target range"));
        return raw_reply;
      }
      length = std::min<std::uint64_t>(
          target->size_bytes - request.offset_bytes, max_read_bytes_);
    }
    if (length > max_read_bytes_) {
      fail(invalid("raw device dump length exceeds max_read_bytes"));
      return raw_reply;
    }
    MacVmRawReadResult raw = vm_memory_->read_raw_memory_with_options(
        raw_target_key, request.offset_bytes, length, request.permit_side_effects);
    if (raw.byte_count == 0u && raw.status.code == Status::Unavailable &&
        !request.device_key.empty() && request.device_key != raw_target_key) {
      raw = vm_memory_->read_raw_memory_with_options(
          request.device_key, request.offset_bytes, length, request.permit_side_effects);
    }
    raw_reply.status = raw.byte_count == 0u && raw.status.ok()
                           ? Status{Status::Unavailable, "raw device dump returned zero bytes"}
                           : raw.status;
    raw_reply.decoded.status = raw_reply.status;
    raw_reply.generation = raw.generation;
    raw_reply.raw_data = std::move(raw.data);
    if (raw_reply.raw_data.empty()) {
      fail(raw_reply.status);
      return raw_reply;
    }

    std::string rel_bin;
    std::string stem = request.artifact_stem;
    const bool write_artifact = !artifact_dir_.empty() && request.write_artifact;
    if (write_artifact) {
      if (stem.empty()) {
        ++artifact_counter_;
        stem = "raw_" + std::to_string(artifact_counter_) + "_" +
               sanitize_stem_token(request.request_id.empty()
                                       ? raw.resolved_target_key : request.request_id);
      } else if (!is_safe_artifact_stem(stem)) {
        fail(invalid("unsafe artifact_stem rejected"));
        raw_reply.raw_data.clear();
        return raw_reply;
      }
      rel_bin = stem + ".bin";
      raw_reply.bin_path = join_path(artifact_dir_, rel_bin);
      raw_reply.sidecar_path = join_path(artifact_dir_, stem + ".json");
      const Status wrote = write_file_bytes(
          raw_reply.bin_path,
          Bytes{raw_reply.raw_data.data(), raw_reply.raw_data.size()});
      if (!wrote.ok()) {
        fail(wrote);
        raw_reply.raw_data.clear();
        return raw_reply;
      }
    }

    const std::string digest = sha256_hex(
        Bytes{raw_reply.raw_data.data(), raw_reply.raw_data.size()});
    const bool partial = raw_reply.status.code == Status::InvalidArgument;
    std::ostringstream os;
    os << "{\"protocol_version\":1,\"command\":\"device.dump\""
       << ",\"request_id\":" << json_string(request.request_id)
       << ",\"status\":" << json_string(partial ? "partial" : (raw_reply.status.ok() ? "ok" : "error"))
       << ",\"source\":\"raw_fallback\",\"semantic_declared\":false"
       << ",\"device_key\":" << json_string(request.device_key)
       << ",\"target_key\":" << json_string(raw_target_key)
       << ",\"resolved_target\":" << json_string(raw.resolved_target_key)
       << ",\"resolved_device_name\":" << json_string(raw.resolved_device_name)
       << ",\"generation\":" << raw.generation
       << ",\"catalog_digest\":"
       << (raw_reply.catalog_digest.empty() ? "null" : json_string(raw_reply.catalog_digest))
       << ",\"offset_bytes\":" << request.offset_bytes
       << ",\"logical_length_bytes\":" << length
       << ",\"byte_count\":" << raw_reply.raw_data.size()
       << ",\"sha256\":" << json_string(digest)
       << ",\"data_base64\":"
       << json_string(base64_encode(Bytes{raw_reply.raw_data.data(), raw_reply.raw_data.size()}))
       << ",\"data_ref\":";
    if (rel_bin.empty()) {
      os << "null";
    } else {
      os << "{\"path\":" << json_string(rel_bin)
         << ",\"sha256\":" << json_string(digest)
         << ",\"byte_count\":" << raw_reply.raw_data.size() << "}";
    }
    os << ",\"sidecar_path\":"
       << (raw_reply.sidecar_path.empty() ? "null" : json_string(raw_reply.sidecar_path))
       << ",\"error\":";
    if (raw_reply.status.ok()) {
      os << "null";
    } else {
      os << "{\"code\":" << json_string(status_code_name(raw_reply.status.code))
         << ",\"detail\":" << json_string(raw_reply.status.detail) << "}";
    }
    os << "}";
    raw_reply.json_payload = os.str();
    if (write_artifact) {
      const Status wrote_json = write_file_string(raw_reply.sidecar_path,
                                                  raw_reply.json_payload + "\n");
      if (!wrote_json.ok()) {
        fail(wrote_json);
        raw_reply.raw_data.clear();
      }
    }
    return raw_reply;
  };

  if (request.named_state_value) return raw_fallback();

  const ISemanticProvider* prov = active_provider();
  if (prov == nullptr || catalog_ == nullptr) {
    return raw_fallback();
  }

  // Keep generation synchronized with live VM resets/state loads.
  if (effective_generation() != catalog_->generation) {
    (void)refresh_catalog();
  }

  reply.generation = catalog_->generation;
  reply.catalog_digest = catalog_->digest;

  if (request.expected_generation != 0u &&
      request.expected_generation != catalog_->generation) {
    reply.status = Status{Status::StaleGeneration, "semantic catalog generation mismatch"};
    reply.decoded.status = reply.status;
    reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
    return reply;
  }

  const DeviceDescriptor* device = nullptr;
  for (const DeviceDescriptor& d : catalog_->devices) {
    if (d.instance_key == request.device_key) {
      device = &d;
      break;
    }
  }
  if (device == nullptr) {
    return raw_fallback();
  }

  const RegionDescriptor* region = nullptr;
  const RegisterDescriptor* reg = nullptr;
  if (request.target_kind == SemanticTargetKind::Region) {
    for (const RegionDescriptor& r : device->regions) {
      if (r.key == request.target_key) {
        region = &r;
        break;
      }
    }
  } else {
    for (const RegisterDescriptor& g : device->registers) {
      if (g.key == request.target_key) {
        reg = &g;
        break;
      }
    }
  }

  if (region == nullptr && reg == nullptr) {
    return raw_fallback();
  }

  const bool readable = region != nullptr ? region->readable : reg->readable;
  const ReadEffect effect = region != nullptr ? region->read_effect : reg->read_effect;
  const std::uint64_t declared_len =
      region != nullptr ? region->byte_length
                        : ((static_cast<std::uint64_t>(reg->width_bits) + 7u) / 8u);

  if (!readable) {
    reply.status = Status{Status::Unsupported, "declared target is not readable"};
    reply.decoded.status = reply.status;
    reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
    return reply;
  }
  if (effect != ReadEffect::None && !request.permit_side_effects) {
    reply.status = Status{Status::Unsupported,
                          "declared target has non-none read_effect and permit_side_effects is false"};
    reply.decoded.status = reply.status;
    reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
    return reply;
  }

  std::uint64_t effective_offset = request.offset_bytes;
  std::uint64_t effective_len = request.length_bytes;
  if (reg != nullptr) {
    if (effective_offset != 0u) {
      reply.status = invalid("register dump requires offset_bytes == 0");
      reply.decoded.status = reply.status;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
    if (effective_len == 0u) effective_len = declared_len;
    if (effective_len != declared_len) {
      reply.status = invalid("register dump length must equal ceil(width_bits / 8)");
      reply.decoded.status = reply.status;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
  } else {
    if (effective_offset >= declared_len) {
      reply.status = invalid("region dump offset_bytes exceeds declared byte_length");
      reply.decoded.status = reply.status;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
    if (effective_len == 0u) {
      effective_len = std::min<std::uint64_t>(declared_len - effective_offset, max_read_bytes_);
    }
    if (effective_len > max_read_bytes_ ||
        effective_len > declared_len - effective_offset) {
      reply.status = invalid("region dump length out of declared bounds or exceeds max_read_bytes");
      reply.decoded.status = reply.status;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
  }

  ReadRequest provider_req;
  provider_req.request_id = request.request_id;
  provider_req.target.kind = request.target_kind;
  provider_req.target.device_key = device->instance_key;
  provider_req.target.target_key = request.target_key;
  provider_req.target.offset_bytes = effective_offset;
  provider_req.target.length_bytes = effective_len;
  provider_req.generation = catalog_->generation;
  provider_req.permit_side_effects = request.permit_side_effects;

  ByteBuffer scratch(static_cast<std::size_t>(effective_len), 0u);
  const ReadOutcome outcome =
      prov->read(provider_req, MutableBytes{scratch.data(), scratch.size()});

  if (!validate_read_outcome_contract(outcome, effective_len)) {
    reply.status = invalid("semantic provider violated ReadOutcome valid_ranges contract");
    reply.decoded.status = reply.status;
    reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
    return reply;
  }
  if (outcome.byte_count == 0u) {
    reply.status = outcome.status.ok()
                       ? Status{Status::Unavailable, "semantic provider returned zero bytes"}
                       : outcome.status;
    reply.decoded.status = reply.status;
    reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
    return reply;
  }

  reply.raw_data.assign(scratch.begin(),
                        scratch.begin() + static_cast<std::ptrdiff_t>(outcome.byte_count));

  SemanticDecodeOptions dec_opts;
  dec_opts.max_entries = request.max_entries > 0u ? request.max_entries : max_decoded_entries_;

  // Declaration-driven decode: NEVER dispatches by device type!
  if (region != nullptr) {
    reply.decoded = decode_semantic_region(
        *region,
        Bytes{reply.raw_data.data(), reply.raw_data.size()},
        effective_offset,
        effective_len,
        outcome.valid_ranges,
        dec_opts);
  } else {
    reply.decoded = decode_semantic_register(
        *reg,
        Bytes{reply.raw_data.data(), reply.raw_data.size()},
        outcome.valid_ranges,
        dec_opts);
  }
  reply.decoded.device_key = device->instance_key;
  reply.decoded.device_type = device->type_key;
  reply.decoded.device_meaning = device->meaning;
  if (reply.decoded.status.ok()) {
    reply.status = outcome.status;
  } else {
    reply.status = reply.decoded.status;
  }

  std::string rel_bin;
  if (!artifact_dir_.empty() && request.write_artifact && reply.decoded.status.ok()) {
    std::string stem = request.artifact_stem;
    if (stem.empty()) {
      ++artifact_counter_;
      stem = "cat_" + std::to_string(artifact_counter_) + "_" +
             sanitize_stem_token(request.request_id.empty()
                                     ? (device->instance_key + "_" + request.target_key)
                                     : request.request_id);
    } else if (!is_safe_artifact_stem(stem)) {
      reply.status = invalid("unsafe artifact_stem rejected");
      reply.decoded.status = reply.status;
      reply.raw_data.clear();
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
    rel_bin = stem + ".bin";
    const std::string bin_full = join_path(artifact_dir_, rel_bin);
    const std::string sidecar_full = join_path(artifact_dir_, stem + ".decoded.json");
    const Status wrote_bin =
        write_file_bytes(bin_full, Bytes{reply.raw_data.data(), reply.raw_data.size()});
    if (!wrote_bin.ok()) {
      reply.status = wrote_bin;
      reply.decoded.status = wrote_bin;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
    reply.bin_path = bin_full;
    reply.sidecar_path = sidecar_full;
    reply.json_payload = serialize_decoded_dump_json(
        reply.decoded, request.request_id, reply.generation, reply.catalog_digest,
        rel_bin, reply.sidecar_path);
    const Status wrote_json = write_file_string(sidecar_full, reply.json_payload + "\n");
    if (!wrote_json.ok()) {
      reply.status = wrote_json;
      reply.decoded.status = wrote_json;
      reply.json_payload = build_error_json("catalog.dump", request.request_id, reply.status);
      return reply;
    }
    return reply;
  }

  reply.json_payload = serialize_decoded_dump_json(
      reply.decoded, request.request_id, reply.generation, reply.catalog_digest,
      rel_bin, reply.sidecar_path);
  return reply;
}

bool MacDeviceCatalogController::is_catalog_topic(const std::string& topic) {
  return topic == "catalog.devices" || topic == "catalog.list" ||
         topic == "device.catalog" ||
         topic == "catalog.describe" || topic == "device.describe" ||
         topic == "catalog.dump" || topic == "device.dump" ||
         topic == "catalog.decode" ||
         topic == "catalog.refresh" || topic == "device.catalog.refresh";
}

MacControlMessage MacDeviceCatalogController::dispatch_message(
    const MacControlMessage& message,
    std::uint64_t frame_index) {
  (void)frame_index;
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

  if (message.topic == "catalog.devices" || message.topic == "catalog.list" ||
      message.topic == "device.catalog") {
    ++handled_list_commands_;
    if (catalog_ == nullptr || effective_generation() != catalog_->generation) {
      (void)refresh_catalog();
    }
    if (catalog_ == nullptr) {
      return MacControlMessage{
          "catalog.devices.reply",
          build_error_json("catalog.devices", get_param("request_id", "id"),
                           Status{Status::Unavailable, "semantic catalog unavailable"})};
    }
    return MacControlMessage{"catalog.devices.reply",
                             serialize_catalog_with_debugger(*catalog_)};
  }

  if (message.topic == "catalog.refresh" || message.topic == "device.catalog.refresh") {
    ++handled_refresh_commands_;
    const std::string req_id = get_param("request_id", "id");
    const Status st = refresh_catalog();
    if (!st.ok() || catalog_ == nullptr) {
      return MacControlMessage{
          "catalog.refresh.reply",
          build_error_json("catalog.refresh", req_id,
                           st.ok() ? Status{Status::Unavailable, "catalog missing"} : st)};
    }
    std::ostringstream os;
    os << "{\"protocol_version\":1,\"command\":\"catalog.refresh\""
       << ",\"request_id\":" << json_string(req_id)
       << ",\"status\":\"ok\""
       << ",\"generation\":" << catalog_->generation
       << ",\"digest\":" << json_string(catalog_->digest)
       << ",\"device_count\":" << catalog_->devices.size()
       << ",\"unsupported_count\":" << catalog_->unsupported_devices.size()
       << ",\"error\":null}";
    return MacControlMessage{"catalog.refresh.reply", os.str()};
  }

  if (message.topic == "catalog.describe" || message.topic == "device.describe") {
    ++handled_describe_commands_;
    const std::string req_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      return MacControlMessage{"catalog.describe.reply",
                               build_error_json("catalog.describe", req_id, parsed)};
    }
    if (catalog_ == nullptr || effective_generation() != catalog_->generation) {
      (void)refresh_catalog();
    }
    const std::string dev_key = get_param("device_key", "device");
    if (dev_key.empty()) {
      return MacControlMessage{
          "catalog.describe.reply",
          build_error_json("catalog.describe", req_id,
                           invalid("catalog.describe requires device_key"))};
    }
    if (catalog_ != nullptr) {
      for (const DeviceDescriptor& d : catalog_->devices) {
        if (d.instance_key == dev_key) {
          std::ostringstream os;
          os << "{\"protocol_version\":1,\"command\":\"catalog.describe\""
             << ",\"request_id\":" << json_string(req_id)
             << ",\"status\":\"ok\""
             << ",\"generation\":" << catalog_->generation
             << ",\"catalog_digest\":" << json_string(catalog_->digest)
             << ",\"device\":" << serialize_device_descriptor_json(d)
             << ",\"error\":null}";
          return MacControlMessage{"catalog.describe.reply", os.str()};
        }
      }
    }
    if (vm_memory_ != nullptr) {
      const std::string requested_lower = to_lower_ascii(dev_key);
      for (const MacVmRawDevice& raw : vm_memory_->list_raw_devices()) {
        if (raw.instance_key != dev_key &&
            to_lower_ascii(raw.device_name) != requested_lower) {
          continue;
        }
        std::ostringstream os;
        os << "{\"protocol_version\":1,\"command\":\"device.describe\""
           << ",\"request_id\":" << json_string(req_id)
           << ",\"status\":\"ok\",\"source\":\"raw_inventory\""
           << ",\"semantic_declared\":false"
           << ",\"generation\":" << vm_memory_->memory_generation()
           << ",\"catalog_digest\":"
           << (catalog_ == nullptr ? "null" : json_string(catalog_->digest))
           << ",\"device\":{\"instance_key\":" << json_string(raw.instance_key)
           << ",\"device_name\":" << json_string(raw.device_name)
           << ",\"device_id\":" << raw.device_id
           << ",\"is_cpu\":" << (raw.is_cpu ? "true" : "false")
           << ",\"memory_spaces\":[";
        for (std::size_t i = 0; i < raw.memory_spaces.size(); ++i) {
          if (i > 0) os << ",";
          const MacVmMemoryTarget& space = raw.memory_spaces[i];
          os << "{\"key\":" << json_string(space.key)
             << ",\"address_space\":" << json_string(space.address_space)
             << ",\"size_bytes\":" << space.size_bytes
             << ",\"read_requires_side_effects\":"
             << (space.read_requires_side_effects ? "true" : "false") << "}";
        }
        os << "],\"state_values\":[";
        for (std::size_t i = 0; i < raw.state_values.size(); ++i) {
          if (i > 0) os << ",";
          os << "{\"name\":" << json_string(raw.state_values[i].name)
             << ",\"value\":" << json_string(raw.state_values[i].value) << "}";
        }
        os << "],\"no_readable_state_reason\":"
           << (raw.no_readable_state_reason.empty()
                   ? "null" : json_string(raw.no_readable_state_reason))
           << "},\"error\":null}";
        return MacControlMessage{"catalog.describe.reply", os.str()};
      }
    }
    return MacControlMessage{
        "catalog.describe.reply",
        build_error_json("catalog.describe", req_id,
                         Status{Status::Unavailable, "unknown device_key: " + dev_key})};
  }

  if (message.topic == "catalog.dump" || message.topic == "device.dump" ||
      message.topic == "catalog.decode") {
    const std::string req_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      return MacControlMessage{"catalog.dump.reply",
                               build_error_json("catalog.dump", req_id, parsed)};
    }
    MacCatalogDumpRequest req;
    req.request_id = req_id;
    req.device_key = get_param("device_key", "device");
    req.target_key = get_param("target_key", "target");
    const std::string state_str = get_param("named_state_value", "state_value");
    if (!state_str.empty()) (void)parse_bool_flag(state_str, &req.named_state_value);
    const std::string kind_str = to_lower_ascii(get_param("target_kind", "kind"));
    if (kind_str == "register" || kind_str == "reg") {
      req.target_kind = SemanticTargetKind::Register;
    } else if (!kind_str.empty() && kind_str != "region") {
      return MacControlMessage{
          "catalog.dump.reply",
          build_error_json("catalog.dump", req_id,
                           invalid("unknown target_kind (expected region or register): " + kind_str))};
    }
    const std::string off_str = get_param("offset_bytes", "offset");
    if (!off_str.empty() && !parse_u64(off_str, &req.offset_bytes)) {
      return MacControlMessage{
          "catalog.dump.reply",
          build_error_json("catalog.dump", req_id, invalid("invalid offset_bytes: " + off_str))};
    }
    const std::string len_str = get_param("length_bytes", "length");
    if (!len_str.empty() && !parse_u64(len_str, &req.length_bytes)) {
      return MacControlMessage{
          "catalog.dump.reply",
          build_error_json("catalog.dump", req_id, invalid("invalid length_bytes: " + len_str))};
    }
    const std::string gen_str = get_param("generation", "expected_generation");
    if (!gen_str.empty() && !parse_u64(gen_str, &req.expected_generation)) {
      return MacControlMessage{
          "catalog.dump.reply",
          build_error_json("catalog.dump", req_id, invalid("invalid generation: " + gen_str))};
    }
    const std::string side_str = get_param("permit_side_effects");
    if (!side_str.empty()) (void)parse_bool_flag(side_str, &req.permit_side_effects);
    const std::string write_str = get_param("write_artifact");
    if (!write_str.empty()) (void)parse_bool_flag(write_str, &req.write_artifact);
    const std::string max_e_str = get_param("max_entries");
    if (!max_e_str.empty() && !parse_u64(max_e_str, &req.max_entries)) {
      return MacControlMessage{
          "catalog.dump.reply",
          build_error_json("catalog.dump", req_id, invalid("invalid max_entries: " + max_e_str))};
    }
    req.artifact_stem = get_param("artifact", "artifact_stem");

    const MacCatalogDumpReply reply = dump_and_decode(req);
    return MacControlMessage{"catalog.dump.reply", reply.json_payload};
  }

  return MacControlMessage{
      "catalog.error",
      build_error_json(message.topic, get_param("request_id", "id"),
                       Status{Status::Unsupported, "unknown catalog topic: " + message.topic})};
}

void MacDeviceCatalogController::process_bridge_queues() {
  const ISemanticProvider* prov = active_provider();
  if (prov == nullptr || catalog_ == nullptr) return;

  while (!bridge_reads_.empty()) {
    ReadRequest req = std::move(bridge_reads_.front());
    bridge_reads_.pop_front();

    MacCatalogDumpRequest dump_req;
    dump_req.request_id = req.request_id;
    dump_req.device_key = req.target.device_key;
    dump_req.target_key = req.target.target_key;
    dump_req.target_kind = req.target.kind;
    dump_req.offset_bytes = req.target.offset_bytes;
    dump_req.length_bytes = req.target.length_bytes;
    dump_req.expected_generation = req.generation;
    dump_req.permit_side_effects = req.permit_side_effects;
    dump_req.write_artifact = false;

    const MacCatalogDumpReply reply = dump_and_decode(dump_req);
    Snapshot snap;
    snap.request_id = req.request_id;
    snap.catalog_digest = reply.catalog_digest;
    snap.generation = reply.generation;
    snap.data = reply.raw_data;
    snap.logical_length_bytes = reply.decoded.logical_length_bytes;
    snap.byte_count = reply.raw_data.size();
    snap.valid_ranges = reply.decoded.valid_ranges;
    snap.status = reply.status;
    bridge_replies_.push_back(std::move(snap));
  }

  while (!bridge_writes_.empty()) {
    WriteRequest req = std::move(bridge_writes_.front());
    bridge_writes_.pop_front();

    Snapshot snap;
    snap.request_id = req.request_id;
    snap.catalog_digest = catalog_->digest;
    snap.generation = catalog_->generation;
    snap.logical_length_bytes = req.data.size();
    ISemanticProvider* mutable_prov = active_mutable_provider();
    if (req.generation != 0u && req.generation != catalog_->generation) {
      snap.status = Status{Status::StaleGeneration, "semantic catalog generation mismatch"};
    } else if (mutable_prov == nullptr) {
      snap.status = Status{Status::Unsupported, "semantic provider is read-only"};
    } else {
      snap.status = mutable_prov->write(req);
      if (snap.status.ok()) {
        snap.byte_count = req.data.size();
      }
    }
    bridge_replies_.push_back(std::move(snap));
  }
}

void MacDeviceCatalogController::on_frame_begin(const MacStepFrame& frame,
                                                MacMessageQueue* inbox) {
  (void)frame;
  if (inbox == nullptr || inbox->empty()) return;
  std::deque<MacControlMessage> passthrough;
  MacControlMessage msg;
  while (inbox->pop(&msg)) {
    if (is_catalog_topic(msg.topic)) {
      pending_messages_.push_back(std::move(msg));
    } else {
      passthrough.push_back(std::move(msg));
    }
  }
  while (!passthrough.empty()) {
    inbox->push(std::move(passthrough.front()));
    passthrough.pop_front();
  }
}

void MacDeviceCatalogController::on_frame_end(const MacStepFrame& frame,
                                              MacMessageQueue* outbox) {
  // Detect generation change from live VM resets/state loads.
  if (catalog_ == nullptr || effective_generation() != catalog_->generation) {
    (void)refresh_catalog();
  }

  // Publish aggregated DEVICE catalog onto outbox automatically on first frame
  // and whenever catalog digest or generation changes.
  if (auto_publish_on_change_ && outbox != nullptr && catalog_ != nullptr) {
    if (catalog_->digest != last_published_digest_ ||
        catalog_->generation != last_published_generation_) {
      outbox->push(MacControlMessage{
          "catalog.devices", serialize_semantic_catalog_json(*catalog_)});
      last_published_digest_ = catalog_->digest;
      last_published_generation_ = catalog_->generation;
      ++published_catalog_count_;
    }
  }

  while (!pending_messages_.empty()) {
    MacControlMessage msg = std::move(pending_messages_.front());
    pending_messages_.pop_front();
    MacControlMessage reply = dispatch_message(msg, frame.index);
    if (outbox != nullptr) {
      outbox->push(std::move(reply));
    }
  }

  process_bridge_queues();
}

} // namespace neo::mac
