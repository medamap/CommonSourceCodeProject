#pragma once

// Control-plane key + AutoKey text input of the Windows port (TEM-0420 slice 5).
//
// `control.key` / `key.send` / `control.key_send`:
//
// The held-state management goes through the shared `neo::LegacyKeyBridge`
// aggregation (link-reused from `neowin_common`, same TU the mac build uses),
// which keys presses by `source_id` and reference-counts each legacy code.
// Unlike the mac `MacControlController` held table (one owner per key name),
// the Windows held table is keyed by (topic domain, virtual key): the same
// key pressed through two topics (e.g. `control.key` + `key.send`) becomes
// two bridge owners, so the first Up leaves the guest bit set. A repeat Down
// through the same topic stays a repeat of the same owner.
//
// Delivery (`WinLegacySink`) updates the core OSD key buffer and notifies the
// VM key handler, with the Win32 aggregate-modifier rule (SHIFT/CONTROL/MENU
// follow their left/right sides). After every emulated frame the controller
// re-asserts bridge-held codes whose OSD bit the core AutoKey delivery
// cleared: the core OSD has no reference count, so the bridge aggregate is
// the source of truth and the buffer is treated as a clobberable cache.
//
// Physical window keys (slice 5):
//
// Real Win32 key events of the window (`WM_KEYDOWN`/`WM_KEYUP` and friends)
// join the same bridge aggregation as a fourth owner domain (`"physical"`),
// so a key the window holds and a key the mailbox holds are two owners of
// one guest bit. The native window backend resolves left/right variants
// before the events reach this controller. Focus loss releases the physical
// domain only (`release_physical_keys`); the mailbox `release_all` still
// releases every domain. Real codes with no profile row (browser keys and
// friends) are ignored and counted, never an error to the window loop.
//
// `control.text_send` / `control.text_stop` / `control.text_status`:
//
// TEM-0411 design, same as mac: text flows into the existing AutoKey FIFO
// (`stop_auto_key` -> `set_auto_key_list` -> `start_auto_key`); no second
// key/text mechanism is added. STOP halts progress but keeps the queue.
//
// Wire formats mirror the mac replies (`format_key_reply_json`,
// `format_auto_key_reply_json`); only `input_path` names the Windows path
// honestly (`win_input/legacy_bridge`: no GUI consumer exists here, so the
// shared `InputRouter` layer is omitted and the controller submits resolved
// host events straight to the bridge).
//
// This header includes no core header; `win_key.cpp` is a neutral
// translation unit (through `win_core_bridge.hpp`).

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "neo/input.hpp"
#include "neo/types.hpp"

class EMU;

namespace neo::win {

// Key operation action kinds for `control.key` (same vocabulary as mac).
enum class WinKeyAction : std::uint8_t {
  Down = 0,
  Up = 1,
  Tap = 2,
  ReleaseAll = 3,
};

const char* to_string(WinKeyAction action);
std::optional<WinKeyAction> parse_key_action(const std::string& text);

// Normalizes virtual key tokens (canonical `"Keyboard.Legacy.VK_*"` or
// shorthand `"VK_A"`, `"A"`, `"RETURN"`, `"SPACE"`, etc.) into a canonical
// `neo::VirtualKey`. Same rules as the mac normalizer. Returns an empty
// VirtualKey when input is blank.
neo::VirtualKey normalize_virtual_key_name(const std::string& raw);

// True for the three key topics (owner domains).
bool is_key_topic(const std::string& topic);

struct WinKeyCommandRequest {
  std::string request_id;
  WinKeyAction action = WinKeyAction::Tap;
  // Virtual key name (e.g. "Keyboard.Legacy.VK_A", "VK_A", "A", "RETURN").
  // Unused when action == WinKeyAction::ReleaseAll.
  std::string virtual_key;
  bool repeat = false;
  std::uint32_t modifiers = 0;
  // Frames to keep a Tap held before auto-release at a frame boundary
  // (0 releases immediately; >= 1 holds across that many frames).
  std::uint32_t hold_frames = 1;
  // Optional profile generation check (0 disables).
  Generation expected_generation = 0;
};

struct WinKeyCommandReply {
  Status status;
  std::string request_id;
  WinKeyAction action = WinKeyAction::Tap;
  std::string virtual_key;
  std::uint32_t native_code = 0;
  bool has_native_code = false;
  int legacy_vk = -1;
  bool repeat = false;
  std::uint32_t hold_frames = 0;
  std::uint64_t source_id = 0;
  Generation binding_generation = 0;
  std::uint64_t frame_index = 0;
  bool key_pressed = false;
  std::uint64_t released_count = 0;
  std::string json_payload;
};

std::string format_key_reply_json(const WinKeyCommandReply& reply);
std::string format_auto_key_reply_json(const std::string& request_id,
                                       const Status& status,
                                       bool has_queued_bytes,
                                       std::size_t queued_bytes,
                                       bool has_state,
                                       bool running,
                                       std::uint32_t pending_events);

class WinKeyController {
 public:
  static Result<std::unique_ptr<WinKeyController>> create(EMU* emu);
  ~WinKeyController();
  WinKeyController(const WinKeyController&) = delete;
  WinKeyController& operator=(const WinKeyController&) = delete;

  // Executes one key command. `topic` is the normalized dotted topic
  // ("control.key", "key.send", or "control.key_send") and doubles as the
  // owner domain: the same key held through two topics yields two bridge
  // owners. Must be called on the emulation thread (bridge owners bind there).
  WinKeyCommandReply send_key(const std::string& topic,
                              const WinKeyCommandRequest& request,
                              std::uint64_t frame_index);

  // Releases every held key through the bridge. Returns keys released.
  std::uint64_t release_all_keys();

  // Physical window-key surface (slice 5). `code` is a resolved Win32
  // virtual-key code (left/right variants already selected by the native
  // side); `extended` is accepted and ignored (see win_os_api.hpp).
  // Must be called on the emulation thread (bridge owners bind there).
  // Unknown codes are ignored and counted, never an error: real keyboards
  // carry keys the profile does not model.
  Status physical_key_down(int code, bool extended, bool repeat);
  Status physical_key_up(int code, bool extended);
  // Releases the physical domain only (focus loss). Returns keys released.
  std::uint64_t release_physical_keys();
  // Canonical virtual-key names currently held by the physical domain.
  std::vector<std::string> physical_held_keys() const;
  std::uint64_t physical_unknown_keys() const { return physical_unknown_keys_; }
  std::uint64_t physical_stray_ups() const { return physical_stray_ups_; }

  // Releases taps whose hold expired (`frame_index >= release_at_frame`).
  // Called at the start of every emulated frame, before the core runs.
  void process_scheduled_releases(std::uint64_t frame_index);

  // Re-asserts bridge-held codes whose OSD buffer bit is clear (the core
  // AutoKey delivery clears bits unconditionally). Called at the end of
  // every emulated frame, after the core runs. Only ever sets bits.
  void reassert_held_keys();

  // AutoKey text surface (existing FIFO only; see file header).
  Status auto_key_send(const std::string& text);
  Status auto_key_stop();
  Status auto_key_status(bool* running, std::uint32_t* pending_events) const;

  // True when the core OSD key buffer currently holds `legacy_code` pressed.
  bool key_pressed(int legacy_code) const;

  std::size_t held_key_count() const { return held_keys_.size(); }
  std::uint64_t handled_key_commands() const { return handled_key_commands_; }

  // Default M4 profile of the Windows port: every virtual key of the mac
  // binding table (names, legacy codes, locations) with the host platform
  // "windows" and identity native codes (native == legacy; the mailbox
  // path never sees real host codes). Aggregate modifiers (VK_SHIFT and
  // friends) resolve to Unsupported, same as mac.
  static std::shared_ptr<const neo::ImmutableKeyProfile> default_profile();

 private:
  class WinLegacySink;

  using HeldKey = std::pair<std::string, std::string>;  // (domain, virtual key)

  struct HeldKeyState {
    std::string virtual_key;
    std::uint32_t native_code = 0;
    int legacy_vk = -1;
    std::uint64_t source_id = 0;
    // 0 means held until explicit `up` or `release_all`; non-zero means
    // release when `frame.index >= release_at_frame`.
    std::uint64_t release_at_frame = 0;
  };

  struct ResolvedKey {
    neo::VirtualKey virtual_key;
    neo::HostKey host;
    int legacy_vk = -1;
    Generation effective_generation = 0;
  };

  explicit WinKeyController(EMU* emu);

  Result<ResolvedKey> resolve_virtual_key(const std::string& raw_name,
                                          Generation expected_generation) const;
  Status drain_bridge();

  EMU* emu_ = nullptr;
  std::shared_ptr<const neo::ImmutableKeyProfile> profile_;
  std::shared_ptr<const neo::IKeyMapper> mapper_;
  Generation profile_generation_ = 1;
  std::unique_ptr<neo::LegacyKeyBridge> bridge_;
  std::unique_ptr<WinLegacySink> sink_;

  std::uint64_t next_source_id_ = 0x574B000000000001ULL;  // "WK" win-key domain
  std::uint64_t next_physical_source_id_ =
      0x5750000000000001ULL;  // "WP" win-physical domain
  std::map<HeldKey, HeldKeyState> held_keys_;
  std::uint64_t handled_key_commands_ = 0;
  std::uint64_t auto_released_keys_ = 0;
  std::uint64_t physical_unknown_keys_ = 0;
  std::uint64_t physical_stray_ups_ = 0;
};

}  // namespace neo::win
