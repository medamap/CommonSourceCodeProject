#include "mac_state.hpp"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace neo::mac {
namespace {

Status invalid(const std::string& detail) {
  return Status{Status::InvalidArgument, detail};
}

Status io_error(const std::string& detail) {
  return Status{Status::Unavailable, detail};
}

bool valid_slot(int slot) { return slot >= 0 && slot < kStateSlotCount; }

std::string normalize_directory(std::string dir) {
  while (dir.size() > 1 && dir.back() == '/') {
    dir.pop_back();
  }
  return dir;
}

std::string join_path(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
  if (dir.back() == '/') return dir + name;
  return dir + "/" + name;
}

std::string parent_directory(const std::string& path) {
  const std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return std::string();
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

bool stat_regular_file(const std::string& path,
                       std::int64_t* mtime_sec,
                       std::uint64_t* size_bytes) {
  if (path.empty()) return false;
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) return false;
  if (!S_ISREG(st.st_mode)) return false;
  if (mtime_sec != nullptr) *mtime_sec = static_cast<std::int64_t>(st.st_mtime);
  if (size_bytes != nullptr) {
    *size_bytes = st.st_size >= 0 ? static_cast<std::uint64_t>(st.st_size) : 0u;
  }
  return true;
}

} // namespace

std::optional<MacStateMenuCommand> parse_state_menu_command(const std::string& command) {
  constexpr const char* kSavePrefix = "ID_SAVE_STATE";
  constexpr const char* kLoadPrefix = "ID_LOAD_STATE";
  const std::size_t prefix_len = std::strlen(kSavePrefix);
  if (command.size() != prefix_len + 1) return std::nullopt;
  const char digit = command[prefix_len];
  if (digit < '0' || digit > '9') return std::nullopt;
  const int slot = static_cast<int>(digit - '0');
  if (command.compare(0, prefix_len, kSavePrefix) == 0) {
    return MacStateMenuCommand{MacStateMenuAction::Save, slot};
  }
  if (command.compare(0, prefix_len, kLoadPrefix) == 0) {
    return MacStateMenuCommand{MacStateMenuAction::Load, slot};
  }
  return std::nullopt;
}

Status write_state_thumbnail_scr(const std::string& file_path,
                                 std::uint32_t width,
                                 std::uint32_t height,
                                 const ByteBuffer& rgba8888) {
  if (file_path.empty()) return invalid("thumbnail path is empty");
  if (width == 0 || height == 0 || width > 0xFFFFu || height > 0xFFFFu) {
    return invalid("thumbnail dimensions out of uint16 range");
  }
  const std::size_t pixel_count = static_cast<std::size_t>(width) * height;
  if (rgba8888.size() < pixel_count * 4u) {
    return invalid("RGBA8888 frame buffer is smaller than width * height * 4");
  }

  // Android .scr<slot> layout:
  //   4-byte LE header (uint16_t width, uint16_t height)
  //   followed by bottom-up RGB565 LE pixels (row 0 in file = bottom scanline).
  ByteBuffer payload(4u + pixel_count * 2u, 0u);
  payload[0] = static_cast<std::uint8_t>(width & 0xFFu);
  payload[1] = static_cast<std::uint8_t>((width >> 8) & 0xFFu);
  payload[2] = static_cast<std::uint8_t>(height & 0xFFu);
  payload[3] = static_cast<std::uint8_t>((height >> 8) & 0xFFu);

  std::size_t out = 4u;
  for (std::uint32_t file_row = 0; file_row < height; ++file_row) {
    const std::uint32_t src_y = height - 1u - file_row;
    const std::size_t row_base = static_cast<std::size_t>(src_y) * width * 4u;
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::size_t idx = row_base + static_cast<std::size_t>(x) * 4u;
      const std::uint16_t r5 = static_cast<std::uint16_t>(rgba8888[idx + 0] >> 3);
      const std::uint16_t g6 = static_cast<std::uint16_t>(rgba8888[idx + 1] >> 2);
      const std::uint16_t b5 = static_cast<std::uint16_t>(rgba8888[idx + 2] >> 3);
      const std::uint16_t rgb565 =
          static_cast<std::uint16_t>((r5 << 11) | (g6 << 5) | b5);
      payload[out++] = static_cast<std::uint8_t>(rgb565 & 0xFFu);
      payload[out++] = static_cast<std::uint8_t>((rgb565 >> 8) & 0xFFu);
    }
  }

  std::FILE* fp = std::fopen(file_path.c_str(), "wb");
  if (fp == nullptr) {
    return io_error("failed to open thumbnail file for writing: " + file_path);
  }
  const std::size_t written = std::fwrite(payload.data(), 1, payload.size(), fp);
  const int closed = std::fclose(fp);
  if (written != payload.size() || closed != 0) {
    return io_error("failed to write thumbnail file: " + file_path);
  }
  return Status{};
}

Result<StateThumbnail> read_state_thumbnail_scr(const std::string& file_path) {
  if (file_path.empty()) {
    return {invalid("thumbnail path is empty"), std::nullopt};
  }
  std::FILE* fp = std::fopen(file_path.c_str(), "rb");
  if (fp == nullptr) {
    return {io_error("failed to open thumbnail file: " + file_path), std::nullopt};
  }
  std::uint8_t header[4] = {0, 0, 0, 0};
  if (std::fread(header, 1, sizeof(header), fp) != sizeof(header)) {
    std::fclose(fp);
    return {invalid("thumbnail header is truncated"), std::nullopt};
  }
  const std::uint16_t width = static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(header[0]) |
      (static_cast<std::uint16_t>(header[1]) << 8));
  const std::uint16_t height = static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(header[2]) |
      (static_cast<std::uint16_t>(header[3]) << 8));
  if (width == 0 || height == 0) {
    std::fclose(fp);
    return {invalid("thumbnail dimensions are zero"), std::nullopt};
  }

  const std::size_t pixel_count = static_cast<std::size_t>(width) * height;
  const std::size_t payload_bytes = pixel_count * 2u;
  ByteBuffer raw(payload_bytes, 0u);
  if (std::fread(raw.data(), 1, payload_bytes, fp) != payload_bytes) {
    std::fclose(fp);
    return {invalid("thumbnail pixel payload is truncated"), std::nullopt};
  }
  std::uint8_t extra = 0;
  const bool has_trailing = (std::fread(&extra, 1, 1, fp) == 1);
  std::fclose(fp);
  if (has_trailing) {
    return {invalid("thumbnail file contains unexpected trailing bytes"), std::nullopt};
  }

  StateThumbnail thumb;
  thumb.width = width;
  thumb.height = height;
  thumb.rgba8888.resize(pixel_count * 4u, 0u);

  // Decode bottom-up RGB565 LE into top-down RGBA8888 matching
  // EmulatorActivity.java decodeCustomImageFile().
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::uint32_t inv_y = height - 1u - y;
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::size_t src = (static_cast<std::size_t>(inv_y) * width + x) * 2u;
      const std::uint16_t rgb565 = static_cast<std::uint16_t>(
          static_cast<std::uint16_t>(raw[src]) |
          (static_cast<std::uint16_t>(raw[src + 1u]) << 8));
      const std::uint8_t r = static_cast<std::uint8_t>(((rgb565 >> 11) & 0x1Fu) << 3);
      const std::uint8_t g = static_cast<std::uint8_t>(((rgb565 >> 5) & 0x3Fu) << 2);
      const std::uint8_t b = static_cast<std::uint8_t>((rgb565 & 0x1Fu) << 3);
      const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4u;
      thumb.rgba8888[dst + 0] = r;
      thumb.rgba8888[dst + 1] = g;
      thumb.rgba8888[dst + 2] = b;
      thumb.rgba8888[dst + 3] = 0xFFu;
    }
  }
  return {Status{}, std::move(thumb)};
}

std::string format_state_timestamp(std::int64_t epoch_sec) {
  const std::time_t ts = static_cast<std::time_t>(epoch_sec);
  std::tm local_tm{};
  if (::localtime_r(&ts, &local_tm) == nullptr) {
    return std::string();
  }
  char buf[64];
  if (std::strftime(buf, sizeof(buf), "%Y-%m-%d  %H:%M:%S", &local_tm) == 0) {
    return std::string();
  }
  return std::string(buf);
}

MacStateController::MacStateController(IMacVmState* vm_state,
                                       const IMacFrameProvider* frame_source,
                                       std::string state_directory,
                                       std::string config_name)
    : vm_state_(vm_state),
      frame_source_(frame_source),
      state_directory_(normalize_directory(std::move(state_directory))),
      config_name_(std::move(config_name)) {}

Result<std::unique_ptr<MacStateController>> MacStateController::create(
    IMacVmState* vm_state,
    const IMacFrameProvider* frame_source,
    const MacStateOptions& options) {
  if (vm_state == nullptr) {
    return {invalid("state controller requires a non-null IMacVmState"), std::nullopt};
  }
  std::string cfg = options.config_name;
  if (cfg.empty()) cfg = vm_state->state_config_name();
  if (cfg.empty()) cfg = "state";
  auto controller = std::unique_ptr<MacStateController>(
      new MacStateController(vm_state, frame_source, options.state_directory, std::move(cfg)));
  return {Status{}, std::move(controller)};
}

std::string MacStateController::state_path(int slot) const {
  if (!valid_slot(slot)) return std::string();
  if (!state_directory_.empty()) {
    return join_path(state_directory_, config_name_ + ".sta" + std::to_string(slot));
  }
  if (vm_state_ != nullptr) {
    const std::string core_path = vm_state_->default_state_file_path(slot);
    if (!core_path.empty()) return core_path;
  }
  return config_name_ + ".sta" + std::to_string(slot);
}

std::string MacStateController::thumbnail_path(int slot) const {
  if (!valid_slot(slot)) return std::string();
  if (!state_directory_.empty()) {
    return join_path(state_directory_, config_name_ + ".scr" + std::to_string(slot));
  }
  const std::string st_path = state_path(slot);
  const std::string dir = parent_directory(st_path);
  return join_path(dir, config_name_ + ".scr" + std::to_string(slot));
}

Status MacStateController::save_slot(int slot) {
  if (!valid_slot(slot)) {
    last_error_ = "state slot out of range (expected 0..9)";
    return invalid(last_error_);
  }
  if (vm_state_ == nullptr) {
    last_error_ = "VM state backend is missing";
    return invalid(last_error_);
  }

  const std::string st_path = state_path(slot);
  const std::string th_path = thumbnail_path(slot);
  if (st_path.empty()) {
    last_error_ = "resolved state path is empty";
    record_event(MacStateEvent::Kind::SaveFailed, slot, st_path, th_path, false, last_error_);
    return invalid(last_error_);
  }

  // Record thumbnail first (matching Android ID_SAVE_STATE0..9 handler order:
  // saveImage(...) then emu->save_state(...)).
  bool thumb_written = false;
  if (frame_source_ != nullptr) {
    const auto packet = frame_source_->frame();
    if (packet.status.ok() && packet.value.has_value() &&
        packet.value->vm_frame != nullptr &&
        packet.value->vm_frame->storage != nullptr &&
        packet.value->vm_frame->format == PixelFormat::Rgba8888 &&
        packet.value->vm_frame->width > 0 &&
        packet.value->vm_frame->height > 0) {
      const auto& lease = *packet.value->vm_frame;
      const Status th_status = write_state_thumbnail_scr(
          th_path, lease.width, lease.height, *lease.storage);
      if (!th_status.ok()) {
        last_error_ = th_status.detail;
        record_event(MacStateEvent::Kind::SaveFailed, slot, st_path, th_path, false, last_error_);
        return th_status;
      }
      thumb_written = true;
    }
  }

  const Status saved = vm_state_->save_state_to_file(st_path);
  if (!saved.ok()) {
    last_error_ = saved.detail;
    record_event(MacStateEvent::Kind::SaveFailed, slot, st_path, th_path, thumb_written, last_error_);
    return saved;
  }

  last_error_.clear();
  record_event(MacStateEvent::Kind::Saved, slot, st_path, th_path, thumb_written, "");
  return Status{};
}

Status MacStateController::load_slot(int slot) {
  if (!valid_slot(slot)) {
    last_error_ = "state slot out of range (expected 0..9)";
    return invalid(last_error_);
  }
  if (vm_state_ == nullptr) {
    last_error_ = "VM state backend is missing";
    return invalid(last_error_);
  }

  const std::string st_path = state_path(slot);
  const std::string th_path = thumbnail_path(slot);
  std::int64_t mtime = 0;
  std::uint64_t size = 0;
  if (!stat_regular_file(st_path, &mtime, &size)) {
    last_error_ = "state file does not exist: " + st_path;
    record_event(MacStateEvent::Kind::LoadFailed, slot, st_path, th_path, false, last_error_);
    return io_error(last_error_);
  }

  const Status loaded = vm_state_->load_state_from_file(st_path);
  if (!loaded.ok()) {
    last_error_ = loaded.detail;
    record_event(MacStateEvent::Kind::LoadFailed, slot, st_path, th_path, false, last_error_);
    return loaded;
  }

  last_error_.clear();
  record_event(MacStateEvent::Kind::Loaded, slot, st_path, th_path, false, "");
  return Status{};
}

StateSlotInfo MacStateController::query_slot(int slot) const {
  StateSlotInfo info;
  info.slot = slot;
  if (!valid_slot(slot)) {
    info.menu_label = std::to_string(slot) + ": (Invalid)";
    return info;
  }
  info.state_path = state_path(slot);
  info.thumbnail_path = thumbnail_path(slot);

  std::int64_t mtime = 0;
  std::uint64_t size = 0;
  if (stat_regular_file(info.state_path, &mtime, &size)) {
    info.exists = true;
    info.mtime_epoch_sec = mtime;
    info.state_size_bytes = size;
    info.formatted_timestamp = format_state_timestamp(mtime);
    if (!info.formatted_timestamp.empty()) {
      info.menu_label = std::to_string(slot) + ":  " + info.formatted_timestamp;
    } else {
      info.menu_label = std::to_string(slot) + ": (Saved)";
    }
  } else {
    info.exists = false;
    info.menu_label = std::to_string(slot) + ": (No Data)";
  }

  std::int64_t th_mtime = 0;
  std::uint64_t th_size = 0;
  info.has_thumbnail = stat_regular_file(info.thumbnail_path, &th_mtime, &th_size) && th_size >= 4u;
  return info;
}

std::vector<StateSlotInfo> MacStateController::query_all_slots() const {
  std::vector<StateSlotInfo> slots;
  slots.reserve(kStateSlotCount);
  for (int i = 0; i < kStateSlotCount; ++i) {
    slots.push_back(query_slot(i));
  }
  return slots;
}

Result<StateThumbnail> MacStateController::load_slot_thumbnail(int slot) const {
  if (!valid_slot(slot)) {
    return {invalid("state slot out of range (expected 0..9)"), std::nullopt};
  }
  return read_state_thumbnail_scr(thumbnail_path(slot));
}

bool MacStateController::query_menu_command_state(
    const std::string& command,
    bool* enabled,
    bool* checked,
    bool* radio,
    std::optional<std::string>* dynamic_label) const {
  const auto parsed = parse_state_menu_command(command);
  if (!parsed.has_value()) return false;
  const StateSlotInfo info = query_slot(parsed->slot);
  if (checked != nullptr) *checked = false;
  if (radio != nullptr) *radio = false;
  if (dynamic_label != nullptr) *dynamic_label = info.menu_label;
  if (enabled != nullptr) {
    *enabled = (parsed->action == MacStateMenuAction::Save) ? true : info.exists;
  }
  return true;
}

std::optional<Status> MacStateController::handle_menu_command(const std::string& command) {
  const auto parsed = parse_state_menu_command(command);
  if (!parsed.has_value()) return std::nullopt;
  if (parsed->action == MacStateMenuAction::Save) {
    return save_slot(parsed->slot);
  }
  return load_slot(parsed->slot);
}

void MacStateController::record_event(MacStateEvent::Kind kind,
                                      int slot,
                                      const std::string& state_path,
                                      const std::string& thumbnail_path,
                                      bool thumbnail_written,
                                      const std::string& detail) {
  MacStateEvent event;
  event.kind = kind;
  event.slot = slot;
  event.state_path = state_path;
  event.thumbnail_path = thumbnail_path;
  event.thumbnail_written = thumbnail_written;
  event.detail = detail;
  history_.push_back(std::move(event));
}

} // namespace neo::mac
