#include "mac_cp_observe.hpp"

#include "mac_cp_vblank.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <sstream>
#include <unordered_set>

namespace neo::mac {
namespace {

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

Status io_err(const std::string& detail) {
  return Status{Status::Unavailable, detail};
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
  if (out.empty()) out = "req";
  return out;
}

Status write_file_bytes(const std::string& path, Bytes data) {
  if (path.empty()) return invalid("output file path is empty");
  std::FILE* fp = std::fopen(path.c_str(), "wb");
  if (fp == nullptr) {
    return io_err("failed to open artifact file for writing: " + path);
  }
  std::size_t written = 0;
  if (data.size > 0 && data.data != nullptr) {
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

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4)
// ---------------------------------------------------------------------------

inline std::uint32_t rotr32(std::uint32_t x, std::uint32_t n) {
  return (x >> n) | (x << (32u - n));
}

constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

// ---------------------------------------------------------------------------
// PNG helpers (IEEE CRC-32 + Adler-32 + big-endian writers)
// ---------------------------------------------------------------------------

void append_be32(ByteBuffer* out, std::uint32_t value) {
  out->push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
  out->push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
  out->push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
  out->push_back(static_cast<std::uint8_t>(value & 0xFFu));
}

std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t len, std::uint32_t init = 0u) {
  static const std::array<std::uint32_t, 256> kTable = []() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256u; ++i) {
      std::uint32_t c = i;
      for (int bit = 0; bit < 8; ++bit) {
        c = (c & 1u) != 0u ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      }
      table[i] = c;
    }
    return table;
  }();
  std::uint32_t crc = init ^ 0xFFFFFFFFu;
  for (std::size_t i = 0; i < len; ++i) {
    crc = kTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

std::uint32_t adler32_compute(const std::uint8_t* data, std::size_t len) {
  constexpr std::uint32_t kMod = 65521u;
  std::uint32_t a = 1u;
  std::uint32_t b = 0u;
  for (std::size_t i = 0; i < len; ++i) {
    a += data[i];
    if (a >= kMod) a -= kMod;
    b += a;
    if (b >= kMod) b -= kMod;
  }
  return (b << 16) | a;
}

void append_png_chunk(ByteBuffer* out, const char type[4], Bytes payload) {
  append_be32(out, static_cast<std::uint32_t>(payload.size));
  const std::size_t type_offset = out->size();
  out->push_back(static_cast<std::uint8_t>(type[0]));
  out->push_back(static_cast<std::uint8_t>(type[1]));
  out->push_back(static_cast<std::uint8_t>(type[2]));
  out->push_back(static_cast<std::uint8_t>(type[3]));
  if (payload.size > 0 && payload.data != nullptr) {
    out->insert(out->end(), payload.data, payload.data + payload.size);
  }
  const std::uint32_t crc =
      crc32_ieee(out->data() + type_offset, 4u + payload.size);
  append_be32(out, crc);
}

// ---------------------------------------------------------------------------
// Semantic catalog sink & digest
// ---------------------------------------------------------------------------

class CatalogCollectorSink final : public ISemanticSink {
 public:
  explicit CatalogCollectorSink(SemanticCatalog* catalog) : catalog_(catalog) {}

  Status declare_device(const DeviceDescriptor& descriptor) override {
    if (catalog_ == nullptr) return invalid("catalog sink target is null");
    if (descriptor.instance_key.empty() || descriptor.type_key.empty()) {
      return invalid("device descriptor requires non-empty type_key and instance_key");
    }
    if (!device_keys_.insert(descriptor.instance_key).second) {
      return invalid("duplicate device instance_key in semantic catalog: " +
                     descriptor.instance_key);
    }
    std::unordered_set<std::string> region_keys;
    for (const RegionDescriptor& region : descriptor.regions) {
      if (region.key.empty()) {
        return invalid("region descriptor key is empty on device " + descriptor.instance_key);
      }
      if (!region_keys.insert(region.key).second) {
        return invalid("duplicate region key on device " + descriptor.instance_key + ": " +
                       region.key);
      }
    }
    std::unordered_set<std::string> reg_keys;
    for (const RegisterDescriptor& reg : descriptor.registers) {
      if (reg.key.empty()) {
        return invalid("register descriptor key is empty on device " + descriptor.instance_key);
      }
      if (!reg_keys.insert(reg.key).second) {
        return invalid("duplicate register key on device " + descriptor.instance_key + ": " +
                       reg.key);
      }
    }
    catalog_->devices.push_back(descriptor);
    return Status{};
  }

 private:
  SemanticCatalog* catalog_ = nullptr;
  std::unordered_set<std::string> device_keys_;
};

std::string compute_catalog_digest(const SemanticCatalog& catalog) {
  std::ostringstream os;
  os << catalog.machine.platform << "|" << catalog.machine.variant << "|"
     << catalog.machine.configuration << "|" << catalog.generation << "\n";
  for (const DeviceDescriptor& dev : catalog.devices) {
    os << "D|" << dev.type_key << "|" << dev.instance_key << "|"
       << dev.schema_version << "|" << dev.meaning << "\n";
    for (const RegionDescriptor& r : dev.regions) {
      os << "R|" << r.key << "|" << r.byte_length << "|" << r.base_bit << "|"
         << to_string(r.endian) << "|" << to_string(r.read_effect) << "|"
         << (r.readable ? 1 : 0) << "|" << (r.writable ? 1 : 0) << "|"
         << r.meaning << "\n";
    }
    for (const RegisterDescriptor& g : dev.registers) {
      os << "G|" << g.key << "|" << g.width_bits << "|"
         << to_string(g.endian) << "|" << to_string(g.read_effect) << "|"
         << (g.readable ? 1 : 0) << "|" << (g.writable ? 1 : 0) << "|"
         << g.meaning << "\n";
    }
  }
  const std::string canonical = os.str();
  return sha256_hex(Bytes{
      reinterpret_cast<const std::uint8_t*>(canonical.data()),
      canonical.size()});
}

// ---------------------------------------------------------------------------
// Payload parsing (supports key=value tokens and flat JSON objects)
// ---------------------------------------------------------------------------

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
// `{"key": "value", "num": 123, "flag": true}`.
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

  // key=value whitespace-separated format (supports quoted values).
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

std::string format_memory_reply_json(const MacMemoryReadReply& r,
                                     bool include_inline_base64,
                                     const std::string& rel_bin_name) {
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
  os << "\"source\":" << json_string(to_string(r.source)) << ",";
  os << "\"semantic_declared\":" << (r.semantic_declared ? "true" : "false") << ",";
  os << "\"fallback_used\":" << (r.fallback_used ? "true" : "false") << ",";
  os << "\"fallback_reason\":"
     << (r.fallback_reason.empty() ? "null" : json_string(r.fallback_reason)) << ",";
  os << "\"device_key\":" << json_string(r.device_key) << ",";
  os << "\"target_kind\":" << json_string(to_string(r.target_kind)) << ",";
  os << "\"target_key\":" << json_string(r.target_key) << ",";
  os << "\"named_state_value\":" << (r.named_state_value ? "true" : "false") << ",";
  os << "\"state_value\":"
     << (r.named_state_value ? json_string(r.state_value) : "null") << ",";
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
  if (include_inline_base64 && !r.data.empty()) {
    os << "\"data_base64\":"
       << json_string(base64_encode(Bytes{r.data.data(), r.data.size()})) << ",";
  } else {
    os << "\"data_base64\":null,";
  }
  if (!rel_bin_name.empty() && r.byte_count > 0) {
    os << "\"data_ref\":{\"path\":" << json_string(rel_bin_name)
       << ",\"sha256\":" << json_string(r.sha256)
       << ",\"byte_count\":" << r.byte_count << "},";
  } else {
    os << "\"data_ref\":null,";
  }
  os << "\"sidecar_path\":"
     << (r.sidecar_path.empty() ? "null" : json_string(r.sidecar_path)) << ",";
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

std::string format_screenshot_reply_json(const MacScreenshotReply& r,
                                         bool include_inline_base64,
                                         const std::string& rel_png_name,
                                         const char* command_name = "observe.screenshot") {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":" << json_string(command_name) << ",";
  os << "\"request_id\":" << json_string(r.request_id) << ",";
  os << "\"status\":" << json_string(r.status.ok() ? "ok" : "error") << ",";
  os << "\"scale\":" << json_string(to_string(r.scale)) << ",";
  os << "\"source_width\":" << r.source_width << ",";
  os << "\"source_height\":" << r.source_height << ",";
  os << "\"width\":" << r.width << ",";
  os << "\"height\":" << r.height << ",";
  os << "\"format\":\"png\",";
  os << "\"frame_sequence\":" << r.frame_sequence << ",";
  os << "\"frame_index\":" << r.frame_index << ",";
  os << "\"byte_count\":" << r.png_bytes << ",";
  os << "\"sha256\":" << (r.png_sha256.empty() ? "null" : json_string(r.png_sha256)) << ",";
  if (include_inline_base64 && !r.png_data.empty()) {
    os << "\"data_base64\":"
       << json_string(base64_encode(Bytes{r.png_data.data(), r.png_data.size()})) << ",";
  } else {
    os << "\"data_base64\":null,";
  }
  if (!rel_png_name.empty() && r.status.ok()) {
    os << "\"data_ref\":{\"path\":" << json_string(rel_png_name)
       << ",\"sha256\":" << json_string(r.png_sha256)
       << ",\"byte_count\":" << r.png_bytes << "},";
  } else {
    os << "\"data_ref\":null,";
  }
  os << "\"sidecar_path\":"
     << (r.sidecar_path.empty() ? "null" : json_string(r.sidecar_path)) << ",";
  if (!r.status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(r.status.code))
       << ",\"detail\":" << json_string(r.status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

} // namespace

// ---------------------------------------------------------------------------
// Scale & source enum helpers
// ---------------------------------------------------------------------------

const char* to_string(MacScreenshotScale scale) {
  switch (scale) {
    case MacScreenshotScale::Quarter: return "0.25";
    case MacScreenshotScale::Half: return "0.5";
    case MacScreenshotScale::Full: return "1.0";
  }
  return "0.25";
}

std::optional<MacScreenshotScale> parse_screenshot_scale(const std::string& text) {
  const std::string s = to_lower_ascii(trim_ascii(text));
  if (s.empty() || s == "0.25" || s == "quarter" || s == "1/4") {
    return MacScreenshotScale::Quarter;
  }
  if (s == "0.5" || s == "0.50" || s == "half" || s == "1/2") {
    return MacScreenshotScale::Half;
  }
  if (s == "1.0" || s == "1.00" || s == "1" || s == "full") {
    return MacScreenshotScale::Full;
  }
  return std::nullopt;
}

const char* to_string(MacMemoryReadSource source) {
  switch (source) {
    case MacMemoryReadSource::SemanticDeclaration: return "semantic_declaration";
    case MacMemoryReadSource::RawFallback: return "raw_fallback";
    case MacMemoryReadSource::ExplicitRaw: return "explicit_raw";
  }
  return "raw_fallback";
}

// ---------------------------------------------------------------------------
// Pure C++ SHA-256 & Base64
// ---------------------------------------------------------------------------

std::string sha256_hex(Bytes data) {
  std::uint32_t h[8] = {
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };

  auto compress = [&](const std::uint8_t block[64]) {
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4 + 0]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const std::uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + S1 + ch + kSha256K[static_cast<std::size_t>(i)] + w[i];
      const std::uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  };

  std::size_t offset = 0;
  while (offset + 64u <= data.size) {
    compress(data.data + offset);
    offset += 64u;
  }

  std::uint8_t tail[128];
  std::memset(tail, 0, sizeof(tail));
  const std::size_t rem = data.size - offset;
  if (rem > 0 && data.data != nullptr) {
    std::memcpy(tail, data.data + offset, rem);
  }
  tail[rem] = 0x80u;
  const std::size_t total_blocks = (rem + 1u + 8u <= 64u) ? 1u : 2u;
  const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size) * 8u;
  const std::size_t len_pos = total_blocks * 64u - 8u;
  for (int i = 0; i < 8; ++i) {
    tail[len_pos + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((bit_len >> (56 - i * 8)) & 0xFFu);
  }
  compress(tail);
  if (total_blocks == 2u) {
    compress(tail + 64u);
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out(64u, '0');
  for (int i = 0; i < 8; ++i) {
    for (int nib = 0; nib < 8; ++nib) {
      out[static_cast<std::size_t>(i * 8 + nib)] =
          kHex[(h[i] >> (28 - nib * 4)) & 0xFu];
    }
  }
  return out;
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

// ---------------------------------------------------------------------------
// Deterministic RGBA8888 downscaler & PNG encoder
// ---------------------------------------------------------------------------

Result<ByteBuffer> downscale_rgba8888(std::uint32_t src_width,
                                      std::uint32_t src_height,
                                      Bytes src_rgba8888,
                                      MacScreenshotScale scale,
                                      std::uint32_t* out_width,
                                      std::uint32_t* out_height) {
  if (src_width == 0 || src_height == 0) {
    return {invalid("source screenshot dimensions are zero"), std::nullopt};
  }
  const std::uint64_t expected_bytes =
      static_cast<std::uint64_t>(src_width) * src_height * 4u;
  if (src_rgba8888.data == nullptr || src_rgba8888.size < expected_bytes) {
    return {invalid("source RGBA8888 buffer is smaller than width * height * 4"), std::nullopt};
  }

  std::uint32_t divisor = 4u;
  switch (scale) {
    case MacScreenshotScale::Quarter: divisor = 4u; break;
    case MacScreenshotScale::Half: divisor = 2u; break;
    case MacScreenshotScale::Full: divisor = 1u; break;
  }

  const std::uint32_t dst_w = std::max<std::uint32_t>(1u, src_width / divisor);
  const std::uint32_t dst_h = std::max<std::uint32_t>(1u, src_height / divisor);
  if (out_width != nullptr) *out_width = dst_w;
  if (out_height != nullptr) *out_height = dst_h;

  if (divisor == 1u) {
    ByteBuffer copy(src_rgba8888.data, src_rgba8888.data + static_cast<std::size_t>(expected_bytes));
    return {Status{}, std::move(copy)};
  }

  ByteBuffer dst(static_cast<std::size_t>(dst_w) * dst_h * 4u, 0u);
  for (std::uint32_t dy = 0; dy < dst_h; ++dy) {
    const std::uint32_t y0 = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(dy) * src_height) / dst_h);
    const std::uint32_t y1 = std::min<std::uint32_t>(
        src_height,
        std::max<std::uint32_t>(
            y0 + 1u,
            static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(dy + 1u) * src_height) / dst_h)));
    for (std::uint32_t dx = 0; dx < dst_w; ++dx) {
      const std::uint32_t x0 = static_cast<std::uint32_t>(
          (static_cast<std::uint64_t>(dx) * src_width) / dst_w);
      const std::uint32_t x1 = std::min<std::uint32_t>(
          src_width,
          std::max<std::uint32_t>(
              x0 + 1u,
              static_cast<std::uint32_t>(
                  (static_cast<std::uint64_t>(dx + 1u) * src_width) / dst_w)));
      std::uint64_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0;
      std::uint64_t count = 0;
      for (std::uint32_t sy = y0; sy < y1; ++sy) {
        const std::size_t row_base = static_cast<std::size_t>(sy) * src_width * 4u;
        for (std::uint32_t sx = x0; sx < x1; ++sx) {
          const std::size_t idx = row_base + static_cast<std::size_t>(sx) * 4u;
          sum_r += src_rgba8888.data[idx + 0u];
          sum_g += src_rgba8888.data[idx + 1u];
          sum_b += src_rgba8888.data[idx + 2u];
          sum_a += src_rgba8888.data[idx + 3u];
          ++count;
        }
      }
      const std::size_t out_idx =
          (static_cast<std::size_t>(dy) * dst_w + dx) * 4u;
      dst[out_idx + 0u] = static_cast<std::uint8_t>((sum_r + count / 2u) / count);
      dst[out_idx + 1u] = static_cast<std::uint8_t>((sum_g + count / 2u) / count);
      dst[out_idx + 2u] = static_cast<std::uint8_t>((sum_b + count / 2u) / count);
      dst[out_idx + 3u] = static_cast<std::uint8_t>((sum_a + count / 2u) / count);
    }
  }
  return {Status{}, std::move(dst)};
}

Result<ByteBuffer> encode_png_rgba8888(std::uint32_t width,
                                       std::uint32_t height,
                                       Bytes rgba8888) {
  if (width == 0 || height == 0) {
    return {invalid("PNG dimensions must be positive"), std::nullopt};
  }
  const std::uint64_t row_bytes = static_cast<std::uint64_t>(width) * 4u;
  const std::uint64_t expected_bytes = row_bytes * height;
  if (rgba8888.data == nullptr || rgba8888.size < expected_bytes) {
    return {invalid("PNG RGBA8888 input buffer is smaller than width * height * 4"), std::nullopt};
  }

  // Raw PNG scanlines: filter byte (0 = None) + width*4 RGBA bytes per row.
  const std::size_t raw_size = static_cast<std::size_t>((row_bytes + 1u) * height);
  ByteBuffer raw(raw_size, 0u);
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::size_t dst_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(row_bytes + 1u);
    const std::size_t src_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(row_bytes);
    raw[dst_off] = 0u;  // Filter type 0 (None)
    std::memcpy(raw.data() + dst_off + 1u,
                rgba8888.data + src_off,
                static_cast<std::size_t>(row_bytes));
  }

  // Wrap raw scanlines in a valid RFC-1950 zlib stream with RFC-1951 stored blocks.
  constexpr std::size_t kMaxBlock = 65535u;
  const std::size_t block_count = (raw.size() + kMaxBlock - 1u) / kMaxBlock;
  ByteBuffer zlib_stream;
  zlib_stream.reserve(2u + raw.size() + block_count * 5u + 4u);
  zlib_stream.push_back(0x78u);  // CMF: DEFLATE, 32K window
  zlib_stream.push_back(0x01u);  // FLG: fastest, FCHECK valid ((0x7801 % 31) == 0)

  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t chunk = std::min<std::size_t>(kMaxBlock, raw.size() - pos);
    const bool is_final = (pos + chunk == raw.size());
    zlib_stream.push_back(is_final ? 0x01u : 0x00u);
    const std::uint16_t len = static_cast<std::uint16_t>(chunk);
    const std::uint16_t nlen = static_cast<std::uint16_t>(~len);
    zlib_stream.push_back(static_cast<std::uint8_t>(len & 0xFFu));
    zlib_stream.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFFu));
    zlib_stream.push_back(static_cast<std::uint8_t>(nlen & 0xFFu));
    zlib_stream.push_back(static_cast<std::uint8_t>((nlen >> 8) & 0xFFu));
    zlib_stream.insert(zlib_stream.end(),
                       raw.begin() + static_cast<std::ptrdiff_t>(pos),
                       raw.begin() + static_cast<std::ptrdiff_t>(pos + chunk));
    pos += chunk;
  }
  append_be32(&zlib_stream, adler32_compute(raw.data(), raw.size()));

  ByteBuffer png;
  png.reserve(8u + 25u + 12u + zlib_stream.size() + 12u);
  static constexpr std::uint8_t kSig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
  png.insert(png.end(), kSig, kSig + 8u);

  ByteBuffer ihdr;
  ihdr.reserve(13u);
  append_be32(&ihdr, width);
  append_be32(&ihdr, height);
  ihdr.push_back(8u);  // bit depth
  ihdr.push_back(6u);  // color type: RGBA
  ihdr.push_back(0u);  // compression method: deflate
  ihdr.push_back(0u);  // filter method: adaptive
  ihdr.push_back(0u);  // interlace method: none
  append_png_chunk(&png, "IHDR", Bytes{ihdr.data(), ihdr.size()});
  append_png_chunk(&png, "IDAT", Bytes{zlib_stream.data(), zlib_stream.size()});
  append_png_chunk(&png, "IEND", Bytes{nullptr, 0u});

  return {Status{}, std::move(png)};
}

// ---------------------------------------------------------------------------
// MacObserveController
// ---------------------------------------------------------------------------

MacObserveController::MacObserveController(const IMacVmMemory* vm_memory,
                                           const IMacFrameProvider* frame_provider,
                                           std::string artifact_dir,
                                           std::uint64_t max_read_bytes)
    : vm_memory_(vm_memory),
      frame_provider_(frame_provider),
      artifact_dir_(normalize_dir(std::move(artifact_dir))),
      max_read_bytes_(max_read_bytes) {}

Result<std::unique_ptr<MacObserveController>> MacObserveController::create(
    const IMacVmMemory* vm_memory,
    const IMacFrameProvider* frame_provider,
    const MacObserveOptions& options) {
  if (vm_memory == nullptr && frame_provider == nullptr &&
      options.semantic_provider == nullptr) {
    return {invalid("observe controller requires at least one VM memory, frame, or semantic source"),
            std::nullopt};
  }
  const std::uint64_t cap =
      options.max_read_bytes > 0 ? options.max_read_bytes : (4u * 1024u * 1024u);
  auto controller = std::unique_ptr<MacObserveController>(
      new MacObserveController(vm_memory, frame_provider, options.artifact_dir, cap));
  if (options.semantic_provider != nullptr) {
    const Status attached = controller->set_semantic_provider(
        options.semantic_provider, options.machine_key, options.semantic_generation);
    if (!attached.ok()) {
      return {attached, std::nullopt};
    }
  }
  return {Status{}, std::move(controller)};
}

Status MacObserveController::set_semantic_provider(const ISemanticProvider* provider,
                                                   const MachineKey& machine,
                                                   Generation generation) {
  semantic_provider_ = provider;
  semantic_machine_ = machine;
  semantic_generation_ = generation > 0 ? generation : 1u;
  semantic_vm_ = nullptr;

  if (provider == nullptr) {
    catalog_.reset();
    return Status{};
  }

  // The production Mac VM implements both interfaces. Retain that live
  // semantic seam only when the caller attached the VM's own provider; custom
  // providers keep the explicitly supplied machine/generation contract.
  if (vm_memory_ != nullptr) {
    const auto* candidate = dynamic_cast<const IMacVmSemantic*>(vm_memory_);
    if (candidate != nullptr && candidate->semantic_provider() == provider) {
      semantic_vm_ = candidate;
    }
  }

  return rebuild_semantic_catalog(effective_semantic_generation());
}

Generation MacObserveController::effective_semantic_generation() const {
  if (semantic_vm_ != nullptr) {
    const Generation generation = semantic_vm_->semantic_generation();
    return generation > 0 ? generation : 1u;
  }
  return semantic_generation_ > 0 ? semantic_generation_ : 1u;
}

MachineKey MacObserveController::effective_semantic_machine() const {
  return semantic_vm_ != nullptr ? semantic_vm_->semantic_machine_key()
                                 : semantic_machine_;
}

Status MacObserveController::rebuild_semantic_catalog(Generation generation) {
  if (semantic_provider_ == nullptr) {
    catalog_.reset();
    return Status{};
  }

  auto next = std::make_shared<SemanticCatalog>();
  next->machine = effective_semantic_machine();
  next->generation = generation > 0 ? generation : 1u;
  CatalogCollectorSink sink(next.get());
  const Status described = semantic_provider_->describe(sink);
  if (!described.ok()) {
    // Never retain a previous-generation snapshot after a failed rebuild.
    catalog_.reset();
    return described;
  }
  next->digest = compute_catalog_digest(*next);
  catalog_ = std::move(next);
  return Status{};
}

Status MacObserveController::refresh_semantic_catalog_if_needed() {
  if (semantic_provider_ == nullptr) return Status{};
  const Generation generation = effective_semantic_generation();
  const MachineKey machine = effective_semantic_machine();
  if (catalog_ != nullptr && catalog_->generation == generation &&
      catalog_->machine.platform == machine.platform &&
      catalog_->machine.variant == machine.variant &&
      catalog_->machine.configuration == machine.configuration) {
    return Status{};
  }
  return rebuild_semantic_catalog(generation);
}

std::shared_ptr<const SemanticCatalog> MacObserveController::semantic_catalog() const {
  auto* self = const_cast<MacObserveController*>(this);
  (void)self->refresh_semantic_catalog_if_needed();
  return self->catalog_;
}

void MacObserveController::set_artifact_dir(const std::string& dir) {
  artifact_dir_ = normalize_dir(dir);
}

std::vector<MacVmMemoryTarget> MacObserveController::list_raw_targets() const {
  if (vm_memory_ == nullptr) return {};
  return vm_memory_->list_memory_targets();
}

MacMemoryReadReply MacObserveController::execute_semantic_read(
    const MacMemoryReadRequest& request,
    const DeviceDescriptor& device,
    const RegionDescriptor* region,
    const RegisterDescriptor* reg) {
  MacMemoryReadReply reply;
  reply.request_id = request.request_id;
  reply.source = MacMemoryReadSource::SemanticDeclaration;
  reply.semantic_declared = true;
  reply.fallback_used = false;
  reply.device_key = device.instance_key;
  reply.target_kind = request.target_kind;
  reply.target_key = region != nullptr ? region->key : (reg != nullptr ? reg->key : request.target_key);
  reply.resolved_target = device.instance_key + "." + reply.target_key;
  reply.resolved_device_name = device.meaning;
  reply.generation = catalog_ != nullptr ? catalog_->generation : 0;
  reply.catalog_digest = catalog_ != nullptr ? catalog_->digest : std::string();
  reply.offset_bytes = request.offset_bytes;
  reply.logical_length_bytes = request.length_bytes;
  reply.declared_device_type = device.type_key;

  bool readable = false;
  ReadEffect effect = ReadEffect::Unknown;
  std::uint64_t declared_length = 0;
  if (region != nullptr) {
    readable = region->readable;
    effect = region->read_effect;
    declared_length = region->byte_length;
    reply.declared_meaning = region->meaning;
    reply.declared_endian = to_string(region->endian);
    reply.declared_read_effect = to_string(region->read_effect);
    reply.declared_axes_count = region->axes.size();
    reply.declared_fields_count = region->fields.size();
  } else if (reg != nullptr) {
    readable = reg->readable;
    effect = reg->read_effect;
    declared_length = (static_cast<std::uint64_t>(reg->width_bits) + 7u) / 8u;
    reply.declared_meaning = reg->meaning;
    reply.declared_endian = to_string(reg->endian);
    reply.declared_read_effect = to_string(reg->read_effect);
    reply.declared_axes_count = 0;
    reply.declared_fields_count = reg->fields.size();
  }

  auto finalize = [&](const std::string& rel_bin) {
    reply.json_payload =
        format_memory_reply_json(reply, request.include_inline_base64, rel_bin);
  };

  if (request.expected_generation != 0 &&
      catalog_ != nullptr &&
      request.expected_generation != catalog_->generation) {
    reply.status = Status{Status::StaleGeneration,
                          "semantic catalog generation mismatch"};
    finalize(std::string());
    return reply;
  }
  if (!readable) {
    reply.status = Status{Status::Unsupported,
                          "declared target is not readable"};
    finalize(std::string());
    return reply;
  }
  if (effect != ReadEffect::None && !request.permit_side_effects) {
    reply.status = Status{Status::Unsupported,
                          "declared target has non-none read_effect and permit_side_effects is false"};
    finalize(std::string());
    return reply;
  }
  if (reg != nullptr) {
    if (request.offset_bytes != 0 || request.length_bytes != declared_length) {
      reply.status = invalid("register read requires offset=0 and length=ceil(width_bits/8)");
      finalize(std::string());
      return reply;
    }
  } else {
    if (request.offset_bytes >= declared_length ||
        request.length_bytes > declared_length - request.offset_bytes) {
      reply.status = invalid("semantic region read out of declared bounds");
      finalize(std::string());
      return reply;
    }
  }

  ReadRequest provider_req;
  provider_req.request_id = request.request_id;
  provider_req.target.kind = request.target_kind;
  provider_req.target.device_key = device.instance_key;
  provider_req.target.target_key = reply.target_key;
  provider_req.target.offset_bytes = request.offset_bytes;
  provider_req.target.length_bytes = request.length_bytes;
  provider_req.generation = reply.generation;
  provider_req.permit_side_effects = request.permit_side_effects;

  ByteBuffer scratch(static_cast<std::size_t>(request.length_bytes), 0u);
  const ReadOutcome outcome = semantic_provider_->read(
      provider_req, MutableBytes{scratch.data(), scratch.size()});

  // Strict TEM-0026 §6 round1 validation of provider ReadOutcome.
  std::uint64_t sum_len = 0;
  std::uint64_t prev_end = 0;
  bool valid_contract = (outcome.byte_count <= request.length_bytes);
  for (const ValidRange& range : outcome.valid_ranges) {
    if (range.length == 0 ||
        range.offset > request.length_bytes ||
        range.length > request.length_bytes - range.offset ||
        range.offset < prev_end) {
      valid_contract = false;
      break;
    }
    prev_end = range.offset + range.length;
    sum_len += range.length;
  }
  if (sum_len != outcome.byte_count) valid_contract = false;
  if (outcome.status.ok() && outcome.byte_count != request.length_bytes) {
    valid_contract = false;
  }
  if (!valid_contract) {
    reply.status = Status{Status::InvalidArgument,
                          "semantic provider violated ReadOutcome valid_ranges contract"};
    finalize(std::string());
    return reply;
  }

  if (outcome.byte_count > 0) {
    reply.data.assign(scratch.begin(),
                      scratch.begin() + static_cast<std::ptrdiff_t>(outcome.byte_count));
    reply.byte_count = outcome.byte_count;
    reply.valid_ranges = outcome.valid_ranges;
    reply.sha256 = sha256_hex(Bytes{reply.data.data(), reply.data.size()});
    reply.partial = (outcome.byte_count < request.length_bytes);
    reply.status = outcome.status;
  } else {
    reply.status = outcome.status.ok()
                       ? Status{Status::Unavailable, "semantic provider returned zero bytes"}
                       : outcome.status;
    finalize(std::string());
    return reply;
  }

  std::string rel_bin;
  if (!artifact_dir_.empty() && request.write_artifact) {
    std::string stem = request.artifact_stem;
    if (stem.empty()) {
      ++artifact_counter_;
      stem = "mem_" + std::to_string(artifact_counter_) + "_" +
             sanitize_stem_token(request.request_id.empty() ? reply.resolved_target : request.request_id);
    } else if (!is_safe_artifact_stem(stem)) {
      reply.status = invalid("unsafe artifact_stem rejected");
      reply.data.clear();
      reply.byte_count = 0;
      reply.valid_ranges.clear();
      reply.partial = false;
      finalize(std::string());
      return reply;
    }
    rel_bin = stem + ".bin";
    const std::string bin_full = join_path(artifact_dir_, rel_bin);
    const std::string sidecar_full = join_path(artifact_dir_, stem + ".json");
    const Status wrote_bin =
        write_file_bytes(bin_full, Bytes{reply.data.data(), reply.data.size()});
    if (!wrote_bin.ok()) {
      reply.status = wrote_bin;
      reply.partial = false;
      finalize(std::string());
      return reply;
    }
    reply.bin_path = bin_full;
    reply.sidecar_path = sidecar_full;
    finalize(rel_bin);
    const Status wrote_json = write_file_string(sidecar_full, reply.json_payload + "\n");
    if (!wrote_json.ok()) {
      reply.status = wrote_json;
      reply.partial = false;
      finalize(rel_bin);
      return reply;
    }
    return reply;
  }

  finalize(rel_bin);
  return reply;
}

MacMemoryReadReply MacObserveController::execute_raw_read(
    const MacMemoryReadRequest& request,
    MacMemoryReadSource source,
    const std::string& fallback_reason) {
  MacMemoryReadReply reply;
  reply.request_id = request.request_id;
  reply.source = source;
  reply.semantic_declared = false;
  reply.fallback_used = (source == MacMemoryReadSource::RawFallback);
  reply.fallback_reason = fallback_reason;
  reply.device_key = request.device_key.empty() ? "main" : request.device_key;
  reply.target_kind = request.target_kind;
  reply.target_key = request.target_key;
  reply.offset_bytes = request.offset_bytes;
  reply.logical_length_bytes = request.length_bytes;
  if (catalog_ != nullptr) {
    reply.catalog_digest = catalog_->digest;
  }

  auto finalize = [&](const std::string& rel_bin) {
    reply.json_payload =
        format_memory_reply_json(reply, request.include_inline_base64, rel_bin);
  };

  if (vm_memory_ == nullptr) {
    reply.status = Status{Status::Unsupported,
                          "no IMacVmMemory backend is available for raw memory read"};
    finalize(std::string());
    return reply;
  }

  const Generation live_gen = vm_memory_->memory_generation();
  reply.generation = live_gen;
  if (request.expected_generation != 0 && request.expected_generation != live_gen) {
    reply.status = Status{Status::StaleGeneration,
                          "VM memory generation mismatch"};
    finalize(std::string());
    return reply;
  }

  std::string raw_target_key = request.device_key;
  const std::string requested_target = to_lower_ascii(request.target_key);
  if (requested_target == "state" || requested_target == "io") {
    raw_target_key += "." + requested_target;
  } else if (requested_target.size() >= 6u &&
             (requested_target.compare(requested_target.size() - 6u, 6u, ".state") == 0 ||
              (requested_target.size() >= 3u &&
               requested_target.compare(requested_target.size() - 3u, 3u, ".io") == 0))) {
    raw_target_key = request.target_key;
  }
  MacVmRawReadResult raw = vm_memory_->read_raw_memory_with_options(
      raw_target_key, request.offset_bytes, request.length_bytes,
      request.permit_side_effects);
  if (raw.status.code == Status::Unavailable && !request.target_key.empty() &&
      raw_target_key != request.target_key) {
    MacVmRawReadResult by_target = vm_memory_->read_raw_memory_with_options(
        request.target_key, request.offset_bytes, request.length_bytes,
        request.permit_side_effects);
    if (by_target.status.ok() || by_target.byte_count > 0) {
      raw = std::move(by_target);
    }
  }

  reply.resolved_target = raw.resolved_target_key;
  reply.resolved_device_name = raw.resolved_device_name;
  reply.generation = raw.generation;

  if (raw.byte_count == 0) {
    reply.status = raw.status.ok()
                       ? Status{Status::Unavailable, "raw memory read returned zero bytes"}
                       : raw.status;
    finalize(std::string());
    return reply;
  }

  reply.data = std::move(raw.data);
  reply.byte_count = raw.byte_count;
  reply.valid_ranges = {ValidRange{0u, raw.byte_count}};
  reply.sha256 = sha256_hex(Bytes{reply.data.data(), reply.data.size()});
  reply.partial = (raw.byte_count < request.length_bytes);
  reply.status = raw.status;

  std::string rel_bin;
  if (!artifact_dir_.empty() && request.write_artifact) {
    std::string stem = request.artifact_stem;
    if (stem.empty()) {
      ++artifact_counter_;
      stem = "mem_" + std::to_string(artifact_counter_) + "_" +
             sanitize_stem_token(request.request_id.empty() ? reply.resolved_target : request.request_id);
    } else if (!is_safe_artifact_stem(stem)) {
      reply.status = invalid("unsafe artifact_stem rejected");
      reply.data.clear();
      reply.byte_count = 0;
      reply.valid_ranges.clear();
      reply.partial = false;
      finalize(std::string());
      return reply;
    }
    rel_bin = stem + ".bin";
    const std::string bin_full = join_path(artifact_dir_, rel_bin);
    const std::string sidecar_full = join_path(artifact_dir_, stem + ".json");
    const Status wrote_bin =
        write_file_bytes(bin_full, Bytes{reply.data.data(), reply.data.size()});
    if (!wrote_bin.ok()) {
      reply.status = wrote_bin;
      reply.partial = false;
      finalize(std::string());
      return reply;
    }
    reply.bin_path = bin_full;
    reply.sidecar_path = sidecar_full;
    finalize(rel_bin);
    const Status wrote_json = write_file_string(sidecar_full, reply.json_payload + "\n");
    if (!wrote_json.ok()) {
      reply.status = wrote_json;
      reply.partial = false;
      finalize(rel_bin);
      return reply;
    }
    return reply;
  }

  finalize(rel_bin);
  return reply;
}

MacMemoryReadReply MacObserveController::read_memory(const MacMemoryReadRequest& request) {
  ++handled_memory_reads_;

  if (request.named_state_value) {
    MacMemoryReadReply reply;
    reply.request_id = request.request_id;
    reply.source = MacMemoryReadSource::ExplicitRaw;
    reply.device_key = request.device_key.empty() ? "main" : request.device_key;
    reply.target_key = request.target_key;
    reply.named_state_value = true;
    reply.generation = vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0;
    if (vm_memory_ == nullptr) {
      reply.status = Status{Status::Unavailable,
                            "no IMacVmMemory backend is available for named state reads"};
    } else if (request.expected_generation != 0 &&
               request.expected_generation != reply.generation) {
      reply.status = Status{Status::StaleGeneration, "VM memory generation mismatch"};
    } else {
      const MacVmNamedStateReadResult raw = vm_memory_->read_named_state_value(
          request.device_key, request.target_key);
      reply.device_key = raw.device_key.empty() ? reply.device_key : raw.device_key;
      reply.resolved_device_name = raw.device_name;
      reply.resolved_target = raw.device_key + "." + raw.variable_name;
      reply.target_key = raw.variable_name.empty() ? request.target_key : raw.variable_name;
      reply.state_value = raw.value;
      reply.generation = raw.generation;
      reply.status = raw.status;
    }
    reply.json_payload = format_memory_reply_json(reply, false, std::string());
    return reply;
  }

  if (request.force_raw) {
    if (request.length_bytes == 0 || request.length_bytes > max_read_bytes_) {
      MacMemoryReadReply reply;
      reply.request_id = request.request_id;
      reply.device_key = request.device_key;
      reply.target_key = request.target_key;
      reply.status = invalid("memory read length must be in [1, max_read_bytes]");
      reply.json_payload = format_memory_reply_json(reply, false, std::string());
      return reply;
    }
    return execute_raw_read(request, MacMemoryReadSource::ExplicitRaw, std::string());
  }

  const Status refreshed = refresh_semantic_catalog_if_needed();
  if (!refreshed.ok()) {
    MacMemoryReadReply reply;
    reply.request_id = request.request_id;
    reply.source = MacMemoryReadSource::SemanticDeclaration;
    reply.fallback_used = false;
    reply.device_key = request.device_key;
    reply.target_kind = request.target_kind;
    reply.target_key = request.target_key;
    reply.generation = effective_semantic_generation();
    reply.offset_bytes = request.offset_bytes;
    reply.logical_length_bytes = request.length_bytes;
    reply.status = refreshed;
    reply.json_payload = format_memory_reply_json(reply, false, std::string());
    return reply;
  }

  if (request.length_bytes == 0 || request.length_bytes > max_read_bytes_) {
    MacMemoryReadReply reply;
    reply.request_id = request.request_id;
    reply.device_key = request.device_key;
    reply.target_kind = request.target_kind;
    reply.target_key = request.target_key;
    reply.offset_bytes = request.offset_bytes;
    reply.logical_length_bytes = request.length_bytes;
    reply.status = invalid("memory read length must be in [1, max_read_bytes]");
    reply.json_payload = format_memory_reply_json(reply, false, std::string());
    return reply;
  }

  if (semantic_provider_ != nullptr && catalog_ != nullptr) {
    for (const DeviceDescriptor& dev : catalog_->devices) {
      if (dev.instance_key != request.device_key) continue;
      if (request.target_kind == SemanticTargetKind::Region) {
        for (const RegionDescriptor& region : dev.regions) {
          if (region.key == request.target_key) {
            return execute_semantic_read(request, dev, &region, nullptr);
          }
        }
      } else {
        for (const RegisterDescriptor& reg : dev.registers) {
          if (reg.key == request.target_key) {
            return execute_semantic_read(request, dev, nullptr, &reg);
          }
        }
      }
    }
    // Loose coupling: requested device/region is not declared -> raw read fallback.
    return execute_raw_read(request,
                            MacMemoryReadSource::RawFallback,
                            "undeclared_device_or_region");
  }

  // Loose coupling: no DEVICE semantic provider attached -> raw read fallback.
  return execute_raw_read(request,
                          MacMemoryReadSource::RawFallback,
                          "no_semantic_provider");
}

MacScreenshotReply MacObserveController::capture_screenshot(
    const MacScreenshotRequest& request,
    std::uint64_t frame_index) {
  ++handled_screenshots_;
  MacScreenshotReply reply;
  reply.request_id = request.request_id;
  reply.scale = request.scale;
  reply.frame_index = frame_index;

  auto finalize = [&](const std::string& rel_png) {
    reply.json_payload =
        format_screenshot_reply_json(
            reply, request.include_inline_base64, rel_png,
            request.force_presented_frame ? "observe.shell.screenshot" : "observe.screenshot");
  };

  const bool use_presented = request.force_presented_frame ||
      (presented_frame_enabled_ && presented_frame_enabled_());
  Result<FramePacket> packet{Status{}, std::nullopt};
  if (frame_provider_ != nullptr) packet = frame_provider_->frame();
  const FrameLease* vm_lease = nullptr;
  if (packet.status.ok() && packet.value.has_value() &&
      packet.value->vm_frame != nullptr && packet.value->vm_frame->storage != nullptr) {
    vm_lease = packet.value->vm_frame.get();
  }
  ByteBuffer presented_pixels;
  Bytes source_bytes{};
  if (use_presented) {
    if (!presented_frame_reader_) {
      reply.status = Status{Status::NoSurface,
                            "presented-frame readback is not available"};
      finalize(std::string());
      return reply;
    }
    std::uint32_t width = 0, height = 0;
    Result<ByteBuffer> readback = presented_frame_reader_(&width, &height);
    if (!readback.status.ok() || !readback.value.has_value()) {
      reply.status = readback.status.ok()
                         ? Status{Status::NoSurface, "presented-frame readback returned no pixels"}
                         : readback.status;
      finalize(std::string());
      return reply;
    }
    if (width == 0 || height == 0) {
      reply.status = Status{Status::NoSurface, "presented-frame readback has zero dimensions"};
      finalize(std::string());
      return reply;
    }
    presented_pixels = std::move(*readback.value);
    source_bytes = Bytes{presented_pixels.data(), presented_pixels.size()};
    reply.source_width = width;
    reply.source_height = height;
    reply.frame_sequence = vm_lease != nullptr ? vm_lease->sequence
        : frame_provider_ != nullptr ? frame_provider_->frame_sequence() : 0;
  } else {
    if (frame_provider_ == nullptr) {
      reply.status = Status{Status::Unsupported,
                            "no IMacFrameProvider is available for screenshot capture"};
      finalize(std::string());
      return reply;
    }
    if (vm_lease == nullptr) {
      reply.status = packet.status.ok()
                         ? Status{Status::Unavailable, "VM frame provider returned no frame"}
                         : packet.status;
      finalize(std::string());
      return reply;
    }
    if (vm_lease->format != PixelFormat::Rgba8888 ||
        vm_lease->width == 0 || vm_lease->height == 0) {
      reply.status = Status{Status::UnsupportedFormat,
                            "VM frame is not non-empty RGBA8888"};
      finalize(std::string());
      return reply;
    }
    source_bytes = Bytes{vm_lease->storage->data(), vm_lease->storage->size()};
    reply.source_width = vm_lease->width;
    reply.source_height = vm_lease->height;
    reply.frame_sequence = vm_lease->sequence;
  }

  std::uint32_t scaled_w = 0;
  std::uint32_t scaled_h = 0;
  Result<ByteBuffer> scaled = downscale_rgba8888(
      reply.source_width, reply.source_height, source_bytes,
      request.scale, &scaled_w, &scaled_h);
  if (!scaled.status.ok() || !scaled.value.has_value()) {
    reply.status = scaled.status;
    finalize(std::string());
    return reply;
  }

  Result<ByteBuffer> png = encode_png_rgba8888(
      scaled_w, scaled_h,
      Bytes{scaled.value->data(), scaled.value->size()});
  if (!png.status.ok() || !png.value.has_value()) {
    reply.status = png.status;
    finalize(std::string());
    return reply;
  }

  reply.width = scaled_w;
  reply.height = scaled_h;
  reply.rgba8888 = std::move(*scaled.value);
  reply.png_data = std::move(*png.value);
  reply.png_bytes = reply.png_data.size();
  reply.png_sha256 = sha256_hex(Bytes{reply.png_data.data(), reply.png_data.size()});
  reply.status = Status{};

  std::string rel_png;
  if (!artifact_dir_.empty() && request.write_artifact) {
    std::string stem = request.artifact_stem;
    if (stem.empty()) {
      ++artifact_counter_;
      std::string scale_tag = to_string(request.scale);
      for (char& ch : scale_tag) {
        if (ch == '.') ch = '_';
      }
      stem = "scr_" + std::to_string(artifact_counter_) + "_" + scale_tag + "_" +
             sanitize_stem_token(request.request_id.empty() ? "frame" : request.request_id);
    } else if (!is_safe_artifact_stem(stem)) {
      reply.status = invalid("unsafe artifact_stem rejected");
      finalize(std::string());
      return reply;
    }
    rel_png = stem + ".png";
    const std::string png_full = join_path(artifact_dir_, rel_png);
    const std::string sidecar_full = join_path(artifact_dir_, stem + ".json");
    const Status wrote_png =
        write_file_bytes(png_full, Bytes{reply.png_data.data(), reply.png_data.size()});
    if (!wrote_png.ok()) {
      reply.status = wrote_png;
      finalize(std::string());
      return reply;
    }
    reply.png_path = png_full;
    reply.sidecar_path = sidecar_full;
    finalize(rel_png);
    const Status wrote_json = write_file_string(sidecar_full, reply.json_payload + "\n");
    if (!wrote_json.ok()) {
      reply.status = wrote_json;
      finalize(rel_png);
      return reply;
    }
    return reply;
  }

  finalize(rel_png);
  return reply;
}

std::string MacObserveController::build_targets_json() {
  const Status refreshed = refresh_semantic_catalog_if_needed();
  std::ostringstream os;
  const std::vector<MacVmMemoryTarget> raw_targets = list_raw_targets();
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"observe.targets\",";
  os << "\"status\":\""
     << ((refreshed.ok() || vm_memory_ != nullptr) ? "ok" : "error") << "\",";
  if (!refreshed.ok()) {
    os << "\"semantic_error\":{\"code\":" << json_string(status_code_name(refreshed.code))
       << ",\"detail\":" << json_string(refreshed.detail) << "},";
  }
  os << "\"raw_generation\":" << (vm_memory_ != nullptr ? vm_memory_->memory_generation() : 0) << ",";
  os << "\"raw_targets\":[";
  for (std::size_t i = 0; i < raw_targets.size(); ++i) {
    if (i > 0) os << ",";
    os << "{\"key\":" << json_string(raw_targets[i].key)
       << ",\"device_name\":" << json_string(raw_targets[i].device_name)
       << ",\"device_id\":" << raw_targets[i].device_id
       << ",\"size_bytes\":" << raw_targets[i].size_bytes
       << ",\"is_cpu\":" << (raw_targets[i].is_cpu ? "true" : "false")
       << ",\"address_space\":" << json_string(raw_targets[i].address_space)
       << ",\"read_requires_side_effects\":"
       << (raw_targets[i].read_requires_side_effects ? "true" : "false") << "}";
  }
  os << "],";
  const std::vector<MacVmRawDevice> raw_devices =
      vm_memory_ != nullptr ? vm_memory_->list_raw_devices()
                            : std::vector<MacVmRawDevice>{};
  os << "\"raw_devices\":[";
  for (std::size_t i = 0; i < raw_devices.size(); ++i) {
    if (i > 0) os << ",";
    const MacVmRawDevice& device = raw_devices[i];
    os << "{\"instance_key\":" << json_string(device.instance_key)
       << ",\"device_name\":" << json_string(device.device_name)
       << ",\"device_id\":" << device.device_id
       << ",\"is_cpu\":" << (device.is_cpu ? "true" : "false")
       << ",\"memory_spaces\":[";
    for (std::size_t j = 0; j < device.memory_spaces.size(); ++j) {
      if (j > 0) os << ",";
      const MacVmMemoryTarget& space = device.memory_spaces[j];
      os << "{\"key\":" << json_string(space.key)
         << ",\"address_space\":" << json_string(space.address_space)
         << ",\"size_bytes\":" << space.size_bytes
         << ",\"read_requires_side_effects\":"
         << (space.read_requires_side_effects ? "true" : "false") << "}";
    }
    os << "],\"state_values\":[";
    for (std::size_t j = 0; j < device.state_values.size(); ++j) {
      if (j > 0) os << ",";
      os << "{\"name\":" << json_string(device.state_values[j].name)
         << ",\"value\":" << json_string(device.state_values[j].value) << "}";
    }
    os << "],\"no_readable_state_reason\":"
       << (device.no_readable_state_reason.empty()
               ? "null" : json_string(device.no_readable_state_reason)) << "}";
  }
  os << "],";
  if (catalog_ != nullptr) {
    os << "\"semantic_catalog\":{\"generation\":" << catalog_->generation
       << ",\"digest\":" << json_string(catalog_->digest)
       << ",\"devices\":[";
    for (std::size_t i = 0; i < catalog_->devices.size(); ++i) {
      if (i > 0) os << ",";
      const DeviceDescriptor& d = catalog_->devices[i];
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

bool MacObserveController::is_observe_topic(const std::string& topic) {
  return topic == "observe.memory" || topic == "memory.read" ||
         topic == "observe.screenshot" || topic == "screenshot" ||
         topic == "observe.shell.screenshot" ||
         topic == "observe.targets" || topic == "observe.list";
}

MacControlMessage MacObserveController::dispatch_message(const MacControlMessage& message,
                                                         std::uint64_t frame_index) {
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

  if (message.topic == "observe.targets" || message.topic == "observe.list") {
    ++handled_target_lists_;
    return MacControlMessage{"observe.targets.reply", build_targets_json()};
  }

  if (message.topic == "observe.screenshot" || message.topic == "screenshot" ||
      message.topic == "observe.shell.screenshot") {
    const bool shell_view = message.topic == "observe.shell.screenshot";
    const char* screenshot_command =
        shell_view ? "observe.shell.screenshot" : "observe.screenshot";
    const char* screenshot_reply_topic =
        shell_view ? "observe.shell.screenshot.reply" : "observe.screenshot.reply";
    MacScreenshotRequest req;
    req.request_id = get_param("request_id", "id");
    req.force_presented_frame = shell_view;
    if (!parsed.ok()) {
      MacScreenshotReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = parsed;
      err.json_payload = format_screenshot_reply_json(
          err, false, std::string(), screenshot_command);
      return MacControlMessage{screenshot_reply_topic, err.json_payload};
    }
    const std::string scale_str = get_param("scale");
    const auto parsed_scale = parse_screenshot_scale(scale_str);
    if (!parsed_scale.has_value()) {
      MacScreenshotReply err;
      err.request_id = req.request_id;
      err.frame_index = frame_index;
      err.status = invalid("unsupported screenshot scale (expected 0.25, 0.5, or 1.0): " + scale_str);
      err.json_payload = format_screenshot_reply_json(
          err, false, std::string(), screenshot_command);
      return MacControlMessage{screenshot_reply_topic, err.json_payload};
    }
    req.scale = *parsed_scale;
    req.artifact_stem = get_param("artifact", "artifact_stem");
    const std::string write_str = get_param("write_artifact");
    if (!write_str.empty()) (void)parse_bool_flag(write_str, &req.write_artifact);
    const std::string inline_str = get_param("inline", "include_inline_base64");
    if (!inline_str.empty()) (void)parse_bool_flag(inline_str, &req.include_inline_base64);

    // TEM-0229: the VBlank specified screenshot. The picture is taken at the
    // next VBlank edge, so it is the picture of the frame of that edge.
    const std::string at_vblank = get_param("at_vblank");
    if (vblank_ != nullptr && (at_vblank == "true" || at_vblank == "1")) {
      MacVBlankController::ScreenshotRequest vblank_request;
      vblank_request.request_id = message.request_id;
      vblank_request.sequence = message.sequence;
      vblank_request.command = screenshot_command;
      vblank_request.screenshot = req;
      const std::string timeout_str = get_param("timeout_ms");
      if (!timeout_str.empty()) {
        const std::uint64_t timeout = std::strtoull(timeout_str.c_str(), nullptr, 10);
        if (timeout > 0u) {
          vblank_request.timeout_ms = static_cast<std::uint32_t>(
              timeout > kMacVBlankMaxTimeoutMs ? kMacVBlankMaxTimeoutMs : timeout);
        }
      }
      if (!vblank_->arm_screenshot(vblank_request)) {
        MacScreenshotReply err;
        err.request_id = req.request_id;
        err.frame_index = frame_index;
        err.status = Status{Status::Unavailable, "the VBlank edge could not be armed"};
        err.json_payload = format_screenshot_reply_json(
            err, false, std::string(), screenshot_command);
        return MacControlMessage{screenshot_reply_topic, err.json_payload};
      }
      // The reply of the screenshot is deferred: it is delivered when the
      // awaited edge arrives, or when the wait times out.
      return MacControlMessage{screenshot_reply_topic, "", message.request_id,
                               message.sequence, true};
    }

    const MacScreenshotReply reply = capture_screenshot(req, frame_index);
    return MacControlMessage{screenshot_reply_topic, reply.json_payload};
  }

  if (message.topic == "observe.memory" || message.topic == "memory.read") {
    MacMemoryReadRequest req;
    req.request_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      MacMemoryReadReply err;
      err.request_id = req.request_id;
      err.status = parsed;
      err.json_payload = format_memory_reply_json(err, false, std::string());
      return MacControlMessage{"observe.memory.reply", err.json_payload};
    }
    req.device_key = get_param("device_key", "device");
    req.target_key = get_param("target_key", "target");
    const std::string state_str = get_param("named_state_value", "state_value");
    if (!state_str.empty()) (void)parse_bool_flag(state_str, &req.named_state_value);
    const std::string kind_str = to_lower_ascii(get_param("target_kind", "kind"));
    if (kind_str == "register" || kind_str == "reg") {
      req.target_kind = SemanticTargetKind::Register;
    } else if (!kind_str.empty() && kind_str != "region") {
      MacMemoryReadReply err;
      err.request_id = req.request_id;
      err.status = invalid("unknown target_kind (expected region or register): " + kind_str);
      err.json_payload = format_memory_reply_json(err, false, std::string());
      return MacControlMessage{"observe.memory.reply", err.json_payload};
    }
    const std::string offset_str = get_param("offset_bytes", "offset");
    if (!offset_str.empty() && !parse_u64(offset_str, &req.offset_bytes)) {
      MacMemoryReadReply err;
      err.request_id = req.request_id;
      err.status = invalid("invalid offset value: " + offset_str);
      err.json_payload = format_memory_reply_json(err, false, std::string());
      return MacControlMessage{"observe.memory.reply", err.json_payload};
    }
    const std::string len_str = get_param("length_bytes", "length");
    if ((!len_str.empty() && !parse_u64(len_str, &req.length_bytes)) ||
        (len_str.empty() && !req.named_state_value)) {
      MacMemoryReadReply err;
      err.request_id = req.request_id;
      err.status = invalid("missing or invalid length value: " + len_str);
      err.json_payload = format_memory_reply_json(err, false, std::string());
      return MacControlMessage{"observe.memory.reply", err.json_payload};
    }
    const std::string gen_str = get_param("generation", "machine_generation");
    if (!gen_str.empty() && !parse_u64(gen_str, &req.expected_generation)) {
      MacMemoryReadReply err;
      err.request_id = req.request_id;
      err.status = invalid("invalid generation value: " + gen_str);
      err.json_payload = format_memory_reply_json(err, false, std::string());
      return MacControlMessage{"observe.memory.reply", err.json_payload};
    }
    const std::string mode_str = to_lower_ascii(get_param("mode"));
    if (mode_str == "raw") req.force_raw = true;
    const std::string raw_flag = get_param("force_raw");
    if (!raw_flag.empty()) (void)parse_bool_flag(raw_flag, &req.force_raw);
    const std::string side_str = get_param("permit_side_effects");
    if (!side_str.empty()) (void)parse_bool_flag(side_str, &req.permit_side_effects);
    const std::string write_str = get_param("write_artifact");
    if (!write_str.empty()) (void)parse_bool_flag(write_str, &req.write_artifact);
    const std::string inline_str = get_param("inline", "include_inline_base64");
    if (!inline_str.empty()) (void)parse_bool_flag(inline_str, &req.include_inline_base64);
    req.artifact_stem = get_param("artifact", "artifact_stem");

    const MacMemoryReadReply reply = read_memory(req);
    return MacControlMessage{"observe.memory.reply", reply.json_payload};
  }

  return MacControlMessage{
      "observe.error",
      "{\"protocol_version\":1,\"status\":\"error\",\"error\":{\"code\":\"Unsupported\","
      "\"detail\":\"unknown observe topic: " + json_escape(message.topic) + "\"}}"};
}

void MacObserveController::on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) {
  (void)frame;
  if (inbox == nullptr || inbox->empty()) return;
  std::deque<MacControlMessage> passthrough;
  MacControlMessage msg;
  while (inbox->pop(&msg)) {
    if (is_observe_topic(msg.topic)) {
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

void MacObserveController::on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) {
  // Reset/state-load/special-reset can advance the live VM generation in an
  // earlier hook during this same frame. Rebuild now even when no observe
  // command is pending so the next command cannot see a stale snapshot.
  (void)refresh_semantic_catalog_if_needed();
  if (pending_messages_.empty()) return;
  while (!pending_messages_.empty()) {
    MacControlMessage msg = std::move(pending_messages_.front());
    pending_messages_.pop_front();
    MacControlMessage reply = dispatch_message(msg, frame.index);
    if (outbox != nullptr) {
      outbox->push(std::move(reply));
    }
  }
}

} // namespace neo::mac
