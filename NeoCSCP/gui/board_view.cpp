#include "board_view.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace neo::gui {
namespace {

Status invalid(const std::string& detail) { return {Status::InvalidArgument, detail}; }
Status unsupported(const std::string& detail) { return {Status::Unsupported, detail}; }

bool positive_rect(const Rect& r) { return r.width > 0 && r.height > 0; }

// ===========================================================================
// Minimal JSON reader
// ===========================================================================

struct JsonValue;
using JsonObject = std::map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  bool number_is_integer = false;
  std::string text;
  JsonArray array;
  JsonObject object;

  bool is_object() const { return type == Type::Object; }
  bool is_array() const { return type == Type::Array; }
  bool is_string() const { return type == Type::String; }
  bool is_integer() const { return type == Type::Number && number_is_integer; }
};

class JsonParser {
 public:
  explicit JsonParser(const std::string& text) : text_(text) {}

  Result<JsonValue> parse() {
    skip_space();
    auto value = parse_value(0);
    if (!value.status.ok()) return value;
    skip_space();
    if (pos_ != text_.size())
      return Result<JsonValue>{invalid("trailing data after JSON value"), std::nullopt};
    return value;
  }

 private:
  static constexpr int kMaxDepth = 64;

  void skip_space() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { ++pos_; continue; }
      break;
    }
  }

  bool eof() const { return pos_ >= text_.size(); }
  char peek() const { return text_[pos_]; }

  bool literal(const char* word) {
    const std::size_t n = std::strlen(word);
    if (text_.compare(pos_, n, word) != 0) return false;
    pos_ += n; return true;
  }

  Result<JsonValue> parse_value(int depth) {
    if (depth > kMaxDepth)
      return Result<JsonValue>{invalid("JSON nesting is too deep"), std::nullopt};
    skip_space();
    if (eof()) return Result<JsonValue>{invalid("unexpected end of JSON"), std::nullopt};
    switch (peek()) {
      case '{': return parse_object(depth);
      case '[': return parse_array(depth);
      case '"': {
        std::string s;
        if (!parse_string(&s))
          return Result<JsonValue>{invalid("malformed JSON string"), std::nullopt};
        JsonValue v; v.type = JsonValue::Type::String; v.text = std::move(s);
        return Result<JsonValue>{{}, std::move(v)};
      }
      case 't': {
        if (!literal("true"))
          return Result<JsonValue>{invalid("malformed JSON literal"), std::nullopt};
        JsonValue v; v.type = JsonValue::Type::Bool; v.boolean = true; return Result<JsonValue>{{}, std::move(v)};
      }
      case 'f': {
        if (!literal("false"))
          return Result<JsonValue>{invalid("malformed JSON literal"), std::nullopt};
        JsonValue v; v.type = JsonValue::Type::Bool; v.boolean = false; return Result<JsonValue>{{}, std::move(v)};
      }
      case 'n': {
        if (!literal("null"))
          return Result<JsonValue>{invalid("malformed JSON literal"), std::nullopt};
        JsonValue v; v.type = JsonValue::Type::Null; return Result<JsonValue>{{}, std::move(v)};
      }
      default: return parse_number();
    }
  }

  Result<JsonValue> parse_object(int depth) {
    ++pos_; // '{'
    JsonValue v; v.type = JsonValue::Type::Object;
    skip_space();
    if (!eof() && peek() == '}') { ++pos_; return Result<JsonValue>{{}, std::move(v)}; }
    for (;;) {
      skip_space();
      if (eof() || peek() != '"')
        return Result<JsonValue>{invalid("object key must be a string"), std::nullopt};
      std::string key;
      if (!parse_string(&key))
        return Result<JsonValue>{invalid("malformed object key"), std::nullopt};
      skip_space();
      if (eof() || peek() != ':')
        return Result<JsonValue>{invalid("object key must be followed by ':'"), std::nullopt};
      ++pos_;
      auto member_value = parse_value(depth + 1);
      if (!member_value.status.ok()) return member_value;
      if (!v.object.emplace(std::move(key), std::move(*member_value.value)).second)
        return Result<JsonValue>{invalid("duplicate object key"), std::nullopt};
      skip_space();
      if (eof()) return Result<JsonValue>{invalid("unterminated object"), std::nullopt};
      if (peek() == ',') { ++pos_; continue; }
      if (peek() == '}') { ++pos_; return Result<JsonValue>{{}, std::move(v)}; }
      return Result<JsonValue>{invalid("object member must be ',' or '}'"), std::nullopt};
    }
  }

  Result<JsonValue> parse_array(int depth) {
    ++pos_; // '['
    JsonValue v; v.type = JsonValue::Type::Array;
    skip_space();
    if (!eof() && peek() == ']') { ++pos_; return Result<JsonValue>{{}, std::move(v)}; }
    for (;;) {
      auto element = parse_value(depth + 1);
      if (!element.status.ok()) return element;
      v.array.push_back(std::move(*element.value));
      skip_space();
      if (eof()) return Result<JsonValue>{invalid("unterminated array"), std::nullopt};
      if (peek() == ',') { ++pos_; continue; }
      if (peek() == ']') { ++pos_; return Result<JsonValue>{{}, std::move(v)}; }
      return Result<JsonValue>{invalid("array element must be ',' or ']'"), std::nullopt};
    }
  }

  bool parse_string(std::string* out) {
    if (eof() || peek() != '"') return false;
    ++pos_;
    out->clear();
    while (!eof()) {
      const unsigned char c = static_cast<unsigned char>(text_[pos_]);
      if (c == '"') { ++pos_; return true; }
      if (c == '\\') {
        ++pos_;
        if (eof()) return false;
        const char e = text_[pos_++];
        switch (e) {
          case '"': out->push_back('"'); break;
          case '\\': out->push_back('\\'); break;
          case '/': out->push_back('/'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'u': {
            unsigned code = 0;
            if (!parse_hex4(&code)) return false;
            if (code < 0x80) {
              out->push_back(static_cast<char>(code));
            } else if (code < 0x800) {
              out->push_back(static_cast<char>(0xC0 | (code >> 6)));
              out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
              out->push_back(static_cast<char>(0xE0 | (code >> 12)));
              out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
              out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            break;
          }
          default: return false;
        }
        continue;
      }
      if (c < 0x20) return false;
      out->push_back(static_cast<char>(c));
      ++pos_;
    }
    return false;
  }

  bool parse_hex4(unsigned* out) {
    if (pos_ + 4 > text_.size()) return false;
    unsigned value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = text_[pos_ + static_cast<std::size_t>(i)];
      value <<= 4;
      if (c >= '0' && c <= '9') value |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned>(c - 'A' + 10);
      else return false;
    }
    pos_ += 4;
    *out = value; return true;
  }

  Result<JsonValue> parse_number() {
    const std::size_t start = pos_;
    if (!eof() && (peek() == '-' || peek() == '+')) ++pos_;
    bool any = false;
    bool integer = true;
    while (!eof() && peek() >= '0' && peek() <= '9') { ++pos_; any = true; }
    if (!eof() && peek() == '.') {
      integer = false; ++pos_;
      while (!eof() && peek() >= '0' && peek() <= '9') { ++pos_; any = true; }
    }
    if (!eof() && (peek() == 'e' || peek() == 'E')) {
      integer = false; ++pos_;
      if (!eof() && (peek() == '-' || peek() == '+')) ++pos_;
      while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
    }
    if (!any) return Result<JsonValue>{invalid("malformed JSON number"), std::nullopt};
    const std::string literal_text = text_.substr(start, pos_ - start);
    JsonValue v;
    v.type = JsonValue::Type::Number;
    v.number = std::strtod(literal_text.c_str(), nullptr);
    v.number_is_integer = integer;
    if (integer) {
      errno = 0;
      char* end = nullptr;
      const long long parsed = std::strtoll(literal_text.c_str(), &end, 10);
      (void)parsed;
      if (errno != 0 || end == nullptr || *end != '\0') v.number_is_integer = false;
    }
    return Result<JsonValue>{{}, std::move(v)};
  }

  const std::string& text_;
  std::size_t pos_ = 0;
};

const JsonValue* member(const JsonValue& object, const std::string& key) {
  if (!object.is_object()) return nullptr;
  auto it = object.object.find(key);
  return it == object.object.end() ? nullptr : &it->second;
}

bool read_rect(const JsonValue& object, const std::string& key, Rect* out) {
  const JsonValue* value = member(object, key);
  if (value == nullptr || !value->is_object()) return false;
  const JsonValue* x = member(*value, "x");
  const JsonValue* y = member(*value, "y");
  const JsonValue* w = member(*value, "width");
  const JsonValue* h = member(*value, "height");
  if (x == nullptr || y == nullptr || w == nullptr || h == nullptr) return false;
  if (!x->is_integer() || !y->is_integer() || !w->is_integer() || !h->is_integer())
    return false;
  const double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
  const double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
  if (x->number < kMin || x->number > kMax || y->number < kMin || y->number > kMax ||
      w->number < kMin || w->number > kMax || h->number < kMin || h->number > kMax)
    return false;
  out->x = static_cast<std::int32_t>(x->number);
  out->y = static_cast<std::int32_t>(y->number);
  out->width = static_cast<std::int32_t>(w->number);
  out->height = static_cast<std::int32_t>(h->number);
  return true;
}

bool read_int(const JsonValue& object, const std::string& key, std::int64_t* out) {
  const JsonValue* value = member(object, key);
  if (value == nullptr || !value->is_integer()) return false;
  *out = static_cast<std::int64_t>(value->number);
  return true;
}

bool read_string(const JsonValue& object, const std::string& key, std::string* out) {
  const JsonValue* value = member(object, key);
  if (value == nullptr || !value->is_string()) return false;
  *out = value->text;
  return true;
}

bool read_bool(const JsonValue& object, const std::string& key, bool* out) {
  const JsonValue* value = member(object, key);
  if (value == nullptr || value->type != JsonValue::Type::Bool) return false;
  *out = value->boolean;
  return true;
}

bool read_optional_string(const JsonValue& object, const std::string& key,
                          std::optional<std::string>* out) {
  const JsonValue* value = member(object, key);
  if (value == nullptr) return false;
  if (value->type == JsonValue::Type::Null) { out->reset(); return true; }
  if (!value->is_string()) return false;
  *out = value->text;
  return true;
}

// ===========================================================================
// SHA-256 (checks the asset hash declared by the document)
// ===========================================================================

class Sha256 {
 public:
  Sha256() { reset(); }

  void reset() {
    state_[0] = 0x6a09e667U; state_[1] = 0xbb67ae85U;
    state_[2] = 0x3c6ef372U; state_[3] = 0xa54ff53aU;
    state_[4] = 0x510e527fU; state_[5] = 0x9b05688cU;
    state_[6] = 0x1f83d9abU; state_[7] = 0x5be0cd19U;
    length_ = 0; buffer_used_ = 0;
  }

  void update(const std::uint8_t* data, std::size_t size) {
    length_ += static_cast<std::uint64_t>(size);
    while (size > 0) {
      const std::size_t take = std::min(size, std::size_t{64} - buffer_used_);
      std::memcpy(buffer_ + buffer_used_, data, take);
      buffer_used_ += take; data += take; size -= take;
      if (buffer_used_ == 64) { compress(buffer_); buffer_used_ = 0; }
    }
  }

  std::string hex() {
    const std::uint64_t bits = length_ * 8U;
    std::uint8_t pad[72];
    std::size_t pad_size = 0;
    pad[pad_size++] = 0x80;
    while ((buffer_used_ + pad_size) % 64 != 56) pad[pad_size++] = 0x00;
    for (int i = 7; i >= 0; --i)
      pad[pad_size++] = static_cast<std::uint8_t>((bits >> (i * 8)) & 0xFFU);
    update(pad, pad_size);
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (std::uint32_t word : state_) {
      for (int i = 3; i >= 0; --i) {
        const std::uint8_t byte = static_cast<std::uint8_t>((word >> (i * 8)) & 0xFFU);
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0FU]);
      }
    }
    return out;
  }

 private:
  static std::uint32_t rotr(std::uint32_t value, std::uint32_t bits) {
    return (value >> bits) | (value << (32U - bits));
  }

  void compress(const std::uint8_t* block) {
    static const std::uint32_t k[64] = {
      0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,
      0x923f82a4U,0xab1c5ed5U,0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,
      0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,0xe49b69c1U,0xefbe4786U,
      0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
      0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,
      0x06ca6351U,0x14292967U,0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,
      0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,0xa2bfe8a1U,0xa81a664bU,
      0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
      0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,
      0x5b9cca4fU,0x682e6ff3U,0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,
      0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U};
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int i = 0; i < 64; ++i) {
      const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const std::uint32_t ch = (e & f) ^ (~e & g);
      const std::uint32_t temp1 = h + s1 + ch + k[i] + w[i];
      const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = s0 + maj;
      h = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
    state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
  }

  std::uint32_t state_[8]{};
  std::uint64_t length_ = 0;
  std::uint8_t buffer_[64]{};
  std::size_t buffer_used_ = 0;
};

// ===========================================================================
// CRC-32 (PNG chunk integrity)
// ===========================================================================

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
  static std::uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (std::uint32_t n = 0; n < 256; ++n) {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
      table[n] = c;
    }
    ready = true;
  }
  std::uint32_t crc = 0xFFFFFFFFU;
  for (std::size_t i = 0; i < size; ++i)
    crc = table[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFU;
}

// ===========================================================================
// DEFLATE / zlib inflate
//
// The decoder is the canonical "puff" structure: a canonical Huffman decoder
// driven by per-length symbol counts.  It is self-contained so that the
// product does not depend on the frozen core's vendored zlib, and it refuses
// to produce more output than the caller allows (decompression bomb defence).
// ===========================================================================

constexpr int kMaxBits = 15;

struct Huffman {
  std::vector<std::int16_t> count;   // number of symbols per code length
  std::vector<std::int16_t> symbol;  // symbols ordered by code
};

class Inflater {
 public:
  Inflater(const std::uint8_t* data, std::size_t size)
      : data_(data), size_(size) {}

  Status run(std::vector<std::uint8_t>* out, std::size_t max_output) {
    if (size_ < 2) return invalid("zlib stream is truncated");
    const std::uint8_t cmf = data_[0];
    const std::uint8_t flg = data_[1];
    if ((cmf & 0x0FU) != 8U) return unsupported("zlib compression method is not deflate");
    if (((static_cast<std::uint32_t>(cmf) << 8) | flg) % 31U != 0U)
      return invalid("zlib header check failed");
    if ((flg & 0x20U) != 0U) return unsupported("zlib preset dictionary is not supported");
    pos_ = 2;
    bit_buffer_ = 0; bit_count_ = 0;
    int last = 0;
    do {
      last = bits(1);
      const int type = bits(2);
      if (!ok_) return invalid("zlib stream is truncated");
      Status status{};
      if (type == 0) status = stored(out, max_output);
      else if (type == 1) status = fixed(out, max_output);
      else if (type == 2) status = dynamic(out, max_output);
      else status = invalid("zlib block type is reserved");
      if (!status.ok()) return status;
    } while (last == 0);
    // The Adler-32 trailer follows the final block, byte aligned.
    while (bit_count_ != 0) bits(1);
    if (pos_ + 4 > size_) return invalid("zlib stream is truncated");
    const std::uint32_t expected = read_be32(data_ + pos_);
    const std::uint32_t actual = adler32(out->data(), out->size());
    if (expected != actual) return invalid("zlib Adler-32 mismatch");
    return {};
  }

 private:
  static std::uint32_t read_be32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
  }

  static std::uint32_t adler32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < size; ++i) {
      a = (a + data[i]) % 65521U;
      b = (b + a) % 65521U;
    }
    return (b << 16) | a;
  }

  int bits(int need) {
    long value = bit_buffer_;
    while (bit_count_ < need) {
      if (pos_ >= size_) { ok_ = false; return 0; }
      value |= static_cast<long>(data_[pos_++]) << bit_count_;
      bit_count_ += 8;
    }
    bit_buffer_ = value >> need;
    bit_count_ -= need;
    return static_cast<int>(value & ((1L << need) - 1));
  }

  Status stored(std::vector<std::uint8_t>* out, std::size_t max_output) {
    bit_buffer_ = 0; bit_count_ = 0;
    if (pos_ + 4 > size_) return invalid("zlib stored block is truncated");
    const unsigned length = static_cast<unsigned>(data_[pos_]) |
                            (static_cast<unsigned>(data_[pos_ + 1]) << 8);
    const unsigned inverse = static_cast<unsigned>(data_[pos_ + 2]) |
                             (static_cast<unsigned>(data_[pos_ + 3]) << 8);
    if ((length ^ 0xFFFFU) != inverse) return invalid("zlib stored block length is inconsistent");
    pos_ += 4;
    if (pos_ + length > size_) return invalid("zlib stored block is truncated");
    if (out->size() + length > max_output)
      return invalid("zlib stream exceeds the decoded size bound");
    out->insert(out->end(), data_ + pos_, data_ + pos_ + length);
    pos_ += length;
    return {};
  }

  Status construct(Huffman* h, const std::int16_t* lengths, int n) {
    h->count.assign(kMaxBits + 1, 0);
    for (int symbol = 0; symbol < n; ++symbol) h->count[lengths[symbol]]++;
    if (h->count[0] == n) return invalid("zlib code table is empty");
    // Check for an over-subscribed or incomplete set.
    int left = 1;
    for (int length = 1; length <= kMaxBits; ++length) {
      left <<= 1;
      left -= h->count[length];
      if (left < 0) return invalid("zlib code table is over-subscribed");
    }
    std::vector<std::int16_t> offsets(kMaxBits + 1, 0);
    for (int length = 1; length < kMaxBits; ++length)
      offsets[static_cast<std::size_t>(length + 1)] =
          static_cast<std::int16_t>(offsets[static_cast<std::size_t>(length)] +
                                    h->count[static_cast<std::size_t>(length)]);
    h->symbol.assign(static_cast<std::size_t>(n), 0);
    for (int symbol = 0; symbol < n; ++symbol)
      if (lengths[symbol] != 0)
        h->symbol[static_cast<std::size_t>(offsets[static_cast<std::size_t>(lengths[symbol])]++)] =
            static_cast<std::int16_t>(symbol);
    return {};
  }

  Status decode(const Huffman& h, int* symbol) {
    int code = 0, first = 0, index = 0;
    for (int length = 1; length <= kMaxBits; ++length) {
      code |= bits(1);
      if (!ok_) return invalid("zlib stream is truncated");
      const int count = h.count[static_cast<std::size_t>(length)];
      if (code - count < first) {
        *symbol = h.symbol[static_cast<std::size_t>(index + (code - first))];
        return {};
      }
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    return invalid("zlib code is out of range");
  }

  Status codes(const Huffman& lencode, const Huffman& distcode,
               std::vector<std::uint8_t>* out, std::size_t max_output) {
    static const std::int16_t length_base[29] = {
      3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const std::int16_t length_extra[29] = {
      0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const std::int16_t distance_base[30] = {
      1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,
      4097,6145,8193,12289,16385,24577};
    static const std::int16_t distance_extra[30] = {
      0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    for (;;) {
      int symbol = 0;
      Status status = decode(lencode, &symbol);
      if (!status.ok()) return status;
      if (symbol < 256) {
        if (out->size() + 1 > max_output)
          return invalid("zlib stream exceeds the decoded size bound");
        out->push_back(static_cast<std::uint8_t>(symbol));
      } else if (symbol == 256) {
        return {};
      } else {
        const int index = symbol - 257;
        if (index < 0 || index >= 29) return invalid("zlib length symbol is out of range");
        const int length = length_base[index] + bits(length_extra[index]);
        if (!ok_) return invalid("zlib stream is truncated");
        int dist_symbol = 0;
        status = decode(distcode, &dist_symbol);
        if (!status.ok()) return status;
        if (dist_symbol < 0 || dist_symbol >= 30)
          return invalid("zlib distance symbol is out of range");
        const int distance = distance_base[dist_symbol] + bits(distance_extra[dist_symbol]);
        if (!ok_) return invalid("zlib stream is truncated");
        if (distance <= 0 || static_cast<std::size_t>(distance) > out->size())
          return invalid("zlib distance is out of range");
        if (out->size() + static_cast<std::size_t>(length) > max_output)
          return invalid("zlib stream exceeds the decoded size bound");
        const std::size_t start = out->size() - static_cast<std::size_t>(distance);
        for (int i = 0; i < length; ++i)
          out->push_back((*out)[start + static_cast<std::size_t>(i)]);
      }
    }
  }

  Status fixed(std::vector<std::uint8_t>* out, std::size_t max_output) {
    static std::int16_t lengths[288];
    static bool ready = false;
    if (!ready) {
      int symbol = 0;
      for (; symbol < 144; ++symbol) lengths[symbol] = 8;
      for (; symbol < 256; ++symbol) lengths[symbol] = 9;
      for (; symbol < 280; ++symbol) lengths[symbol] = 7;
      for (; symbol < 288; ++symbol) lengths[symbol] = 8;
      ready = true;
    }
    Huffman lencode, distcode;
    Status status = construct(&lencode, lengths, 288);
    if (!status.ok()) return status;
    std::int16_t dist_lengths[30];
    for (int i = 0; i < 30; ++i) dist_lengths[i] = 5;
    status = construct(&distcode, dist_lengths, 30);
    if (!status.ok()) return status;
    return codes(lencode, distcode, out, max_output);
  }

  Status dynamic(std::vector<std::uint8_t>* out, std::size_t max_output) {
    static const int order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    const int nlen = bits(5) + 257;
    const int ndist = bits(5) + 1;
    const int ncode = bits(4) + 4;
    if (!ok_) return invalid("zlib stream is truncated");
    if (nlen > 286 || ndist > 30) return invalid("zlib dynamic header is out of range");
    std::int16_t lengths[320] = {0};
    for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<std::int16_t>(bits(3));
    if (!ok_) return invalid("zlib stream is truncated");
    Huffman lencode, distcode;
    Status status = construct(&lencode, lengths, 19);
    if (!status.ok()) return status;
    int index = 0;
    while (index < nlen + ndist) {
      int symbol = 0;
      status = decode(lencode, &symbol);
      if (!status.ok()) return status;
      if (symbol < 16) {
        lengths[index++] = static_cast<std::int16_t>(symbol);
      } else {
        int length = 0;
        if (symbol == 16) {
          if (index == 0) return invalid("zlib code length repeat has no predecessor");
          length = lengths[index - 1];
          symbol = 3 + bits(2);
        } else if (symbol == 17) {
          symbol = 3 + bits(3);
        } else {
          symbol = 11 + bits(7);
        }
        if (!ok_) return invalid("zlib stream is truncated");
        if (index + symbol > nlen + ndist) return invalid("zlib code length repeat overflows");
        while (symbol-- > 0) lengths[index++] = static_cast<std::int16_t>(length);
      }
    }
    if (lengths[256] == 0) return invalid("zlib code table has no end-of-block code");
    status = construct(&lencode, lengths, nlen);
    if (!status.ok()) return status;
    status = construct(&distcode, lengths + nlen, ndist);
    if (!status.ok()) return status;
    return codes(lencode, distcode, out, max_output);
  }

  const std::uint8_t* data_;
  std::size_t size_;
  std::size_t pos_ = 0;
  long bit_buffer_ = 0;
  int bit_count_ = 0;
  bool ok_ = true;
};

bool read_file(const std::string& path, std::vector<std::uint8_t>* out) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  std::uint8_t chunk[65536];
  for (;;) {
    const std::size_t got = std::fread(chunk, 1, sizeof(chunk), file);
    if (got > 0) out->insert(out->end(), chunk, chunk + got);
    if (got < sizeof(chunk)) break;
  }
  const bool failed = std::ferror(file) != 0;
  std::fclose(file);
  return !failed;
}

// ===========================================================================
// PNG container
// ===========================================================================

constexpr std::uint8_t kPngSignature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};

enum class PngColorType : std::uint8_t {
  Grey = 0, Truecolour = 2, Indexed = 3, GreyAlpha = 4, TruecolourAlpha = 6
};

std::uint32_t read_be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

struct PngHeader {
  std::uint32_t width = 0, height = 0;
  std::uint8_t bit_depth = 0;
  PngColorType color_type = PngColorType::Truecolour;
  std::uint8_t interlace = 0;
};

std::size_t channels_for(PngColorType type) {
  switch (type) {
    case PngColorType::Grey: return 1;
    case PngColorType::Truecolour: return 3;
    case PngColorType::Indexed: return 1;
    case PngColorType::GreyAlpha: return 2;
    case PngColorType::TruecolourAlpha: return 4;
  }
  return 0;
}

int paeth_predictor(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = std::abs(p - a);
  const int pb = std::abs(p - b);
  const int pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

} // namespace

// ===========================================================================
// BoardDocument parsing
// ===========================================================================

Result<BoardDocument> parse_board_document(const std::string& json_text) {
  JsonParser parser(json_text);
  auto root = parser.parse();
  if (!root.status.ok()) return Result<BoardDocument>{root.status, std::nullopt};
  const JsonValue& doc = *root.value;
  if (!doc.is_object()) return Result<BoardDocument>{invalid("board document is not a JSON object"), std::nullopt};

  BoardDocument board;
  if (!read_string(doc, "variant", &board.variant) || board.variant.empty())
    return Result<BoardDocument>{invalid("board document has no variant"), std::nullopt};
  if (!read_string(doc, "policy_status", &board.policy_status))
    return Result<BoardDocument>{invalid("board document has no policy_status"), std::nullopt};
  read_string(doc, "schema_version", &board.schema_version);

  const JsonValue* canvas = member(doc, "canvas_px");
  if (canvas == nullptr || !canvas->is_object())
    return Result<BoardDocument>{invalid("board document has no canvas_px"), std::nullopt};
  std::int64_t canvas_width = 0, canvas_height = 0;
  if (!read_int(*canvas, "width", &canvas_width) || !read_int(*canvas, "height", &canvas_height) ||
      canvas_width <= 0 || canvas_height <= 0 ||
      canvas_width > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()) ||
      canvas_height > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
    return Result<BoardDocument>{invalid("board canvas_px is malformed"), std::nullopt};
  board.canvas_width = static_cast<std::uint32_t>(canvas_width);
  board.canvas_height = static_cast<std::uint32_t>(canvas_height);

  const JsonValue* assets = member(doc, "assets");
  if (assets == nullptr || !assets->is_array())
    return Result<BoardDocument>{invalid("board document has no assets array"), std::nullopt};
  for (const JsonValue& entry : assets->array) {
    if (!entry.is_object())
      return Result<BoardDocument>{invalid("board asset is not an object"), std::nullopt};
    BoardAsset asset;
    if (!read_string(entry, "key", &asset.key) || asset.key.empty())
      return Result<BoardDocument>{invalid("board asset has no key"), std::nullopt};
    if (!read_string(entry, "path", &asset.path) || asset.path.empty())
      return Result<BoardDocument>{invalid("board asset has no path"), std::nullopt};
    if (!read_string(entry, "sha256", &asset.sha256))
      return Result<BoardDocument>{invalid("board asset has no sha256"), std::nullopt};
    if (!read_string(entry, "canonical_format", &asset.canonical_format))
      return Result<BoardDocument>{invalid("board asset has no canonical_format"), std::nullopt};
    std::int64_t width = 0, height = 0;
    if (!read_int(entry, "width", &width) || !read_int(entry, "height", &height) ||
        width <= 0 || height <= 0)
      return Result<BoardDocument>{invalid("board asset has malformed dimensions"), std::nullopt};
    asset.width = static_cast<std::uint32_t>(width);
    asset.height = static_cast<std::uint32_t>(height);
    if (!read_bool(entry, "source_has_alpha", &asset.source_has_alpha))
      return Result<BoardDocument>{invalid("board asset has no source_has_alpha"), std::nullopt};
    board.assets.push_back(std::move(asset));
  }

  const JsonValue* layers = member(doc, "layers");
  if (layers == nullptr || !layers->is_array())
    return Result<BoardDocument>{invalid("board document has no layers array"), std::nullopt};
  for (const JsonValue& entry : layers->array) {
    if (!entry.is_object())
      return Result<BoardDocument>{invalid("board layer is not an object"), std::nullopt};
    BoardLayer layer;
    if (!read_string(entry, "id", &layer.id) || layer.id.empty())
      return Result<BoardDocument>{invalid("board layer has no id"), std::nullopt};
    if (!read_string(entry, "asset_key", &layer.asset_key) || layer.asset_key.empty())
      return Result<BoardDocument>{invalid("board layer has no asset_key"), std::nullopt};
    if (!read_rect(entry, "source", &layer.source))
      return Result<BoardDocument>{invalid("board layer has a malformed source rect"), std::nullopt};
    if (!read_rect(entry, "destination", &layer.destination))
      return Result<BoardDocument>{invalid("board layer has a malformed destination rect"), std::nullopt};
    std::int64_t z = 0, pivot_x = 0, pivot_y = 0;
    if (!read_int(entry, "z", &z))
      return Result<BoardDocument>{invalid("board layer has no z"), std::nullopt};
    if (!read_int(entry, "pivot_x", &pivot_x) || !read_int(entry, "pivot_y", &pivot_y))
      return Result<BoardDocument>{invalid("board layer has no pivot"), std::nullopt};
    if (z < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
        z > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) ||
        pivot_x < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
        pivot_x > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) ||
        pivot_y < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
        pivot_y > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
      return Result<BoardDocument>{invalid("board layer z or pivot is out of range"), std::nullopt};
    layer.z = static_cast<std::int32_t>(z);
    layer.pivot_x = static_cast<std::int32_t>(pivot_x);
    layer.pivot_y = static_cast<std::int32_t>(pivot_y);
    if (!read_optional_string(entry, "command", &layer.command))
      return Result<BoardDocument>{invalid("board layer has a malformed command"), std::nullopt};
    if (!read_optional_string(entry, "held_virtual_key", &layer.held_virtual_key))
      return Result<BoardDocument>{invalid("board layer has a malformed held_virtual_key"), std::nullopt};
    if (!read_bool(entry, "enabled", &layer.enabled))
      return Result<BoardDocument>{invalid("board layer has no enabled flag"), std::nullopt};
    board.layers.push_back(std::move(layer));
  }
  const JsonValue* hit_regions = member(doc, "hit_regions");
  if (hit_regions != nullptr) {
    if (!hit_regions->is_array())
      return Result<BoardDocument>{invalid("board hit_regions is not an array"), std::nullopt};
    for (const JsonValue& entry : hit_regions->array) {
      if (!entry.is_object())
        return Result<BoardDocument>{invalid("board hit region is not an object"), std::nullopt};
      BoardHitRegion region;
      if (!read_string(entry, "id", &region.id) || region.id.empty() ||
          !read_string(entry, "placement_id", &region.placement_id) || region.placement_id.empty() ||
          !read_string(entry, "legacy_code_literal", &region.legacy_code_literal))
        return Result<BoardDocument>{invalid("board hit region has malformed identity"), std::nullopt};
      if (!read_optional_string(entry, "virtual_key", &region.virtual_key))
        return Result<BoardDocument>{invalid("board hit region has malformed virtual_key"), std::nullopt};
      board.hit_regions.push_back(std::move(region));
    }
  }
  return {{}, std::move(board)};
}

// ===========================================================================
// PNG decoding
// ===========================================================================

namespace {

Status decode_png_bytes(const std::vector<std::uint8_t>& file,
                        const PngLimits& limits, DecodedAsset* out) {
  if (file.size() < 8) return invalid("PNG file is too short");
  if (std::memcmp(file.data(), kPngSignature, 8) != 0)
    return invalid("PNG signature is missing");
  if (file.size() > limits.max_encoded_bytes)
    return invalid("PNG file exceeds the encoded byte-size bound");

  PngHeader header;
  bool header_seen = false;
  std::vector<std::uint8_t> palette;      // RGB triples
  std::vector<std::uint8_t> palette_alpha; // per palette entry alpha
  std::vector<std::uint8_t> idat;
  bool idat_seen = false;

  std::size_t pos = 8;
  while (pos + 8 <= file.size()) {
    const std::uint32_t length = read_be32(&file[pos]);
    if (length > 0x7FFFFFFFu) return invalid("PNG chunk length is out of range");
    const std::string type(reinterpret_cast<const char*>(&file[pos + 4]), 4);
    if (pos + 12 + length > file.size()) return invalid("PNG chunk is truncated");
    const std::uint8_t* body = &file[pos + 8];
    const std::uint32_t expected_crc = read_be32(&file[pos + 8 + length]);
    const std::uint32_t actual_crc = crc32(&file[pos + 4], 4 + length);
    if (expected_crc != actual_crc)
      return invalid("PNG chunk CRC mismatch in chunk '" + type + "'");
    if (type == "IHDR") {
      if (header_seen) return invalid("PNG has more than one IHDR");
      if (length != 13) return invalid("PNG IHDR length is not 13");
      header.width = read_be32(body);
      header.height = read_be32(body + 4);
      header.bit_depth = body[8];
      header.color_type = static_cast<PngColorType>(body[9]);
      if (body[10] != 0) return invalid("PNG compression method is not 0");
      if (body[11] != 0) return invalid("PNG filter method is not 0");
      header.interlace = body[12];
      header_seen = true;
      if (header.width == 0 || header.height == 0)
        return invalid("PNG dimensions are zero");
      if (header.width > limits.max_width || header.height > limits.max_height)
        return invalid("PNG dimensions exceed the configured bound");
      if (header.interlace != 0)
        return unsupported("interlaced PNG is not supported");
      const std::uint8_t depth = header.bit_depth;
      const PngColorType type = header.color_type;
      if (type == PngColorType::Indexed) {
        if (depth != 1 && depth != 2 && depth != 4 && depth != 8)
          return unsupported("PNG palette bit depth is not supported");
      } else if (type == PngColorType::Grey) {
        if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16)
          return unsupported("PNG grey bit depth is not supported");
      } else if (type == PngColorType::GreyAlpha) {
        if (depth != 8 && depth != 16)
          return unsupported("PNG grey+alpha bit depth is not supported");
      } else {
        if (depth != 8 && depth != 16)
          return unsupported("PNG truecolour bit depth is not supported");
      }
    } else if (type == "PLTE") {
      if (length % 3 != 0) return invalid("PNG PLTE length is not a multiple of 3");
      palette.assign(body, body + length);
    } else if (type == "tRNS") {
      if (header.color_type == PngColorType::Indexed) {
        palette_alpha.assign(body, body + length);
      } else {
        // A tRNS chunk on a non-palette image carries a single transparent
        // colour; it is accepted but the colour key is not applied because
        // the canonical format is premultiplied RGBA and no BoardDocument
        // asset declares one.
        return unsupported("PNG tRNS colour key is not supported");
      }
    } else if (type == "IDAT") {
      if (!header_seen) return invalid("PNG IDAT appears before IHDR");
      idat.insert(idat.end(), body, body + length);
      idat_seen = true;
    } else if (type == "IEND") {
      break;
    }
    pos += 12 + length;
  }
  if (!header_seen) return invalid("PNG has no IHDR");
  if (!idat_seen) return invalid("PNG has no IDAT");
  if (header.color_type == PngColorType::Indexed && palette.empty())
    return invalid("indexed PNG has no palette");

  const std::size_t channels = channels_for(header.color_type);
  const std::size_t bits_per_pixel = channels * header.bit_depth;
  const std::size_t bytes_per_pixel = (bits_per_pixel + 7) / 8;
  const std::size_t row_bytes = (static_cast<std::size_t>(header.width) * bits_per_pixel + 7) / 8;

  // Upper bound on the inflated size before it is materialised.  A row has a
  // filter byte in front of it.
  const std::uint64_t expected_inflated =
      (static_cast<std::uint64_t>(row_bytes) + 1U) * header.height;
  if (expected_inflated > limits.max_decoded_bytes)
    return invalid("PNG inflated size exceeds the decoded byte-size bound");

  std::vector<std::uint8_t> inflated;
  inflated.reserve(static_cast<std::size_t>(expected_inflated));
  Inflater inflater(idat.data(), idat.size());
  Status status = inflater.run(&inflated, static_cast<std::size_t>(expected_inflated));
  if (!status.ok()) return status;
  if (inflated.size() < expected_inflated)
    return invalid("PNG inflated stream is shorter than the declared geometry");

  // Unfilter the rows.  Each filtered row is preceded by its filter byte.
  std::vector<std::uint8_t> previous(row_bytes, 0);
  std::vector<std::uint8_t> current(row_bytes, 0);
  std::vector<std::uint8_t> rows(static_cast<std::size_t>(row_bytes) * header.height, 0);
  std::size_t offset = 0;
  for (std::uint32_t y = 0; y < header.height; ++y) {
    const std::uint8_t filter = inflated[offset++];
    std::memcpy(current.data(), &inflated[offset], row_bytes);
    offset += row_bytes;
    for (std::size_t i = 0; i < row_bytes; ++i) {
      const int a = i >= bytes_per_pixel ? current[i - bytes_per_pixel] : 0;
      const int b = previous[i];
      const int c = i >= bytes_per_pixel ? previous[i - bytes_per_pixel] : 0;
      int value = current[i];
      switch (filter) {
        case 0: break;
        case 1: value += a; break;
        case 2: value += b; break;
        case 3: value += (a + b) / 2; break;
        case 4: value += paeth_predictor(a, b, c); break;
        default: return invalid("PNG row filter type is unknown");
      }
      current[i] = static_cast<std::uint8_t>(value & 0xFF);
    }
    std::memcpy(&rows[static_cast<std::size_t>(y) * row_bytes], current.data(), row_bytes);
    previous.swap(current);
  }

  // Expand into canonical premultiplied RGBA8.
  out->width = header.width;
  out->height = header.height;
  out->has_transparency = false;
  out->rgba.assign(static_cast<std::size_t>(header.width) * header.height * 4U, 0);

  const std::uint8_t depth = header.bit_depth;
  const std::size_t max_value = depth >= 8 ? 255U : ((1U << depth) - 1U);

  for (std::uint32_t y = 0; y < header.height; ++y) {
    const std::uint8_t* row = &rows[static_cast<std::size_t>(y) * row_bytes];
    for (std::uint32_t x = 0; x < header.width; ++x) {
      std::uint8_t r = 0, g = 0, b = 0, a = 255;
      if (header.color_type == PngColorType::Indexed) {
        std::size_t index = 0;
        if (depth == 8) {
          index = row[x];
        } else {
          const std::size_t per_byte = 8 / depth;
          const std::uint8_t byte = row[x / per_byte];
          const std::size_t shift = 8 - depth * (1 + (x % per_byte));
          index = (byte >> shift) & max_value;
        }
        if (index * 3 + 2 >= palette.size()) return invalid("PNG palette index is out of range");
        r = palette[index * 3];
        g = palette[index * 3 + 1];
        b = palette[index * 3 + 2];
        a = index < palette_alpha.size() ? palette_alpha[index] : 255;
      } else if (header.color_type == PngColorType::Grey ||
                 header.color_type == PngColorType::GreyAlpha) {
        std::size_t sample = 0;
        if (depth == 16) {
          sample = (static_cast<std::size_t>(row[x * 2]) << 8) | row[x * 2 + 1];
        } else if (depth == 8) {
          sample = row[x];
        } else {
          const std::size_t per_byte = 8 / depth;
          const std::uint8_t byte = row[x / per_byte];
          const std::size_t shift = 8 - depth * (1 + (x % per_byte));
          sample = (byte >> shift) & max_value;
        }
        if (depth == 16) {
          r = g = b = static_cast<std::uint8_t>(sample >> 8);
        } else if (depth == 8) {
          r = g = b = static_cast<std::uint8_t>(sample);
        } else {
          r = g = b = static_cast<std::uint8_t>((sample * 255U) / max_value);
        }
        if (header.color_type == PngColorType::GreyAlpha) {
          a = depth == 16 ? row[x * 4 + 3] : row[x * 2 + 1];
        }
      } else {
        const std::size_t pixel_bytes = channels * (depth / 8);
        const std::uint8_t* p = row + static_cast<std::size_t>(x) * pixel_bytes;
        if (depth == 16) {
          r = p[0]; g = p[2]; b = p[4];
          a = header.color_type == PngColorType::TruecolourAlpha ? p[6] : 255;
        } else {
          r = p[0]; g = p[1]; b = p[2];
          a = header.color_type == PngColorType::TruecolourAlpha ? p[3] : 255;
        }
      }
      if (a < 255) out->has_transparency = true;
      // Premultiply exactly once: (c * a + 127) / 255.
      const std::uint32_t alpha = a;
      const auto premultiply = [alpha](std::uint8_t v) -> std::uint8_t {
        return static_cast<std::uint8_t>((static_cast<std::uint32_t>(v) * alpha + 127U) / 255U);
      };
      const std::size_t i = (static_cast<std::size_t>(y) * header.width + x) * 4;
      out->rgba[i] = premultiply(r);
      out->rgba[i + 1] = premultiply(g);
      out->rgba[i + 2] = premultiply(b);
      out->rgba[i + 3] = a;
    }
  }
  return {};
}

} // namespace

Result<DecodedAsset> decode_png_file(const std::string& absolute_path,
                                      const PngLimits& limits) {
  std::vector<std::uint8_t> file;
  if (!read_file(absolute_path, &file))
    return Result<DecodedAsset>{invalid("PNG file cannot be read: " + absolute_path), std::nullopt};
  DecodedAsset asset;
  Status status = decode_png_bytes(file, limits, &asset);
  if (!status.ok()) return Result<DecodedAsset>{status, std::nullopt};
  return {{}, std::move(asset)};
}

// ===========================================================================
// The single affine transform
// ===========================================================================

namespace {

using U64 = std::uint64_t;
using I64 = std::int64_t;

U64 gcd_u64(U64 a, U64 b) {
  while (b != 0) { const U64 t = a % b; a = b; b = t; }
  return a == 0 ? 1 : a;
}

// Computes floor(a * b / d) without a non-standard wide integer type.
bool mul_div_u64(U64 a, U64 b, U64 d, U64* out) {
  if (d == 0) return false;
  const U64 bq = b / d, br = b % d;
  U64 q = 0, r = 0;
  for (int bit = 63; bit >= 0; --bit) {
    U64 add = ((a >> bit) & 1U) ? br : 0;
    U64 q_part = 0, rem = 0;
    if (r >= d - r) { rem = r - (d - r); q_part = 1; }
    else rem = r + r;
    if (add != 0) {
      if (rem >= d - add) { rem = rem - (d - add); ++q_part; }
      else rem += add;
    }
    if (((a >> bit) & 1U) != 0) {
      if (q_part > std::numeric_limits<U64>::max() - bq) return false;
      q_part += bq;
    }
    if (q > (std::numeric_limits<U64>::max() - q_part) / 2) return false;
    q = q * 2 + q_part;
    r = rem;
  }
  *out = q;
  return true;
}

bool mul_div_signed(I64 value, U64 num, U64 den, I64* out) {
  if (value == 0) { *out = 0; return den != 0; }
  U64 magnitude = value < 0 ? static_cast<U64>(-(value + 1)) + 1U : static_cast<U64>(value);
  U64 result = 0;
  if (!mul_div_u64(magnitude, num, den, &result)) return false;
  const U64 max_positive = static_cast<U64>(std::numeric_limits<I64>::max());
  if (value < 0) {
    if (result > max_positive + 1U) return false;
    if (result == max_positive + 1U) *out = std::numeric_limits<I64>::min();
    else *out = -static_cast<I64>(result);
  } else {
    if (result > max_positive) return false;
    *out = static_cast<I64>(result);
  }
  return true;
}

bool oriented_size(Orientation o, std::uint32_t bw, std::uint32_t bh,
                    std::uint32_t* ow, std::uint32_t* oh) {
  if (bw == 0 || bh == 0) return false;
  if (o == Orientation::LandscapeLeft || o == Orientation::LandscapeRight) {
    *ow = bh; *oh = bw;
  } else { *ow = bw; *oh = bh; }
  return true;
}

Rect intersect_rect(const Rect& a, const Rect& b) {
  const I64 left = std::max<I64>(a.x, b.x);
  const I64 top = std::max<I64>(a.y, b.y);
  const I64 right = std::min<I64>(static_cast<I64>(a.x) + a.width, static_cast<I64>(b.x) + b.width);
  const I64 bottom = std::min<I64>(static_cast<I64>(a.y) + a.height, static_cast<I64>(b.y) + b.height);
  if (right <= left || bottom <= top) return {};
  return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
          static_cast<std::int32_t>(right - left), static_cast<std::int32_t>(bottom - top)};
}

} // namespace

Result<BoardTransform> compose_board_transform(const SurfaceMetrics& surface,
                                                std::uint32_t board_width,
                                                std::uint32_t board_height) {
  if (surface.width_px == 0 || surface.height_px == 0)
    return Result<BoardTransform>{invalid("surface dimensions are zero"), std::nullopt};
  if (!positive_rect(surface.safe_rect_px))
    return Result<BoardTransform>{invalid("safe rect is empty"), std::nullopt};
  std::uint32_t oriented_width = 0, oriented_height = 0;
  if (!oriented_size(surface.orientation, board_width, board_height,
                     &oriented_width, &oriented_height))
    return Result<BoardTransform>{invalid("board dimensions are empty"), std::nullopt};

  // 1. aspect preserving fit of the oriented board into the safe rect.
  const U64 safe_width = static_cast<U64>(surface.safe_rect_px.width);
  const U64 safe_height = static_cast<U64>(surface.safe_rect_px.height);
  const U64 board_w = oriented_width, board_h = oriented_height;
  U64 num = 1, den = 1;
  if (safe_width * board_h <= safe_height * board_w) { num = safe_width; den = board_w; }
  else { num = safe_height; den = board_h; }
  const U64 g = gcd_u64(num, den);
  num /= g; den /= g;

  // 2. the fitted box is centred in the safe rect (the safe inset is the
  //    layout placement of the fitted box).
  U64 scaled_width = 0, scaled_height = 0;
  if (!mul_div_u64(board_w, num, den, &scaled_width) ||
      !mul_div_u64(board_h, num, den, &scaled_height))
    return Result<BoardTransform>{invalid("viewport arithmetic overflow"), std::nullopt};
  if (scaled_width == 0 || scaled_height == 0 ||
      scaled_width > static_cast<U64>(std::numeric_limits<std::int32_t>::max()) ||
      scaled_height > static_cast<U64>(std::numeric_limits<std::int32_t>::max()))
    return Result<BoardTransform>{invalid("viewport arithmetic overflow"), std::nullopt};
  const I64 viewport_x = static_cast<I64>(surface.safe_rect_px.x) +
                         (static_cast<I64>(safe_width) - static_cast<I64>(scaled_width)) / 2;
  const I64 viewport_y = static_cast<I64>(surface.safe_rect_px.y) +
                         (static_cast<I64>(safe_height) - static_cast<I64>(scaled_height)) / 2;

  // 3. orientation.
  BoardTransform transform;
  transform.denominator = static_cast<std::uint32_t>(den);
  transform.viewport = {static_cast<std::int32_t>(viewport_x), static_cast<std::int32_t>(viewport_y),
                         static_cast<std::int32_t>(scaled_width), static_cast<std::int32_t>(scaled_height)};
  const I64 s = static_cast<I64>(num);
  switch (surface.orientation) {
    case Orientation::Portrait:
      transform.xx = s; transform.xy = 0; transform.yx = 0; transform.yy = s;
      transform.tx = viewport_x; transform.ty = viewport_y;
      break;
    case Orientation::PortraitInverted:
      transform.xx = -s; transform.xy = 0; transform.yx = 0; transform.yy = -s;
      transform.tx = viewport_x + static_cast<I64>(scaled_width);
      transform.ty = viewport_y + static_cast<I64>(scaled_height);
      break;
    case Orientation::LandscapeLeft:
      transform.xx = 0; transform.xy = s; transform.yx = -s; transform.yy = 0;
      transform.tx = viewport_x;
      transform.ty = viewport_y + static_cast<I64>(scaled_height);
      break;
    case Orientation::LandscapeRight:
      transform.xx = 0; transform.xy = -s; transform.yx = s; transform.yy = 0;
      transform.tx = viewport_x + static_cast<I64>(scaled_width);
      transform.ty = viewport_y;
      break;
  }
  if (transform.denominator == 0)
    return Result<BoardTransform>{invalid("scale denominator is zero"), std::nullopt};
  return {{}, transform};
}

// Applies the transform's linear part to a board point and divides it by the
// denominator.  The terms are scaled one at a time so that the intermediate
// sum cannot overflow: the coefficients are at most the safe rect's extent
// and the coordinates are bounded by the board's canvas.
bool apply_affine(const BoardTransform& transform, I64 board_x, I64 board_y,
                   I64* out_x, I64* out_y) {
  const U64 denominator = static_cast<U64>(transform.denominator);
  if (denominator == 0) return false;
  // The four terms are scaled one at a time and accumulated, so that the
  // intermediate sum cannot overflow: the coefficients are at most the safe
  // rect's extent and the coordinates are bounded by the board's canvas.
  I64 term = 0, sx = 0, sy = 0;
  if (!mul_div_signed(transform.xx * board_x, 1, denominator, &term)) return false;
  sx = term;
  if (!mul_div_signed(transform.xy * board_y, 1, denominator, &term)) return false;
  sx += term;
  if (!mul_div_signed(transform.yx * board_x, 1, denominator, &term)) return false;
  sy = term;
  if (!mul_div_signed(transform.yy * board_y, 1, denominator, &term)) return false;
  sy += term;
  *out_x = sx;
  *out_y = sy;
  return true;
}

bool map_board_point_to_surface(const BoardTransform& transform,
                                std::int32_t board_x, std::int32_t board_y,
                                std::int32_t* surface_x, std::int32_t* surface_y) {
  if (transform.denominator == 0) return false;
  I64 sx = 0, sy = 0;
  if (!apply_affine(transform, board_x, board_y, &sx, &sy)) return false;
  sx += transform.tx;
  sy += transform.ty;
  if (sx < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
      sx > static_cast<I64>(std::numeric_limits<std::int32_t>::max()) ||
      sy < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
      sy > static_cast<I64>(std::numeric_limits<std::int32_t>::max())) return false;
  if (surface_x != nullptr) *surface_x = static_cast<std::int32_t>(sx);
  if (surface_y != nullptr) *surface_y = static_cast<std::int32_t>(sy);
  return true;
}

bool map_surface_point_to_board(const BoardTransform& transform,
                                std::int32_t surface_x, std::int32_t surface_y,
                                std::int32_t* board_x, std::int32_t* board_y) {
  using Long = long double;
  const Long determinant = static_cast<Long>(transform.xx) * transform.yy -
                           static_cast<Long>(transform.xy) * transform.yx;
  if (transform.denominator == 0 || determinant == 0) return false;
  const Long sx = static_cast<Long>(surface_x) - transform.tx;
  const Long sy = static_cast<Long>(surface_y) - transform.ty;
  const Long numerator_x = (static_cast<Long>(transform.yy) * sx -
                            static_cast<Long>(transform.xy) * sy) * transform.denominator;
  const Long numerator_y = (-static_cast<Long>(transform.yx) * sx +
                            static_cast<Long>(transform.xx) * sy) * transform.denominator;
  const Long bx = numerator_x / determinant;
  const Long by = numerator_y / determinant;
  if (bx < std::numeric_limits<std::int32_t>::min() ||
      bx > std::numeric_limits<std::int32_t>::max() ||
      by < std::numeric_limits<std::int32_t>::min() ||
      by > std::numeric_limits<std::int32_t>::max()) return false;
  if (board_x != nullptr) *board_x = static_cast<std::int32_t>(bx);
  if (board_y != nullptr) *board_y = static_cast<std::int32_t>(by);
  return true;
}

// Maps a board-space rect onto the surface through the single transform.
bool map_board_rect_to_surface(const BoardTransform& t, const Rect& in, Rect* out) {
  const I64 xs[4] = {in.x, static_cast<I64>(in.x) + in.width,
                     in.x, static_cast<I64>(in.x) + in.width};
  const I64 ys[4] = {in.y, in.y, static_cast<I64>(in.y) + in.height,
                     static_cast<I64>(in.y) + in.height};
  I64 min_x = 0, max_x = 0, min_y = 0, max_y = 0;
  for (int i = 0; i < 4; ++i) {
    I64 sx = 0, sy = 0;
    if (!apply_affine(t, xs[i], ys[i], &sx, &sy)) return false;
    if (i == 0) { min_x = max_x = sx; min_y = max_y = sy; continue; }
    min_x = std::min(min_x, sx); max_x = std::max(max_x, sx);
    min_y = std::min(min_y, sy); max_y = std::max(max_y, sy);
  }
  min_x += t.tx; max_x += t.tx;
  min_y += t.ty; max_y += t.ty;
  if (max_x <= min_x || max_y <= min_y) return false;
  if (min_x < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
      max_x > static_cast<I64>(std::numeric_limits<std::int32_t>::max()) ||
      min_y < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
      max_y > static_cast<I64>(std::numeric_limits<std::int32_t>::max())) return false;
  *out = {static_cast<std::int32_t>(min_x), static_cast<std::int32_t>(min_y),
          static_cast<std::int32_t>(max_x - min_x), static_cast<std::int32_t>(max_y - min_y)};
  return positive_rect(*out);
}


// ===========================================================================
// The board view
// ===========================================================================

namespace {

// The sentinel asset key the BoardDocument uses for a dynamic VM region.
constexpr const char* kVmScreenBufferAsset = "vm-screen-buffer";

std::string join_path(const std::string& root, const std::string& relative) {
  if (root.empty()) return relative;
  if (!relative.empty() && relative[0] == '/') return relative;
  if (root.back() == '/') return root + relative;
  return root + "/" + relative;
}

// The sampling policy of the one-board design:
//   * upscale is nearest only;
//   * downscale may be bilinear;
//   * when the two axes disagree the conservative nearest is used;
//   * when the backend cannot filter, nearest is used even for downscale.
Sampling choose_sampling(std::int32_t dest_width, std::int32_t dest_height,
                         std::int32_t source_width, std::int32_t source_height,
                         bool backend_supports_bilinear) {
  if (source_width <= 0 || source_height <= 0) return Sampling::Nearest;
  // An upscale in either axis forces nearest.
  if (dest_width > source_width || dest_height > source_height)
    return Sampling::Nearest;
  // The two axes disagree when one of them is a downscale and the other is
  // not.  A pure downscale on both axes may be filtered; a mixed case is
  // conservative and stays nearest.
  const bool downscale_x = dest_width < source_width;
  const bool downscale_y = dest_height < source_height;
  if (downscale_x != downscale_y) return Sampling::Nearest;
  if (!backend_supports_bilinear) return Sampling::Nearest;
  return Sampling::Bilinear;
}

// Rotates the canonical RGBA8 pixels of an asset by a quarter turn.
//
// The Direct reference backend expresses a draw as an axis aligned
// source->destination blit, so a 90 degree orientation cannot be expressed
// by the transform alone: the pixels themselves have to be turned.  The
// board_view therefore uploads the turned asset and draws the turned source
// rect, which keeps the single affine transform in charge of the geometry.
//
//   LandscapeLeft      : the board is turned 90 degrees counter clockwise,
//   LandscapeRight     : the board is turned 90 degrees clockwise,
//   Portrait/Inverted  : the pixels are not turned (the inverted case only
//                        mirrors the placement, which the transform does).
void rotate_rgba_cw(const ByteBuffer& source, std::uint32_t width, std::uint32_t height,
                    ByteBuffer* out) {
  // Clockwise: destination(x, y) = source(y, height - 1 - x).
  out->assign(static_cast<std::size_t>(height) * width * 4U, 0);
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::size_t si = (static_cast<std::size_t>(y) * width + x) * 4U;
      const std::size_t di = (static_cast<std::size_t>(x) * height + (height - 1 - y)) * 4U;
      (*out)[di] = source[si];
      (*out)[di + 1] = source[si + 1];
      (*out)[di + 2] = source[si + 2];
      (*out)[di + 3] = source[si + 3];
    }
  }
}

void rotate_rgba_ccw(const ByteBuffer& source, std::uint32_t width, std::uint32_t height,
                     ByteBuffer* out) {
  // Counter clockwise: the result is height x width and the source pixel
  // (x, y) lands at (y, width - 1 - x).
  out->assign(static_cast<std::size_t>(height) * width * 4U, 0);
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::size_t si = (static_cast<std::size_t>(y) * width + x) * 4U;
      const std::size_t di = (static_cast<std::size_t>(width - 1 - x) * height + y) * 4U;
      (*out)[di] = source[si];
      (*out)[di + 1] = source[si + 1];
      (*out)[di + 2] = source[si + 2];
      (*out)[di + 3] = source[si + 3];
    }
  }
}

} // namespace

// ---------------------------------------------------------------------------
// Board space composition
// ---------------------------------------------------------------------------

namespace {

// Scales the source rect of an asset into the layer's board rect.
//
// The board's original pixel grid is the source of truth, so the layer's
// placement is resolved here, in board pixels, before the single affine
// transform maps the board onto the surface.  The sampling rule of the
// one-board design applies: an upscale is nearest only, a downscale may be
// bilinear, and the two axes disagreeing or the backend lacking the filter
// capability both force the conservative nearest.
void scale_region(const ByteBuffer& source, std::uint32_t source_width,
                  const Rect& source_rect, std::uint32_t target_width,
                  std::uint32_t target_height, bool allow_bilinear,
                  ByteBuffer* out) {
  out->assign(static_cast<std::size_t>(target_width) * target_height * 4U, 0);
  const bool upscale = target_width > static_cast<std::uint32_t>(source_rect.width) ||
                       target_height > static_cast<std::uint32_t>(source_rect.height);
  const bool bilinear = allow_bilinear && !upscale;
  for (std::uint32_t y = 0; y < target_height; ++y) {
    for (std::uint32_t x = 0; x < target_width; ++x) {
      std::uint32_t sx = 0, sy = 0;
      if (bilinear) {
        // Bilinear over the source rect's own grid.
        const double fx = (static_cast<double>(x) + 0.5) * source_rect.width /
                          target_width - 0.5;
        const double fy = (static_cast<double>(y) + 0.5) * source_rect.height /
                          target_height - 0.5;
        const double cx = std::min<double>(std::max<double>(fx, 0.0),
                                           source_rect.width - 1.0);
        const double cy = std::min<double>(std::max<double>(fy, 0.0),
                                           source_rect.height - 1.0);
        const std::uint32_t x0 = static_cast<std::uint32_t>(cx);
        const std::uint32_t y0 = static_cast<std::uint32_t>(cy);
        const std::uint32_t x1 = std::min<std::uint32_t>(x0 + 1,
                                                          static_cast<std::uint32_t>(source_rect.width) - 1);
        const std::uint32_t y1 = std::min<std::uint32_t>(y0 + 1,
                                                          static_cast<std::uint32_t>(source_rect.height) - 1);
        const double wx = cx - static_cast<double>(x0);
        const double wy = cy - static_cast<double>(y0);
        for (std::uint32_t channel = 0; channel < 4; ++channel) {
          const auto at = [&](std::uint32_t px, std::uint32_t py) -> std::uint8_t {
            const std::size_t index =
                ((static_cast<std::size_t>(source_rect.y + py) * source_width) +
                 static_cast<std::size_t>(source_rect.x + px)) * 4U + channel;
            return source[index];
          };
          const double top = static_cast<double>(at(x0, y0)) * (1.0 - wx) +
                             static_cast<double>(at(x1, y0)) * wx;
          const double bottom = static_cast<double>(at(x0, y1)) * (1.0 - wx) +
                                static_cast<double>(at(x1, y1)) * wx;
          const double value = top * (1.0 - wy) + bottom * wy;
          const std::size_t index =
              (static_cast<std::size_t>(y) * target_width + x) * 4U + channel;
          (*out)[index] = static_cast<std::uint8_t>(value + 0.5);
        }
      } else {
        // Nearest, pixel centre, ties to the lower source index.
        sx = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(x) * 2U + 1U) * source_rect.width / (target_width * 2U));
        sy = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(y) * 2U + 1U) * source_rect.height / (target_height * 2U));
        if (sx >= static_cast<std::uint32_t>(source_rect.width))
          sx = static_cast<std::uint32_t>(source_rect.width) - 1U;
        if (sy >= static_cast<std::uint32_t>(source_rect.height))
          sy = static_cast<std::uint32_t>(source_rect.height) - 1U;
        const std::size_t source_index =
            ((static_cast<std::size_t>(source_rect.y + sy) * source_width) +
             static_cast<std::size_t>(source_rect.x + sx)) * 4U;
        const std::size_t index =
            (static_cast<std::size_t>(y) * target_width + x) * 4U;
        (*out)[index] = source[source_index];
        (*out)[index + 1] = source[source_index + 1];
        (*out)[index + 2] = source[source_index + 2];
        (*out)[index + 3] = source[source_index + 3];
      }
    }
  }
}

// Source-over of one premultiplied RGBA8 pixel onto a board canvas.
void blend_pixel(ByteBuffer* canvas, std::uint32_t canvas_width,
                 std::int32_t x, std::int32_t y, const std::uint8_t* source) {
  if (x < 0 || y < 0) return;
  const std::size_t index =
      (static_cast<std::size_t>(y) * canvas_width + static_cast<std::size_t>(x)) * 4U;
  const std::uint32_t alpha = source[3];
  if (alpha == 0U) return;
  if (alpha == 255U) {
    (*canvas)[index] = source[0];
    (*canvas)[index + 1] = source[1];
    (*canvas)[index + 2] = source[2];
    (*canvas)[index + 3] = 255U;
    return;
  }
  for (std::uint32_t channel = 0; channel < 3; ++channel) {
    const std::uint32_t s = source[channel];
    const std::uint32_t d = (*canvas)[index + channel];
    (*canvas)[index + channel] =
        static_cast<std::uint8_t>(s + (d * (255U - alpha) + 127U) / 255U);
  }
  (*canvas)[index + 3] =
      static_cast<std::uint8_t>(alpha + ((*canvas)[index + 3] * (255U - alpha) + 127U) / 255U);
}

} // namespace

Result<BoardView> build_board_view(const BoardViewRequest& request,
                                   IRenderBackend& backend) {
  const BoardDocument& document = request.document;
  if (document.canvas_width == 0 || document.canvas_height == 0)
    return Result<BoardView>{invalid("board document has an empty canvas"), std::nullopt};

  auto transform = compose_board_transform(request.surface,
                                           document.canvas_width,
                                           document.canvas_height);
  if (!transform.status.ok()) return Result<BoardView>{transform.status, std::nullopt};

  BoardView view;
  view.transform = *transform.value;
  view.generation = request.surface.generation;
  view.document_canvas_width = document.canvas_width;
  view.document_canvas_height = document.canvas_height;

  // Probe the backend so that the sampling policy can respect its
  // capabilities.  A failing probe leaves the capabilities at their
  // (conservative) defaults.
  Capabilities capabilities;
  const ProbeResult probe = backend.probe(request.surface);
  if (probe.status.ok()) capabilities = probe.capabilities;

  // --- decode the assets -------------------------------------------------
  struct DecodedAssetEntry {
    std::uint32_t width = 0, height = 0;
    ByteBuffer rgba;
  };
  std::map<std::string, DecodedAssetEntry> decoded_assets;
  for (const BoardAsset& asset : document.assets) {
    const std::string absolute = join_path(request.asset_root, asset.path);
    // The document declares the asset's sha256.  A file that does not match
    // is not the asset the document describes, so it is not drawn: the
    // mismatch is a diagnostic, not a generic screen.
    if (!asset.sha256.empty()) {
      std::vector<std::uint8_t> file_bytes;
      if (!read_file(absolute, &file_bytes)) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::AssetMissing;
        diagnostic.subject = asset.key;
        diagnostic.detail = "the asset file cannot be read: " + asset.path;
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
      Sha256 digest;
      digest.update(file_bytes.data(), file_bytes.size());
      std::string actual = digest.hex();
      std::string declared = asset.sha256;
      std::transform(declared.begin(), declared.end(), declared.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (actual != declared) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::AssetHashMismatch;
        diagnostic.subject = asset.key;
        diagnostic.detail = "the asset's sha256 is " + actual + " but the document declares " +
                            asset.sha256;
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
    }
    auto decoded = decode_png_file(absolute, request.png_limits);
    if (!decoded.status.ok()) {
      BoardDiagnostic diagnostic;
      diagnostic.kind = BoardDiagnostic::Kind::AssetDecodeFailed;
      diagnostic.subject = asset.key;
      diagnostic.detail = decoded.status.detail;
      view.diagnostics.push_back(std::move(diagnostic));
      continue;
    }
    if (decoded.value->width != asset.width || decoded.value->height != asset.height) {
      BoardDiagnostic diagnostic;
      diagnostic.kind = BoardDiagnostic::Kind::AssetSizeMismatch;
      diagnostic.subject = asset.key;
      diagnostic.detail = "document declares " + std::to_string(asset.width) + "x" +
                          std::to_string(asset.height) + " but the PNG is " +
                          std::to_string(decoded.value->width) + "x" +
                          std::to_string(decoded.value->height);
      view.diagnostics.push_back(std::move(diagnostic));
      continue;
    }
    if (asset.source_has_alpha != decoded.value->has_transparency) {
      BoardDiagnostic diagnostic;
      diagnostic.kind = BoardDiagnostic::Kind::AssetSizeMismatch;
      diagnostic.subject = asset.key;
      diagnostic.detail = "document declares source_has_alpha=" +
                          std::string(asset.source_has_alpha ? "true" : "false") +
                          " but the PNG reports " +
                          std::string(decoded.value->has_transparency ? "true" : "false");
      view.diagnostics.push_back(std::move(diagnostic));
      continue;
    }
    DecodedAssetEntry entry;
    entry.width = decoded.value->width;
    entry.height = decoded.value->height;
    entry.rgba = std::move(decoded.value->rgba);
    decoded_assets.emplace(asset.key, std::move(entry));
  }

  // --- order the layers by z --------------------------------------------
  std::vector<BoardLayer> layers = document.layers;
  std::stable_sort(layers.begin(), layers.end(),
                   [](const BoardLayer& a, const BoardLayer& b) { return a.z < b.z; });

  // --- compose the board in its own pixel grid ----------------------------
  // The board canvas is the original size of the board, which is the single
  // source of truth.  Every layer is placed here, in board pixels, and the
  // one affine transform later maps the composed board onto the surface.
  ByteBuffer board_canvas(static_cast<std::size_t>(document.canvas_width) *
                               document.canvas_height * 4U, 0);
  for (const BoardLayer& layer : layers) {
    if (!layer.enabled) continue;
    if (!positive_rect(layer.destination)) {
      BoardDiagnostic diagnostic;
      diagnostic.kind = BoardDiagnostic::Kind::LayerSkipped;
      diagnostic.subject = layer.id;
      diagnostic.detail = "destination rect is empty";
      view.diagnostics.push_back(std::move(diagnostic));
      continue;
    }
    // The pivot is a board space offset the document states; it shifts the
    // layer's destination before the layer is placed.
    Rect board_rect = layer.destination;
    const I64 pivot_x = board_rect.x + layer.pivot_x;
    const I64 pivot_y = board_rect.y + layer.pivot_y;
    if (pivot_x < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
        pivot_x > static_cast<I64>(std::numeric_limits<std::int32_t>::max()) ||
        pivot_y < static_cast<I64>(std::numeric_limits<std::int32_t>::min()) ||
        pivot_y > static_cast<I64>(std::numeric_limits<std::int32_t>::max())) {
      BoardDiagnostic diagnostic;
      diagnostic.kind = BoardDiagnostic::Kind::LayerSkipped;
      diagnostic.subject = layer.id;
      diagnostic.detail = "pivot offset overflows";
      view.diagnostics.push_back(std::move(diagnostic));
      continue;
    }
    board_rect.x = static_cast<std::int32_t>(pivot_x);
    board_rect.y = static_cast<std::int32_t>(pivot_y);

    const std::uint32_t target_width = static_cast<std::uint32_t>(board_rect.width);
    const std::uint32_t target_height = static_cast<std::uint32_t>(board_rect.height);
    ByteBuffer content;

    if (layer.asset_key == kVmScreenBufferAsset) {
      // A VM dynamic region.  Its pixels come from the emulation screen
      // buffer, which the view does not own.  When the caller supplies a
      // provider the region is composited from it; when it does not, the
      // region is recorded as unavailable and nothing is drawn -- the view
      // never invents the content and never falls back to a generic screen.
      if (!request.compose_vm_regions) continue;
      if (request.vm_regions == nullptr) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::VmRegionUnavailable;
        diagnostic.subject = layer.id;
        diagnostic.detail = "no emulation screen buffer source was supplied";
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
      std::optional<ByteBuffer> pixels =
          request.vm_regions->region(layer.id, target_width, target_height);
      if (!pixels.has_value() ||
          pixels->size() != static_cast<std::size_t>(target_width) * target_height * 4U) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::VmRegionUnavailable;
        diagnostic.subject = layer.id;
        diagnostic.detail = "the emulation screen buffer has no content for this region";
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
      content = std::move(*pixels);
    } else {
      auto found = decoded_assets.find(layer.asset_key);
      if (found == decoded_assets.end()) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::AssetMissing;
        diagnostic.subject = layer.id;
        diagnostic.detail = "asset '" + layer.asset_key + "' was not decoded";
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
      const DecodedAssetEntry& asset = found->second;
      if (layer.source.x < 0 || layer.source.y < 0 ||
          static_cast<std::int64_t>(layer.source.x) + layer.source.width > asset.width ||
          static_cast<std::int64_t>(layer.source.y) + layer.source.height > asset.height) {
        BoardDiagnostic diagnostic;
        diagnostic.kind = BoardDiagnostic::Kind::LayerSkipped;
        diagnostic.subject = layer.id;
        diagnostic.detail = "the source rect falls outside the asset";
        view.diagnostics.push_back(std::move(diagnostic));
        continue;
      }
      // The same sampling policy the surface blit uses: an upscale is
      // nearest only, a mixed axis case is conservative, and a backend
      // without the filter capability stays nearest even for a downscale.
      const bool bilinear =
          choose_sampling(static_cast<std::int32_t>(target_width),
                          static_cast<std::int32_t>(target_height),
                          layer.source.width, layer.source.height,
                          capabilities.bilinear) == Sampling::Bilinear;
      scale_region(asset.rgba, asset.width, layer.source, target_width, target_height,
                   bilinear, &content);
    }

    // Place the layer content on the board canvas.
    for (std::uint32_t y = 0; y < target_height; ++y) {
      const std::int32_t canvas_y = board_rect.y + static_cast<std::int32_t>(y);
      if (canvas_y < 0 || canvas_y >= static_cast<std::int32_t>(document.canvas_height))
        continue;
      for (std::uint32_t x = 0; x < target_width; ++x) {
        const std::int32_t canvas_x = board_rect.x + static_cast<std::int32_t>(x);
        if (canvas_x < 0 || canvas_x >= static_cast<std::int32_t>(document.canvas_width))
          continue;
        const std::size_t source_index = (static_cast<std::size_t>(y) * target_width + x) * 4U;
        blend_pixel(&board_canvas, document.canvas_width, canvas_x, canvas_y,
                    &content[source_index]);
      }
    }
    view.drawn_layers.push_back(layer.id);
  }

  // --- the orientation turns the composed board --------------------------
  ByteBuffer oriented;
  std::uint32_t oriented_width = document.canvas_width;
  std::uint32_t oriented_height = document.canvas_height;
  if (request.surface.orientation == Orientation::LandscapeRight) {
    rotate_rgba_cw(board_canvas, document.canvas_width, document.canvas_height, &oriented);
    oriented_width = document.canvas_height;
    oriented_height = document.canvas_width;
  } else if (request.surface.orientation == Orientation::LandscapeLeft) {
    rotate_rgba_ccw(board_canvas, document.canvas_width, document.canvas_height, &oriented);
    oriented_width = document.canvas_height;
    oriented_height = document.canvas_width;
  } else {
    oriented = std::move(board_canvas);
  }

  // --- hand the composed board to the backend ----------------------------
  ImageView image{PixelFormat::Rgba8888, oriented_width, oriented_height,
                  oriented_width * 4U, Bytes{oriented.data(), oriented.size()}};
  auto uploaded = backend.upload(image);
  if (!uploaded.status.ok()) {
    BoardDiagnostic diagnostic;
    diagnostic.kind = BoardDiagnostic::Kind::AssetDecodeFailed;
    diagnostic.subject = document.variant;
    diagnostic.detail = "backend refused the composed board: " + uploaded.status.detail;
    view.diagnostics.push_back(std::move(diagnostic));
    return Result<BoardView>{uploaded.status, std::nullopt};
  }
  BoardTexture texture;
  texture.asset_key = document.variant;
  texture.texture = *uploaded.value;
  texture.width = oriented_width;
  texture.height = oriented_height;
  texture.source_width = document.canvas_width;
  texture.source_height = document.canvas_height;
  view.textures.push_back(texture);

  // --- the one draw command ----------------------------------------------
  // The destination is the fitted board box of the transform, and the source
  // is the whole composed board.  The transform's scale is uniform, so this
  // single blit is exact.
  Rect destination = view.transform.viewport;
  const Rect clipped = intersect_rect(destination, request.surface.safe_rect_px);
  if (!positive_rect(clipped)) {
    BoardDiagnostic diagnostic;
    diagnostic.kind = BoardDiagnostic::Kind::LayerSkipped;
    diagnostic.subject = document.variant;
    diagnostic.detail = "the fitted board box lies outside the safe rect";
    view.diagnostics.push_back(std::move(diagnostic));
    return Result<BoardView>{invalid("the board does not fit into the safe rect"), std::nullopt};
  }
  DrawCommand command;
  command.kind = DrawKind::Image;
  command.destination = clipped;
  command.source = Rect{0, 0, static_cast<std::int32_t>(oriented_width),
                        static_cast<std::int32_t>(oriented_height)};
  command.texture = texture.texture;
  command.sampling = choose_sampling(clipped.width, clipped.height,
                                     static_cast<std::int32_t>(oriented_width),
                                     static_cast<std::int32_t>(oriented_height),
                                     capabilities.bilinear);
  view.draw_list.layout_generation = request.surface.generation;
  view.draw_list.commands.push_back(command);
  return {{}, std::move(view)};
}

} // namespace neo::gui
