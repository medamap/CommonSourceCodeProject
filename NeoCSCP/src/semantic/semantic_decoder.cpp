#include "neo/semantic_decoder.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>

namespace neo {
namespace {

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

std::string to_lower_ascii(const std::string& input) {
  std::string out = input;
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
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

// ---------------------------------------------------------------------------
// Pure C++ FIPS 180-4 SHA-256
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
// ValidRange packed-buffer reader (never zero-fills unreadable holes)
// ---------------------------------------------------------------------------

struct PackedRangeView {
  Bytes packed;
  std::uint64_t offset_bytes = 0;
  std::uint64_t logical_length_bytes = 0;
  struct MappedSpan {
    std::uint64_t logical_begin = 0;
    std::uint64_t logical_end = 0;
    std::size_t packed_offset = 0;
  };
  std::vector<MappedSpan> spans;

  Status init(Bytes data,
              std::uint64_t req_offset_bytes,
              std::uint64_t req_logical_length,
              const std::vector<ValidRange>& ranges) {
    packed = data;
    offset_bytes = req_offset_bytes;
    logical_length_bytes = req_logical_length;
    spans.clear();

    std::uint64_t prev_end = 0;
    std::uint64_t sum_len = 0;
    for (const ValidRange& r : ranges) {
      if (r.length == 0 ||
          r.offset > req_logical_length ||
          r.length > req_logical_length - r.offset ||
          r.offset < prev_end) {
        return invalid("invalid or overlapping valid_ranges passed to semantic decoder");
      }
      spans.push_back(MappedSpan{
          r.offset, r.offset + r.length, static_cast<std::size_t>(sum_len)});
      prev_end = r.offset + r.length;
      sum_len += r.length;
    }
    if (sum_len != data.size) {
      return invalid("packed_data size does not match sum of valid_ranges");
    }
    if (data.size > 0 && data.data == nullptr) {
      return invalid("packed_data pointer is null with non-zero length");
    }
    return Status{};
  }

  // Reads absolute region byte `abs_byte`, returning std::nullopt if outside
  // the dumped window or inside an unreadable hole.
  std::optional<std::uint8_t> read_abs_byte(std::uint64_t abs_byte) const {
    if (abs_byte < offset_bytes) return std::nullopt;
    const std::uint64_t rel = abs_byte - offset_bytes;
    if (rel >= logical_length_bytes) return std::nullopt;
    // Binary search spans by logical_begin.
    std::size_t lo = 0;
    std::size_t hi = spans.size();
    while (lo < hi) {
      const std::size_t mid = lo + (hi - lo) / 2u;
      if (spans[mid].logical_end <= rel) {
        lo = mid + 1u;
      } else {
        hi = mid;
      }
    }
    if (lo < spans.size() &&
        rel >= spans[lo].logical_begin &&
        rel < spans[lo].logical_end) {
      const std::size_t idx =
          spans[lo].packed_offset + static_cast<std::size_t>(rel - spans[lo].logical_begin);
      return packed.data[idx];
    }
    return std::nullopt;
  }
};

// Extracts `bit_width` (1..64) bits for a field strictly from declaration endian
// and bit coordinates. Returns false if any required byte is unavailable.
bool extract_field_bits(const PackedRangeView& view,
                        Endian endian,
                        std::uint64_t entry_bit_origin,
                        std::uint64_t entry_container_bits,
                        std::uint64_t field_bit_offset,
                        std::uint32_t bit_width,
                        std::uint64_t* out_val) {
  if (out_val == nullptr || bit_width == 0 || bit_width > 64u) return false;
  const std::uint64_t mask =
      (bit_width == 64u) ? ~std::uint64_t{0} : ((std::uint64_t{1} << bit_width) - 1u);

  if (endian == Endian::Big) {
    // Case 1: Byte-aligned big-endian multi-byte (or 8-bit) field directly in
    // the byte stream when the field is a whole number of bytes and the entry
    // is either > 64 bits or byte-aligned on its own.
    const std::uint64_t abs_bit = entry_bit_origin + field_bit_offset;
    if (entry_container_bits > 64u ||
        (entry_container_bits == 0u) ||
        (abs_bit % 8u == 0u && bit_width % 8u == 0u && entry_container_bits == bit_width)) {
      if (abs_bit % 8u == 0u && bit_width % 8u == 0u) {
        const std::uint64_t start_byte = abs_bit / 8u;
        const std::uint32_t nbytes = bit_width / 8u;
        std::uint64_t acc = 0;
        for (std::uint32_t b = 0; b < nbytes; ++b) {
          const auto bv = view.read_abs_byte(start_byte + b);
          if (!bv.has_value()) return false;
          acc = (acc << 8u) | static_cast<std::uint64_t>(*bv);
        }
        *out_val = acc & mask;
        return true;
      }
    }

    // Case 2: Bitfield inside a big-endian container (register or fixed-size
    // entry <= 64 bits). Read the container bytes in big-endian order, then
    // extract [field_bit_offset, field_bit_offset + bit_width) from LSB0.
    if (entry_bit_origin % 8u == 0u &&
        entry_container_bits > 0u &&
        entry_container_bits <= 64u &&
        field_bit_offset + bit_width <= ((entry_container_bits + 7u) / 8u) * 8u) {
      const std::uint64_t start_byte = entry_bit_origin / 8u;
      const std::uint64_t container_bytes = (entry_container_bits + 7u) / 8u;
      std::uint64_t container_val = 0;
      for (std::uint64_t b = 0; b < container_bytes; ++b) {
        const auto bv = view.read_abs_byte(start_byte + b);
        if (!bv.has_value()) return false;
        container_val = (container_val << 8u) | static_cast<std::uint64_t>(*bv);
      }
      *out_val = (container_val >> field_bit_offset) & mask;
      return true;
    }

    // Fallback for unaligned sub-byte span inside a large big-endian region:
    // read minimal covering bytes in big-endian order and shift.
    const std::uint64_t first_byte = abs_bit / 8u;
    const std::uint64_t last_byte = (abs_bit + bit_width - 1u) / 8u;
    const std::uint64_t span_bytes = last_byte - first_byte + 1u;
    if (span_bytes > 8u) return false;
    std::uint64_t span_val = 0;
    for (std::uint64_t b = 0; b < span_bytes; ++b) {
      const auto bv = view.read_abs_byte(first_byte + b);
      if (!bv.has_value()) return false;
      span_val = (span_val << 8u) | static_cast<std::uint64_t>(*bv);
    }
    const std::uint64_t total_span_bits = span_bytes * 8u;
    const std::uint64_t lead_bits = abs_bit - first_byte * 8u;
    const std::uint64_t right_shift = total_span_bits - lead_bits - bit_width;
    *out_val = (span_val >> right_shift) & mask;
    return true;
  }

  // Endian::Little and Endian::PackedLsb0: LSB0 bit addressing across bytes.
  const std::uint64_t abs_bit = entry_bit_origin + field_bit_offset;
  std::uint64_t acc = 0;
  for (std::uint32_t i = 0; i < bit_width; ++i) {
    const std::uint64_t cur_bit = abs_bit + i;
    const auto bv = view.read_abs_byte(cur_bit / 8u);
    if (!bv.has_value()) return false;
    const std::uint64_t bit = (static_cast<std::uint64_t>(*bv) >> (cur_bit % 8u)) & 1u;
    acc |= (bit << i);
  }
  *out_val = acc & mask;
  return true;
}

bool parse_enum_literal_u64(const std::string& lit, std::uint64_t* out) {
  if (out == nullptr || lit.empty()) return false;
  char* end = nullptr;
  const int base = (lit.size() > 2u && lit[0] == '0' && (lit[1] == 'x' || lit[1] == 'X'))
                       ? 16
                       : 10;
  if (lit[0] == '-') return false;
  const unsigned long long val = std::strtoull(lit.c_str(), &end, base);
  if (end == lit.c_str() || *end != '\0') return false;
  *out = static_cast<std::uint64_t>(val);
  return true;
}

bool parse_enum_literal_i64(const std::string& lit, std::int64_t* out) {
  if (out == nullptr || lit.empty()) return false;
  char* end = nullptr;
  const int base = (lit.size() > 2u && lit[0] == '0' && (lit[1] == 'x' || lit[1] == 'X'))
                       ? 16
                       : 10;
  const long long val = std::strtoll(lit.c_str(), &end, base);
  if (end == lit.c_str() || *end != '\0') return false;
  *out = static_cast<std::int64_t>(val);
  return true;
}

std::string format_hex_value(std::uint64_t val, std::uint32_t bit_width) {
  const std::uint32_t hex_digits = std::max<std::uint32_t>(1u, (bit_width + 3u) / 4u);
  std::ostringstream os;
  os << "0x" << std::hex << std::nouppercase << std::setfill('0')
     << std::setw(static_cast<int>(hex_digits)) << val;
  return os.str();
}

std::string format_scaled_number(double v) {
  if (!std::isfinite(v)) return "0";
  const double rounded = std::round(v);
  if (std::fabs(v - rounded) < 1e-9 && std::fabs(rounded) < 9e15) {
    return std::to_string(static_cast<std::int64_t>(rounded));
  }
  std::ostringstream os;
  os << std::fixed << std::setprecision(6) << v;
  std::string s = os.str();
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

DecodedField decode_single_field(const PackedRangeView& view,
                                 Endian endian,
                                 std::uint64_t entry_bit_origin,
                                 std::uint64_t entry_container_bits,
                                 const SemanticField& field) {
  DecodedField df;
  df.key = field.key;
  df.meaning = field.meaning;
  df.value_kind = field.value_kind.empty() ? "uint" : field.value_kind;
  df.unit = field.unit;
  df.bit_offset = field.bit_offset;
  df.bit_width = field.bit_width;

  std::uint64_t raw = 0;
  if (!extract_field_bits(view, endian, entry_bit_origin, entry_container_bits,
                          field.bit_offset, field.bit_width, &raw)) {
    df.valid = false;
    df.formatted_value = "<unavailable>";
    return df;
  }

  df.valid = true;
  df.raw_unsigned = raw;

  const std::string kind = to_lower_ascii(df.value_kind);
  const bool is_signed = (kind == "int" || kind == "sint" || kind == "signed");
  if (is_signed && field.bit_width > 0u && field.bit_width < 64u) {
    const std::uint64_t sign_bit = std::uint64_t{1} << (field.bit_width - 1u);
    if ((raw & sign_bit) != 0u) {
      const std::uint64_t ext = raw | (~std::uint64_t{0} << field.bit_width);
      df.raw_signed = static_cast<std::int64_t>(ext);
    } else {
      df.raw_signed = static_cast<std::int64_t>(raw);
    }
  } else {
    df.raw_signed = static_cast<std::int64_t>(raw);
  }

  const std::uint64_t den = field.scale_den == 0u ? 1u : field.scale_den;
  df.has_scaled_value = (field.scale_num != 1 || den != 1u || field.bias != 0);
  const double base =
      is_signed ? static_cast<double>(df.raw_signed) : static_cast<double>(df.raw_unsigned);
  df.scaled_value =
      (base * static_cast<double>(field.scale_num)) / static_cast<double>(den) +
      static_cast<double>(field.bias);

  // Check declared enumeration table (if any).
  for (const EnumValue& ev : field.enumeration) {
    bool matched = false;
    if (is_signed) {
      std::int64_t parsed = 0;
      if (parse_enum_literal_i64(ev.numeric_literal, &parsed) && parsed == df.raw_signed) {
        matched = true;
      }
    } else {
      std::uint64_t parsed = 0;
      if (parse_enum_literal_u64(ev.numeric_literal, &parsed) && parsed == df.raw_unsigned) {
        matched = true;
      }
    }
    if (matched) {
      df.enum_meaning = ev.meaning;
      break;
    }
  }

  if (df.enum_meaning.has_value()) {
    df.formatted_value = *df.enum_meaning;
  } else if (kind == "bool") {
    df.formatted_value = (raw != 0u) ? "true" : "false";
  } else if (kind == "hex" || kind == "flags" || kind == "bitmask") {
    df.formatted_value = format_hex_value(raw, field.bit_width);
  } else if (df.has_scaled_value) {
    df.formatted_value = format_scaled_number(df.scaled_value);
    if (!df.unit.empty()) {
      df.formatted_value += " " + df.unit;
    }
  } else if (is_signed) {
    df.formatted_value = std::to_string(df.raw_signed);
    if (!df.unit.empty()) {
      df.formatted_value += " " + df.unit;
    }
  } else {
    df.formatted_value = std::to_string(df.raw_unsigned);
    if (!df.unit.empty()) {
      df.formatted_value += " " + df.unit;
    }
  }
  return df;
}

Status validate_field(const SemanticField& f, const std::string& ctx) {
  if (f.key.empty()) return invalid("empty field key in " + ctx);
  if (f.bit_width == 0u || f.bit_width > 64u) {
    return invalid("field bit_width must be in [1, 64] on " + ctx + "." + f.key);
  }
  if (f.scale_den == 0u) {
    return invalid("field scale_den must be > 0 on " + ctx + "." + f.key);
  }
  return Status{};
}

void write_field_descriptor_json(std::ostringstream& os, const SemanticField& f) {
  os << "{\"key\":" << json_string(f.key)
     << ",\"meaning\":" << json_string(f.meaning)
     << ",\"value_kind\":" << json_string(f.value_kind.empty() ? "uint" : f.value_kind)
     << ",\"unit\":" << json_string(f.unit)
     << ",\"bit_offset\":" << f.bit_offset
     << ",\"bit_width\":" << f.bit_width
     << ",\"scale_num\":" << f.scale_num
     << ",\"scale_den\":" << (f.scale_den == 0u ? 1u : f.scale_den)
     << ",\"bias\":" << f.bias
     << ",\"enumeration\":[";
  for (std::size_t i = 0; i < f.enumeration.size(); ++i) {
    if (i > 0u) os << ",";
    os << "{\"numeric_literal\":" << json_string(f.enumeration[i].numeric_literal)
       << ",\"meaning\":" << json_string(f.enumeration[i].meaning) << "}";
  }
  os << "]}";
}

void write_region_descriptor_json(std::ostringstream& os, const RegionDescriptor& r) {
  os << "{\"key\":" << json_string(r.key)
     << ",\"meaning\":" << json_string(r.meaning)
     << ",\"byte_length\":" << r.byte_length
     << ",\"base_bit\":" << r.base_bit
     << ",\"endian\":" << json_string(to_string(r.endian))
     << ",\"read_effect\":" << json_string(to_string(r.read_effect))
     << ",\"readable\":" << (r.readable ? "true" : "false")
     << ",\"writable\":" << (r.writable ? "true" : "false")
     << ",\"axes\":[";
  for (std::size_t i = 0; i < r.axes.size(); ++i) {
    if (i > 0u) os << ",";
    os << "{\"name\":" << json_string(r.axes[i].name)
       << ",\"count\":" << r.axes[i].count
       << ",\"stride_bits\":" << r.axes[i].stride_bits << "}";
  }
  os << "],\"fields\":[";
  for (std::size_t i = 0; i < r.fields.size(); ++i) {
    if (i > 0u) os << ",";
    write_field_descriptor_json(os, r.fields[i]);
  }
  os << "]";
  if (r.alias_of.has_value()) {
    os << ",\"alias_of\":" << json_string(*r.alias_of);
  }
  os << "}";
}

void write_register_descriptor_json(std::ostringstream& os, const RegisterDescriptor& g) {
  os << "{\"key\":" << json_string(g.key)
     << ",\"meaning\":" << json_string(g.meaning)
     << ",\"width_bits\":" << g.width_bits
     << ",\"endian\":" << json_string(to_string(g.endian))
     << ",\"read_effect\":" << json_string(to_string(g.read_effect))
     << ",\"readable\":" << (g.readable ? "true" : "false")
     << ",\"writable\":" << (g.writable ? "true" : "false")
     << ",\"allowed_write_mask\":" << g.allowed_write_mask
     << ",\"fields\":[";
  for (std::size_t i = 0; i < g.fields.size(); ++i) {
    if (i > 0u) os << ",";
    write_field_descriptor_json(os, g.fields[i]);
  }
  os << "]}";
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

} // namespace

// ---------------------------------------------------------------------------
// SHA-256 & Catalog Builder
// ---------------------------------------------------------------------------

std::string semantic_sha256_hex(Bytes data) {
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
  if (rem > 0u && data.data != nullptr) {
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

Status validate_device_descriptor(const DeviceDescriptor& descriptor) {
  if (descriptor.type_key.empty() || descriptor.instance_key.empty()) {
    return invalid("device descriptor requires non-empty type_key and instance_key");
  }
  std::unordered_set<std::string> region_keys;
  for (const RegionDescriptor& r : descriptor.regions) {
    if (r.key.empty()) {
      return invalid("region descriptor key is empty on device " + descriptor.instance_key);
    }
    if (!region_keys.insert(r.key).second) {
      return invalid("duplicate region key on device " + descriptor.instance_key + ": " + r.key);
    }
    for (const Axis& ax : r.axes) {
      if (ax.name.empty() || ax.count == 0u) {
        return invalid("axis requires non-empty name and count > 0 on " +
                       descriptor.instance_key + "." + r.key);
      }
    }
    for (const SemanticField& f : r.fields) {
      const Status st = validate_field(f, descriptor.instance_key + "." + r.key);
      if (!st.ok()) return st;
    }
  }

  std::unordered_set<std::string> reg_keys;
  for (const RegisterDescriptor& g : descriptor.registers) {
    if (g.key.empty()) {
      return invalid("register descriptor key is empty on device " + descriptor.instance_key);
    }
    if (!reg_keys.insert(g.key).second) {
      return invalid("duplicate register key on device " + descriptor.instance_key + ": " + g.key);
    }
    if (g.width_bits == 0u || g.width_bits > 64u) {
      return invalid("register width_bits must be in [1, 64] on " +
                     descriptor.instance_key + "." + g.key);
    }
    for (const SemanticField& f : g.fields) {
      const Status st = validate_field(f, descriptor.instance_key + "." + g.key);
      if (!st.ok()) return st;
      if (f.bit_offset + f.bit_width > ((g.width_bits + 7u) / 8u) * 8u) {
        return invalid("register field exceeds register width on " +
                       descriptor.instance_key + "." + g.key + "." + f.key);
      }
    }
  }
  return Status{};
}

std::string compute_semantic_catalog_digest(const SemanticCatalog& catalog) {
  std::ostringstream os;
  os << catalog.machine.platform << "|" << catalog.machine.variant << "|"
     << catalog.machine.configuration << "|" << catalog.generation << "\n";
  for (const DeviceDescriptor& d : catalog.devices) {
    os << "D|" << d.type_key << "|" << d.instance_key << "|" << d.schema_version
       << "|" << d.meaning << "\n";
    for (const RegionDescriptor& r : d.regions) {
      os << "R|" << r.key << "|" << r.byte_length << "|" << r.base_bit << "|"
         << to_string(r.endian) << "|" << to_string(r.read_effect) << "|"
         << (r.readable ? 1 : 0) << "|" << (r.writable ? 1 : 0) << "|"
         << r.meaning << "\n";
      for (const Axis& ax : r.axes) {
        os << "A|" << ax.name << "|" << ax.count << "|" << ax.stride_bits << "\n";
      }
      for (const SemanticField& f : r.fields) {
        os << "F|" << f.key << "|" << f.value_kind << "|" << f.unit << "|"
           << f.bit_offset << "|" << f.bit_width << "|"
           << f.scale_num << "|" << f.scale_den << "|" << f.bias << "|"
           << f.meaning << "\n";
        for (const EnumValue& ev : f.enumeration) {
          os << "E|" << ev.numeric_literal << "|" << ev.meaning << "\n";
        }
      }
    }
    for (const RegisterDescriptor& g : d.registers) {
      os << "G|" << g.key << "|" << g.width_bits << "|"
         << to_string(g.endian) << "|" << to_string(g.read_effect) << "|"
         << (g.readable ? 1 : 0) << "|" << (g.writable ? 1 : 0) << "|"
         << g.allowed_write_mask << "|" << g.meaning << "\n";
      for (const SemanticField& f : g.fields) {
        os << "F|" << f.key << "|" << f.value_kind << "|" << f.unit << "|"
           << f.bit_offset << "|" << f.bit_width << "|"
           << f.scale_num << "|" << f.scale_den << "|" << f.bias << "|"
           << f.meaning << "\n";
        for (const EnumValue& ev : f.enumeration) {
          os << "E|" << ev.numeric_literal << "|" << ev.meaning << "\n";
        }
      }
    }
  }
  for (const std::string& u : catalog.unsupported_devices) {
    os << "U|" << u << "\n";
  }
  const std::string canonical = os.str();
  return semantic_sha256_hex(Bytes{
      reinterpret_cast<const std::uint8_t*>(canonical.data()),
      canonical.size()});
}

SemanticCatalogBuilder::SemanticCatalogBuilder(const MachineKey& machine,
                                               Generation generation)
    : catalog_(std::make_shared<SemanticCatalog>()) {
  catalog_->machine = machine;
  catalog_->generation = generation > 0u ? generation : 1u;
}

Status SemanticCatalogBuilder::declare_device(const DeviceDescriptor& descriptor) {
  const Status valid = validate_device_descriptor(descriptor);
  if (!valid.ok()) return valid;
  if (!device_keys_.insert(descriptor.instance_key).second) {
    return invalid("duplicate device instance_key in semantic catalog: " +
                   descriptor.instance_key);
  }
  catalog_->devices.push_back(descriptor);
  return Status{};
}

void SemanticCatalogBuilder::record_unsupported_device(const std::string& label) {
  if (!label.empty()) {
    catalog_->unsupported_devices.push_back(label);
  }
}

std::shared_ptr<const SemanticCatalog> SemanticCatalogBuilder::build() {
  catalog_->digest = compute_semantic_catalog_digest(*catalog_);
  return catalog_;
}

// ---------------------------------------------------------------------------
// Generic Declaration-Driven Decoder (zero device-type hardcoding)
// ---------------------------------------------------------------------------

DecodedDump decode_semantic_region(const RegionDescriptor& region,
                                   Bytes packed_data,
                                   std::uint64_t offset_bytes,
                                   std::uint64_t logical_length_bytes,
                                   const std::vector<ValidRange>& valid_ranges,
                                   const SemanticDecodeOptions& options) {
  DecodedDump out;
  out.target_kind = SemanticTargetKind::Region;
  out.target_key = region.key;
  out.target_meaning = region.meaning;
  out.endian = region.endian;
  out.read_effect = region.read_effect;
  out.offset_bytes = offset_bytes;
  out.logical_length_bytes = logical_length_bytes;
  out.valid_byte_count = packed_data.size;
  out.partial = (packed_data.size < logical_length_bytes);
  out.axes = region.axes;
  out.valid_ranges = valid_ranges;
  out.raw_sha256 = semantic_sha256_hex(packed_data);

  if (logical_length_bytes == 0u) {
    out.status = invalid("logical_length_bytes must be greater than zero");
    return out;
  }

  PackedRangeView view;
  const Status view_st = view.init(packed_data, offset_bytes, logical_length_bytes, valid_ranges);
  if (!view_st.ok()) {
    out.status = view_st;
    return out;
  }

  // Synthesize a default 8-bit raw-byte field if a declared region omitted fields.
  std::vector<SemanticField> effective_fields = region.fields;
  if (effective_fields.empty()) {
    SemanticField raw_byte;
    raw_byte.key = "byte";
    raw_byte.meaning = "Declared region byte";
    raw_byte.value_kind = "hex";
    raw_byte.bit_offset = 0;
    raw_byte.bit_width = 8;
    effective_fields.push_back(std::move(raw_byte));
  }

  std::uint64_t entry_span_bits = 8u;
  for (const SemanticField& f : effective_fields) {
    const Status fst = validate_field(f, region.key);
    if (!fst.ok()) {
      out.status = fst;
      return out;
    }
    entry_span_bits = std::max<std::uint64_t>(entry_span_bits, f.bit_offset + f.bit_width);
  }

  // Use declared axes; if none were declared, synthesize a 1D byte axis when
  // fields fit in one byte or a 0D single-element entry covering the region.
  std::vector<Axis> effective_axes = region.axes;
  if (effective_axes.empty() && region.fields.empty() && region.byte_length > 1u) {
    effective_axes.push_back(Axis{"byte", region.byte_length, 8u});
    out.axes = effective_axes;
  }

  const std::uint64_t dump_start_bit = offset_bytes * 8u;
  const std::uint64_t dump_end_bit = (offset_bytes + logical_length_bytes) * 8u;
  const std::uint64_t entry_container_bits =
      (!effective_axes.empty() && effective_axes.back().stride_bits >= entry_span_bits)
          ? effective_axes.back().stride_bits
          : entry_span_bits;

  // Precompute tail maximum bit extent below each axis for O(slice) pruning.
  const std::size_t ndims = effective_axes.size();
  std::vector<std::uint64_t> tail_max_bits(ndims + 1u, entry_span_bits);
  for (std::size_t d = ndims; d > 0u; --d) {
    const Axis& ax = effective_axes[d - 1u];
    const std::uint64_t ax_span =
        (ax.count > 1u) ? ((ax.count - 1u) * ax.stride_bits) : 0u;
    tail_max_bits[d - 1u] = tail_max_bits[d] + ax_span;
  }

  const std::uint64_t max_entries = options.max_entries > 0u ? options.max_entries : 4096u;
  std::vector<std::uint64_t> coords(ndims, 0u);

  auto emit_entry = [&](std::uint64_t bit_origin) {
    if (bit_origin + entry_span_bits <= dump_start_bit || bit_origin >= dump_end_bit) {
      return;
    }
    ++out.total_matching_entries;
    if (out.entries.size() >= max_entries) {
      out.truncated = true;
      return;
    }
    DecodedEntry entry;
    entry.coords = coords;
    entry.bit_origin = bit_origin;
    bool all_valid = true;
    entry.fields.reserve(effective_fields.size());
    for (const SemanticField& f : effective_fields) {
      DecodedField df = decode_single_field(view, region.endian, bit_origin,
                                            entry_container_bits, f);
      if (!df.valid) all_valid = false;
      entry.fields.push_back(std::move(df));
    }
    entry.valid = all_valid;
    out.entries.push_back(std::move(entry));
  };

  auto walk = [&](auto&& self, std::size_t dim, std::uint64_t cur_bit) -> void {
    if (dim == ndims) {
      emit_entry(cur_bit);
      return;
    }
    const Axis& ax = effective_axes[dim];
    if (ax.count == 0u) return;

    std::uint64_t i_begin = 0u;
    std::uint64_t i_end = ax.count;
    if (ax.stride_bits > 0u) {
      const std::uint64_t sub_extent = tail_max_bits[dim + 1u];
      if (cur_bit + sub_extent <= dump_start_bit) {
        const std::uint64_t diff = dump_start_bit - (cur_bit + sub_extent);
        i_begin = (diff / ax.stride_bits) + 1u;
      }
      if (cur_bit >= dump_end_bit) {
        return;
      }
      const std::uint64_t max_idx = (dump_end_bit - 1u - cur_bit) / ax.stride_bits;
      i_end = std::min<std::uint64_t>(ax.count, max_idx + 1u);
    }

    for (std::uint64_t i = i_begin; i < i_end; ++i) {
      coords[dim] = i;
      self(self, dim + 1u, cur_bit + i * ax.stride_bits);
      if (out.truncated && out.total_matching_entries > max_entries + 64u) {
        // Stop counting far past truncation cap on very large regions.
        break;
      }
    }
  };

  walk(walk, 0u, region.base_bit);
  out.status = Status{};
  return out;
}

DecodedDump decode_semantic_register(const RegisterDescriptor& reg,
                                     Bytes packed_data,
                                     const std::vector<ValidRange>& valid_ranges,
                                     const SemanticDecodeOptions& options) {
  (void)options;
  DecodedDump out;
  out.target_kind = SemanticTargetKind::Register;
  out.target_key = reg.key;
  out.target_meaning = reg.meaning;
  out.endian = reg.endian;
  out.read_effect = reg.read_effect;
  out.offset_bytes = 0u;
  out.logical_length_bytes = (static_cast<std::uint64_t>(reg.width_bits) + 7u) / 8u;
  out.valid_byte_count = packed_data.size;
  out.partial = (packed_data.size < out.logical_length_bytes);
  out.valid_ranges = valid_ranges;
  out.raw_sha256 = semantic_sha256_hex(packed_data);

  if (reg.width_bits == 0u || reg.width_bits > 64u) {
    out.status = invalid("register width_bits must be in [1, 64]");
    return out;
  }

  PackedRangeView view;
  const Status view_st = view.init(packed_data, 0u, out.logical_length_bytes, valid_ranges);
  if (!view_st.ok()) {
    out.status = view_st;
    return out;
  }

  std::vector<SemanticField> effective_fields = reg.fields;
  if (effective_fields.empty()) {
    SemanticField whole;
    whole.key = "value";
    whole.meaning = reg.meaning.empty() ? "Declared register value" : reg.meaning;
    whole.value_kind = "hex";
    whole.bit_offset = 0;
    whole.bit_width = reg.width_bits;
    effective_fields.push_back(std::move(whole));
  }

  DecodedEntry entry;
  entry.bit_origin = 0u;
  bool all_valid = true;
  entry.fields.reserve(effective_fields.size());
  for (const SemanticField& f : effective_fields) {
    const Status fst = validate_field(f, reg.key);
    if (!fst.ok()) {
      out.status = fst;
      return out;
    }
    DecodedField df = decode_single_field(view, reg.endian, 0u, reg.width_bits, f);
    if (!df.valid) all_valid = false;
    entry.fields.push_back(std::move(df));
  }
  entry.valid = all_valid;
  out.total_matching_entries = 1u;
  out.entries.push_back(std::move(entry));
  out.status = Status{};
  return out;
}

// ---------------------------------------------------------------------------
// Canonical JSON Serializers
// ---------------------------------------------------------------------------

std::string serialize_device_descriptor_json(const DeviceDescriptor& device) {
  std::ostringstream os;
  os << "{\"type_key\":" << json_string(device.type_key)
     << ",\"instance_key\":" << json_string(device.instance_key)
     << ",\"meaning\":" << json_string(device.meaning)
     << ",\"schema_version\":" << json_string(device.schema_version)
     << ",\"regions\":[";
  for (std::size_t i = 0; i < device.regions.size(); ++i) {
    if (i > 0u) os << ",";
    write_region_descriptor_json(os, device.regions[i]);
  }
  os << "],\"registers\":[";
  for (std::size_t i = 0; i < device.registers.size(); ++i) {
    if (i > 0u) os << ",";
    write_register_descriptor_json(os, device.registers[i]);
  }
  os << "]}";
  return os.str();
}

std::string serialize_semantic_catalog_json(const SemanticCatalog& catalog) {
  std::ostringstream os;
  os << "{\"protocol_version\":1"
     << ",\"machine\":{\"platform\":" << json_string(catalog.machine.platform)
     << ",\"variant\":" << json_string(catalog.machine.variant)
     << ",\"configuration\":" << json_string(catalog.machine.configuration) << "}"
     << ",\"generation\":" << catalog.generation
     << ",\"digest\":" << json_string(catalog.digest)
     << ",\"device_count\":" << catalog.devices.size()
     << ",\"devices\":[";
  for (std::size_t i = 0; i < catalog.devices.size(); ++i) {
    if (i > 0u) os << ",";
    os << serialize_device_descriptor_json(catalog.devices[i]);
  }
  os << "],\"unsupported_devices\":[";
  for (std::size_t i = 0; i < catalog.unsupported_devices.size(); ++i) {
    if (i > 0u) os << ",";
    os << json_string(catalog.unsupported_devices[i]);
  }
  os << "]}";
  return os.str();
}

std::string serialize_decoded_dump_json(const DecodedDump& dump,
                                        const std::string& request_id,
                                        Generation generation,
                                        const std::string& catalog_digest,
                                        const std::string& rel_bin_path,
                                        const std::string& sidecar_path) {
  std::ostringstream os;
  const char* wire_status = "error";
  if (dump.status.ok() && !dump.partial) {
    wire_status = "ok";
  } else if (dump.status.ok() && dump.partial && dump.valid_byte_count > 0u) {
    wire_status = "partial";
  }
  os << "{\"protocol_version\":1"
     << ",\"command\":\"catalog.dump\""
     << ",\"decode_mode\":\"declaration_driven\""
     << ",\"request_id\":" << json_string(request_id)
     << ",\"status\":" << json_string(wire_status)
     << ",\"generation\":" << generation
     << ",\"catalog_digest\":"
     << (catalog_digest.empty() ? "null" : json_string(catalog_digest))
     << ",\"device_key\":" << json_string(dump.device_key)
     << ",\"device_type\":" << json_string(dump.device_type)
     << ",\"device_meaning\":" << json_string(dump.device_meaning)
     << ",\"target_kind\":" << json_string(to_string(dump.target_kind))
     << ",\"target_key\":" << json_string(dump.target_key)
     << ",\"target_meaning\":" << json_string(dump.target_meaning)
     << ",\"endian\":" << json_string(to_string(dump.endian))
     << ",\"read_effect\":" << json_string(to_string(dump.read_effect))
     << ",\"offset_bytes\":" << dump.offset_bytes
     << ",\"logical_length_bytes\":" << dump.logical_length_bytes
     << ",\"valid_byte_count\":" << dump.valid_byte_count
     << ",\"partial\":" << (dump.partial ? "true" : "false")
     << ",\"truncated\":" << (dump.truncated ? "true" : "false")
     << ",\"total_matching_entries\":" << dump.total_matching_entries
     << ",\"raw_sha256\":" << (dump.raw_sha256.empty() ? "null" : json_string(dump.raw_sha256))
     << ",\"valid_ranges\":[";
  for (std::size_t i = 0; i < dump.valid_ranges.size(); ++i) {
    if (i > 0u) os << ",";
    os << "{\"offset\":" << dump.valid_ranges[i].offset
       << ",\"length\":" << dump.valid_ranges[i].length << "}";
  }
  os << "],\"axes\":[";
  for (std::size_t i = 0; i < dump.axes.size(); ++i) {
    if (i > 0u) os << ",";
    os << "{\"name\":" << json_string(dump.axes[i].name)
       << ",\"count\":" << dump.axes[i].count
       << ",\"stride_bits\":" << dump.axes[i].stride_bits << "}";
  }
  os << "],\"entries\":[";
  for (std::size_t e = 0; e < dump.entries.size(); ++e) {
    if (e > 0u) os << ",";
    const DecodedEntry& entry = dump.entries[e];
    os << "{\"coords\":[";
    for (std::size_t c = 0; c < entry.coords.size(); ++c) {
      if (c > 0u) os << ",";
      os << entry.coords[c];
    }
    os << "],\"bit_origin\":" << entry.bit_origin
       << ",\"valid\":" << (entry.valid ? "true" : "false")
       << ",\"fields\":[";
    for (std::size_t fi = 0; fi < entry.fields.size(); ++fi) {
      if (fi > 0u) os << ",";
      const DecodedField& df = entry.fields[fi];
      os << "{\"key\":" << json_string(df.key)
         << ",\"meaning\":" << json_string(df.meaning)
         << ",\"value_kind\":" << json_string(df.value_kind)
         << ",\"unit\":" << json_string(df.unit)
         << ",\"bit_offset\":" << df.bit_offset
         << ",\"bit_width\":" << df.bit_width
         << ",\"valid\":" << (df.valid ? "true" : "false")
         << ",\"raw_unsigned\":" << df.raw_unsigned
         << ",\"raw_signed\":" << df.raw_signed
         << ",\"has_scaled_value\":" << (df.has_scaled_value ? "true" : "false")
         << ",\"scaled_value\":" << format_scaled_number(df.scaled_value)
         << ",\"enum_meaning\":"
         << (df.enum_meaning.has_value() ? json_string(*df.enum_meaning) : "null")
         << ",\"formatted\":" << json_string(df.formatted_value) << "}";
    }
    os << "]}";
  }
  os << "]";
  if (!rel_bin_path.empty() && dump.valid_byte_count > 0u) {
    os << ",\"data_ref\":{\"path\":" << json_string(rel_bin_path)
       << ",\"sha256\":" << json_string(dump.raw_sha256)
       << ",\"byte_count\":" << dump.valid_byte_count << "}";
  } else {
    os << ",\"data_ref\":null";
  }
  os << ",\"sidecar_path\":"
     << (sidecar_path.empty() ? "null" : json_string(sidecar_path));
  if (!dump.status.ok()) {
    os << ",\"error\":{\"code\":" << json_string(status_code_name(dump.status.code))
       << ",\"detail\":" << json_string(dump.status.detail) << "}";
  } else {
    os << ",\"error\":null";
  }
  os << "}";
  return os.str();
}

} // namespace neo
