#pragma once

// Mac control-plane media operation controller (TEM-0126).
//
// Follows the established Mac control-plane conventions (`mac_cp_control`,
// `mac_cp_observe`):
//   1. Frame-boundary execution via `IMacStepHooks`:
//      - `on_frame_begin`: drains media topics from `inbox` (preserving all
//        non-media messages in FIFO order), executes mount/eject immediately
//        at frame start through `MacMediaController` (`MediaManager` ->
//        real `IMediaPort`), and buffers structured JSON replies.
//      - `on_frame_end`: emits buffered replies onto `outbox`.
//   2. Same operation layer as the menu:
//      Both menu actions (`MacMediaController::handle_menu_command`) and
//      mailbox topics (`media.mount` / `media.eject` / `media.status` /
//      `media.list`) route through the exact same `MacMediaController` ->
//      `neo::media::MediaManager` -> `neo::media::IMediaPort`.
//   3. Supported topics & aliases:
//      - `media.mount` (`media.open`, `media.insert`, `control.media.mount`)
//        -> `media.mount.reply`
//      - `media.eject` (`media.close`, `media.unmount`, `control.media.eject`)
//        -> `media.eject.reply`
//      - `media.status` (`media.query`, `media.state`)
//        -> `media.status.reply`
//      - `media.list` (`media.slots`, `media.recent`)
//        -> `media.list.reply`
//
// Zero modifications to protected core (src/*.cpp|h, src/vm/**, .rc).

#include "mac_media.hpp"
#include "mac_step.hpp"
#include "neo/media.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// Parses a media kind token (`floppy`/`fd`/`fdd`, `hard_disk`/`hd`/`hdd`,
// `tape`/`cmt`, `compact_disc`/`cd`, `quick_disk`/`qd`, `cartridge`/`cart`,
// `memory_card`/`memcard`/`binary`, `laser_disc`/`ld`, `bubble`).
std::optional<media::MediaKind> parse_media_kind_token(const std::string& raw);
const char* media_kind_canonical_id(media::MediaKind kind);

struct MacMediaMountRequest {
  std::string request_id;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::string path;
  std::uint32_t bank = 0;
};

struct MacMediaEjectRequest {
  std::string request_id;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
};

struct MacMediaStatusRequest {
  std::string request_id;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
};

struct MacMediaCommandReply {
  Status status;
  std::string command;
  std::string request_id;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::uint32_t bank = 0;
  bool occupied = false;
  bool vm_inserted = false;
  std::string path;
  std::string label;
  std::vector<std::string> recent;
  std::uint64_t frame_index = 0;
  std::string json_payload;
};

// Control-plane media controller bridging MacStepper inbox/outbox to the
// shell's live MacMediaController (same operation layer as the menu).
class MacMediaControlController final : public IMacStepHooks {
 public:
  static Result<std::unique_ptr<MacMediaControlController>> create(
      MacMediaController* media);

  ~MacMediaControlController() override = default;
  MacMediaControlController(const MacMediaControlController&) = delete;
  MacMediaControlController& operator=(const MacMediaControlController&) = delete;

  void set_media_controller(MacMediaController* media) { media_ = media; }
  MacMediaController* media_controller() const { return media_; }

  // Direct synchronous operations (all routed through MacMediaController).
  MacMediaCommandReply mount_media(const MacMediaMountRequest& request,
                                   std::uint64_t frame_index = 0);
  MacMediaCommandReply eject_media(const MacMediaEjectRequest& request,
                                   std::uint64_t frame_index = 0);
  MacMediaCommandReply query_status(const MacMediaStatusRequest& request,
                                    std::uint64_t frame_index = 0);
  MacControlMessage list_slots(const std::string& request_id,
                               std::optional<media::MediaKind> kind_filter,
                               std::uint64_t frame_index = 0);

  // Returns true if `topic` belongs to the media mailbox command family.
  static bool is_media_topic(const std::string& topic);

  // Dispatches a single mailbox message synchronously and returns its reply.
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);

  // IMacStepHooks implementation:
  //   - `on_frame_begin`: drains media topics from `inbox` (preserving all
  //     other messages in FIFO order), executes through MacMediaController
  //     at frame start so the VM runs this frame with the updated media, and
  //     buffers replies.
  //   - `on_frame_end`: emits buffered replies onto `outbox`.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

  std::uint64_t handled_mount_commands() const { return handled_mount_commands_; }
  std::uint64_t handled_eject_commands() const { return handled_eject_commands_; }
  std::uint64_t handled_status_commands() const { return handled_status_commands_; }
  std::uint64_t handled_list_commands() const { return handled_list_commands_; }

 private:
  explicit MacMediaControlController(MacMediaController* media);

  MacMediaController* media_ = nullptr;
  std::deque<MacControlMessage> pending_replies_;
  std::uint64_t handled_mount_commands_ = 0;
  std::uint64_t handled_eject_commands_ = 0;
  std::uint64_t handled_status_commands_ = 0;
  std::uint64_t handled_list_commands_ = 0;
};

} // namespace neo::mac
