#pragma once

// VM owner of the Windows port (TEM-0420 slice 5).
//
// Creates the neutral core (`EMU`) the way the mac port does
// (`MacX1Vm::create`): the machine home is published through `cpp_homedir`,
// the config is initialized or loaded, then `new EMU()` boots the machine.
// One `run_frame()` drives the core by one frame (`EMU::run()` plus
// `EMU::draw_screen()`), the same two calls the mac step makes.
//
// The live device catalog (`catalog_json()`) is the ported per-chip
// declaration set (`win_vm_device_catalog.cpp`, from
// `mac_vm_device_catalog.cpp`): `device.catalog` carries regions and
// registers with the shared serializer (`serialize_semantic_catalog_json`),
// identical to the mac payload minus the mac debugger appendix. Slice 2
// declared identity only; slice 3 declares the full per-chip semantics.
//
// The mailbox control surface lives here too: `handle_media` (shared
// `MailboxOpsDispatcher` + `MediaManager` + a thin core `IMediaPort`),
// `handle_reset` (`EMU::reset`/`special_reset`, releasing held keys on hard
// reset), `handle_observe_memory` (semantic reads plus the Display
// serialized-state raw fallback for `dev:<id>.state`),
// `handle_device_dump` (shared declaration-driven decoder),
// `handle_observe_targets` (raw `.state` inventory + semantic summary),
// `handle_key` (shared-bridge key delivery via `WinKeyController`),
// `handle_text_send`/`handle_text_stop`/`handle_text_status` (existing
// AutoKey FIFO), `handle_observe_sound` (sound-layer metrics, producer +
// native WASAPI consumer), and `handle_observe_input` (mouse buffer +
// physical key holds). All reply payloads use the mac wire format.
//
// Slice 5 also owns the window input: physical keys join the same bridge
// as the mailbox (the `"physical"` owner domain, released on focus loss),
// and window mouse motion is latched per frame into the OSD mouse buffer
// the guest `MOUSE` device reads. The sound hooks of the OSD drive
// `WinSound` (WASAPI render plus observable metrics).
//
// This header includes no core header; the definitions are a neutral
// translation unit (through `win_core_bridge.hpp`).

#include <cstdint>
#include <memory>
#include <string>

#include "neo/mailbox_ops.hpp"
#include "neo/media.hpp"
#include "win_key.hpp"
#include "win_sound.hpp"
#include "win_vm_device_catalog.hpp"

class EMU;
class OSD;

namespace neo::win {

struct WinVmOptions {
  std::string home;
  std::string config_path;
};

class WinVm {
 public:
  ~WinVm();
  WinVm(const WinVm&) = delete;
  WinVm& operator=(const WinVm&) = delete;

  static std::unique_ptr<WinVm> create(const WinVmOptions& options,
                                       std::string* error);

  // Drives the core by one frame.  Returns false only when the core is gone.
  bool run_frame();

  // Live device catalog as one JSON object (never empty on success).
  std::string catalog_json();

  // Mailbox control surface (all payloads use the mac wire format).
  // `topic` is the dotted command (e.g. "media.insert"); `payload` is the
  // raw command payload (flat JSON or key=value); `frame_index` stamps the
  // reply. Each returns the reply payload JSON (never empty).
  std::string handle_media(const std::string& topic, const std::string& payload,
                           std::uint64_t frame_index);
  std::string handle_reset(const std::string& payload, std::uint64_t frame_index,
                           const std::string& outer_request_id);
  std::string handle_observe_memory(const std::string& payload,
                                    const std::string& outer_request_id);
  std::string handle_device_dump(const std::string& payload,
                                 const std::string& outer_request_id);
  std::string handle_observe_targets();
  std::string handle_key(const std::string& topic, const std::string& payload,
                         std::uint64_t frame_index);
  std::string handle_text_send(const std::string& payload);
  std::string handle_text_stop(const std::string& payload);
  std::string handle_text_status(const std::string& payload);
  std::string handle_observe_sound();
  std::string handle_observe_input();

  // Window input (slice 5, called on the emulation thread from the window
  // callbacks of `win_main.cpp`).
  void physical_key_down(int code, bool extended, bool repeat);
  void physical_key_up(int code, bool extended);
  // Releases the physical key domain only (focus loss). Returns released.
  std::uint64_t release_physical_keys();
  // Accumulates relative window motion for the next frame latch.
  void add_mouse_motion(std::int32_t dx, std::int32_t dy);
  // Absolute button word (bit0 = left, bit1 = right, bit2 = middle).
  void set_mouse_buttons(std::uint32_t buttons);

  std::string sound_status_line() const;

  EMU* emu() const { return emu_.get(); }
  OSD* osd() const { return osd_; }

  std::uint64_t frame_count() const { return frame_count_; }
  std::uint64_t virtual_us() const { return virtual_us_; }
  std::uint64_t generation() const { return memory_generation_; }
  std::uint64_t reset_count() const { return reset_count_; }

  std::uint32_t screen_width() const { return screen_width_; }
  std::uint32_t screen_height() const { return screen_height_; }
  const std::uint32_t* screen_pixels() const { return screen_pixels_; }
  std::uint32_t window_width() const;
  std::uint32_t window_height() const;

 private:
  WinVm() = default;

  void refresh_catalog();

  std::unique_ptr<EMU> emu_;
  OSD* osd_ = nullptr;
  std::uint64_t frame_count_ = 0;
  std::uint64_t virtual_us_ = 0;
  std::uint64_t virtual_remainder_ = 0;
  std::uint32_t screen_width_ = 0;
  std::uint32_t screen_height_ = 0;
  const std::uint32_t* screen_pixels_ = nullptr;

  VmTemplateDeviceCatalog device_catalog_;
  std::uint64_t memory_generation_ = 1;
  std::uint64_t reset_count_ = 0;

  std::shared_ptr<const media::MediaCatalog> media_catalog_;
  std::unique_ptr<media::MediaManager> media_manager_;
  std::unique_ptr<media::IMediaPort> media_port_;
  std::unique_ptr<mailbox::IMediaOpsPort> media_ops_port_;
  std::unique_ptr<mailbox::MailboxOpsDispatcher> media_dispatcher_;
  std::unique_ptr<WinKeyController> keys_;
  // Declared after `emu_`, so the sound layer (which borrows it) dies first.
  std::unique_ptr<WinSound> sound_;
  // Pending window mouse motion, latched into the OSD buffer at the next
  // frame boundary (per-frame relative deltas; the guest re-reading the
  // buffer within one frame sees one frame of motion, never stale drift).
  std::int32_t mouse_dx_ = 0;
  std::int32_t mouse_dy_ = 0;
  std::uint32_t mouse_buttons_ = 0;
  // Cumulative motion odometer (monotonic): the per-frame latch only holds
  // one frame of motion, which a slow mailbox poll can never catch, so the
  // odometer is the observable proof that motion arrived at all.
  std::uint64_t mouse_motion_events_ = 0;
  std::uint64_t mouse_motion_units_ = 0;
  std::uint64_t state_temp_counter_ = 0;
};

}  // namespace neo::win
