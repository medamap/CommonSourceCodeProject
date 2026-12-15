#include "mac_cp_media.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <sstream>
#include <system_error>

namespace neo::mac {
namespace {

Status invalid(const std::string& detail) {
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

bool parse_u32(const std::string& raw, std::uint32_t* out) {
  if (out == nullptr) return false;
  const std::string s = trim_ascii(raw);
  if (s.empty() || s[0] == '-') return false;
  char* end = nullptr;
  const unsigned long long val = std::strtoull(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != '\0' || val > 0xFFFFFFFFULL) return false;
  *out = static_cast<std::uint32_t>(val);
  return true;
}

bool parse_i32(const std::string& raw, std::int32_t* out) {
  if (out == nullptr) return false;
  const std::string s = trim_ascii(raw);
  if (s.empty()) return false;
  char* end = nullptr;
  const long long value = std::strtoll(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != '\0' ||
      value < std::numeric_limits<std::int32_t>::min() ||
      value > std::numeric_limits<std::int32_t>::max()) {
    return false;
  }
  *out = static_cast<std::int32_t>(value);
  return true;
}

bool parse_d88_type(const std::string& raw, std::uint8_t* out) {
  if (out == nullptr) return false;
  std::string s = trim_ascii(raw);
  if (s.empty() || s[0] == '-') return false;
  int base = 10;
  if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s.erase(0, 2);
    base = 16;
  }
  if (s.empty()) return false;
  char* end = nullptr;
  const unsigned long long value = std::strtoull(s.c_str(), &end, base);
  if (end == s.c_str() || *end != '\0' || value > 0xFFu ||
      (value != 0x00u && value != 0x10u && value != 0x20u)) {
    return false;
  }
  *out = static_cast<std::uint8_t>(value);
  return true;
}

bool parse_bool(const std::string& raw, bool* out) {
  if (out == nullptr) return false;
  const std::string value = to_lower_ascii(trim_ascii(raw));
  if (value == "true" || value == "1") {
    *out = true;
    return true;
  }
  if (value == "false" || value == "0") {
    *out = false;
    return true;
  }
  return false;
}

// Parses either whitespace-separated `key=value` pairs (with double-quoted
// values for paths containing spaces) or a flat JSON object, matching
// `MacControlController` and `MacObserveController`.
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

std::string format_media_reply_json(const MacMediaCommandReply& r,
                                    bool include_recent) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":" << json_string(r.command) << ",";
  os << "\"request_id\":" << json_string(r.request_id) << ",";
  os << "\"status\":" << json_string(r.status.ok() ? "ok" : "error") << ",";
  os << "\"kind\":" << json_string(media_kind_canonical_id(r.kind)) << ",";
  os << "\"slot\":" << r.slot << ",";
  os << "\"bank\":" << r.bank << ",";
  os << "\"occupied\":" << (r.occupied ? "true" : "false") << ",";
  os << "\"vm_inserted\":" << (r.vm_inserted ? "true" : "false") << ",";
  os << "\"path\":" << (r.path.empty() ? "null" : json_string(r.path)) << ",";
  os << "\"label\":" << (r.label.empty() ? "null" : json_string(r.label)) << ",";
  if (r.command == "media.create") {
    os << "\"created_path\":"
       << (r.created_path.empty() ? "null" : json_string(r.created_path)) << ",";
    os << "\"file_size_bytes\":"
       << (r.has_file_size ? std::to_string(r.file_size_bytes) : "null") << ",";
  }
  os << "\"operation_layer\":\"MacMediaController/MediaManager/IMediaPort\",";
  if (include_recent) {
    os << "\"recent\":[";
    for (std::size_t i = 0; i < r.recent.size(); ++i) {
      if (i > 0) os << ",";
      os << json_string(r.recent[i]);
    }
    os << "],";
  }
  os << "\"frame_index\":" << r.frame_index << ",";
  if (!r.status.ok()) {
    os << "\"error\":{\"code\":" << json_string(status_code_name(r.status.code))
       << ",\"detail\":" << json_string(r.status.detail) << "}";
  } else {
    os << "\"error\":null";
  }
  os << "}";
  return os.str();
}

void populate_slot_snapshot(MacMediaController* media,
                            media::MediaKind kind,
                            std::uint32_t slot,
                            MacMediaCommandReply* reply) {
  if (media == nullptr || reply == nullptr) return;
  const auto st = media->manager().state(kind, slot);
  if (st.status.ok() && st.value.has_value()) {
    reply->occupied = st.value->occupied;
    reply->path = st.value->path;
    reply->label = st.value->label;
    reply->bank = st.value->bank;
  }
  reply->recent = media->manager().recent_items(kind, slot);
  if (media->port() != nullptr) {
    const auto port_st = media->port()->query(kind, slot);
    if (port_st.status.ok() && port_st.value.has_value()) {
      reply->vm_inserted = port_st.value->occupied;
    }
  }
}

} // namespace

const char* media_kind_canonical_id(media::MediaKind kind) {
  switch (kind) {
    case media::MediaKind::Floppy: return "floppy";
    case media::MediaKind::HardDisk: return "hard_disk";
    case media::MediaKind::CompactDisc: return "compact_disc";
    case media::MediaKind::Cartridge: return "cartridge";
    case media::MediaKind::MemoryCard: return "memory_card";
    case media::MediaKind::Tape: return "tape";
    case media::MediaKind::LaserDisc: return "laser_disc";
    case media::MediaKind::QuickDisk: return "quick_disk";
    case media::MediaKind::Bubble: return "bubble";
  }
  return "floppy";
}

std::optional<media::MediaKind> parse_media_kind_token(const std::string& raw) {
  const std::string s = to_lower_ascii(trim_ascii(raw));
  if (s.empty() || s == "floppy" || s == "fd" || s == "fdd" || s == "floppy_disk") {
    return media::MediaKind::Floppy;
  }
  if (s == "hard_disk" || s == "hd" || s == "hdd" || s == "harddisk" || s == "sasi") {
    return media::MediaKind::HardDisk;
  }
  if (s == "tape" || s == "cmt" || s == "cassette") {
    return media::MediaKind::Tape;
  }
  if (s == "compact_disc" || s == "cd" || s == "cdrom") {
    return media::MediaKind::CompactDisc;
  }
  if (s == "quick_disk" || s == "qd" || s == "quickdisk") {
    return media::MediaKind::QuickDisk;
  }
  if (s == "cartridge" || s == "cart") {
    return media::MediaKind::Cartridge;
  }
  if (s == "memory_card" || s == "memcard" || s == "binary") {
    return media::MediaKind::MemoryCard;
  }
  if (s == "laser_disc" || s == "ld" || s == "laserdisc") {
    return media::MediaKind::LaserDisc;
  }
  if (s == "bubble" || s == "bubble_casette" || s == "bubble_cassette") {
    return media::MediaKind::Bubble;
  }
  return std::nullopt;
}

MacMediaControlController::MacMediaControlController(MacMediaController* media)
    : media_(media) {}

Result<std::unique_ptr<MacMediaControlController>> MacMediaControlController::create(
    MacMediaController* media) {
  if (media == nullptr) {
    return {invalid("MacMediaController is required for MacMediaControlController"),
            std::nullopt};
  }
  return {Status{},
          std::unique_ptr<MacMediaControlController>(new MacMediaControlController(media))};
}

MacMediaCommandReply MacMediaControlController::mount_media(
    const MacMediaMountRequest& request, std::uint64_t frame_index) {
  ++handled_mount_commands_;
  MacMediaCommandReply reply;
  reply.command = "media.mount";
  reply.request_id = request.request_id;
  reply.kind = request.kind;
  reply.slot = request.slot;
  reply.bank = request.bank;
  reply.frame_index = frame_index;

  if (media_ == nullptr) {
    reply.status = Status{Status::Unavailable, "media controller is not attached"};
    reply.json_payload = format_media_reply_json(reply, false);
    return reply;
  }

  reply.status = media_->open_media(request.kind, request.slot, request.path, request.bank);
  populate_slot_snapshot(media_, request.kind, request.slot, &reply);
  reply.json_payload = format_media_reply_json(reply, false);
  return reply;
}

MacMediaCommandReply MacMediaControlController::create_media(
    const MacMediaCreateRequest& request, std::uint64_t frame_index) {
  ++handled_create_commands_;
  MacMediaCommandReply reply;
  reply.command = "media.create";
  reply.request_id = request.request_id;
  reply.kind = request.kind;
  reply.slot = request.slot;
  reply.path = request.path;
  reply.frame_index = frame_index;

  auto finish = [&]() {
    reply.json_payload = format_media_reply_json(reply, false);
    return reply;
  };
  if (media_ == nullptr) {
    reply.status = Status{Status::Unavailable, "media controller is not attached"};
    return finish();
  }
  if (request.kind != media::MediaKind::Floppy &&
      request.kind != media::MediaKind::HardDisk) {
    reply.status = invalid("media.create kind must be floppy or hard_disk");
    return finish();
  }
  if (request.path.empty() || !std::filesystem::path(request.path).is_absolute()) {
    reply.status = invalid("media.create requires an absolute path");
    return finish();
  }
  if (request.kind == media::MediaKind::Floppy &&
      request.d88_type != 0x00u && request.d88_type != 0x10u &&
      request.d88_type != 0x20u) {
    reply.status = invalid("media.create d88_type must be 0x00, 0x10, or 0x20");
    return finish();
  }
  if (request.mount &&
      request.slot >= media_->manager().profile().slot_count(request.kind)) {
    reply.status = invalid("the machine has no such media drive");
    return finish();
  }
  auto* blank_port = dynamic_cast<IMacBlankMediaPort*>(media_->port());
  if (blank_port == nullptr) {
    reply.status = Status{Status::Unsupported,
                          "the active media port cannot create blank disks"};
    return finish();
  }

  std::error_code filesystem_error;
  const bool target_exists = std::filesystem::exists(
      std::filesystem::path(request.path), filesystem_error);
  if (filesystem_error) {
    reply.status = Status{Status::Unavailable,
                          "cannot inspect media.create target: " + filesystem_error.message()};
    return finish();
  }
  if (target_exists && !request.overwrite) {
    reply.status = invalid(
        "media.create target already exists; set overwrite=true to replace it");
    return finish();
  }

  if (request.kind == media::MediaKind::Floppy) {
    reply.status = blank_port->create_blank_floppy(
        request.path, request.d88_type, request.overwrite);
  } else {
    reply.status = blank_port->create_blank_hard_disk(
        request.path, request.hard_disk_geometry, request.overwrite);
  }
  if (!reply.status.ok()) return finish();

  reply.created_path = request.path;
  reply.path = request.path;
  filesystem_error.clear();
  const std::uintmax_t file_size = std::filesystem::file_size(
      std::filesystem::path(request.path), filesystem_error);
  if (filesystem_error) {
    reply.status = Status{Status::Unavailable,
                          "blank media was created but its file size could not be read: " +
                              filesystem_error.message()};
  } else {
    reply.file_size_bytes = static_cast<std::uint64_t>(file_size);
    reply.has_file_size = true;
  }
  if (request.mount) {
    const Status mounted = media_->open_media(request.kind, request.slot, request.path, 0u);
    populate_slot_snapshot(media_, request.kind, request.slot, &reply);
    if (!mounted.ok()) reply.status = mounted;
  }
  return finish();
}

MacMediaCommandReply MacMediaControlController::eject_media(
    const MacMediaEjectRequest& request, std::uint64_t frame_index) {
  ++handled_eject_commands_;
  MacMediaCommandReply reply;
  reply.command = "media.eject";
  reply.request_id = request.request_id;
  reply.kind = request.kind;
  reply.slot = request.slot;
  reply.frame_index = frame_index;

  if (media_ == nullptr) {
    reply.status = Status{Status::Unavailable, "media controller is not attached"};
    reply.json_payload = format_media_reply_json(reply, false);
    return reply;
  }

  reply.status = media_->close_media(request.kind, request.slot);
  populate_slot_snapshot(media_, request.kind, request.slot, &reply);
  reply.json_payload = format_media_reply_json(reply, false);
  return reply;
}

MacMediaCommandReply MacMediaControlController::query_status(
    const MacMediaStatusRequest& request, std::uint64_t frame_index) {
  ++handled_status_commands_;
  MacMediaCommandReply reply;
  reply.command = "media.status";
  reply.request_id = request.request_id;
  reply.kind = request.kind;
  reply.slot = request.slot;
  reply.frame_index = frame_index;

  if (media_ == nullptr) {
    reply.status = Status{Status::Unavailable, "media controller is not attached"};
    reply.json_payload = format_media_reply_json(reply, true);
    return reply;
  }

  const auto st = media_->manager().state(request.kind, request.slot);
  reply.status = st.status;
  if (st.status.ok() && st.value.has_value()) {
    populate_slot_snapshot(media_, request.kind, request.slot, &reply);
  }
  reply.json_payload = format_media_reply_json(reply, true);
  return reply;
}

MacControlMessage MacMediaControlController::list_slots(
    const std::string& request_id,
    std::optional<media::MediaKind> kind_filter,
    std::uint64_t frame_index) {
  ++handled_list_commands_;
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"media.list\",";
  os << "\"request_id\":" << json_string(request_id) << ",";
  if (media_ == nullptr) {
    os << "\"status\":\"error\",\"slots\":[],\"frame_index\":" << frame_index
       << ",\"error\":{\"code\":\"Unavailable\",\"detail\":\"media controller is not attached\"}}";
    return MacControlMessage{"media.list.reply", os.str()};
  }

  const auto& mgr = media_->manager();
  const auto& profile = mgr.profile();
  os << "\"status\":\"ok\",";
  os << "\"machine_id\":" << json_string(profile.machine_id) << ",";
  os << "\"operation_layer\":\"MacMediaController/MediaManager/IMediaPort\",";
  os << "\"slots\":[";
  bool first_slot = true;
  for (const media::MediaKind kind : mgr.catalog()->kinds()) {
    if (kind_filter.has_value() && *kind_filter != kind) continue;
    const std::uint32_t count = profile.slot_count(kind);
    for (std::uint32_t slot = 0; slot < count; ++slot) {
      if (!first_slot) os << ",";
      first_slot = false;
      const auto st = mgr.state(kind, slot);
      bool occupied = st.status.ok() && st.value.has_value() && st.value->occupied;
      std::string path = (st.status.ok() && st.value.has_value()) ? st.value->path : "";
      std::string label = (st.status.ok() && st.value.has_value()) ? st.value->label : "";
      std::uint32_t bank = (st.status.ok() && st.value.has_value()) ? st.value->bank : 0u;
      bool vm_inserted = false;
      if (media_->port() != nullptr) {
        const auto pst = media_->port()->query(kind, slot);
        if (pst.status.ok() && pst.value.has_value()) {
          vm_inserted = pst.value->occupied;
        }
      }
      const auto recent = mgr.recent_items(kind, slot);
      os << "{";
      os << "\"kind\":" << json_string(media_kind_canonical_id(kind)) << ",";
      os << "\"slot\":" << slot << ",";
      os << "\"occupied\":" << (occupied ? "true" : "false") << ",";
      os << "\"vm_inserted\":" << (vm_inserted ? "true" : "false") << ",";
      os << "\"bank\":" << bank << ",";
      os << "\"path\":" << (path.empty() ? "null" : json_string(path)) << ",";
      os << "\"label\":" << (label.empty() ? "null" : json_string(label)) << ",";
      os << "\"recent\":[";
      for (std::size_t i = 0; i < recent.size(); ++i) {
        if (i > 0) os << ",";
        os << json_string(recent[i]);
      }
      os << "]}";
    }
  }
  os << "],";
  os << "\"frame_index\":" << frame_index << ",";
  os << "\"error\":null}";
  return MacControlMessage{"media.list.reply", os.str()};
}

bool MacMediaControlController::is_media_topic(const std::string& topic) {
  return topic == "media.create" || topic == "media.mount" || topic == "media.open" ||
         topic == "media.insert" || topic == "control.media.mount" ||
         topic == "media.eject" || topic == "media.close" ||
         topic == "media.unmount" || topic == "control.media.eject" ||
         topic == "media.status" || topic == "media.query" || topic == "media.state" ||
         topic == "media.list" || topic == "media.slots" || topic == "media.recent";
}

MacControlMessage MacMediaControlController::dispatch_message(
    const MacControlMessage& message, std::uint64_t frame_index) {
  std::map<std::string, std::string> params;
  const Status parsed = parse_command_params(message.payload, &params);
  auto get_param = [&](const char* a, const char* b = nullptr,
                       const char* c = nullptr) -> std::string {
    auto it = params.find(a);
    if (it != params.end()) return it->second;
    if (b != nullptr) {
      it = params.find(b);
      if (it != params.end()) return it->second;
    }
    if (c != nullptr) {
      it = params.find(c);
      if (it != params.end()) return it->second;
    }
    return std::string();
  };

  if (message.topic == "media.create") {
    MacMediaCreateRequest req;
    req.request_id = get_param("request_id", "id");
    auto make_err = [&](const Status& st) -> MacControlMessage {
      MacMediaCommandReply err;
      err.command = "media.create";
      err.request_id = req.request_id;
      err.kind = req.kind;
      err.slot = req.slot;
      err.path = req.path;
      err.frame_index = frame_index;
      err.status = st;
      err.json_payload = format_media_reply_json(err, false);
      return MacControlMessage{"media.create.reply", err.json_payload};
    };
    if (!parsed.ok()) return make_err(parsed);

    const std::string kind_str = to_lower_ascii(trim_ascii(get_param("kind")));
    if (kind_str == "floppy") {
      req.kind = media::MediaKind::Floppy;
    } else if (kind_str == "hard_disk") {
      req.kind = media::MediaKind::HardDisk;
    } else {
      return make_err(invalid("media.create kind must be floppy or hard_disk"));
    }
    req.path = get_param("path");
    if (req.path.empty()) return make_err(invalid("media.create requires non-empty path"));

    const std::string slot_str = get_param("slot");
    if (!slot_str.empty() && !parse_u32(slot_str, &req.slot)) {
      return make_err(invalid("invalid media slot index: " + slot_str));
    }
    const std::string mount_str = get_param("mount");
    if (!mount_str.empty() && !parse_bool(mount_str, &req.mount)) {
      return make_err(invalid("media.create mount must be a boolean"));
    }
    const std::string overwrite_str = get_param("overwrite");
    if (!overwrite_str.empty() && !parse_bool(overwrite_str, &req.overwrite)) {
      return make_err(invalid("media.create overwrite must be a boolean"));
    }

    if (req.kind == media::MediaKind::Floppy) {
      const std::string d88_type_str = get_param("d88_type");
      if (d88_type_str.empty() || !parse_d88_type(d88_type_str, &req.d88_type)) {
        return make_err(invalid("media.create floppy requires d88_type 0x00, 0x10, or 0x20"));
      }
    } else {
      const std::string sector_size = get_param("sector_size");
      const std::string sectors = get_param("sectors");
      const std::string surfaces = get_param("surfaces");
      const std::string cylinders = get_param("cylinders");
      if (sector_size.empty() || !parse_i32(sector_size, &req.hard_disk_geometry.sector_size)) {
        return make_err(invalid("media.create hard_disk requires integer sector_size"));
      }
      if (sectors.empty() || !parse_i32(sectors, &req.hard_disk_geometry.sectors)) {
        return make_err(invalid("media.create hard_disk requires integer sectors"));
      }
      if (surfaces.empty() || !parse_i32(surfaces, &req.hard_disk_geometry.surfaces)) {
        return make_err(invalid("media.create hard_disk requires integer surfaces"));
      }
      if (cylinders.empty() || !parse_i32(cylinders, &req.hard_disk_geometry.cylinders)) {
        return make_err(invalid("media.create hard_disk requires integer cylinders"));
      }
    }
    const MacMediaCommandReply reply = create_media(req, frame_index);
    return MacControlMessage{"media.create.reply", reply.json_payload};
  }

  if (message.topic == "media.mount" || message.topic == "media.open" ||
      message.topic == "media.insert" || message.topic == "control.media.mount") {
    MacMediaMountRequest req;
    req.request_id = get_param("request_id", "id");
    auto make_err = [&](const Status& st) -> MacControlMessage {
      MacMediaCommandReply err;
      err.command = "media.mount";
      err.request_id = req.request_id;
      err.kind = req.kind;
      err.slot = req.slot;
      err.bank = req.bank;
      err.frame_index = frame_index;
      err.status = st;
      err.json_payload = format_media_reply_json(err, false);
      return MacControlMessage{"media.mount.reply", err.json_payload};
    };
    if (!parsed.ok()) return make_err(parsed);

    const std::string kind_str = get_param("kind", "media", "type");
    const auto parsed_kind = parse_media_kind_token(kind_str);
    if (!parsed_kind.has_value()) {
      return make_err(invalid("unknown media kind: " + kind_str));
    }
    req.kind = *parsed_kind;

    const std::string slot_str = get_param("slot", "drive", "drv");
    const std::string idx_str = slot_str.empty() ? get_param("index") : slot_str;
    if (!idx_str.empty() && !parse_u32(idx_str, &req.slot)) {
      return make_err(invalid("invalid media slot index: " + idx_str));
    }

    const std::string bank_str = get_param("bank");
    if (!bank_str.empty() && !parse_u32(bank_str, &req.bank)) {
      return make_err(invalid("invalid media bank index: " + bank_str));
    }

    req.path = get_param("path", "file");
    if (req.path.empty()) {
      return make_err(invalid("media.mount requires non-empty path"));
    }

    const MacMediaCommandReply reply = mount_media(req, frame_index);
    return MacControlMessage{"media.mount.reply", reply.json_payload};
  }

  if (message.topic == "media.eject" || message.topic == "media.close" ||
      message.topic == "media.unmount" || message.topic == "control.media.eject") {
    MacMediaEjectRequest req;
    req.request_id = get_param("request_id", "id");
    auto make_err = [&](const Status& st) -> MacControlMessage {
      MacMediaCommandReply err;
      err.command = "media.eject";
      err.request_id = req.request_id;
      err.kind = req.kind;
      err.slot = req.slot;
      err.frame_index = frame_index;
      err.status = st;
      err.json_payload = format_media_reply_json(err, false);
      return MacControlMessage{"media.eject.reply", err.json_payload};
    };
    if (!parsed.ok()) return make_err(parsed);

    const std::string kind_str = get_param("kind", "media", "type");
    const auto parsed_kind = parse_media_kind_token(kind_str);
    if (!parsed_kind.has_value()) {
      return make_err(invalid("unknown media kind: " + kind_str));
    }
    req.kind = *parsed_kind;

    const std::string slot_str = get_param("slot", "drive", "drv");
    const std::string idx_str = slot_str.empty() ? get_param("index") : slot_str;
    if (!idx_str.empty() && !parse_u32(idx_str, &req.slot)) {
      return make_err(invalid("invalid media slot index: " + idx_str));
    }

    const MacMediaCommandReply reply = eject_media(req, frame_index);
    return MacControlMessage{"media.eject.reply", reply.json_payload};
  }

  if (message.topic == "media.status" || message.topic == "media.query" ||
      message.topic == "media.state") {
    MacMediaStatusRequest req;
    req.request_id = get_param("request_id", "id");
    auto make_err = [&](const Status& st) -> MacControlMessage {
      MacMediaCommandReply err;
      err.command = "media.status";
      err.request_id = req.request_id;
      err.kind = req.kind;
      err.slot = req.slot;
      err.frame_index = frame_index;
      err.status = st;
      err.json_payload = format_media_reply_json(err, true);
      return MacControlMessage{"media.status.reply", err.json_payload};
    };
    if (!parsed.ok()) return make_err(parsed);

    const std::string kind_str = get_param("kind", "media", "type");
    const auto parsed_kind = parse_media_kind_token(kind_str);
    if (!parsed_kind.has_value()) {
      return make_err(invalid("unknown media kind: " + kind_str));
    }
    req.kind = *parsed_kind;

    const std::string slot_str = get_param("slot", "drive", "drv");
    const std::string idx_str = slot_str.empty() ? get_param("index") : slot_str;
    if (!idx_str.empty() && !parse_u32(idx_str, &req.slot)) {
      return make_err(invalid("invalid media slot index: " + idx_str));
    }

    const MacMediaCommandReply reply = query_status(req, frame_index);
    return MacControlMessage{"media.status.reply", reply.json_payload};
  }

  if (message.topic == "media.list" || message.topic == "media.slots" ||
      message.topic == "media.recent") {
    const std::string request_id = get_param("request_id", "id");
    if (!parsed.ok()) {
      std::ostringstream os;
      os << "{\"protocol_version\":1,\"command\":\"media.list\",\"request_id\":"
         << json_string(request_id)
         << ",\"status\":\"error\",\"slots\":[],\"frame_index\":" << frame_index
         << ",\"error\":{\"code\":" << json_string(status_code_name(parsed.code))
         << ",\"detail\":" << json_string(parsed.detail) << "}}";
      return MacControlMessage{"media.list.reply", os.str()};
    }
    std::optional<media::MediaKind> filter;
    const std::string kind_str = get_param("kind", "media", "type");
    if (!kind_str.empty()) {
      const auto parsed_kind = parse_media_kind_token(kind_str);
      if (!parsed_kind.has_value()) {
        std::ostringstream os;
        os << "{\"protocol_version\":1,\"command\":\"media.list\",\"request_id\":"
           << json_string(request_id)
           << ",\"status\":\"error\",\"slots\":[],\"frame_index\":" << frame_index
           << ",\"error\":{\"code\":\"InvalidArgument\",\"detail\":"
           << json_string("unknown media kind: " + kind_str) << "}}";
        return MacControlMessage{"media.list.reply", os.str()};
      }
      filter = *parsed_kind;
    }
    return list_slots(request_id, filter, frame_index);
  }

  return MacControlMessage{
      "media.error",
      "{\"protocol_version\":1,\"status\":\"error\",\"error\":{\"code\":\"Unsupported\","
      "\"detail\":\"unknown media topic: " + json_escape(message.topic) + "\"}}"};
}

void MacMediaControlController::on_frame_begin(const MacStepFrame& frame,
                                               MacMessageQueue* inbox) {
  if (inbox == nullptr || inbox->empty()) return;

  std::deque<MacControlMessage> media_messages;
  std::deque<MacControlMessage> passthrough;
  MacControlMessage msg;
  while (inbox->pop(&msg)) {
    if (is_media_topic(msg.topic)) {
      media_messages.push_back(std::move(msg));
    } else {
      passthrough.push_back(std::move(msg));
    }
  }
  while (!passthrough.empty()) {
    inbox->push(std::move(passthrough.front()));
    passthrough.pop_front();
  }

  // Execute media mount/eject at frame start so the VM runs this frame with
  // the newly mounted/ejected medium; emit replies onto outbox at frame end.
  while (!media_messages.empty()) {
    MacControlMessage current = std::move(media_messages.front());
    media_messages.pop_front();
    pending_replies_.push_back(dispatch_message(current, frame.index));
  }
}

void MacMediaControlController::on_frame_end(const MacStepFrame& frame,
                                             MacMessageQueue* outbox) {
  (void)frame;
  if (pending_replies_.empty()) return;
  while (!pending_replies_.empty()) {
    MacControlMessage reply = std::move(pending_replies_.front());
    pending_replies_.pop_front();
    if (outbox != nullptr) {
      outbox->push(std::move(reply));
    }
  }
}

} // namespace neo::mac
