#pragma once

// VM owner of the Windows port (TEM-0420 slice 4).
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
// `handle_key` (shared-bridge key delivery via `WinKeyController`), and
// `handle_text_send`/`handle_text_stop`/`handle_text_status` (existing
// AutoKey FIFO). All reply payloads use the mac wire format.
//
// This header includes no core header; the definitions are a neutral
// translation unit (through `win_core_bridge.hpp`).

#include <cstdint>
#include <memory>
#include <string>

#include "neo/mailbox_ops.hpp"
#include "neo/media.hpp"
#include "win_key.hpp"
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
  std::uint64_t state_temp_counter_ = 0;
};

}  // namespace neo::win
