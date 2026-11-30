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
//   - provider status vs decode status (kept apart),
//   - target identity with the descriptor of the same moment,
//   - byte provenance (sha256, valid ranges, valid byte count),
//   - relevant_fields: valid fields with meaning, unit and value,
//   - changed_fields: when a previous bundle of the same target is
//     given, fields whose raw value moved (before/after),
//   - unknown_fields: fields the AI must not guess at (invalid,
//     absent from the descriptor, or an unlisted enum value),
//   - warnings: partial/truncated decodes, missing frame stamps,
//     byte hash mismatches, generation changes.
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
Json jnum(double n) {
  Json j;
  j.kind = Json::Kind::Number;
  j.number = n;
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
      if (j.number == static_cast<double>(static_cast<long long>(j.number)) &&
          j.number < 9.0e15 && j.number > -9.0e15) {
        *out += std::to_string(static_cast<long long>(j.number));
      } else {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.17g", j.number);
        *out += buf;
      }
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

std::string coords_key(const Json& coords) {
  std::string out;
  for (const auto& c : coords.items) {
    if (!out.empty()) out += ",";
    out += std::to_string(static_cast<long long>(c.number));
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

  // Descriptor field lookup for the target (meaning / unit / enum).
  struct FieldInfo {
    std::string meaning;
    std::string unit;
    bool has_enum = false;
  };
  std::map<std::string, FieldInfo> field_info;
  if (const Json* devices = catalog.find("devices")) {
    for (const auto& d : devices->items) {
      if (d.str("instance_key") != acq.str("device_key")) continue;
      const Json* targets =
          d.find(acq.str("target_kind") == "region" ? "regions" : "registers");
      if (targets == nullptr) break;
      for (const auto& t : targets->items) {
        if (t.str("key") != acq.str("target_key")) continue;
        if (const Json* fields = t.find("fields")) {
          for (const auto& f : fields->items) {
            FieldInfo info;
            info.meaning = f.str("meaning");
            info.unit = f.str("unit");
            if (const Json* e = f.find("enumeration")) {
              info.has_enum = !e->items.empty();
            }
            field_info[f.str("key")] = info;
          }
        }
      }
    }
  }

  // Previous observation values for changed_fields.
  std::map<std::string, std::pair<std::uint64_t, std::string>> previous;
  std::uint64_t previous_generation = 0;
  bool have_previous = false;
  if (argc == 3) {
    std::string prev_text, prev_acq_text;
    if (read_file(std::string(argv[2]) + "/decoded-live.json", &prev_text) &&
        read_file(std::string(argv[2]) + "/acquisition.json", &prev_acq_text)) {
      Json prev, prev_acq;
      if (parse_json(prev_text, &prev) && parse_json(prev_acq_text, &prev_acq)) {
        have_previous = true;
        previous_generation = prev_acq.u64("generation");
        if (const Json* entries = prev.find("entries")) {
          for (const auto& e : entries->items) {
            const Json* coords = e.find("coords");
            if (coords == nullptr) continue;
            if (const Json* fields = e.find("fields")) {
              for (const auto& f : fields->items) {
                previous[coords_key(*coords) + "|" + f.str("key")] = {
                    f.u64("raw_unsigned"), f.str("formatted")};
              }
            }
          }
        }
      }
    }
  }

  Json warnings = jarr();
  Json relevant = jarr();
  Json changed = jarr();
  Json unknown = jarr();

  if (decoded.boolean_or("partial")) {
    warnings.items.push_back(jstr(
        "decode_partial: some byte ranges were not readable; affected "
        "fields are in unknown_fields"));
  }
  if (decoded.boolean_or("truncated")) {
    warnings.items.push_back(jstr(
        "decode_truncated: the entry list was cut at max_entries"));
  }
  const bool have_frame = acq.find("frame_index") != nullptr;
  if (!have_frame) {
    warnings.items.push_back(
        jstr("frame_sequence_not_recorded: this bundle carries no frame "
             "index or sequence"));
  }
  const std::vector<std::uint8_t> bytes(bin_text.begin(), bin_text.end());
  if (neo::semantic_sha256_hex(neo::Bytes{bytes.data(), bytes.size()}) !=
      decoded.str("raw_sha256")) {
    warnings.items.push_back(
        jstr("bytes_sha_mismatch: dump.bin does not match the decoded "
             "dump's raw_sha256"));
  }
  if (have_previous && previous_generation != acq.u64("generation")) {
    warnings.items.push_back(jstr(
        "generation_changed_since_previous: the device catalog "
        "generation moved between the two dumps"));
  }

  if (const Json* entries = decoded.find("entries")) {
    for (const auto& e : entries->items) {
      const Json* coords = e.find("coords");
      const bool entry_valid = e.boolean_or("valid", true);
      if (const Json* fields = e.find("fields")) {
        for (const auto& f : fields->items) {
          const std::string key = f.str("key");
          const auto info_it = field_info.find(key);
          Json coords_copy = coords != nullptr ? *coords : jarr();
          auto base_item = [&]() {
            Json item = jobj();
            put(&item, "coords", coords_copy);
            put(&item, "key", jstr(key));
            return item;
          };
          if (!entry_valid || !f.boolean_or("valid", true)) {
            Json item = base_item();
            put(&item, "reason", jstr("invalid"));
            put(&item, "raw", jnum(static_cast<double>(f.u64("raw_unsigned"))));
            unknown.items.push_back(std::move(item));
            continue;
          }
          if (info_it == field_info.end()) {
            Json item = base_item();
            put(&item, "reason", jstr("not_in_descriptor"));
            put(&item, "raw", jnum(static_cast<double>(f.u64("raw_unsigned"))));
            put(&item, "formatted", jstr(f.str("formatted")));
            unknown.items.push_back(std::move(item));
            continue;
          }
          if (info_it->second.has_enum && f.is_null("enum_meaning")) {
            Json item = base_item();
            put(&item, "reason", jstr("unlisted_enum_value"));
            put(&item, "raw", jnum(static_cast<double>(f.u64("raw_unsigned"))));
            put(&item, "formatted", jstr(f.str("formatted")));
            unknown.items.push_back(std::move(item));
            continue;
          }
          Json item = base_item();
          put(&item, "meaning", jstr(info_it->second.meaning));
          put(&item, "unit", jstr(info_it->second.unit));
          put(&item, "raw", jnum(static_cast<double>(f.u64("raw_unsigned"))));
          if (f.find("has_scaled_value") != nullptr &&
              f.boolean_or("has_scaled_value")) {
            put(&item, "value",
                jnum(f.find("scaled_value") != nullptr
                         ? f.find("scaled_value")->number
                         : 0));
          } else {
            put(&item, "value",
                jnum(static_cast<double>(f.u64("raw_unsigned"))));
          }
          put(&item, "formatted", jstr(f.str("formatted")));
          if (!f.is_null("enum_meaning")) {
            put(&item, "enum_meaning", jstr(f.str("enum_meaning")));
          }
          relevant.items.push_back(item);

          if (have_previous && coords != nullptr) {
            const auto pit =
                previous.find(coords_key(*coords) + "|" + key);
            if (pit != previous.end() &&
                pit->second.first != f.u64("raw_unsigned")) {
              Json c = base_item();
              put(&c, "meaning", jstr(info_it->second.meaning));
              Json before = jobj();
              put(&before, "raw",
                  jnum(static_cast<double>(pit->second.first)));
              put(&before, "formatted", jstr(pit->second.second));
              put(&c, "before", std::move(before));
              Json after = jobj();
              put(&after, "raw",
                  jnum(static_cast<double>(f.u64("raw_unsigned"))));
              put(&after, "formatted", jstr(f.str("formatted")));
              put(&c, "after", std::move(after));
              changed.items.push_back(std::move(c));
            }
          }
        }
      }
    }
  }

  Json obs = jobj();
  put(&obs, "format", jstr("cscp.debug.observation/v1"));
  put(&obs, "request_id", jstr(acq.str("request_id")));
  put(&obs, "generation", jnum(static_cast<double>(acq.u64("generation"))));
  put(&obs, "catalog_digest", jstr(acq.str("catalog_digest")));
  if (have_frame) {
    put(&obs, "frame_index",
        jnum(static_cast<double>(acq.u64("frame_index"))));
    put(&obs, "sequence", jnum(static_cast<double>(acq.u64("sequence"))));
  } else {
    put(&obs, "frame_index", jnull());
    put(&obs, "sequence", jnull());
  }
  Json target = jobj();
  put(&target, "device_key", jstr(decoded.str("device_key")));
  put(&target, "device_type", jstr(decoded.str("device_type")));
  put(&target, "device_meaning", jstr(decoded.str("device_meaning")));
  put(&target, "target_kind", jstr(decoded.str("target_kind")));
  put(&target, "target_key", jstr(decoded.str("target_key")));
  put(&target, "target_meaning", jstr(decoded.str("target_meaning")));
  put(&obs, "target", std::move(target));
  Json provider = jobj();
  const bool provider_inferred = acq.find("provider_status") == nullptr;
  put(&provider, "code",
      jstr(provider_inferred ? "ok" : acq.str("provider_status")));
  put(&provider, "inferred", jbool(provider_inferred));
  put(&obs, "provider_status", std::move(provider));
  Json decode_status = jobj();
  put(&decode_status, "code", jstr(decoded.str("status")));
  put(&decode_status, "partial", jbool(decoded.boolean_or("partial")));
  put(&decode_status, "truncated", jbool(decoded.boolean_or("truncated")));
  put(&obs, "decode_status", std::move(decode_status));
  Json bytes_section = jobj();
  put(&bytes_section, "sha256", jstr(decoded.str("raw_sha256")));
  put(&bytes_section, "byte_count",
      jnum(static_cast<double>(bytes.size())));
  put(&bytes_section, "valid_byte_count",
      jnum(static_cast<double>(decoded.u64("valid_byte_count"))));
  if (const Json* vr = decoded.find("valid_ranges")) {
    put(&bytes_section, "valid_ranges", *vr);
  }
  put(&obs, "bytes", std::move(bytes_section));
  put(&obs, "relevant_fields", std::move(relevant));
  put(&obs, "changed_fields", std::move(changed));
  put(&obs, "unknown_fields", std::move(unknown));
  put(&obs, "warnings", std::move(warnings));

  std::string out;
  write_json(&out, obs, 0);
  std::cout << out << "\n";
  return 0;
}