// replay_dump: offline replay of a catalog.dump acquisition bundle.
//
// TEM-0110 (decoder connection, TEM-0102 design stage 2). A bundle
// captured from a live catalog.dump (see tools/neocscp/smoke_boot/
// smoke_dump.mm) holds everything a decode consumed:
//
//   catalog.json       the catalog.devices reply (descriptors + digest)
//   dump.bin           the packed bytes the provider returned
//   acquisition.json   request id, generation, catalog digest, target,
//                      offsets and valid ranges of the live dump
//   decoded-live.json  the decoded JSON the live dump produced
//
// This tool re-runs the decode from the bundle alone (no VM): it
// verifies the byte hash and the catalog digest consistency, rebuilds
// the descriptor from catalog.json, calls the semantic decoder, and
// prints the serialized decoded dump to stdout. A byte mismatch or a
// stale catalog is a refusal (exit 2), never a silent decode.
//
// Build: c++ -std=c++20 -INeoCSCP/include replay_dump.cpp
//          NeoCSCP/src/semantic/semantic_decoder.cpp -o replay_dump
// Usage: replay_dump <bundle_dir>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "neo/semantic_decoder.hpp"

namespace {

// ---------- minimal JSON reader (the catalog JSON is canonical) ----
struct Json {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0;
  std::string text;
  std::vector<Json> items;
  std::vector<std::pair<std::string, Json>> members;

  const Json* find(const std::string& key) const {
    if (kind != Kind::Object) return nullptr;
    for (const auto& m : members) {
      if (m.first == key) return &m.second;
    }
    return nullptr;
  }
  std::string str(const std::string& key, const std::string& fallback = "") const {
    const Json* v = find(key);
    return (v != nullptr && v->kind == Kind::String) ? v->text : fallback;
  }
  std::uint64_t u64(const std::string& key, std::uint64_t fallback = 0) const {
    const Json* v = find(key);
    return (v != nullptr && v->kind == Kind::Number)
               ? static_cast<std::uint64_t>(v->number)
               : fallback;
  }
  std::int64_t i64(const std::string& key, std::int64_t fallback = 0) const {
    const Json* v = find(key);
    return (v != nullptr && v->kind == Kind::Number)
               ? static_cast<std::int64_t>(v->number)
               : fallback;
  }
  bool boolean_or(const std::string& key, bool fallback = false) const {
    const Json* v = find(key);
    return (v != nullptr && v->kind == Kind::Bool) ? v->boolean : fallback;
  }
};

struct JsonParser {
  const char* p = nullptr;
  const char* end = nullptr;

  void skip_ws() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
  }
  bool consume(char c) {
    skip_ws();
    if (p < end && *p == c) {
      ++p;
      return true;
    }
    return false;
  }
  bool parse_value(Json* out) {
    skip_ws();
    if (p >= end) return false;
    if (*p == '{') return parse_object(out);
    if (*p == '[') return parse_array(out);
    if (*p == '"') {
      out->kind = Json::Kind::String;
      return parse_string(&out->text);
    }
    if (std::strncmp(p, "true", 4) == 0) {
      p += 4;
      out->kind = Json::Kind::Bool;
      out->boolean = true;
      return true;
    }
    if (std::strncmp(p, "false", 5) == 0) {
      p += 5;
      out->kind = Json::Kind::Bool;
      out->boolean = false;
      return true;
    }
    if (std::strncmp(p, "null", 4) == 0) {
      p += 4;
      out->kind = Json::Kind::Null;
      return true;
    }
    char* num_end = nullptr;
    out->number = std::strtod(p, &num_end);
    if (num_end == p) return false;
    p = num_end;
    out->kind = Json::Kind::Number;
    return true;
  }
  bool parse_string(std::string* out) {
    if (p >= end || *p != '"') return false;
    ++p;
    out->clear();
    while (p < end && *p != '"') {
      if (*p == '\\' && p + 1 < end) {
        ++p;
        switch (*p) {
          case 'n': out->push_back('\n'); break;
          case 't': out->push_back('\t'); break;
          case 'r': out->push_back('\r'); break;
          case 'u': {
            if (p + 4 >= end) return false;
            unsigned cp = 0;
            for (int i = 1; i <= 4; ++i) {
              cp <<= 4;
              const char h = p[i];
              if (h >= '0' && h <= '9') cp += static_cast<unsigned>(h - '0');
              else if (h >= 'a' && h <= 'f') cp += static_cast<unsigned>(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp += static_cast<unsigned>(h - 'A' + 10);
              else return false;
            }
            p += 4;
            if (cp < 0x80) {
              out->push_back(static_cast<char>(cp));
            } else if (cp < 0x800) {
              out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
              out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
              out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
              out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
              out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            break;
          }
          default: out->push_back(*p); break;
        }
        ++p;
      } else {
        out->push_back(*p);
        ++p;
      }
    }
    if (p >= end) return false;
    ++p;
    return true;
  }
  bool parse_array(Json* out) {
    out->kind = Json::Kind::Array;
    ++p;
    if (consume(']')) return true;
    while (true) {
      Json item;
      if (!parse_value(&item)) return false;
      out->items.push_back(std::move(item));
      if (consume(']')) return true;
      if (!consume(',')) return false;
    }
  }
  bool parse_object(Json* out) {
    out->kind = Json::Kind::Object;
    ++p;
    if (consume('}')) return true;
    while (true) {
      skip_ws();
      std::string key;
      if (!parse_string(&key)) return false;
      if (!consume(':')) return false;
      Json value;
      if (!parse_value(&value)) return false;
      out->members.emplace_back(key, std::move(value));
      if (consume('}')) return true;
      if (!consume(',')) return false;
    }
  }
};

bool parse_json(const std::string& text, Json* out) {
  JsonParser parser{text.data(), text.data() + text.size()};
  if (!parser.parse_value(out)) return false;
  parser.skip_ws();
  return parser.p == parser.end;
}

bool read_file(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return true;
}

neo::Endian parse_endian(const std::string& s) {
  if (s == "big") return neo::Endian::Big;
  if (s.find("packed") != std::string::npos) return neo::Endian::PackedLsb0;
  return neo::Endian::Little;
}

neo::ReadEffect parse_read_effect(const std::string& s) {
  if (s == "none") return neo::ReadEffect::None;
  if (s == "destructive") return neo::ReadEffect::Destructive;
  return neo::ReadEffect::Unknown;
}

neo::SemanticField parse_field(const Json& j) {
  neo::SemanticField f;
  f.key = j.str("key");
  f.meaning = j.str("meaning");
  f.value_kind = j.str("value_kind");
  f.unit = j.str("unit");
  f.bit_offset = j.u64("bit_offset");
  f.bit_width = j.u64("bit_width");
  f.scale_num = j.i64("scale_num", 1);
  f.bias = j.i64("bias", 0);
  f.scale_den = j.i64("scale_den", 1);
  if (const Json* e = j.find("enumeration")) {
    for (const auto& item : e->items) {
      neo::EnumValue v;
      v.numeric_literal = item.str("numeric_literal");
      v.meaning = item.str("meaning");
      f.enumeration.push_back(std::move(v));
    }
  }
  return f;
}

int refuse(const std::string& why) {
  std::cout << "REFUSED: " << why << "\n";
  return 2;
}

bool has_nonempty_string(const Json& object, const std::string& key) {
  const Json* value = object.find(key);
  return value != nullptr && value->kind == Json::Kind::String && !value->text.empty();
}

bool validate_packed_ranges(const Json& acquisition, std::size_t byte_count,
                            std::vector<neo::ValidRange>* out) {
  const Json* ranges = acquisition.find("valid_ranges");
  if (ranges == nullptr || ranges->kind != Json::Kind::Array || ranges->items.empty()) {
    return false;
  }
  const std::uint64_t logical_length = acquisition.u64("logical_length_bytes");
  if (logical_length == 0 || acquisition.u64("byte_count") != byte_count) return false;

  std::uint64_t packed_count = 0;
  std::uint64_t previous_end = 0;
  bool first = true;
  for (const Json& item : ranges->items) {
    if (item.kind != Json::Kind::Object) return false;
    const Json* offset = item.find("offset");
    const Json* length = item.find("length");
    if (offset == nullptr || length == nullptr || offset->kind != Json::Kind::Number ||
        length->kind != Json::Kind::Number || length->number < 0 || offset->number < 0) {
      return false;
    }
    const std::uint64_t begin = item.u64("offset");
    const std::uint64_t length_value = item.u64("length");
    if (length_value == 0 || begin > logical_length ||
        length_value > logical_length - begin || (!first && begin < previous_end) ||
        packed_count > UINT64_MAX - length_value) {
      return false;
    }
    previous_end = begin + length_value;
    packed_count += length_value;
    out->push_back(neo::ValidRange{begin, length_value});
    first = false;
  }
  return packed_count == byte_count;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: replay_dump <bundle_dir>\n";
    return 2;
  }
  const std::string dir = argv[1];
  std::string acq_text, catalog_text, bin_text;
  if (!read_file(dir + "/acquisition.json", &acq_text) ||
      !read_file(dir + "/catalog.json", &catalog_text) ||
      !read_file(dir + "/dump.bin", &bin_text)) {
    return refuse("bundle files missing");
  }
  Json acq, catalog;
  if (!parse_json(acq_text, &acq) || !parse_json(catalog_text, &catalog)) {
    return refuse("bundle JSON unparsable");
  }

  if (acq.kind != Json::Kind::Object || catalog.kind != Json::Kind::Object ||
      !has_nonempty_string(acq, "request_id") ||
      !has_nonempty_string(acq, "device_key") ||
      !has_nonempty_string(acq, "target_key") ||
      !has_nonempty_string(acq, "catalog_digest") ||
      !has_nonempty_string(acq, "raw_sha256")) {
    return refuse("bundle acquisition provenance incomplete");
  }

  // Consistency: the acquisition must belong to this catalog and bytes.
  if (acq.str("catalog_digest") != catalog.str("digest")) {
    return refuse("catalog digest mismatch (stale catalog)");
  }
  if (acq.u64("generation") == 0 || acq.u64("generation") != catalog.u64("generation")) {
    return refuse("catalog generation mismatch (stale provenance)");
  }
  const std::vector<std::uint8_t> bytes(bin_text.begin(), bin_text.end());
  if (neo::semantic_sha256_hex(
          neo::Bytes{bytes.data(), bytes.size()}) != acq.str("raw_sha256")) {
    return refuse("dump.bin sha256 mismatch (bytes tampered or truncated)");
  }

  std::vector<neo::ValidRange> ranges;
  if (!validate_packed_ranges(acq, bytes.size(), &ranges)) {
    return refuse("invalid packed valid_ranges or byte_count");
  }

  // Locate the device and the target descriptor.  Unknown kinds are never
  // coerced to register: doing so could turn a malformed request into a decode.
  const Json* devices = catalog.find("devices");
  if (devices == nullptr || devices->kind != Json::Kind::Array) {
    return refuse("catalog has no devices");
  }
  const Json* device = nullptr;
  for (const auto& d : devices->items) {
    if (d.str("instance_key") == acq.str("device_key")) device = &d;
  }
  if (device == nullptr) return refuse("device not in catalog");
  const std::string target_kind = acq.str("target_kind");
  if (target_kind != "region" && target_kind != "register") {
    return refuse("unknown target kind");
  }
  const bool is_region = target_kind == "region";
  const Json* targets = device->find(is_region ? "regions" : "registers");
  if (targets == nullptr) return refuse("device has no such target kind");
  const Json* target = nullptr;
  for (const auto& t : targets->items) {
    if (t.str("key") == acq.str("target_key")) target = &t;
  }
  if (target == nullptr) return refuse("target not in catalog");

  neo::DecodedDump decoded;
  if (is_region) {
    neo::RegionDescriptor region;
    region.key = target->str("key");
    region.meaning = target->str("meaning");
    region.byte_length = target->u64("byte_length");
    region.base_bit = target->u64("base_bit");
    region.endian = parse_endian(target->str("endian"));
    region.read_effect = parse_read_effect(target->str("read_effect"));
    region.readable = target->boolean_or("readable");
    region.writable = target->boolean_or("writable");
    const std::uint64_t offset = acq.u64("offset_bytes");
    const std::uint64_t length = acq.u64("logical_length_bytes");
    if (!region.readable || region.read_effect != neo::ReadEffect::None ||
        offset >= region.byte_length || length > region.byte_length - offset) {
      return refuse("region target or logical range is not replayable");
    }
    if (const Json* axes = target->find("axes")) {
      for (const auto& a : axes->items) {
        region.axes.push_back(
            neo::Axis{a.str("name"), a.u64("count"), a.u64("stride_bits")});
      }
    }
    if (const Json* fields = target->find("fields")) {
      for (const auto& f : fields->items) region.fields.push_back(parse_field(f));
    }
    decoded = neo::decode_semantic_region(
        region, neo::Bytes{bytes.data(), bytes.size()},
        acq.u64("offset_bytes"), acq.u64("logical_length_bytes"), ranges,
        neo::SemanticDecodeOptions{});
  } else {
    neo::RegisterDescriptor reg;
    reg.key = target->str("key");
    reg.meaning = target->str("meaning");
    reg.width_bits = target->u64("width_bits");
    reg.endian = parse_endian(target->str("endian"));
    reg.read_effect = parse_read_effect(target->str("read_effect"));
    reg.readable = target->boolean_or("readable");
    reg.writable = target->boolean_or("writable");
    reg.allowed_write_mask = target->u64("allowed_write_mask");
    if (const Json* fields = target->find("fields")) {
      for (const auto& f : fields->items) reg.fields.push_back(parse_field(f));
    }
    if (!reg.readable || reg.read_effect != neo::ReadEffect::None ||
        acq.u64("offset_bytes") != 0 ||
        acq.u64("logical_length_bytes") != (reg.width_bits + 7u) / 8u) {
      return refuse("register target or logical range is not replayable");
    }
    decoded = neo::decode_semantic_register(
        reg, neo::Bytes{bytes.data(), bytes.size()}, ranges,
        neo::SemanticDecodeOptions{});
  }
  if (!decoded.status.ok()) {
    return refuse("decode failed: " + decoded.status.detail);
  }
  decoded.device_key = device->str("instance_key");
  decoded.device_type = device->str("type_key");
  decoded.device_meaning = device->str("meaning");

  const std::string json = neo::serialize_decoded_dump_json(
      decoded, acq.str("request_id"), acq.u64("generation"),
      acq.str("catalog_digest"), acq.str("rel_bin"), acq.str("sidecar_path"));
  std::cout << json;
  return 0;
}
