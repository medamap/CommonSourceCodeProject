#pragma once

// Mac control-plane operation commands (TEM-0097).
//
// Implements:
//   1. Key send (`control.key` / `key.send` / `control.key_send`):
//      Routes external virtual key codes (`neo::VirtualKey`) through the shared
//      `osd_input` (`MacInput`) + `InputRouter` + `LegacyKeyBridge` abstraction
//      and delivers the resulting legacy Win32-compatible key codes into
//      `IMacVmControl` (OSD key buffer + VM key_down/key_up).
//      Supports `down`, `up`, `tap` (with frame-counted `hold_frames`), and
//      `release_all` actions.
//   2. Reset (`control.reset` / `vm.reset`):
//      Triggers hard reset (`EMU::reset`, releasing held control keys first)
//      or machine-specific special reset (`EMU::special_reset`, e.g. X1turbo
//      NMI reset) through `IMacVmControl`.
//   3. Step-boundary inbox/outbox integration (`IMacStepHooks`):
//      Mirrors `MacObserveController` semantics: drains control topics from
//      `inbox` at `on_frame_begin` (preserving non-control messages in FIFO
//      order), injects operations at frame start so the VM reacts during the
//      current frame, and pushes structured JSON replies to `outbox` at
//      `on_frame_end`.
//
// Zero modifications to protected core (src/*.cpp|h, src/vm/**, .rc).

#include "mac_step.hpp"
#include "mac_vm.hpp"
#include "mac_events.hpp"
#include "osd_input.hpp"
#include "neo/input.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// Key operation action kinds for `control.key`.
enum class MacKeyAction : std::uint8_t {
  Down = 0,
  Up = 1,
  Tap = 2,
  ReleaseAll = 3,
};

const char* to_string(MacKeyAction action);
std::optional<MacKeyAction> parse_key_action(const std::string& text);

// Reset kinds for `control.reset`.
enum class MacResetKind : std::uint8_t {
  Hard = 0,
  Special = 1,
};

const char* to_string(MacResetKind kind);
std::optional<MacResetKind> parse_reset_kind(const std::string& text);

// Normalizes virtual key tokens (canonical `"Keyboard.Legacy.VK_*"` or
// shorthand `"VK_A"`, `"A"`, `"RETURN"`, `"SPACE"`, etc.) into a canonical
// `neo::VirtualKey`. Returns empty VirtualKey when input is blank.
neo::VirtualKey normalize_virtual_key_name(const std::string& raw);

// ---------------------------------------------------------------------------
// Key send request & reply
// ---------------------------------------------------------------------------

struct MacKeyCommandRequest {
  std::string request_id;
  MacKeyAction action = MacKeyAction::Tap;
  // Virtual key name (e.g. "Keyboard.Legacy.VK_A", "VK_A", "A", "RETURN").
  // Unused when action == MacKeyAction::ReleaseAll.
  std::string virtual_key;
  bool repeat = false;
  std::uint32_t modifiers = 0;
  // Number of frames to keep the key held for `Tap` before auto-releasing at
  // a subsequent frame boundary (0 releases immediately on synchronous calls;
  // >= 1 holds across that many frames when driven by MacStepper).
  std::uint32_t hold_frames = 1;
  // Optional profile generation check (0 disables check; non-zero enforces
  // StaleGeneration matching InputRouter::gui semantics).
  Generation expected_generation = 0;
};

struct MacKeyCommandReply {
  Status status;
  std::string request_id;
  MacKeyAction action = MacKeyAction::Tap;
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
  // Canonical JSON representation emitted onto outbox.
  std::string json_payload;
};

// ---------------------------------------------------------------------------
// Reset request & reply
// ---------------------------------------------------------------------------

struct MacResetCommandRequest {
  std::string request_id;
  MacResetKind kind = MacResetKind::Hard;
};

struct MacResetCommandReply {
  Status status;
  std::string request_id;
  MacResetKind kind = MacResetKind::Hard;
  std::uint64_t reset_count = 0;
  Generation memory_generation = 0;
  std::uint64_t released_keys = 0;
  std::uint64_t frame_index = 0;
  std::string json_payload;
};

// ---------------------------------------------------------------------------
// Controller options & class
// ---------------------------------------------------------------------------

struct MacControlOptions {
  // Optional externally owned, already-initialized MacInput to share directly
  // with host/GUI input. When null, MacControlController creates and owns a
  // MacInput instance configured with the profile/mapper below and wired to
  // `IMacVmControl` through `neo::LegacySink`.
  MacInput* shared_input = nullptr;
  // Optional profile/mapper/consumers used when `shared_input` is null.
  // `profile` is also used to resolve `neo::VirtualKey` candidates.
  std::shared_ptr<const neo::ImmutableKeyProfile> profile;
  std::shared_ptr<const neo::IKeyMapper> mapper;
  neo::IGuiInputConsumer* gui = nullptr;
  neo::ITextInputConsumer* text = nullptr;
  std::size_t queue_capacity = 64;
  Generation profile_generation = 1;
  // TEM-0291: the joystick to key configuration of the machine
  // (`use_joy_to_key`, `joy_to_key_type`, `joy_to_key_numpad5` and
  // `joy_to_key_buttons` of the core config).  The input layer uses it for
  // the conversion of the joypad into key input.
  JoyToKeyConfig joy_to_key;
};

// Standalone Mac control-plane operation controller (TEM-0097).
//
// Usable both synchronously (direct API / `dispatch_message`) and
// asynchronously at the `MacStepper` frame boundary via `IMacStepHooks`.
class MacControlController final : public IMacStepHooks {
 public:
  static Result<std::unique_ptr<MacControlController>> create(
      IMacVmControl* vm_control,
      const IMacVmMemory* vm_memory = nullptr,
      const MacControlOptions& options = {});

  ~MacControlController() override;
  MacControlController(const MacControlController&) = delete;
  MacControlController& operator=(const MacControlController&) = delete;

  // Direct operation command execution.
  // A tap with positive hold_frames is always released by on_frame_begin at
  // the requested future frame boundary.  The boolean is retained for source
  // compatibility with older host adapters, but may not force an immediate
  // release.
  MacKeyCommandReply send_key(const MacKeyCommandRequest& request,
                              std::uint64_t frame_index = 0,
                              bool defer_tap_release = true);
  MacResetCommandReply reset_vm(const MacResetCommandRequest& request,
                                std::uint64_t frame_index = 0);

  // Releases every key currently held by control-plane operations through the
  // shared `MacInput` / `InputRouter` path. Returns the number of keys released.
  std::uint64_t release_all_keys();

  // TEM-0291: replaces the joystick to key configuration of the input layer.
  // The host calls it when the configuration of the machine changes, so the
  // conversion follows the configuration of the core.
  Status set_joy_to_key(const JoyToKeyConfig& config);

  // TEM-0291: injects a joypad event into the input layer.
  //
  // This is the injection surface of the pad input (the port has no host pad
  // reading layer yet; the pad reading layer of TEM-0257 replaces it).  The
  // injection applies the joystick to key conversion immediately, so the
  // conversion can be measured without a physical pad.
  //
  // TEM-0233: the state of the pad is handed to the core as well, so the
  // guest reads it through the PSG ports of the machine.
  Status inject_joystick(std::uint32_t device_index, bool connected,
                         std::int32_t axis_x, std::int32_t axis_y,
                         std::uint32_t buttons);

  // TEM-0233: injects a mouse event into the input layer and hands the
  // motion and the button state to the core, so the guest reads them
  // through the mouse interface of the machine.
  //
  // The motion is relative (the convention of the host mouse path of the
  // port) and the buttons are absolute (bit0 left, bit1 right, bit2 middle).
  Status inject_mouse(std::int32_t dx, std::int32_t dy, std::uint32_t buttons);

  // TEM-0309: routes a physical host keyboard event through the M4 key
  // abstraction layer (MacInput -> InputRouter -> ProfileKeyMapper ->
  // LegacyKeyBridge -> AggregateSink -> VM) instead of bypassing it.
  Status inject_host_key(const MacHostKeyEvent& event);
  Status release_host_keys();

  // TEM-0233: the mouse state of the core (the state the guest reads).
  Status mouse_state(MacVmMouseState* out) const;

  // TEM-0232: hooks for shell-level mouse enable toggle and capture control
  // (so mailbox commands keep icon state, ini persistence, and host cursor
  // hiding in sync with UI actions).
  void set_mouse_toggle_handler(
      std::function<Status(bool has_value, bool enabled)> handler) {
    mouse_toggle_handler_ = std::move(handler);
  }
  void set_mouse_capture_handler(
      std::function<Status(bool has_value, bool captured)> handler) {
    mouse_capture_handler_ = std::move(handler);
  }

  // TEM-0233: the state of the two I/O ports of the PSG (the direction, the
  // input value and the output value of every port).
  Status psg_port_state(std::vector<MacVmPsgPortState>* out) const;
  // Events are offered only after native-code resolution and generation checks.
  // Returning true consumes the event instead of routing it to the VM.
  void set_ui_key_handler(std::function<bool(const MacHostKeyEvent&)> handler) {
    ui_key_handler_ = std::move(handler);
  }

  // Returns true if `topic` belongs to the control command family:
  //   "control.key", "key.send", "control.key_send",
  //   "control.reset", "vm.reset",
  //   "control.joystick", "joystick.inject",
  //   "control.mouse", "mouse.inject",
  //   "control.mouse.state", "mouse.state",
  //   "control.psg.port", "psg.port.state"
  static bool is_control_topic(const std::string& topic);

  // Dispatches a single control-plane message synchronously and returns the
  // outbox reply message.
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0,
                                     bool defer_tap_release = true);

  // IMacStepHooks implementation:
  //   - `on_frame_begin`: processes any scheduled tap auto-releases due at
  //     `frame.index`, drains control topics from `inbox` (preserving all
  //     non-control messages in FIFO order), injects the operations right at
  //     frame start so the VM sees them during this frame, and buffers replies.
  //   - `on_frame_end`: pushes buffered operation replies to `outbox`.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

  // Access to the active MacInput instance (either owned or shared).
  MacInput* input() { return input_; }
  const MacInput* input() const { return input_; }

  std::size_t held_key_count() const { return held_keys_.size(); }
  std::uint64_t handled_key_commands() const { return handled_key_commands_; }
  std::uint64_t handled_reset_commands() const { return handled_reset_commands_; }
  std::uint64_t auto_released_keys() const { return auto_released_keys_; }

 private:
  class VmLegacySink;

  struct HeldKeyState {
    std::string virtual_key;
    std::uint32_t native_code = 0;
    int legacy_vk = -1;
    std::uint64_t source_id = 0;
    // 0 means held until explicit `up` or `release_all`; non-zero means release
    // at `on_frame_begin` when `frame.index >= release_at_frame`.
    std::uint64_t release_at_frame = 0;
  };

  struct ResolvedKey {
    neo::VirtualKey virtual_key;
    std::uint32_t native_code = 0;
    int legacy_vk = -1;
    Generation effective_generation = 0;
  };

  MacControlController(IMacVmControl* vm_control,
                       const IMacVmMemory* vm_memory,
                       std::shared_ptr<const neo::ImmutableKeyProfile> profile,
                       std::shared_ptr<const neo::IKeyMapper> mapper,
                       Generation profile_generation);

  Result<ResolvedKey> resolve_virtual_key(const std::string& raw_name,
                                          Generation expected_generation) const;
  void process_scheduled_releases(std::uint64_t frame_index);

  IMacVmControl* vm_control_ = nullptr;
  const IMacVmMemory* vm_memory_ = nullptr;
  std::shared_ptr<const neo::ImmutableKeyProfile> profile_;
  std::shared_ptr<const neo::IKeyMapper> mapper_;
  Generation profile_generation_ = 1;
  std::unique_ptr<VmLegacySink> vm_sink_;
  std::unique_ptr<MacInput> owned_input_;
  MacInput* input_ = nullptr;

  std::uint64_t next_source_id_ = 0x4350000000000001ULL;  // "CP" control-plane domain
  std::map<std::string, HeldKeyState> held_keys_;
  // GUI-owned keys remain consumed through matching and automatic releases.
  std::map<std::string, HeldKeyState> ui_held_keys_;
  std::function<bool(const MacHostKeyEvent&)> ui_key_handler_;
  std::function<Status(bool has_value, bool enabled)> mouse_toggle_handler_;
  std::function<Status(bool has_value, bool captured)> mouse_capture_handler_;
  std::deque<MacControlMessage> pending_replies_;
  std::uint64_t handled_key_commands_ = 0;
  std::uint64_t handled_reset_commands_ = 0;
  std::uint64_t auto_released_keys_ = 0;
};

} // namespace neo::mac
