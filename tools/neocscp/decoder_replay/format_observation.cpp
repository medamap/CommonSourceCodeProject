// format_observation: shape a decoded dump into the AI-facing
// observation format cscp.debug.observation/v1.
//
// TEM-0111 (semantic decode output shaping; TEM-0102 design stage 3).
// The input is a TEM-0110 acquisition bundle (catalog.json, dump.bin,
// decoded-live.json, acquisition.json). The formatter is a separate
// layer behind the decoder: it never re-decodes and never discards
// the originals (the bundle keeps the raw bytes, the descriptors and
// the DecodedDump JSON; the observation references them by hash).
//
// The v1 document separates what the design requires:
//   - acquisition status vs decode status/error,
//   - target identity with the same-snapshot DEVICE descriptor,
//   - byte provenance (sha256, coordinates, valid ranges, artifact ref),
//   - decoded fields: valid fields with meaning, unit and exact value,
//   - changed_fields: when a previous bundle of the same target is
//     given, fields whose raw value moved (before/after),
//   - unknown_fields: fields the AI must not guess at (invalid,
//     absent from the descriptor, or an unlisted enum value),
//   - warnings: partial/truncated decodes, missing frame stamps and
//     generation changes.
// Raw bytes and absolute host paths are deliberately not serialized.
//
// Usage: format_observation <bundle_dir> [previous_bundle_dir]
// The observation JSON is written to stdout.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "neo/semantic_decoder.hpp"

namespace {

// ---------- minimal JSON reader/writer ----------------------------
struct Json {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0;
  // Keep the original JSON number spelling.  In particular, DecodedDump
  // contains uint64_t values which cannot make a round trip through double.
  std::string number_text;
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
    if (v == nullptr || v->kind != Kind::Number || v->number_text.empty()) {
      return fallback;
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(v->number_text.c_str(), &end, 10);
    return end != v->number_text.c_str() && *end == '\0'
               ? static_cast<std::uint64_t>(value)
               : fallback;
  }
  bool boolean_or(const std::string& key, bool fallback = false) const {
    const Json* v = find(key);
    return (v != nullptr && v->kind == Kind::Bool) ? v->boolean : fallback;
  }
  bool is_null(const std::string& key) const {
    const Json* v = find(key);
    return v == nullptr || v->kind == Kind::Null;
  }
};

Json jstr(const std::string& s) {
  Json j;
  j.kind = Json::Kind::String;
  j.text = s;
  return j;
}
Json jnum_u64(std::uint64_t n) {
  Json j;
  j.kind = Json::Kind::Number;
  j.number = static_cast<double>(n);
  j.number_text = std::to_string(n);
  return j;
}
Json jbool(bool b) {
  Json j;
  j.kind = Json::Kind::Bool;
  j.boolean = b;
  return j;
}
Json jnull() { return Json{}; }
Json jarr() {
  Json j;
  j.kind = Json::Kind::Array;
  return j;
}
Json jobj() {
  Json j;
  j.kind = Json::Kind::Object;
  return j;
}
void put(Json* obj, const std::string& key, Json value) {
  obj->members.emplace_back(key, std::move(value));
}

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
    const char* num_begin = p;
    char* num_end = nullptr;
    out->number = std::strtod(p, &num_end);
    if (num_end == p) return false;
    p = num_end;
    out->kind = Json::Kind::Number;
    out->number_text.assign(num_begin, static_cast<std::size_t>(num_end - num_begin));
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
  return parser.parse_value(out);
}

void write_json_string(std::string* out, const std::string& s) {
  out->push_back('"');
  for (const char c : s) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          *out += buf;
        } else {
          out->push_back(c);
        }
    }
  }
  out->push_back('"');
}

void write_json(std::string* out, const Json& j, int indent) {
  const std::string pad(static_cast<std::size_t>(indent) * 2, ' ');
  const std::string pad_in(static_cast<std::size_t>(indent + 1) * 2, ' ');
  switch (j.kind) {
    case Json::Kind::Null: *out += "null"; break;
    case Json::Kind::Bool: *out += j.boolean ? "true" : "false"; break;
    case Json::Kind::Number: {
      *out += j.number_text.empty() ? "0" : j.number_text;
      break;
    }
    case Json::Kind::String: write_json_string(out, j.text); break;
    case Json::Kind::Array: {
      if (j.items.empty()) {
        *out += "[]";
        break;
      }
      *out += "[\n";
      for (std::size_t i = 0; i < j.items.size(); ++i) {
        *out += pad_in;
        write_json(out, j.items[i], indent + 1);
        if (i + 1 < j.items.size()) *out += ",";
        *out += "\n";
      }
      *out += pad + "]";
      break;
    }
    case Json::Kind::Object: {
      if (j.members.empty()) {
        *out += "{}";
        break;
      }
      *out += "{\n";
      for (std::size_t i = 0; i < j.members.size(); ++i) {
        *out += pad_in;
        write_json_string(out, j.members[i].first);
        *out += ": ";
        write_json(out, j.members[i].second, indent + 1);
        if (i + 1 < j.members.size()) *out += ",";
        *out += "\n";
      }
      *out += pad + "}";
      break;
    }
  }
}

bool read_file(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return true;
}

std::string number_text(const Json& object, const std::string& key) {
  const Json* value = object.find(key);
  return value != nullptr && value->kind == Json::Kind::Number
             ? value->number_text
             : std::string();
}

bool artifact_root_relative(const std::string& path) {
  if (path.empty() || path.front() == '/' || path.front() == '\\') return false;
  if (path.size() >= 2 &&
      ((path[0] >= 'A' && path[0] <= 'Z') ||
       (path[0] >= 'a' && path[0] <= 'z')) &&
      path[1] == ':') {
    return false;
  }
  std::size_t begin = 0;
  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::string part = path.substr(begin, end - begin);
    if (part.empty() || part == "." || part == ".." ||
        part.find('\\') != std::string::npos) {
      return false;
    }
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return true;
}

Json status_object(const Json* value, const std::string& fallback_code,
                   bool inferred) {
  Json out = jobj();
  put(&out, "code",
      jstr(value != nullptr ? value->str("code", fallback_code) : fallback_code));
  put(&out, "detail", jstr(value != nullptr ? value->str("detail") : ""));
  put(&out, "inferred", jbool(inferred));
  return out;
}

bool json_equal(const Json& a, const Json& b) {
  if (a.kind != b.kind) return false;
  switch (a.kind) {
    case Json::Kind::Null: return true;
    case Json::Kind::Bool: return a.boolean == b.boolean;
    case Json::Kind::Number: return a.number_text == b.number_text;
    case Json::Kind::String: return a.text == b.text;
    case Json::Kind::Array:
      if (a.items.size() != b.items.size()) return false;
      for (std::size_t i = 0; i < a.items.size(); ++i) {
        if (!json_equal(a.items[i], b.items[i])) return false;
      }
      return true;
    case Json::Kind::Object:
      if (a.members.size() != b.members.size()) return false;
      for (const auto& member : a.members) {
        const Json* other = b.find(member.first);
        if (other == nullptr || !json_equal(member.second, *other)) return false;
      }
      return true;
  }
  return false;
}

std::string coords_key(const Json& coords) {
  std::string out;
  for (const auto& c : coords.items) {
    if (!out.empty()) out += ",";
    out += c.number_text;
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || argc > 3) {
    std::cerr << "usage: format_observation <bundle_dir> "
                 "[previous_bundle_dir]\n";
    return 2;
  }
  const std::string dir = argv[1];
  std::string acq_text, catalog_text, decoded_text, bin_text;
  if (!read_file(dir + "/acquisition.json", &acq_text) ||
      !read_file(dir + "/catalog.json", &catalog_text) ||
      !read_file(dir + "/decoded-live.json", &decoded_text) ||
      !read_file(dir + "/dump.bin", &bin_text)) {
    std::cerr << "bundle files missing\n";
    return 2;
  }
  Json acq, catalog, decoded;
  if (!parse_json(acq_text, &acq) || !parse_json(catalog_text, &catalog) ||
      !parse_json(decoded_text, &decoded)) {
    std::cerr << "bundle JSON unparsable\n";
    return 2;
  }

  // Resolve the DEVICE declaration without branching on device type.
  struct FieldInfo {
    std::string meaning;
    std::string unit;
    std::string value_kind;
    bool has_enum = false;
  };
  const Json* descriptor_device = nullptr;
  const Json* descriptor_target = nullptr;
  std::map<std::string, FieldInfo> field_info;
  if (const Json* devices = catalog.find("devices")) {
    for (const auto& d : devices->items) {
      if (d.str("instance_key") != acq.str("device_key")) continue;
      descriptor_device = &d;
      const std::string collection =
          acq.str("target_kind") == "region" ? "regions" : "registers";
      if (const Json* targets = d.find(collection)) {
        for (const auto& t : targets->items) {
          if (t.str("key") != acq.str("target_key")) continue;
          descriptor_target = &t;
          if (const Json* fields = t.find("fields")) {
            for (const auto& f : fields->items) {
              FieldInfo info;
              info.meaning = f.str("meaning");
              info.unit = f.str("unit");
              info.value_kind = f.str("value_kind");
              if (const Json* enumeration = f.find("enumeration")) {
                info.has_enum = !enumeration->items.empty();
              }
              field_info[f.str("key")] = info;
            }
          }
          break;
        }
      }
      break;
    }
  }

  const std::string source_command =
      acq.str("source_command", decoded.str("command"));
  const bool legacy_raw = source_command.rfind("dump.", 0) == 0;
  const Json* outer_status = acq.find("outer_acquisition_status");
  const Json* inner_status = acq.find("inner_acquisition_status");
  const bool acquisition_inferred = outer_status == nullptr &&
                                    inner_status == nullptr &&
                                    acq.find("provider_status") == nullptr;
  const std::string fallback_acquisition =
      acq.str("provider_status", acquisition_inferred ? "unknown" : "ok");
  const std::string outer_code =
      outer_status != nullptr ? outer_status->str("code", fallback_acquisition)
                              : fallback_acquisition;
  const std::string inner_code =
      inner_status != nullptr ? inner_status->str("code", outer_code) : outer_code;
  const bool acquisition_ok = outer_code == "ok" && inner_code == "ok";

  const std::vector<std::uint8_t> bytes(bin_text.begin(), bin_text.end());
  const std::string computed_sha =
      neo::semantic_sha256_hex(neo::Bytes{bytes.data(), bytes.size()});
  std::string validation_error;
  if (acquisition_ok && acq.str("raw_sha256") != computed_sha) {
    validation_error = "dump.bin sha256 does not match acquisition";
  } else if (acquisition_ok &&
             acq.u64("byte_count", bytes.size()) != bytes.size()) {
    validation_error = "dump.bin byte_count does not match acquisition";
  } else if (acquisition_ok && !legacy_raw) {
    if (source_command != "catalog.dump") {
      validation_error = "semantic observation requires catalog.dump";
    } else if (catalog.u64("generation") != acq.u64("generation") ||
               catalog.str("digest") != acq.str("catalog_digest")) {
      validation_error = "catalog snapshot provenance does not match acquisition";
    } else if (descriptor_device == nullptr || descriptor_target == nullptr) {
      validation_error = "same-snapshot DEVICE descriptor target missing";
    } else if (!acq.str("descriptor_version").empty() &&
               descriptor_device->str("schema_version") !=
                   acq.str("descriptor_version")) {
      validation_error = "descriptor version does not match acquisition";
    } else if (decoded.kind != Json::Kind::Object) {
      validation_error = "decoded-live.json is not a decoded object";
    } else if (decoded.str("request_id") != acq.str("request_id") ||
               decoded.u64("generation") != acq.u64("generation") ||
               decoded.str("catalog_digest") != acq.str("catalog_digest") ||
               decoded.str("device_key") != acq.str("device_key") ||
               decoded.str("target_kind") != acq.str("target_kind") ||
               decoded.str("target_key") != acq.str("target_key")) {
      validation_error = "decoded provenance does not match acquisition";
    } else if (decoded.str("raw_sha256") != computed_sha) {
      validation_error = "decoded raw_sha256 does not match dump.bin";
    } else if (decoded.u64("offset_bytes") != acq.u64("offset_bytes") ||
               decoded.u64("logical_length_bytes") !=
                   acq.u64("logical_length_bytes")) {
      validation_error = "decoded coordinates do not match acquisition";
    } else if (acq.find("valid_ranges") == nullptr ||
               decoded.find("valid_ranges") == nullptr ||
               !json_equal(*acq.find("valid_ranges"),
                           *decoded.find("valid_ranges"))) {
      validation_error = "decoded valid_ranges do not match acquisition";
    }
  }

  Json warnings = jarr();
  if (decoded.boolean_or("partial")) {
    warnings.items.push_back(jstr("decode_partial: unavailable ranges remain null"));
  }
  if (decoded.boolean_or("truncated")) {
    warnings.items.push_back(jstr("decode_truncated: entry list reached max_entries"));
  }
  const bool have_frame = acq.find("frame_index") != nullptr;
  if (!have_frame) warnings.items.push_back(jstr("frame_sequence_not_recorded"));

  // Previous exact integer spellings for compatibility with changed_fields.
  std::map<std::string, std::pair<std::string, std::string>> previous;
  bool have_previous = false;
  if (argc == 3) {
    std::string prev_text, prev_acq_text, prev_catalog_text, prev_bin_text;
    Json prev, prev_acq, prev_catalog;
    if (read_file(std::string(argv[2]) + "/decoded-live.json", &prev_text) &&
        read_file(std::string(argv[2]) + "/acquisition.json", &prev_acq_text) &&
        read_file(std::string(argv[2]) + "/catalog.json", &prev_catalog_text) &&
        read_file(std::string(argv[2]) + "/dump.bin", &prev_bin_text) &&
        parse_json(prev_text, &prev) && parse_json(prev_acq_text, &prev_acq) &&
        parse_json(prev_catalog_text, &prev_catalog)) {
      have_previous = true;
      const std::vector<std::uint8_t> prev_bytes(prev_bin_text.begin(),
                                                  prev_bin_text.end());
      const std::string prev_sha = neo::semantic_sha256_hex(
          neo::Bytes{prev_bytes.data(), prev_bytes.size()});
      if (prev_acq.str("source_command", prev.str("command")) != "catalog.dump") {
        std::cerr << "comparison refused: previous source is not catalog.dump\n";
        return 3;
      }
      if (prev_acq.u64("generation") != acq.u64("generation")) {
        std::cerr << "comparison refused: generation mismatch (reset/state-load boundary)\n";
        return 3;
      }
      if (prev_acq.str("catalog_digest") != acq.str("catalog_digest")) {
        std::cerr << "comparison refused: catalog digest mismatch\n";
        return 3;
      }
      if (prev_acq.str("device_key") != acq.str("device_key") ||
          prev_acq.str("target_kind") != acq.str("target_kind") ||
          prev_acq.str("target_key") != acq.str("target_key")) {
        std::cerr << "comparison refused: target mismatch\n";
        return 3;
      }
      if (prev_acq.str("raw_sha256") != prev_sha ||
          prev.str("raw_sha256") != prev_sha ||
          prev_acq.u64("byte_count", prev_bytes.size()) != prev_bytes.size()) {
        std::cerr << "comparison refused: previous raw provenance mismatch\n";
        return 3;
      }
      if (prev_catalog.u64("generation") != prev_acq.u64("generation") ||
          prev_catalog.str("digest") != prev_acq.str("catalog_digest") ||
          prev.str("request_id") != prev_acq.str("request_id") ||
          prev.u64("generation") != prev_acq.u64("generation") ||
          prev.str("catalog_digest") != prev_acq.str("catalog_digest") ||
          prev.str("device_key") != prev_acq.str("device_key") ||
          prev.str("target_kind") != prev_acq.str("target_kind") ||
          prev.str("target_key") != prev_acq.str("target_key") ||
          prev.u64("offset_bytes") != prev_acq.u64("offset_bytes") ||
          prev.u64("logical_length_bytes") !=
              prev_acq.u64("logical_length_bytes") ||
          prev_acq.find("valid_ranges") == nullptr ||
          prev.find("valid_ranges") == nullptr ||
          !json_equal(*prev_acq.find("valid_ranges"),
                      *prev.find("valid_ranges"))) {
        std::cerr << "comparison refused: previous bundle provenance mismatch\n";
        return 3;
      }
      if (const Json* entries = prev.find("entries")) {
        for (const auto& entry : entries->items) {
          const Json* coords = entry.find("coords");
          const Json* fields = entry.find("fields");
          if (coords == nullptr || fields == nullptr) continue;
          for (const auto& field : fields->items) {
            previous[coords_key(*coords) + "|" + field.str("key")] = {
                number_text(field, "raw_unsigned"), field.str("formatted")};
          }
        }
      }
    } else {
      std::cerr << "comparison refused: previous bundle is invalid\n";
      return 3;
    }
  }

  Json normalized_entries = jarr();
  Json relevant = jarr();
  Json changed = jarr();
  Json unknown = jarr();
  if (!legacy_raw && validation_error.empty()) {
    if (const Json* entries = decoded.find("entries")) {
      for (const auto& entry : entries->items) {
        Json normalized_entry = jobj();
        const Json* coords = entry.find("coords");
        Json coords_copy = coords != nullptr ? *coords : jarr();
        put(&normalized_entry, "coordinates", coords_copy);
        if (const Json* origin = entry.find("bit_origin")) {
          put(&normalized_entry, "bit_origin", *origin);
        } else {
          put(&normalized_entry, "bit_origin", jnull());
        }
        const bool entry_valid = entry.boolean_or("valid", true);
        put(&normalized_entry, "valid", jbool(entry_valid));
        Json normalized_fields = jarr();
        if (const Json* fields = entry.find("fields")) {
          for (const auto& field : fields->items) {
            const std::string key = field.str("key");
            const auto info_it = field_info.find(key);
            const bool declared = info_it != field_info.end();
            const bool field_valid = entry_valid && field.boolean_or("valid", true);
            const bool enum_known =
                !declared || !info_it->second.has_enum || !field.is_null("enum_meaning");
            const bool semantic_valid = field_valid && declared && enum_known;
            Json normalized = jobj();
            put(&normalized, "key", jstr(key));
            put(&normalized, "meaning",
                jstr(declared ? info_it->second.meaning : field.str("meaning")));
            put(&normalized, "unit",
                jstr(declared ? info_it->second.unit : field.str("unit")));
            put(&normalized, "value_kind",
                jstr(declared ? info_it->second.value_kind : field.str("value_kind")));
            put(&normalized, "descriptor_declared", jbool(declared));
            put(&normalized, "valid", jbool(semantic_valid));
            if (const Json* offset = field.find("bit_offset")) put(&normalized, "bit_offset", *offset);
            if (const Json* width = field.find("bit_width")) put(&normalized, "bit_width", *width);
            if (semantic_valid) {
              const std::string raw_unsigned = number_text(field, "raw_unsigned");
              const std::string raw_signed = number_text(field, "raw_signed");
              put(&normalized, "raw_unsigned", jstr(raw_unsigned));
              put(&normalized, "raw_signed", jstr(raw_signed));
              const bool has_scaled = field.boolean_or("has_scaled_value");
              put(&normalized, "has_scaled_value", jbool(has_scaled));
              if (has_scaled && field.find("scaled_value") != nullptr) {
                put(&normalized, "scaled_value", *field.find("scaled_value"));
                put(&normalized, "value", *field.find("scaled_value"));
              } else {
                put(&normalized, "scaled_value", jnull());
                put(&normalized, "value", jstr(raw_unsigned));
              }
              put(&normalized, "enum_meaning",
                  field.is_null("enum_meaning") ? jnull()
                                                  : jstr(field.str("enum_meaning")));
              put(&normalized, "formatted", jstr(field.str("formatted")));
            } else {
              put(&normalized, "raw_unsigned", jnull());
              put(&normalized, "raw_signed", jnull());
              put(&normalized, "has_scaled_value", jbool(false));
              put(&normalized, "scaled_value", jnull());
              put(&normalized, "value", jnull());
              put(&normalized, "enum_meaning", jnull());
              put(&normalized, "formatted", jnull());
            }
            normalized_fields.items.push_back(normalized);

            Json summary = jobj();
            put(&summary, "coords", coords_copy);
            put(&summary, "key", jstr(key));
            put(&summary, "valid", jbool(semantic_valid));
            if (!semantic_valid) {
              put(&summary, "reason",
                  jstr(!field_valid ? "invalid"
                                    : (!declared ? "not_in_descriptor"
                                                 : "unlisted_enum_value")));
              put(&summary, "value", jnull());
              unknown.items.push_back(std::move(summary));
              continue;
            }
            put(&summary, "meaning", jstr(info_it->second.meaning));
            put(&summary, "unit", jstr(info_it->second.unit));
            const std::string raw = number_text(field, "raw_unsigned");
            put(&summary, "raw", jstr(raw));
            put(&summary, "value",
                field.boolean_or("has_scaled_value") && field.find("scaled_value") != nullptr
                    ? *field.find("scaled_value")
                    : jstr(raw));
            put(&summary, "formatted", jstr(field.str("formatted")));
            relevant.items.push_back(summary);

            if (have_previous && coords != nullptr) {
              const auto prior = previous.find(coords_key(*coords) + "|" + key);
              if (prior != previous.end() && prior->second.first != raw) {
                Json delta = jobj();
                put(&delta, "coords", coords_copy);
                put(&delta, "key", jstr(key));
                put(&delta, "meaning", jstr(info_it->second.meaning));
                Json before = jobj();
                put(&before, "raw", jstr(prior->second.first));
                put(&before, "formatted", jstr(prior->second.second));
                put(&delta, "before", std::move(before));
                Json after = jobj();
                put(&after, "raw", jstr(raw));
                put(&after, "formatted", jstr(field.str("formatted")));
                put(&delta, "after", std::move(after));
                changed.items.push_back(std::move(delta));
              }
            }
          }
        }
        put(&normalized_entry, "fields", std::move(normalized_fields));
        normalized_entries.items.push_back(std::move(normalized_entry));
      }
    }
  }

  const std::string decode_code =
      !acquisition_ok || legacy_raw ? "not_attempted"
                                    : decoded.str("status", "error");
  std::string overall_status;
  if (!acquisition_ok || !validation_error.empty() || decode_code == "error") {
    overall_status = "error";
  } else if (legacy_raw) {
    overall_status = "raw_only";
  } else if (decoded.boolean_or("partial") || decode_code == "partial") {
    overall_status = "partial";
  } else {
    overall_status = "ok";
  }

  Json acquisition = jobj();
  put(&acquisition, "code", jstr(acquisition_ok ? "ok" :
                                     (outer_code != "ok" ? outer_code : inner_code)));
  put(&acquisition, "detail",
      jstr(outer_status != nullptr && !outer_status->str("detail").empty()
               ? outer_status->str("detail")
               : (inner_status != nullptr ? inner_status->str("detail") : "")));
  put(&acquisition, "inferred", jbool(acquisition_inferred));
  put(&acquisition, "outer", status_object(outer_status, fallback_acquisition,
                                             outer_status == nullptr));
  put(&acquisition, "inner", status_object(inner_status, outer_code,
                                             inner_status == nullptr));

  Json decode_status = jobj();
  put(&decode_status, "code", jstr(decode_code));
  put(&decode_status, "partial", jbool(decoded.boolean_or("partial")));
  put(&decode_status, "truncated", jbool(decoded.boolean_or("truncated")));

  Json decode_error = jnull();
  if (!validation_error.empty()) {
    decode_error = jobj();
    put(&decode_error, "code", jstr("observation_validation_error"));
    put(&decode_error, "detail", jstr(validation_error));
  } else if (!legacy_raw && !decoded.is_null("error")) {
    decode_error = *decoded.find("error");
  }

  Json capture = jobj();
  put(&capture, "source_command", jstr(source_command));
  put(&capture, "sequence", acq.find("sequence") != nullptr ? *acq.find("sequence") : jnull());
  put(&capture, "frame_index",
      acq.find("frame_index") != nullptr ? *acq.find("frame_index") : jnull());
  put(&capture, "phase", jstr(acq.str("phase", "frame_end")));
  put(&capture, "machine", acq.find("machine") != nullptr ? *acq.find("machine") : jobj());
  put(&capture, "generation", jnum_u64(acq.u64("generation")));
  put(&capture, "catalog_digest", jstr(acq.str("catalog_digest")));

  Json target = jobj();
  put(&target, "device_key", jstr(acq.str("device_key")));
  put(&target, "kind", jstr(acq.str("target_kind")));
  put(&target, "key", jstr(acq.str("target_key")));
  put(&target, "resolved_target",
      jstr(acq.str("device_key") + "." + acq.str("target_key")));
  put(&target, "descriptor_version",
      jstr(acq.str("descriptor_version",
                   descriptor_device != nullptr
                       ? descriptor_device->str("schema_version")
                       : "")));
  put(&target, "device_type",
      jstr(descriptor_device != nullptr ? descriptor_device->str("type_key") : ""));
  put(&target, "device_meaning",
      jstr(descriptor_device != nullptr ? descriptor_device->str("meaning") : ""));
  put(&target, "target_meaning",
      jstr(descriptor_target != nullptr ? descriptor_target->str("meaning") : ""));
  // Compatibility aliases used by the already-shipped phase-4 client.
  put(&target, "target_kind", jstr(acq.str("target_kind")));
  put(&target, "target_key", jstr(acq.str("target_key")));

  Json raw = jobj();
  put(&raw, "offset_bytes", jnum_u64(acq.u64("offset_bytes")));
  put(&raw, "logical_length_bytes", jnum_u64(acq.u64("logical_length_bytes")));
  put(&raw, "byte_count", jnum_u64(bytes.size()));
  put(&raw, "valid_byte_count", jnum_u64(decoded.u64("valid_byte_count", bytes.size())));
  const Json* valid_ranges = acq.find("valid_ranges");
  if (valid_ranges == nullptr) valid_ranges = decoded.find("valid_ranges");
  put(&raw, "valid_ranges", valid_ranges != nullptr ? *valid_ranges : jarr());
  put(&raw, "sha256", jstr(computed_sha));
  std::string artifact_ref;
  if (const Json* refs = acq.find("artifact_refs")) artifact_ref = refs->str("dump_bin");
  put(&raw, "artifact_ref",
      artifact_root_relative(artifact_ref) ? jstr(artifact_ref) : jnull());

  Json normalized_decoded = jnull();
  if (!legacy_raw && validation_error.empty() && acquisition_ok && decode_code != "error") {
    normalized_decoded = jobj();
    put(&normalized_decoded, "device_type",
        jstr(descriptor_device != nullptr ? descriptor_device->str("type_key") : ""));
    put(&normalized_decoded, "device_meaning",
        jstr(descriptor_device != nullptr ? descriptor_device->str("meaning") : ""));
    put(&normalized_decoded, "target_meaning",
        jstr(descriptor_target != nullptr ? descriptor_target->str("meaning") : ""));
    put(&normalized_decoded, "endian", jstr(decoded.str("endian")));
    put(&normalized_decoded, "entries", normalized_entries);
  }

  Json obs = jobj();
  put(&obs, "schema", jstr("cscp.debug.observation/v1"));
  put(&obs, "format", jstr("cscp.debug.observation/v1"));
  put(&obs, "request_id", jstr(acq.str("request_id")));
  put(&obs, "capture", std::move(capture));
  put(&obs, "target", std::move(target));
  put(&obs, "status", jstr(overall_status));
  put(&obs, "acquisition", acquisition);
  put(&obs, "decode_status", std::move(decode_status));
  put(&obs, "decode_error", std::move(decode_error));
  put(&obs, "raw", raw);
  put(&obs, "decoded", std::move(normalized_decoded));
  // Compatibility aliases contain no raw bytes or host paths.
  put(&obs, "generation", jnum_u64(acq.u64("generation")));
  put(&obs, "catalog_digest", jstr(acq.str("catalog_digest")));
  put(&obs, "frame_index",
      acq.find("frame_index") != nullptr ? *acq.find("frame_index") : jnull());
  put(&obs, "sequence", acq.find("sequence") != nullptr ? *acq.find("sequence") : jnull());
  put(&obs, "provider_status", acquisition);
  put(&obs, "bytes", raw);
  put(&obs, "relevant_fields", std::move(relevant));
  put(&obs, "changed_fields", std::move(changed));
  put(&obs, "unknown_fields", std::move(unknown));
  put(&obs, "warnings", std::move(warnings));

  std::string out;
  write_json(&out, obs, 0);
  std::cout << out << "\n";
  return 0;
}
