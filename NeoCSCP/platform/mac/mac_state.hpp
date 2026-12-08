#pragma once

// Mac frontend state save/load wiring (TEM-0093).
//
// Connects the core FILEIO-based state serialization (EMU::save_state /
// EMU::load_state via IMacVmState) with the Android-compatible slot file
// convention (<config>.sta0..9), RGB565 bottom-up thumbnail recording
// (<config>.scr0..9), local modification-time formatting
// ("<slot>:  YYYY-MM-DD  HH:MM:SS" / "<slot>: (No Data)"), and the Mac
// software menu (ID_SAVE_STATE0..9 / ID_LOAD_STATE0..9).

#include "mac_switch.hpp"
#include "mac_vm.hpp"
#include "neo/render.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// Number of state save/load slots matching CSCP Win32 and Android (0..9).
inline constexpr int kStateSlotCount = 10;

// ---------------------------------------------------------------------------
// Menu command decoding (ID_SAVE_STATE0..9 / ID_LOAD_STATE0..9)
// ---------------------------------------------------------------------------

enum class MacStateMenuAction : std::uint8_t {
  Save = 0,
  Load,
};

struct MacStateMenuCommand {
  MacStateMenuAction action = MacStateMenuAction::Save;
  int slot = 0;  // 0..9
};

// Parses CSCP state menu command keys ("ID_SAVE_STATE0".."ID_SAVE_STATE9",
// "ID_LOAD_STATE0".."ID_LOAD_STATE9"). Returns std::nullopt for other keys.
std::optional<MacStateMenuCommand> parse_state_menu_command(const std::string& command);

// ---------------------------------------------------------------------------
// Android-compatible .scr<slot> thumbnail codec
// ---------------------------------------------------------------------------
//
// Binary layout matching src/Android/android_main.cpp saveImage() and
// EmulatorActivity.java decodeCustomImageFile():
//   - Bytes 0..1: uint16_t width  (little-endian)
//   - Bytes 2..3: uint16_t height (little-endian)
//   - Bytes 4.. : width * height * 2 bytes of RGB565 little-endian pixels
//                 stored bottom-up (file row 0 = bottom scanline of image).

struct StateThumbnail {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  // Canonical top-down premultiplied RGBA8888 (width * height * 4 bytes).
  ByteBuffer rgba8888;
};

// Encodes a top-down RGBA8888 frame into an Android-compatible .scr<slot> file.
Status write_state_thumbnail_scr(const std::string& file_path,
                                 std::uint32_t width,
                                 std::uint32_t height,
                                 const ByteBuffer& rgba8888);

// Decodes an Android-compatible .scr<slot> file into a top-down RGBA8888 image.
Result<StateThumbnail> read_state_thumbnail_scr(const std::string& file_path);

// ---------------------------------------------------------------------------
// Slot metadata & Android-compatible timestamp formatting
// ---------------------------------------------------------------------------

// Formats an epoch timestamp (seconds) in local time as "YYYY-MM-DD  HH:MM:SS"
// (matching Android update_save_state_menu / update_load_state_menu).
std::string format_state_timestamp(std::int64_t epoch_sec);

struct StateSlotInfo {
  int slot = 0;
  bool exists = false;
  std::string state_path;
  std::string thumbnail_path;
  bool has_thumbnail = false;
  std::int64_t mtime_epoch_sec = 0;
  std::uint64_t state_size_bytes = 0;
  std::string formatted_timestamp;
  // "<slot>:  YYYY-MM-DD  HH:MM:SS" when exists, "<slot>: (No Data)" otherwise.
  std::string menu_label;
};

// ---------------------------------------------------------------------------
// Diagnostic event log entry
// ---------------------------------------------------------------------------

struct MacStateEvent {
  enum class Kind : std::uint8_t {
    Saved = 0,
    Loaded,
    SaveFailed,
    LoadFailed,
  };
  Kind kind = Kind::Saved;
  int slot = 0;
  std::string state_path;
  std::string thumbnail_path;
  bool thumbnail_written = false;
  std::string detail;
};

// ---------------------------------------------------------------------------
// Controller options & class
// ---------------------------------------------------------------------------

struct MacStateOptions {
  // Optional directory where <config>.sta<slot> and <config>.scr<slot> are
  // stored. When empty, the core default directory from
  // IMacVmState::default_state_file_path(slot) is used.
  std::string state_directory;
  // Optional machine config prefix override (e.g. "x1"). When empty, uses
  // IMacVmState::state_config_name().
  std::string config_name;
};

class MacStateController {
 public:
  static Result<std::unique_ptr<MacStateController>> create(
      IMacVmState* vm_state,
      const IMacFrameProvider* frame_source,
      const MacStateOptions& options = {});

  ~MacStateController() = default;
  MacStateController(const MacStateController&) = delete;
  MacStateController& operator=(const MacStateController&) = delete;

  // Resolves the state (.sta<slot>) and thumbnail (.scr<slot>) paths for slot 0..9.
  std::string state_path(int slot) const;
  std::string thumbnail_path(int slot) const;
  const std::string& config_name() const { return config_name_; }

  // Saves current VM state to slot 0..9 and records its .scr<slot> thumbnail
  // (when a frame is available from `frame_source_`).
  Status save_slot(int slot);

  // Loads VM state from slot 0..9.
  Status load_slot(int slot);

  // Queries live filesystem metadata (existence, size, mtime, formatted date,
  // menu label, thumbnail presence) for a slot or all 10 slots.
  StateSlotInfo query_slot(int slot) const;
  std::vector<StateSlotInfo> query_all_slots() const;

  // Decodes the recorded .scr<slot> thumbnail for slot 0..9, if present.
  Result<StateThumbnail> load_slot_thumbnail(int slot) const;

  // Menu integration hooks matching MacMenuController's contract:
  //   - query_menu_command_state: supplies Android-style datetime labels and
  //     enabled states (Save always enabled; Load enabled iff slot exists).
  //     Returns false for non-state commands.
  //   - handle_menu_command: executes save_slot/load_slot for state commands.
  //     Returns std::nullopt for non-state commands.
  bool query_menu_command_state(const std::string& command,
                                bool* enabled,
                                bool* checked,
                                bool* radio,
                                std::optional<std::string>* dynamic_label) const;
  std::optional<Status> handle_menu_command(const std::string& command);

  // Diagnostic event history.
  const std::vector<MacStateEvent>& event_history() const { return history_; }
  void clear_event_history() { history_.clear(); }
  const std::string& last_error() const { return last_error_; }

 private:
  MacStateController(IMacVmState* vm_state,
                     const IMacFrameProvider* frame_source,
                     std::string state_directory,
                     std::string config_name);

  void record_event(MacStateEvent::Kind kind,
                    int slot,
                    const std::string& state_path,
                    const std::string& thumbnail_path,
                    bool thumbnail_written,
                    const std::string& detail);

  IMacVmState* vm_state_ = nullptr;
  const IMacFrameProvider* frame_source_ = nullptr;
  std::string state_directory_;
  std::string config_name_;
  std::vector<MacStateEvent> history_;
  std::string last_error_;
};

} // namespace neo::mac
