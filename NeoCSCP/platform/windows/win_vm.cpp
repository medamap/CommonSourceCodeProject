// VM owner of the Windows port (TEM-0420 slice 3).  See win_vm.hpp.
//
// Neutral translation unit (through `win_core_bridge.hpp`).

#include "win_vm.hpp"

#include "neo/semantic.hpp"
#include "neo/semantic_decoder.hpp"
#include "win_autokey_text.hpp"
#include "win_core_bridge.hpp"

#include "fileio.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <sstream>
#include <utility>
#include <vector>

namespace neo::win {
namespace {

Status invalid_arg(const std::string& detail) {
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

std::string to_lower_ascii(std::string text) {
  for (char& ch : text) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return text;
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

// Parses either whitespace-separated `key=value` pairs or a flat JSON object
// `{"key": "value", "num": 123, "flag": true}`. Same contract as the mac
// control plane parsers; keys are lower-cased.
Status parse_command_params(const std::string& payload,
                            std::map<std::string, std::string>* out) {
  if (out == nullptr) return invalid_arg("parameter destination is null");
  out->clear();
  const std::string trimmed = trim_ascii(payload);
  if (trimmed.empty()) return Status{};

  if (trimmed.front() == '{') {
    if (trimmed.back() != '}') {
      return invalid_arg("malformed JSON payload: missing closing brace");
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
        return invalid_arg("malformed JSON payload: expected string key");
      }
      skip_ws();
      if (pos >= end || trimmed[pos] != ':') {
        return invalid_arg("malformed JSON payload: expected ':' after key");
      }
      ++pos;
      skip_ws();
      std::string value;
      if (pos < end && trimmed[pos] == '"') {
        if (!parse_jstr(&value)) {
          return invalid_arg("malformed JSON payload: unterminated string value");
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
          return invalid_arg("malformed JSON payload: expected ','");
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
      return invalid_arg("malformed key=value payload token near: " + trimmed.substr(pos));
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
        return invalid_arg("unterminated quoted value in payload");
      }
      ++pos;
    } else {
      const std::size_t val_start = pos;
      while (pos < n && std::isspace(static_cast<unsigned char>(trimmed[pos])) == 0) {
        ++pos;
      }
      value = trimmed.substr(val_start, pos - val_start);
    }
    if (key.empty()) return invalid_arg("empty parameter key in payload");
    (*out)[key] = std::move(value);
  }
  return Status{};
}

std::string base64_encode(Bytes data) {
  static constexpr char kAlpha[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (data.size == 0 || data.data == nullptr) return std::string();
  std::string out;
  out.reserve(((data.size + 2u) / 3u) * 4u);
  std::size_t i = 0;
  while (i + 3u <= data.size) {
    const std::uint32_t triple =
        (static_cast<std::uint32_t>(data.data[i]) << 16) |
        (static_cast<std::uint32_t>(data.data[i + 1u]) << 8) |
        static_cast<std::uint32_t>(data.data[i + 2u]);
    out.push_back(kAlpha[(triple >> 18) & 0x3Fu]);
    out.push_back(kAlpha[(triple >> 12) & 0x3Fu]);
    out.push_back(kAlpha[(triple >> 6) & 0x3Fu]);
    out.push_back(kAlpha[triple & 0x3Fu]);
    i += 3u;
  }
  const std::size_t rem = data.size - i;
  if (rem == 1u) {
    const std::uint32_t v = static_cast<std::uint32_t>(data.data[i]) << 16;
    out.push_back(kAlpha[(v >> 18) & 0x3Fu]);
    out.push_back(kAlpha[(v >> 12) & 0x3Fu]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2u) {
    const std::uint32_t v =
        (static_cast<std::uint32_t>(data.data[i]) << 16) |
        (static_cast<std::uint32_t>(data.data[i + 1u]) << 8);
    out.push_back(kAlpha[(v >> 18) & 0x3Fu]);
    out.push_back(kAlpha[(v >> 12) & 0x3Fu]);
    out.push_back(kAlpha[(v >> 6) & 0x3Fu]);
    out.push_back('=');
  }
  return out;
}

// --- observe.memory reply (mac wire format) ---

struct WinMemoryReadReply {
  std::string request_id;
  Status status;
  std::string source = "semantic_declaration";
  bool semantic_declared = false;
  bool fallback_used = false;
  std::string fallback_reason;
  std::string device_key;
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  std::string target_key;
  std::string resolved_target;
  std::string resolved_device_name;
  std::uint64_t generation = 0;
  std::string catalog_digest;
  std::uint64_t offset_bytes = 0;
  std::uint64_t logical_length_bytes = 0;
  std::uint64_t byte_count = 0;
  std::string sha256;
  std::vector<ValidRange> valid_ranges;
  ByteBuffer data;
  bool partial = false;
  std::string declared_device_type;
  std::string declared_meaning;
  std::string declared_endian;
  std::string declared_read_effect;
  std::size_t declared_axes_count = 0;
  std::size_t declared_fields_count = 0;
};

std::string format_memory_reply_json(const WinMemoryReadReply& r) {
  std::ostringstream os;
  const char* wire_status = "error";
  if (r.status.ok() && !r.partial) {
    wire_status = "ok";
  } else if (r.partial && r.byte_count > 0) {
    wire_status = "partial";
  }
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"observe.memory\",";
  os << "\"request_id\":" << json_string(r.request_id) << ",";
  os << "\"status\":" << json_string(wire_status) << ",";
  os << "\"source\":" << json_string(r.source) << ",";
  os << "\"semantic_declared\":" << (r.semantic_declared ? "true" : "false") << ",";
  os << "\"fallback_used\":" << (r.fallback_used ? "true" : "false") << ",";
  os << "\"fallback_reason\":"
     << (r.fallback_reason.empty() ? "null" : json_string(r.fallback_reason)) << ",";
  os << "\"device_key\":" << json_string(r.device_key) << ",";
  os << "\"target_kind\":" << json_string(to_string(r.target_kind)) << ",";
  os << "\"target_key\":" << json_string(r.target_key) << ",";
  os << "\"named_state_value\":false,";
  os << "\"state_value\":null,";
  os << "\"resolved_target\":" << json_string(r.resolved_target) << ",";
  os << "\"resolved_device_name\":" << json_string(r.resolved_device_name) << ",";
  os << "\"generation\":" << r.generation << ",";
  os << "\"catalog_digest\":"
     << (r.catalog_digest.empty() ? "null" : json_string(r.catalog_digest)) << ",";
  os << "\"offset_bytes\":" << r.offset_bytes << ",";
  os << "\"logical_length_bytes\":" << r.logical_length_bytes << ",";
  os << "\"byte_count\":" << r.byte_count << ",";
  os << "\"sha256\":" << (r.sha256.empty() ? "null" : json_string(r.sha256)) << ",";
  os << "\"valid_ranges\":[";
  for (std::size_t i = 0; i < r.valid_ranges.size(); ++i) {
    if (i > 0) os << ",";
    os << "{\"offset\":" << r.valid_ranges[i].offset
       << ",\"length\":" << r.valid_ranges[i].length << "}";
  }
  os << "],";
  if (!r.data.empty()) {
    os << "\"data_base64\":"
       << json_string(base64_encode(Bytes{r.data.data(), r.data.size()})) << ",";
  } else {
    os << "\"data_base64\":null,";
  }
  os << "\"data_ref\":null,";
  os << "\"sidecar_path\":null,";
  if (r.semantic_declared) {
    os << "\"semantic\":{\"device_type\":" << json_string(r.declared_device_type)
       << ",\"meaning\":" << json_string(r.declared_meaning)
       << ",\"endian\":" << json_string(r.declared_endian)
       << ",\"read_effect\":" << json_string(r.declared_read_effect)
       << ",\"axes_count\":" << r.declared_axes_count
       << ",\"fields_count\":" << r.declared_fields_count << "},";
  } else {
    os << "\"semantic\":null,";
  }
  if (!r.status.ok() || r.partial) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(r.status.code))
       << ",\"detail\":" << json_string(r.status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

std::string format_reset_reply_json(const std::string& request_id,
                                    const Status& status,
                                    const std::string& kind,
                                    std::uint64_t reset_count,
                                    std::uint64_t memory_generation,
                                    std::uint64_t released_keys,
                                    std::uint64_t frame_index) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"control.reset\",";
  os << "\"request_id\":" << json_string(request_id) << ",";
  os << "\"status\":" << json_string(status.ok() ? "ok" : "error") << ",";
  os << "\"reset_kind\":" << json_string(kind) << ",";
  os << "\"reset_count\":" << reset_count << ",";
  os << "\"memory_generation\":" << memory_generation << ",";
  os << "\"released_keys\":" << released_keys << ",";
  os << "\"frame_index\":" << frame_index << ",";
  if (!status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(status.code))
       << ",\"detail\":" << json_string(status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

std::string build_dump_error_json(const std::string& request_id,
                                  const Status& st) {
  std::ostringstream os;
  os << "{\"protocol_version\":1"
     << ",\"command\":\"catalog.dump\""
     << ",\"request_id\":" << json_string(request_id)
     << ",\"status\":\"error\""
     << ",\"error\":{\"code\":" << json_string(status_code_name(st.code))
     << ",\"detail\":" << json_string(st.detail) << "}}";
  return os.str();
}

// --- raw serialized-state helpers (Display dev:<id>.state) ---

std::string canonical_device_key(DEVICE* device, bool is_primary_cpu) {
  if (is_primary_cpu) return "main";
  const char* raw_name = device != nullptr ? device->get_device_name() : nullptr;
  const std::string lower = to_lower_ascii(raw_name != nullptr ? std::string(raw_name) : std::string());
  if (lower.find("vram") != std::string::npos || lower.find("i/o bus") != std::string::npos) {
    return "vram";
  }
  if (lower.find("ay-3-891") != std::string::npos || lower.find("psg") != std::string::npos) {
    return "psg";
  }
  if (lower.find("ym2151") != std::string::npos) {
    if (lower.find("#2") != std::string::npos) return "opm2";
    return "opm1";
  }
  return "dev:" + std::to_string(device != nullptr ? device->this_device_id : -1);
}

bool device_matches_key(DEVICE* device,
                        bool is_primary_cpu,
                        const std::string& canonical_key,
                        const std::string& requested_lower) {
  if (device == nullptr) return false;
  if (requested_lower.empty()) return is_primary_cpu;
  if (requested_lower == canonical_key) return true;
  if (is_primary_cpu &&
      (requested_lower == "cpu0" || requested_lower == "cpu" ||
       requested_lower == "memory" || requested_lower == "ram")) {
    return true;
  }
  if (canonical_key == "vram" &&
      (requested_lower == "iobus" || requested_lower == "i/o bus (vram)")) {
    return true;
  }
  if (canonical_key == "psg" && requested_lower == "ay_3_891x") {
    return true;
  }
  const std::string id_key = "dev:" + std::to_string(device->this_device_id);
  if (requested_lower == id_key) return true;
  const char* raw_name = device->get_device_name();
  if (raw_name != nullptr && requested_lower == to_lower_ascii(raw_name)) {
    return true;
  }
  return false;
}

Status capture_serialized_device_state(DEVICE* device, ByteBuffer* out,
                                       std::uint64_t* temp_counter) {
  if (device == nullptr || out == nullptr) {
    return Status{Status::InvalidArgument, "device state capture requires a device and output"};
  }
  out->clear();
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path temp_dir = fs::temp_directory_path(ec);
  if (ec) {
    return Status{Status::Unavailable, "failed to locate the temp directory for device state"};
  }
  const std::uint64_t ticket =
      temp_counter != nullptr ? ++(*temp_counter) : 1u;
  const fs::path temp_path =
      temp_dir / ("neowin-device-state-" + std::to_string(ticket) + ".bin");
  const std::string temp_name = temp_path.string();

  FILEIO writer;
  if (!writer.Fopen(temp_name.c_str(), FILEIO_WRITE_BINARY)) {
    return Status{Status::Unavailable, "failed to open temporary device state file for writing"};
  }
  const bool saved = device->process_state(&writer, false);
  writer.Fclose();
  if (!saved) {
    (void)fs::remove(temp_path, ec);
    return Status{Status::Unavailable, "DEVICE::process_state failed while saving device state"};
  }

  FILEIO reader;
  if (!reader.Fopen(temp_name.c_str(), FILEIO_READ_BINARY)) {
    (void)fs::remove(temp_path, ec);
    return Status{Status::Unavailable, "failed to open temporary device state file for reading"};
  }
  const long length = reader.FileLength();
  if (length < 0) {
    reader.Fclose();
    (void)fs::remove(temp_path, ec);
    return Status{Status::Unavailable, "serialized device state has an invalid length"};
  }
  out->resize(static_cast<std::size_t>(length));
  const std::size_t read_count = length > 0
                                     ? reader.Fread(out->data(), 1u, out->size())
                                     : 0u;
  reader.Fclose();
  (void)fs::remove(temp_path, ec);
  if (read_count != out->size()) {
    out->clear();
    return Status{Status::Unavailable, "failed to read complete serialized device state"};
  }
  return Status{};
}

// --- core media port (floppy only for slice 3) ---

Status validate_media_file_path(const std::string& path, std::uint64_t* out_size) {
  if (path.empty()) {
    return invalid_arg("media file path is empty");
  }
  if (path.size() >= static_cast<std::size_t>(_MAX_PATH)) {
    return invalid_arg("media file path exceeds core _MAX_PATH limit");
  }
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path p(path);
  if (!fs::exists(p, ec) || ec) {
    return Status{Status::Unavailable, "media file does not exist: " + path};
  }
  if (!fs::is_regular_file(p, ec) || ec) {
    return Status{Status::InvalidArgument, "media path is not a regular file: " + path};
  }
  const std::uint64_t size = static_cast<std::uint64_t>(fs::file_size(p, ec));
  if (ec || size == 0) {
    return Status{Status::UnsupportedFormat, "media file is empty: " + path};
  }
  if (out_size != nullptr) *out_size = size;
  return Status{};
}

#ifdef USE_FLOPPY_DISK
bool is_d88_family_extension(const std::string& ext) {
  return ext == ".d88" || ext == ".d8e" || ext == ".d77" || ext == ".1dd";
}

Status validate_d88_container(const std::string& path,
                              std::uint64_t file_size,
                              std::uint32_t bank) {
  constexpr std::uint64_t kD88HeaderMinBytes = 0x2b0u;
  constexpr std::uint64_t kD88MaxBankBytes = 0x380000u;
  if (file_size < kD88HeaderMinBytes) {
    return Status{Status::UnsupportedFormat, "D88 image is shorter than 0x2b0 header"};
  }
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return Status{Status::Unavailable, "failed to open D88 image for validation: " + path};
  }
  std::uint64_t offset = 0;
  std::uint32_t bank_count = 0;
  while (offset + kD88HeaderMinBytes <= file_size && bank_count < 64u) {
    if (std::fseek(fp, static_cast<long>(offset + 0x1cu), SEEK_SET) != 0) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat, "failed to seek D88 bank size header"};
    }
    unsigned char size_bytes[4] = {0, 0, 0, 0};
    if (std::fread(size_bytes, 1, 4, fp) != 4) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat, "truncated D88 bank size header"};
    }
    const std::uint32_t bank_size =
        static_cast<std::uint32_t>(size_bytes[0]) |
        (static_cast<std::uint32_t>(size_bytes[1]) << 8) |
        (static_cast<std::uint32_t>(size_bytes[2]) << 16) |
        (static_cast<std::uint32_t>(size_bytes[3]) << 24);
    if (bank_size < kD88HeaderMinBytes || bank_size > kD88MaxBankBytes ||
        offset + static_cast<std::uint64_t>(bank_size) > file_size) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat, "invalid D88 bank size in container header"};
    }
    offset += static_cast<std::uint64_t>(bank_size);
    ++bank_count;
  }
  std::fclose(fp);
  if (bank_count == 0u) {
    return Status{Status::UnsupportedFormat, "D88 image contains no valid banks"};
  }
  if (bank >= bank_count) {
    return Status{Status::InvalidArgument, "requested D88 bank index exceeds available banks"};
  }
  return Status{};
}
#endif

class WinCoreMediaPort final : public media::IMediaPort {
 public:
  explicit WinCoreMediaPort(EMU* emu) : emu_(emu) {}

  Status insert(media::MediaKind kind, std::uint32_t slot,
                const std::string& path, std::uint32_t bank) override {
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core VM is not built"};
    }
    if (kind != media::MediaKind::Floppy) {
      return Status{Status::Unsupported, "slice 3 mounts floppy media only"};
    }
#ifdef USE_FLOPPY_DISK
    if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
      return invalid_arg("floppy drive slot out of range");
    }
    std::uint64_t file_size = 0;
    const Status path_ok = validate_media_file_path(path, &file_size);
    if (!path_ok.ok()) return path_ok;
    const std::string ext = media::media_extension_of(path);
    if (is_d88_family_extension(ext)) {
      const Status d88_ok = validate_d88_container(path, file_size, bank);
      if (!d88_ok.ok()) return d88_ok;
    }
    const int drv = static_cast<int>(slot);
    const bool was_inserted = emu_->is_floppy_disk_inserted(drv);
    emu_->open_floppy_disk(drv, path.c_str(), static_cast<int>(bank));
    if (!was_inserted && !emu_->is_floppy_disk_inserted(drv)) {
      return Status{Status::UnsupportedFormat,
                    "core EMU::open_floppy_disk refused the floppy image"};
    }
    TrackedSlot info;
    info.path = path;
    info.label = media::media_file_name_of(path);
    info.bank = bank;
    tracked_[SlotKey{kind, slot}] = std::move(info);
    return Status{};
#else
    (void)slot;
    (void)path;
    (void)bank;
    return Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"};
#endif
  }

  Status eject(media::MediaKind kind, std::uint32_t slot) override {
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core VM is not built"};
    }
    if (kind != media::MediaKind::Floppy) {
      return Status{Status::Unsupported, "slice 3 mounts floppy media only"};
    }
#ifdef USE_FLOPPY_DISK
    if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
      return invalid_arg("floppy drive slot out of range");
    }
    emu_->close_floppy_disk(static_cast<int>(slot));
    tracked_.erase(SlotKey{kind, slot});
    return Status{};
#else
    (void)slot;
    return Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"};
#endif
  }

  Result<media::MediaSlotState> query(media::MediaKind kind,
                                      std::uint32_t slot) const override {
    if (emu_ == nullptr) {
      return {Status{Status::Unavailable, "the core VM is not built"}, std::nullopt};
    }
    if (kind != media::MediaKind::Floppy) {
      return {Status{Status::Unsupported, "slice 3 mounts floppy media only"}, std::nullopt};
    }
#ifdef USE_FLOPPY_DISK
    if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
      return {invalid_arg("floppy drive slot out of range"), std::nullopt};
    }
    media::MediaSlotState state;
    state.kind = kind;
    state.slot = slot;
    state.occupied = emu_->is_floppy_disk_inserted(static_cast<int>(slot));
    if (state.occupied) {
      const auto it = tracked_.find(SlotKey{kind, slot});
      if (it != tracked_.end()) {
        state.path = it->second.path;
        state.label = it->second.label;
        state.bank = it->second.bank;
      }
    }
    return {Status{}, state};
#else
    (void)slot;
    return {Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"},
            std::nullopt};
#endif
  }

 private:
  using SlotKey = std::pair<media::MediaKind, std::uint32_t>;
  struct TrackedSlot {
    std::string path;
    std::string label;
    std::uint32_t bank = 0;
  };

  EMU* emu_ = nullptr;
  std::map<SlotKey, TrackedSlot> tracked_;
};

class WinMediaOpsPortAdapter final : public mailbox::IMediaOpsPort {
 public:
  WinMediaOpsPortAdapter(media::MediaManager* manager, media::IMediaPort* port)
      : manager_(manager), port_(port) {}

  mailbox::MediaSlotStatus mount_media(media::MediaKind kind, std::uint32_t slot,
                                       const std::string& path,
                                       std::uint32_t bank) override {
    mailbox::MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    out.bank = bank;
    if (manager_ == nullptr || port_ == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    out.status = manager_->open(kind, slot, path, *port_, bank);
    populate_slot_state(kind, slot, &out);
    return out;
  }

  mailbox::MediaSlotStatus eject_media(media::MediaKind kind,
                                       std::uint32_t slot) override {
    mailbox::MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    if (manager_ == nullptr || port_ == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    out.status = manager_->close(kind, slot, *port_);
    populate_slot_state(kind, slot, &out);
    return out;
  }

  mailbox::MediaSlotStatus query_media(media::MediaKind kind,
                                       std::uint32_t slot) const override {
    mailbox::MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    if (manager_ == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    const auto st = manager_->state(kind, slot);
    if (!st.status.ok() || !st.value.has_value()) {
      out.status = st.status.ok() ? Status{Status::InvalidArgument, "slot not found"} : st.status;
      return out;
    }
    populate_slot_state(kind, slot, &out);
    out.recent = manager_->recent_items(kind, slot);
    return out;
  }

  mailbox::MediaListResult list_media(
      std::optional<media::MediaKind> kind_filter) const override {
    mailbox::MediaListResult out;
    if (manager_ == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    const media::MediaMachineProfile& profile = manager_->profile();
    out.machine_id = profile.machine_id;
    for (const media::MediaSlotCount& entry : profile.slots) {
      if (kind_filter.has_value() && entry.kind != *kind_filter) continue;
      for (std::uint32_t slot = 0; slot < entry.count; ++slot) {
        mailbox::MediaSlotStatus s;
        s.kind = entry.kind;
        s.slot = slot;
        populate_slot_state(entry.kind, slot, &s);
        s.recent = manager_->recent_items(entry.kind, slot);
        out.slots.push_back(std::move(s));
      }
    }
    return out;
  }

 private:
  void populate_slot_state(media::MediaKind kind, std::uint32_t slot,
                           mailbox::MediaSlotStatus* out) const {
    if (manager_ == nullptr || out == nullptr) return;
    const auto st = manager_->state(kind, slot);
    if (st.status.ok() && st.value.has_value()) {
      out->occupied = st.value->occupied;
      out->path = st.value->path;
      out->label = st.value->label;
      out->bank = st.value->bank;
    }
    if (port_ != nullptr) {
      const auto vm_st = port_->query(kind, slot);
      if (vm_st.status.ok() && vm_st.value.has_value()) {
        out->vm_inserted = vm_st.value->occupied;
      }
    }
  }

  media::MediaManager* manager_ = nullptr;
  media::IMediaPort* port_ = nullptr;
};

media::MediaMachineProfile build_media_profile() {
  media::MediaMachineProfile profile;
  profile.machine_id = std::string(CONFIG_NAME);
#ifdef USE_FLOPPY_DISK
  profile.slots.push_back({media::MediaKind::Floppy,
                           static_cast<std::uint32_t>(USE_FLOPPY_DISK)});
#endif
#ifdef USE_HARD_DISK
  profile.slots.push_back({media::MediaKind::HardDisk,
                           static_cast<std::uint32_t>(USE_HARD_DISK)});
#endif
#ifdef USE_TAPE
  profile.slots.push_back({media::MediaKind::Tape,
                           static_cast<std::uint32_t>(USE_TAPE)});
#endif
#ifdef USE_CART
  profile.slots.push_back({media::MediaKind::Cartridge,
                           static_cast<std::uint32_t>(USE_CART)});
#endif
#ifdef USE_QUICK_DISK
  profile.slots.push_back({media::MediaKind::QuickDisk,
                           static_cast<std::uint32_t>(USE_QUICK_DISK)});
#endif
#ifdef USE_COMPACT_DISC
  profile.slots.push_back({media::MediaKind::CompactDisc,
                           static_cast<std::uint32_t>(USE_COMPACT_DISC)});
#endif
#ifdef USE_LASER_DISC
  profile.slots.push_back({media::MediaKind::LaserDisc,
                           static_cast<std::uint32_t>(USE_LASER_DISC)});
#endif
#ifdef USE_BUBBLE
  profile.slots.push_back({media::MediaKind::Bubble,
                           static_cast<std::uint32_t>(USE_BUBBLE)});
#endif
  return profile;
}

}  // namespace

WinVm::~WinVm() {
  // The sound hooks borrow `sound_`: detach them before the members die
  // (`sound_` itself dies before `emu_` by declaration order).
  if (osd_ != nullptr) {
    osd_->set_sound_hooks(nullptr, nullptr, nullptr, nullptr);
  }
}

std::unique_ptr<WinVm> WinVm::create(const WinVmOptions& options,
                                     std::string* error) {
  std::string home = options.home;
  if (home.empty()) home = ".";
  while (home.size() > 1 &&
         (home.back() == '/' || home.back() == '\\')) {
    home.pop_back();
  }
  cpp_homedir = home;
  my_procname.clear();

  if (!options.config_path.empty()) {
    load_config(options.config_path.c_str());
  } else {
    initialize_config();
  }

  std::unique_ptr<WinVm> vm(new WinVm());
  vm->emu_.reset(new EMU());
  vm->osd_ = vm->emu_->get_osd();
  if (vm->osd_ == nullptr) {
    if (error != nullptr) *error = "the core VM has no OSD to draw into";
    return nullptr;
  }

  const MachineKey machine{"windows", CONFIG_NAME, "default"};
  const Status catalog_status =
      vm->device_catalog_.collect_from_vm(vm->emu_->get_vm(), machine, vm->memory_generation_);
  if (!catalog_status.ok()) {
    if (error != nullptr) {
      *error = "device catalog collection failed: " + catalog_status.detail;
    }
    return nullptr;
  }

  auto catalog = media::MediaCatalog::create();
  if (!catalog.status.ok() || !catalog.value.has_value()) {
    if (error != nullptr) {
      *error = "media catalog creation failed: " + catalog.status.detail;
    }
    return nullptr;
  }
  vm->media_catalog_ = *catalog.value;
  vm->media_manager_.reset(
      new media::MediaManager(vm->media_catalog_, build_media_profile()));
  vm->media_port_.reset(new WinCoreMediaPort(vm->emu_.get()));
  vm->media_ops_port_.reset(
      new WinMediaOpsPortAdapter(vm->media_manager_.get(), vm->media_port_.get()));
  vm->media_dispatcher_.reset(
      new mailbox::MailboxOpsDispatcher(nullptr, nullptr, vm->media_ops_port_.get()));
  auto keys = WinKeyController::create(vm->emu_.get());
  if (!keys.status.ok() || !keys.value.has_value()) {
    if (error != nullptr) {
      *error = "key controller creation failed: " + keys.status.detail;
    }
    return nullptr;
  }
  vm->keys_ = std::move(*keys.value);
  // Slice 5: the sound layer owns the OSD hooks (silence stub ends here).
  // A missing WASAPI endpoint is not fatal: the producer keeps counting so
  // the core output stays observable, and the metrics say so honestly.
  auto sound = WinSound::create(vm->emu_.get());
  if (!sound.status.ok() || !sound.value.has_value()) {
    if (error != nullptr) {
      *error = "sound layer creation failed: " + sound.status.detail;
    }
    return nullptr;
  }
  vm->sound_ = std::move(*sound.value);
  vm->osd_->set_sound_hooks(vm->sound_.get(), &WinSound::update_thunk,
                            &WinSound::mute_thunk, &WinSound::stop_thunk);
  // Slice 5: the window mouse feeds the OSD buffer the guest MOUSE device
  // reads. The original defaults to disabled with a menu toggle; the pilot
  // has no menu, so capture starts enabled (zero motion until the window
  // reports any, and the buffer is latched per frame).
  vm->osd_->enable_mouse();
  return vm;
}

void WinVm::refresh_catalog() {
  device_catalog_.set_generation(memory_generation_);
}

bool WinVm::run_frame() {
  if (emu_ == nullptr || osd_ == nullptr) return false;
  // The pending window motion lands in the OSD buffer before the core runs
  // this frame (one frame of motion per frame; the latch is cleared so a
  // still host mouse reads as still, never as stale drift).
  if (int32_t* mouse = osd_->get_mouse_buffer()) {
    if (osd_->is_mouse_enabled()) {
      mouse[0] = mouse_dx_;
      mouse[1] = mouse_dy_;
    } else {
      mouse[0] = 0;
      mouse[1] = 0;
    }
    mouse[2] = static_cast<int32_t>(mouse_buttons_);
  }
  mouse_dx_ = 0;
  mouse_dy_ = 0;
  // Tap auto-releases land before the core runs this frame (mac
  // on_frame_begin parity); bridge-held codes the core AutoKey delivery
  // cleared are re-asserted right after the core ran.
  if (keys_ != nullptr) keys_->process_scheduled_releases(frame_count_);
  emu_->run();
  if (keys_ != nullptr) keys_->reassert_held_keys();
  emu_->draw_screen();
  ++frame_count_;
  // Virtual time advances with the duration of the frame (the fixed-point
  // rule of the mac stepper: the interval is in 1/1024 ms).
  std::uint32_t interval = static_cast<std::uint32_t>(emu_->get_frame_interval());
  if (interval == 0) interval = 17066u;
  virtual_remainder_ += static_cast<std::uint64_t>(interval) * 1000u;
  const std::uint64_t elapsed_us = virtual_remainder_ >> 10;
  virtual_remainder_ -= elapsed_us << 10;
  virtual_us_ += elapsed_us;
  screen_width_ = static_cast<std::uint32_t>(osd_->screen_width());
  screen_height_ = static_cast<std::uint32_t>(osd_->screen_height());
  screen_pixels_ =
      reinterpret_cast<const std::uint32_t*>(osd_->screen_buffer());
  return true;
}

std::string WinVm::catalog_json() {
  std::shared_ptr<const SemanticCatalog> catalog = device_catalog_.snapshot();
  if (catalog == nullptr) return "{}";
  return serialize_semantic_catalog_json(*catalog);
}

std::string WinVm::handle_media(const std::string& topic, const std::string& payload,
                                std::uint64_t frame_index) {
  if (media_dispatcher_ == nullptr) {
    std::ostringstream os;
    os << "{\"protocol_version\":1,\"command\":\"media.mount\",\"request_id\":\"\","
       << "\"status\":\"error\",\"error_code\":\"Unavailable\","
       << "\"error\":\"media controller is not enabled\","
       << "\"kind\":\"floppy\",\"slot\":0,\"bank\":0,"
       << "\"occupied\":false,\"vm_inserted\":false,\"path\":\"\",\"label\":\"\","
       << "\"operation_layer\":\"neo.mailbox.common_ops\","
       << "\"frame_index\":" << frame_index << "}";
    return os.str();
  }
  mailbox::MailboxMessage message{topic, payload};
  const mailbox::MailboxMessage reply =
      media_dispatcher_->dispatch(message, frame_index);
  if (reply.payload.empty()) return "{}";
  return reply.payload;
}

std::string WinVm::handle_reset(const std::string& payload, std::uint64_t frame_index,
                                const std::string& outer_request_id) {
  (void)outer_request_id;
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  std::string request_id;
  auto it = params.find("request_id");
  if (it == params.end()) it = params.find("id");
  if (it != params.end()) request_id = it->second;
  if (!parsed.ok()) {
    return format_reset_reply_json(request_id, parsed, "hard", reset_count_,
                                   memory_generation_, 0, frame_index);
  }
  std::string kind_str;
  it = params.find("kind");
  if (it == params.end()) it = params.find("reset_kind");
  if (it == params.end()) it = params.find("mode");
  if (it != params.end()) kind_str = to_lower_ascii(trim_ascii(it->second));
  bool special = false;
  if (kind_str.empty() || kind_str == "hard" || kind_str == "normal" ||
      kind_str == "cold" || kind_str == "reset") {
    special = false;
  } else if (kind_str == "special" || kind_str == "nmi" || kind_str == "soft") {
    special = true;
  } else {
    return format_reset_reply_json(
        request_id, invalid_arg("unsupported reset kind (expected hard or special): " + kind_str),
        "hard", reset_count_, memory_generation_, 0, frame_index);
  }
  if (emu_ == nullptr) {
    return format_reset_reply_json(
        request_id, Status{Status::Unavailable, "the core VM is not built"},
        special ? "special" : "hard", reset_count_, memory_generation_, 0,
        frame_index);
  }
  Status status;
  std::uint64_t released_keys = 0;
  if (special) {
#ifdef USE_SPECIAL_RESET
    emu_->special_reset();
#else
    status = Status{Status::Unsupported, "the core VM has no special reset"};
#endif
  } else {
    // Hard reset releases held control-plane keys first (mac parity).
    if (keys_ != nullptr) released_keys = keys_->release_all_keys();
    emu_->reset();
  }
  if (status.ok()) {
    ++reset_count_;
    ++memory_generation_;
    refresh_catalog();
  }
  return format_reset_reply_json(request_id, status, special ? "special" : "hard",
                                 reset_count_, memory_generation_, released_keys,
                                 frame_index);
}

namespace {

struct WinRawStateRead {
  Status status;
  ByteBuffer data;
  std::uint64_t byte_count = 0;
  std::string resolved_target_key;
  std::string resolved_device_name;
  std::uint64_t target_size_bytes = 0;
  bool partial = false;
};

WinRawStateRead read_raw_serialized_state(EMU* emu, const std::string& raw_target_key,
                                          std::uint64_t offset_bytes,
                                          std::uint64_t length_bytes,
                                          std::uint64_t* temp_counter) {
  WinRawStateRead out;
  if (emu == nullptr || emu->get_vm() == nullptr) {
    out.status = Status{Status::Unavailable, "the core VM is not built"};
    return out;
  }
  VM_TEMPLATE* vm = emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  const std::string requested_lower = to_lower_ascii(raw_target_key);
  constexpr char kStateSuffix[] = ".state";
  std::string state_device_key;
  if (requested_lower.size() >= sizeof(kStateSuffix) - 1u &&
      requested_lower.compare(requested_lower.size() - (sizeof(kStateSuffix) - 1u),
                              sizeof(kStateSuffix) - 1u, kStateSuffix) == 0) {
    state_device_key = requested_lower.substr(
        0, requested_lower.size() - (sizeof(kStateSuffix) - 1u));
  }
  if (state_device_key.empty()) {
    out.status = Status{Status::Unavailable,
                        "slice 3 raw reads support serialized_state (.state) only: " +
                            raw_target_key};
    return out;
  }
  DEVICE* selected = nullptr;
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    const bool is_primary = dev == primary_cpu;
    if (device_matches_key(dev, is_primary, canonical_device_key(dev, is_primary),
                           state_device_key)) {
      selected = dev;
      break;
    }
  }
  if (selected == nullptr) {
    out.status = Status{Status::Unavailable,
                        "unknown raw serialized-state target: " + raw_target_key};
    return out;
  }
  out.resolved_target_key = "dev:" + std::to_string(selected->this_device_id) + ".state";
  out.resolved_device_name = selected->get_device_name() != nullptr
                                 ? std::string(selected->get_device_name())
                                 : std::string("DEVICE");
  ByteBuffer state;
  const Status captured =
      capture_serialized_device_state(selected, &state, temp_counter);
  if (!captured.ok()) {
    out.status = captured;
    return out;
  }
  out.target_size_bytes = state.size();
  if (state.empty()) {
    out.status = Status{Status::Unavailable,
                        "device process_state exposes no serialized bytes"};
    return out;
  }
  if (offset_bytes >= state.size()) {
    out.status = invalid_arg("serialized device state offset exceeds target size");
    return out;
  }
  const std::uint64_t available = state.size() - offset_bytes;
  const bool partial = length_bytes > available;
  const std::uint64_t to_read = partial ? available : length_bytes;
  const std::size_t begin = static_cast<std::size_t>(offset_bytes);
  const std::size_t end = begin + static_cast<std::size_t>(to_read);
  out.data.assign(state.begin() + static_cast<std::ptrdiff_t>(begin),
                  state.begin() + static_cast<std::ptrdiff_t>(end));
  out.byte_count = to_read;
  out.partial = partial;
  out.status = partial
                   ? Status{Status::InvalidArgument,
                            "raw serialized-state read clamped to target end (partial read; no zero-fill)"}
                   : Status{};
  return out;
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

}  // namespace

std::string WinVm::handle_observe_memory(const std::string& payload,
                                         const std::string& outer_request_id) {
  (void)outer_request_id;
  constexpr std::uint64_t kMaxReadBytes = 4u * 1024u * 1024u;
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  const std::string request_id = get_param("request_id", "id");
  auto err_reply = [&](const Status& st) -> std::string {
    WinMemoryReadReply err;
    err.request_id = request_id;
    err.status = st;
    err.source = "semantic_declaration";
    return format_memory_reply_json(err);
  };
  if (!parsed.ok()) return err_reply(parsed);

  const std::string named_str = get_param("named_state_value", "state_value");
  bool named_state = false;
  if (!named_str.empty()) (void)parse_bool_flag(named_str, &named_state);
  if (named_state) {
    return err_reply(Status{Status::Unsupported,
                            "named state value reads are not supported in slice 3"});
  }

  std::string device_key = get_param("device_key", "device");
  std::string target_key = get_param("target_key", "target");
  const std::string kind_str = to_lower_ascii(get_param("target_kind", "kind"));
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  if (kind_str == "register" || kind_str == "reg") {
    target_kind = SemanticTargetKind::Register;
  } else if (!kind_str.empty() && kind_str != "region") {
    return err_reply(invalid_arg("unknown target_kind (expected region or register): " + kind_str));
  }
  std::uint64_t offset_bytes = 0;
  std::uint64_t length_bytes = 0;
  const std::string offset_str = get_param("offset_bytes", "offset");
  if (!offset_str.empty() && !parse_u64(offset_str, &offset_bytes)) {
    return err_reply(invalid_arg("invalid offset value: " + offset_str));
  }
  const std::string len_str = get_param("length_bytes", "length");
  if (!len_str.empty() && !parse_u64(len_str, &length_bytes)) {
    return err_reply(invalid_arg("missing or invalid length value: " + len_str));
  }
  if (len_str.empty() || length_bytes == 0 || length_bytes > kMaxReadBytes) {
    return err_reply(invalid_arg("memory read length must be in [1, max_read_bytes]"));
  }
  const std::string gen_str = get_param("generation", "machine_generation");
  std::uint64_t expected_generation = 0;
  if (!gen_str.empty() && !parse_u64(gen_str, &expected_generation)) {
    return err_reply(invalid_arg("invalid generation value: " + gen_str));
  }
  if (expected_generation != 0 && expected_generation != memory_generation_) {
    WinMemoryReadReply stale;
    stale.request_id = request_id;
    stale.status = Status{Status::StaleGeneration, "VM memory generation mismatch"};
    stale.device_key = device_key;
    stale.target_kind = target_kind;
    stale.target_key = target_key;
    stale.generation = memory_generation_;
    stale.offset_bytes = offset_bytes;
    stale.logical_length_bytes = length_bytes;
    return format_memory_reply_json(stale);
  }
  const std::string mode_str = to_lower_ascii(get_param("mode"));
  bool force_raw = (mode_str == "raw");
  const std::string raw_flag = get_param("force_raw");
  if (!raw_flag.empty()) (void)parse_bool_flag(raw_flag, &force_raw);
  bool permit_side_effects = false;
  const std::string side_str = get_param("permit_side_effects");
  if (!side_str.empty()) (void)parse_bool_flag(side_str, &permit_side_effects);

  std::shared_ptr<const SemanticCatalog> catalog = device_catalog_.snapshot();
  const std::string catalog_digest =
      catalog != nullptr ? catalog->digest : std::string();

  auto do_raw = [&](const std::string& source,
                    const std::string& fallback_reason) -> std::string {
    WinMemoryReadReply reply;
    reply.request_id = request_id;
    reply.source = source;
    reply.semantic_declared = false;
    reply.fallback_used = (source == "raw_fallback");
    reply.fallback_reason = fallback_reason;
    reply.device_key = device_key.empty() ? "main" : device_key;
    reply.target_kind = target_kind;
    reply.target_key = target_key;
    reply.offset_bytes = offset_bytes;
    reply.logical_length_bytes = length_bytes;
    reply.generation = memory_generation_;
    reply.catalog_digest = catalog_digest;

    std::string raw_target_key = device_key;
    const std::string requested_target = to_lower_ascii(target_key);
    if (requested_target == "state" || requested_target == "io") {
      raw_target_key += "." + requested_target;
    } else if (requested_target.size() >= 6u &&
               (requested_target.compare(requested_target.size() - 6u, 6u, ".state") == 0 ||
                (requested_target.size() >= 3u &&
                 requested_target.compare(requested_target.size() - 3u, 3u, ".io") == 0))) {
      raw_target_key = target_key;
    }
    WinRawStateRead raw = read_raw_serialized_state(
        emu_.get(), raw_target_key, offset_bytes, length_bytes, &state_temp_counter_);
    if (raw.status.code == Status::Unavailable && !target_key.empty() &&
        raw_target_key != target_key) {
      WinRawStateRead by_target = read_raw_serialized_state(
          emu_.get(), target_key, offset_bytes, length_bytes, &state_temp_counter_);
      if (by_target.status.ok() || by_target.byte_count > 0) {
        raw = std::move(by_target);
      }
    }
    reply.resolved_target = raw.resolved_target_key;
    reply.resolved_device_name = raw.resolved_device_name;
    if (raw.byte_count == 0) {
      reply.status = raw.status.ok()
                         ? Status{Status::Unavailable, "raw memory read returned zero bytes"}
                         : raw.status;
      return format_memory_reply_json(reply);
    }
    reply.data = std::move(raw.data);
    reply.byte_count = raw.byte_count;
    reply.valid_ranges = {ValidRange{0u, raw.byte_count}};
    reply.sha256 = semantic_sha256_hex(Bytes{reply.data.data(), reply.data.size()});
    reply.partial = raw.partial;
    reply.status = raw.status;
    return format_memory_reply_json(reply);
  };

  if (!force_raw && catalog != nullptr) {
    for (const DeviceDescriptor& dev : catalog->devices) {
      if (dev.instance_key != device_key) continue;
      if (target_kind == SemanticTargetKind::Region) {
        for (const RegionDescriptor& region : dev.regions) {
          if (region.key != target_key) continue;
          WinMemoryReadReply reply;
          reply.request_id = request_id;
          reply.source = "semantic_declaration";
          reply.semantic_declared = true;
          reply.device_key = dev.instance_key;
          reply.target_kind = target_kind;
          reply.target_key = region.key;
          reply.resolved_target = dev.instance_key + "." + region.key;
          reply.resolved_device_name = dev.meaning;
          reply.generation = catalog->generation;
          reply.catalog_digest = catalog->digest;
          reply.offset_bytes = offset_bytes;
          reply.logical_length_bytes = length_bytes;
          reply.declared_device_type = dev.type_key;
          reply.declared_meaning = region.meaning;
          reply.declared_endian = to_string(region.endian);
          reply.declared_read_effect = to_string(region.read_effect);
          reply.declared_axes_count = region.axes.size();
          reply.declared_fields_count = region.fields.size();
          if (!region.readable) {
            reply.status = Status{Status::Unsupported, "declared target is not readable"};
            return format_memory_reply_json(reply);
          }
          if (region.read_effect != ReadEffect::None && !permit_side_effects) {
            reply.status = Status{Status::Unsupported,
                                  "declared target has non-none read_effect and permit_side_effects is false"};
            return format_memory_reply_json(reply);
          }
          if (offset_bytes >= region.byte_length ||
              length_bytes > region.byte_length - offset_bytes) {
            reply.status = invalid_arg("semantic region read out of declared bounds");
            return format_memory_reply_json(reply);
          }
          ReadRequest provider_req;
          provider_req.request_id = request_id;
          provider_req.target.kind = target_kind;
          provider_req.target.device_key = dev.instance_key;
          provider_req.target.target_key = region.key;
          provider_req.target.offset_bytes = offset_bytes;
          provider_req.target.length_bytes = length_bytes;
          provider_req.generation = catalog->generation;
          provider_req.permit_side_effects = permit_side_effects;
          ByteBuffer scratch(static_cast<std::size_t>(length_bytes), 0u);
          const ReadOutcome outcome = device_catalog_.read(
              provider_req, MutableBytes{scratch.data(), scratch.size()});
          if (!validate_read_outcome_contract(outcome, length_bytes)) {
            reply.status = Status{Status::InvalidArgument,
                                  "semantic provider violated ReadOutcome valid_ranges contract"};
            return format_memory_reply_json(reply);
          }
          if (outcome.byte_count == 0) {
            reply.status = outcome.status.ok()
                               ? Status{Status::Unavailable, "semantic provider returned zero bytes"}
                               : outcome.status;
            return format_memory_reply_json(reply);
          }
          reply.data.assign(scratch.begin(),
                            scratch.begin() + static_cast<std::ptrdiff_t>(outcome.byte_count));
          reply.byte_count = outcome.byte_count;
          reply.valid_ranges = outcome.valid_ranges;
          reply.sha256 = semantic_sha256_hex(Bytes{reply.data.data(), reply.data.size()});
          reply.partial = (outcome.byte_count < length_bytes);
          reply.status = outcome.status;
          return format_memory_reply_json(reply);
        }
      } else {
        for (const RegisterDescriptor& reg : dev.registers) {
          if (reg.key != target_key) continue;
          WinMemoryReadReply reply;
          reply.request_id = request_id;
          reply.source = "semantic_declaration";
          reply.semantic_declared = true;
          reply.device_key = dev.instance_key;
          reply.target_kind = target_kind;
          reply.target_key = reg.key;
          reply.resolved_target = dev.instance_key + "." + reg.key;
          reply.resolved_device_name = dev.meaning;
          reply.generation = catalog->generation;
          reply.catalog_digest = catalog->digest;
          reply.offset_bytes = offset_bytes;
          reply.logical_length_bytes = length_bytes;
          reply.declared_device_type = dev.type_key;
          reply.declared_meaning = reg.meaning;
          reply.declared_endian = to_string(reg.endian);
          reply.declared_read_effect = to_string(reg.read_effect);
          reply.declared_axes_count = 0;
          reply.declared_fields_count = reg.fields.size();
          const std::uint64_t declared_length =
              (static_cast<std::uint64_t>(reg.width_bits) + 7u) / 8u;
          if (!reg.readable) {
            reply.status = Status{Status::Unsupported, "declared target is not readable"};
            return format_memory_reply_json(reply);
          }
          if (reg.read_effect != ReadEffect::None && !permit_side_effects) {
            reply.status = Status{Status::Unsupported,
                                  "declared target has non-none read_effect and permit_side_effects is false"};
            return format_memory_reply_json(reply);
          }
          if (offset_bytes != 0 || length_bytes != declared_length) {
            reply.status = invalid_arg("register read requires offset=0 and length=ceil(width_bits/8)");
            return format_memory_reply_json(reply);
          }
          ReadRequest provider_req;
          provider_req.request_id = request_id;
          provider_req.target.kind = target_kind;
          provider_req.target.device_key = dev.instance_key;
          provider_req.target.target_key = reg.key;
          provider_req.target.offset_bytes = offset_bytes;
          provider_req.target.length_bytes = length_bytes;
          provider_req.generation = catalog->generation;
          provider_req.permit_side_effects = permit_side_effects;
          ByteBuffer scratch(static_cast<std::size_t>(length_bytes), 0u);
          const ReadOutcome outcome = device_catalog_.read(
              provider_req, MutableBytes{scratch.data(), scratch.size()});
          if (!validate_read_outcome_contract(outcome, length_bytes)) {
            reply.status = Status{Status::InvalidArgument,
                                  "semantic provider violated ReadOutcome valid_ranges contract"};
            return format_memory_reply_json(reply);
          }
          if (outcome.byte_count == 0) {
            reply.status = outcome.status.ok()
                               ? Status{Status::Unavailable, "semantic provider returned zero bytes"}
                               : outcome.status;
            return format_memory_reply_json(reply);
          }
          reply.data.assign(scratch.begin(),
                            scratch.begin() + static_cast<std::ptrdiff_t>(outcome.byte_count));
          reply.byte_count = outcome.byte_count;
          reply.valid_ranges = outcome.valid_ranges;
          reply.sha256 = semantic_sha256_hex(Bytes{reply.data.data(), reply.data.size()});
          reply.partial = (outcome.byte_count < length_bytes);
          reply.status = outcome.status;
          return format_memory_reply_json(reply);
        }
      }
    }
    return do_raw("raw_fallback", "undeclared_device_or_region");
  }

  if (force_raw) {
    return do_raw("explicit_raw", std::string());
  }
  return do_raw("raw_fallback", "no_semantic_provider");
}

std::string WinVm::handle_device_dump(const std::string& payload,
                                      const std::string& outer_request_id) {
  (void)outer_request_id;
  constexpr std::uint64_t kMaxDumpBytes = 256u * 1024u;
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  const std::string request_id = get_param("request_id", "id");
  if (!parsed.ok()) return build_dump_error_json(request_id, parsed);
  const std::string device_key = get_param("device_key", "device");
  const std::string target_key = get_param("target_key", "target");
  if (device_key.empty() || target_key.empty()) {
    return build_dump_error_json(
        request_id, invalid_arg("device dump requires device_key and target_key"));
  }
  const std::string kind_str = to_lower_ascii(get_param("target_kind", "kind"));
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  if (kind_str == "register" || kind_str == "reg") {
    target_kind = SemanticTargetKind::Register;
  } else if (!kind_str.empty() && kind_str != "region") {
    return build_dump_error_json(
        request_id, invalid_arg("unknown target_kind (expected region or register): " + kind_str));
  }
  std::uint64_t offset_bytes = 0;
  std::uint64_t length_bytes = 0;
  const std::string offset_str = get_param("offset_bytes", "offset");
  if (!offset_str.empty() && !parse_u64(offset_str, &offset_bytes)) {
    return build_dump_error_json(request_id, invalid_arg("invalid offset_bytes: " + offset_str));
  }
  const std::string len_str = get_param("length_bytes", "length");
  if (!len_str.empty() && !parse_u64(len_str, &length_bytes)) {
    return build_dump_error_json(request_id, invalid_arg("invalid length_bytes: " + len_str));
  }
  std::shared_ptr<const SemanticCatalog> catalog = device_catalog_.snapshot();
  if (catalog == nullptr) {
    return build_dump_error_json(
        request_id, Status{Status::Unavailable, "no semantic catalog snapshot"});
  }
  const DeviceDescriptor* dev_ptr = nullptr;
  for (const DeviceDescriptor& dev : catalog->devices) {
    if (dev.instance_key == device_key) {
      dev_ptr = &dev;
      break;
    }
  }
  if (dev_ptr == nullptr) {
    return build_dump_error_json(
        request_id, Status{Status::Unavailable, "unknown declared device_key: " + device_key});
  }
  const RegionDescriptor* region_ptr = nullptr;
  const RegisterDescriptor* reg_ptr = nullptr;
  if (target_kind == SemanticTargetKind::Region) {
    for (const RegionDescriptor& region : dev_ptr->regions) {
      if (region.key == target_key) {
        region_ptr = &region;
        break;
      }
    }
    if (region_ptr == nullptr) {
      return build_dump_error_json(
          request_id, Status{Status::Unavailable, "unknown region target: " + target_key});
    }
    if (length_bytes == 0) length_bytes = region_ptr->byte_length;
  } else {
    for (const RegisterDescriptor& reg : dev_ptr->registers) {
      if (reg.key == target_key) {
        reg_ptr = &reg;
        break;
      }
    }
    if (reg_ptr == nullptr) {
      return build_dump_error_json(
          request_id, Status{Status::Unavailable, "unknown register target: " + target_key});
    }
    const std::uint64_t reg_bytes =
        (static_cast<std::uint64_t>(reg_ptr->width_bits) + 7u) / 8u;
    if (length_bytes == 0) length_bytes = reg_bytes;
  }
  if (length_bytes == 0 || length_bytes > kMaxDumpBytes) {
    return build_dump_error_json(
        request_id, invalid_arg("device dump length exceeds max_read_bytes"));
  }
  ReadRequest provider_req;
  provider_req.request_id = request_id;
  provider_req.target.kind = target_kind;
  provider_req.target.device_key = device_key;
  provider_req.target.target_key = target_key;
  provider_req.target.offset_bytes = offset_bytes;
  provider_req.target.length_bytes = length_bytes;
  provider_req.generation = catalog->generation;
  ByteBuffer scratch(static_cast<std::size_t>(length_bytes), 0u);
  const ReadOutcome outcome = device_catalog_.read(
      provider_req, MutableBytes{scratch.data(), scratch.size()});
  if (!validate_read_outcome_contract(outcome, length_bytes)) {
    return build_dump_error_json(
        request_id, Status{Status::InvalidArgument,
                            "semantic provider violated ReadOutcome valid_ranges contract"});
  }
  if (outcome.byte_count == 0) {
    return build_dump_error_json(
        request_id, outcome.status.ok()
                        ? Status{Status::Unavailable, "semantic provider returned zero bytes"}
                        : outcome.status);
  }
  ByteBuffer packed(scratch.begin(),
                    scratch.begin() + static_cast<std::ptrdiff_t>(outcome.byte_count));
  DecodedDump dump;
  if (target_kind == SemanticTargetKind::Region) {
    dump = decode_semantic_region(*region_ptr, Bytes{packed.data(), packed.size()},
                                  offset_bytes, length_bytes, outcome.valid_ranges);
  } else {
    dump = decode_semantic_register(*reg_ptr, Bytes{packed.data(), packed.size()},
                                    outcome.valid_ranges);
  }
  if (!dump.status.ok()) {
    return build_dump_error_json(request_id, dump.status);
  }
  return serialize_decoded_dump_json(dump, request_id, catalog->generation, catalog->digest);
}

std::string WinVm::handle_key(const std::string& topic,
                                     const std::string& payload,
                                     std::uint64_t frame_index) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  WinKeyCommandRequest request;
  request.request_id = get_param("request_id", "id");
  auto err_reply = [&](const Status& st) -> std::string {
    WinKeyCommandReply err;
    err.request_id = request.request_id;
    err.action = request.action;
    err.frame_index = frame_index;
    err.status = st;
    err.json_payload = format_key_reply_json(err);
    return err.json_payload;
  };
  if (!parsed.ok()) return err_reply(parsed);
  const std::string action_str = get_param("action", "phase");
  const auto parsed_action = parse_key_action(action_str);
  if (!parsed_action.has_value()) {
    return err_reply(invalid_arg(
        "unsupported key action (expected down, up, tap, or release_all): " +
        action_str));
  }
  request.action = *parsed_action;
  request.virtual_key = get_param("virtual_key", "key");
  if (request.virtual_key.empty()) request.virtual_key = get_param("vk");
  const std::string repeat_str = get_param("repeat");
  if (!repeat_str.empty() && !parse_bool_flag(repeat_str, &request.repeat)) {
    return err_reply(invalid_arg("invalid repeat flag: " + repeat_str));
  }
  const std::string hold_str = get_param("hold_frames", "frames");
  if (!hold_str.empty()) {
    std::uint64_t hold_val = 0;
    if (!parse_u64(hold_str, &hold_val) || hold_val > 600u) {
      return err_reply(invalid_arg(
          "invalid hold_frames value (expected 0..600): " + hold_str));
    }
    request.hold_frames = static_cast<std::uint32_t>(hold_val);
  }
  const std::string mod_str = get_param("modifiers");
  if (!mod_str.empty()) {
    std::uint64_t mod_val = 0;
    if (!parse_u64(mod_str, &mod_val)) {
      return err_reply(invalid_arg("invalid modifiers value: " + mod_str));
    }
    request.modifiers = static_cast<std::uint32_t>(mod_val);
  }
  const std::string gen_str = get_param("generation", "binding_generation");
  if (!gen_str.empty() && !parse_u64(gen_str, &request.expected_generation)) {
    return err_reply(invalid_arg("invalid generation value: " + gen_str));
  }
  if (keys_ == nullptr) {
    return err_reply(Status{Status::Unavailable, "key controller is not enabled"});
  }
  const WinKeyCommandReply reply = keys_->send_key(topic, request, frame_index);
  return reply.json_payload;
}

std::string WinVm::handle_text_send(const std::string& payload) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  const std::string request_id = get_param("request_id", "id");
  if (!parsed.ok()) {
    return format_auto_key_reply_json(request_id, parsed, false, 0, false,
                                      false, 0);
  }
  if (keys_ == nullptr) {
    return format_auto_key_reply_json(
        request_id, Status{Status::Unavailable, "key controller is not enabled"},
        false, 0, false, false, 0);
  }
  std::string normalized;
  std::string error;
  if (!normalize_auto_key_text(get_param("text"), &normalized, &error)) {
    return format_auto_key_reply_json(request_id, invalid_arg(error), false, 0,
                                      false, false, 0);
  }
  const Status sent = keys_->auto_key_send(normalized);
  return format_auto_key_reply_json(request_id, sent, sent.ok(),
                                    normalized.size(), false, false, 0);
}

std::string WinVm::handle_text_stop(const std::string& payload) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  const std::string request_id = get_param("request_id", "id");
  if (keys_ == nullptr) {
    return format_auto_key_reply_json(
        request_id, Status{Status::Unavailable, "key controller is not enabled"},
        false, 0, false, false, 0);
  }
  const Status stopped = parsed.ok() ? keys_->auto_key_stop() : parsed;
  bool running = false;
  std::uint32_t pending_events = 0;
  const Status queried = stopped.ok()
                             ? keys_->auto_key_status(&running, &pending_events)
                             : stopped;
  return format_auto_key_reply_json(request_id, stopped, false, 0, queried.ok(),
                                    running, pending_events);
}

std::string WinVm::handle_text_status(const std::string& payload) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };
  const std::string request_id = get_param("request_id", "id");
  if (keys_ == nullptr) {
    return format_auto_key_reply_json(
        request_id, Status{Status::Unavailable, "key controller is not enabled"},
        false, 0, false, false, 0);
  }
  bool running = false;
  std::uint32_t pending_events = 0;
  const Status queried = parsed.ok()
                             ? keys_->auto_key_status(&running, &pending_events)
                             : parsed;
  return format_auto_key_reply_json(request_id, queried, false, 0, queried.ok(),
                                    running, pending_events);
}

std::string WinVm::handle_observe_sound() {
  if (sound_ == nullptr) {
    return "{\"protocol_version\":1,\"command\":\"observe.sound\","
           "\"status\":\"error\",\"error\":{\"code\":\"Unavailable\",\"detail\":"
           "\"the sound layer is not enabled\"}}";
  }
  return format_sound_metrics_json(sound_->metrics());
}

std::string WinVm::handle_observe_input() {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"observe.input\",";
  os << "\"status\":\"ok\",";
  if (osd_ != nullptr) {
    const int32_t* mouse = osd_->get_mouse_buffer();
    os << "\"mouse\":{";
    os << "\"x\":" << (mouse != nullptr ? mouse[0] : 0) << ",";
    os << "\"y\":" << (mouse != nullptr ? mouse[1] : 0) << ",";
    os << "\"buttons\":"
       << (mouse != nullptr ? static_cast<std::uint32_t>(mouse[2]) : 0) << ",";
    os << "\"enabled\":" << (osd_->is_mouse_enabled() ? "true" : "false")
       << ",";
    os << "\"motion_events\":" << mouse_motion_events_ << ",";
    os << "\"motion_units\":" << mouse_motion_units_;
    os << "},";
  } else {
    os << "\"mouse\":null,";
  }
  os << "\"physical_held\":[";
  bool first = true;
  if (keys_ != nullptr) {
    for (const std::string& name : keys_->physical_held_keys()) {
      if (!first) os << ",";
      first = false;
      os << json_string(name);
    }
  }
  os << "],";
  os << "\"physical_unknown\":"
     << (keys_ != nullptr ? keys_->physical_unknown_keys() : 0) << ",";
  os << "\"physical_stray_ups\":"
     << (keys_ != nullptr ? keys_->physical_stray_ups() : 0) << ",";
  os << "\"mailbox_held\":" << (keys_ != nullptr ? keys_->held_key_count() : 0);
  os << "}";
  return os.str();
}

void WinVm::physical_key_down(int code, bool extended, bool repeat) {
  if (keys_ != nullptr) (void)keys_->physical_key_down(code, extended, repeat);
}

void WinVm::physical_key_up(int code, bool extended) {
  if (keys_ != nullptr) (void)keys_->physical_key_up(code, extended);
}

std::uint64_t WinVm::release_physical_keys() {
  if (keys_ == nullptr) return 0;
  return keys_->release_physical_keys();
}

void WinVm::add_mouse_motion(std::int32_t dx, std::int32_t dy) {
  if (dx != 0 || dy != 0) {
    ++mouse_motion_events_;
    const auto ax = dx < 0 ? -static_cast<std::int64_t>(dx) : dx;
    const auto ay = dy < 0 ? -static_cast<std::int64_t>(dy) : dy;
    mouse_motion_units_ += static_cast<std::uint64_t>(ax + ay);
  }
  // Clamp the per-frame accumulation to half the guest window (the mac
  // rule), so one wild frame cannot wedge the latch off-scale.
  std::int32_t limit = 0;
  if (osd_ != nullptr) {
    const int width = osd_->get_vm_window_width();
    const int height = osd_->get_vm_window_height();
    limit = std::max(width, height) / 2;
  }
  mouse_dx_ += dx;
  mouse_dy_ += dy;
  if (limit > 0) {
    mouse_dx_ = std::max(-limit, std::min(limit, mouse_dx_));
    mouse_dy_ = std::max(-limit, std::min(limit, mouse_dy_));
  }
}

void WinVm::set_mouse_buttons(std::uint32_t buttons) {
  mouse_buttons_ = buttons;
}

std::string WinVm::sound_status_line() const {
  if (sound_ == nullptr) return "sound unavailable (no sound layer)";
  return sound_->status_line();
}

namespace {

struct WinRawTarget {
  std::string key;
  std::string device_name;
  std::int32_t device_id = -1;
  std::uint64_t size_bytes = 0;
  bool is_cpu = false;
};

}  // namespace

std::string WinVm::handle_observe_targets() {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"observe.targets\",";
  if (emu_ == nullptr || emu_->get_vm() == nullptr) {
    os << "\"status\":\"error\",";
    os << "\"semantic_error\":{\"code\":\"Unavailable\",\"detail\":"
       << json_string("the core VM is not built") << "},";
    os << "\"raw_generation\":" << memory_generation_ << ",";
    os << "\"raw_targets\":[],\"raw_devices\":[],\"semantic_catalog\":null}";
    return os.str();
  }
  // Raw inventory: the serialized-state (`.state`) surface only. Debugger
  // live reads (`main`, `vram`, `.io`) stay Unsupported on this port, so
  // they are not advertised as targets.
  VM_TEMPLATE* vm = emu_->get_vm();
  std::vector<WinRawTarget> targets;
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    ByteBuffer state;
    const Status captured =
        capture_serialized_device_state(dev, &state, &state_temp_counter_);
    if (!captured.ok() || state.empty()) continue;
    WinRawTarget target;
    target.key = "dev:" + std::to_string(dev->this_device_id) + ".state";
    target.device_name = dev->get_device_name() != nullptr
                             ? std::string(dev->get_device_name())
                             : std::string("DEVICE");
    target.device_id = dev->this_device_id;
    target.size_bytes = state.size();
    target.is_cpu = dev->is_cpu();
    targets.push_back(std::move(target));
  }
  os << "\"status\":\"ok\",";
  os << "\"raw_generation\":" << memory_generation_ << ",";
  os << "\"raw_targets\":[";
  for (std::size_t i = 0; i < targets.size(); ++i) {
    if (i > 0) os << ",";
    os << "{\"key\":" << json_string(targets[i].key)
       << ",\"device_name\":" << json_string(targets[i].device_name)
       << ",\"device_id\":" << targets[i].device_id
       << ",\"size_bytes\":" << targets[i].size_bytes
       << ",\"is_cpu\":" << (targets[i].is_cpu ? "true" : "false")
       << ",\"address_space\":\"serialized_state\""
       << ",\"read_requires_side_effects\":false}";
  }
  os << "],";
  os << "\"raw_devices\":[";
  bool first_device = true;
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    if (!first_device) os << ",";
    first_device = false;
    const std::string device_name = dev->get_device_name() != nullptr
                                        ? std::string(dev->get_device_name())
                                        : std::string("DEVICE");
    os << "{\"instance_key\":" << json_string("dev:" + std::to_string(dev->this_device_id))
       << ",\"device_name\":" << json_string(device_name)
       << ",\"device_id\":" << dev->this_device_id
       << ",\"is_cpu\":" << (dev->is_cpu() ? "true" : "false")
       << ",\"memory_spaces\":[";
    bool first_space = true;
    for (const WinRawTarget& target : targets) {
      if (target.device_id != dev->this_device_id) continue;
      if (!first_space) os << ",";
      first_space = false;
      os << "{\"key\":" << json_string(target.key)
         << ",\"address_space\":\"serialized_state\""
         << ",\"size_bytes\":" << target.size_bytes
         << ",\"read_requires_side_effects\":false}";
    }
    os << "],\"state_values\":[],\"no_readable_state_reason\":";
    if (first_space) {
      os << json_string(
          "device process_state produced no bytes; named debugger state "
          "reads are not supported on this port");
    } else {
      os << "null";
    }
    os << "}";
  }
  os << "],";
  std::shared_ptr<const SemanticCatalog> catalog = device_catalog_.snapshot();
  if (catalog != nullptr) {
    os << "\"semantic_catalog\":{\"generation\":" << catalog->generation
       << ",\"digest\":" << json_string(catalog->digest)
       << ",\"devices\":[";
    for (std::size_t i = 0; i < catalog->devices.size(); ++i) {
      if (i > 0) os << ",";
      const DeviceDescriptor& d = catalog->devices[i];
      os << "{\"instance_key\":" << json_string(d.instance_key)
         << ",\"type_key\":" << json_string(d.type_key)
         << ",\"regions\":[";
      for (std::size_t r = 0; r < d.regions.size(); ++r) {
        if (r > 0) os << ",";
        os << "{\"key\":" << json_string(d.regions[r].key)
           << ",\"byte_length\":" << d.regions[r].byte_length
           << ",\"readable\":" << (d.regions[r].readable ? "true" : "false")
           << ",\"read_effect\":" << json_string(to_string(d.regions[r].read_effect)) << "}";
      }
      os << "],\"registers\":[";
      for (std::size_t g = 0; g < d.registers.size(); ++g) {
        if (g > 0) os << ",";
        os << "{\"key\":" << json_string(d.registers[g].key)
           << ",\"width_bits\":" << d.registers[g].width_bits
           << ",\"readable\":" << (d.registers[g].readable ? "true" : "false")
           << ",\"read_effect\":" << json_string(to_string(d.registers[g].read_effect)) << "}";
      }
      os << "]}";
    }
    os << "]}";
  } else {
    os << "\"semantic_catalog\":null";
  }
  os << "}";
  return os.str();
}

std::uint32_t WinVm::window_width() const {
  if (emu_ == nullptr) return 0;
  const int width = emu_->get_vm_window_width();
  return width > 0 ? static_cast<std::uint32_t>(width) : 0;
}

std::uint32_t WinVm::window_height() const {
  if (emu_ == nullptr) return 0;
  const int height = emu_->get_vm_window_height();
  return height > 0 ? static_cast<std::uint32_t>(height) : 0;
}

}  // namespace neo::win
