#pragma once

// Mac control-plane VBlank acquisition (TEM-0229).
//
// Implements the mailbox side of the VBlank synchronized acquisition:
//
//   1. `control.wait_vblank`: waits for the next VBlank edge (or for `count`
//      edges). The reply carries the frame identification of the edge (the
//      VBlank sequence number and the guest clock of the edge), so the state
//      that was acquired is traceable to its frame.
//   2. `machine-catalog.read` with `at_vblank=true`: the copy of the
//      requested catalog region is taken at the VBlank edge, under the
//      existing catalog lock of the core.
//   3. `observe.screenshot` or `observe.shell.screenshot` with `at_vblank=true`:
//      the screenshot is taken at the VBlank edge, so the picture is the
//      picture of the frame of that edge.
//
// The acquisition model distinguishes the two access styles of the addendum
// of the instruction (frame quantized display state vs. ad hoc sampled CPU
// state); see `mac_acquisition_kind_for_slot`.
//
// The core is not modified: the edge is observed by the backend through the
// existing vertical-blank output signal of the CRTC (see `mac_vm_x1.cpp`).
// Zero modifications to protected core (src/*.cpp|h, src/vm/**, .rc).

#include "mac_cp_base.hpp"
#include "mac_cp_observe.hpp"
#include "mac_step.hpp"
#include "mac_vm.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace neo::mac {

// The default timeout of a VBlank wait (milliseconds). The wait never blocks
// the mailbox longer than this: when the VM is stopped or paused and no edge
// arrives, a structured timeout error is returned.
constexpr std::uint32_t kMacVBlankDefaultTimeoutMs = 2000u;
// The upper bound of a VBlank wait timeout (milliseconds).
constexpr std::uint32_t kMacVBlankMaxTimeoutMs = 60000u;

// The acquisition style of a catalog slot (TEM-0229 addendum).
//
// FrameSampled: the slot belongs to the display state. It is quantized by the
// frame: one acquisition at a VBlank edge is the state of that frame and no
// re-acquisition is needed until the next VBlank edge.
// InstantSampled: the slot is CPU state (registers, main memory). It is
// sampled at the moment of the request and may change at any time; a VBlank
// edge gives no additional stability guarantee for it.
MacAcquisitionKind mac_acquisition_kind_for_slot(const std::string& slot_id);

// The VBlank acquisition service of the control plane.
//
// The service owns the pending acquisitions and their deadlines. It is a
// thin, transport independent layer on top of `IMacVmVBlank`: the same
// service serves the mailbox (evidence line) and, later, the gRPC
// subscription surface (primary line).
class MacVBlankService final : public IMacStepHooks {
 public:
  // A pending acquisition.
  struct Pending {
    std::uint64_t token = 0;
    // The deadline of the acquisition (host wall clock, milliseconds).
    std::uint64_t deadline_ms = 0;
    std::uint32_t timeout_ms = 0;
    // The number of edges still to wait for (the wait counts edges).
    std::uint64_t remaining_edges = 1;
    // Called at the edge (with the identity of the edge).
    std::function<void(const MacVBlankEdge&)> on_edge;
    // Called when the deadline passes without the awaited edge.
    std::function<void()> on_timeout;
  };

  explicit MacVBlankService(IMacVmVBlank* vblank) : vblank_(vblank) {}
  ~MacVBlankService() override = default;

  // True when the backend can observe VBlank edges.
  bool available() const;

  // The number of edges observed by the backend so far.
  std::uint64_t sequence() const;

  // Arms an acquisition. The acquisition is served at the next VBlank edge
  // (after `remaining_edges` edges). It returns false when no VBlank source
  // is available; in that case the caller answers with an error at once.
  bool arm(Pending pending);

  // Cancels a pending acquisition.
  void cancel(std::uint64_t token);

  // IMacStepHooks: the timeout check of the pending acquisitions. It runs on
  // every host tick, also when the VM does not advance (paused / stopped), so
  // a wait never blocks the mailbox forever.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

 private:
  void on_edge(const MacVBlankEdge& edge);

  IMacVmVBlank* vblank_ = nullptr;
  std::uint64_t next_token_ = 0;
  std::uint64_t armed_token_ = 0;
  // The host frame index the pending acquisitions belong to. The edge of a
  // frame is observed while that frame runs, so the index of the frame that
  // opened at the last frame begin is the index of the edge.
  std::uint64_t current_frame_index_ = 0;
  std::map<std::uint64_t, Pending> pending_;
};

// The control-plane controller of the VBlank acquisition.
//
// The controller answers the `control.wait_vblank` command and serves the
// deferred acquisitions of the catalog read and of the screenshot. The final
// reply of a deferred acquisition is delivered through the control plane, so
// it reaches the client of the transport the command arrived on.
class MacVBlankController final : public IMacStepHooks {
 public:
  struct WaitRequest {
    std::string request_id;
    std::uint64_t sequence = 0;
    std::uint64_t count = 1;
    std::uint32_t timeout_ms = kMacVBlankDefaultTimeoutMs;
  };

  struct CatalogReadRequest {
    std::string request_id;
    std::uint64_t sequence = 0;
    Generation generation = 0;
    std::string slot_id;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    std::uint32_t timeout_ms = kMacVBlankDefaultTimeoutMs;
  };

  struct ScreenshotRequest {
    std::string request_id;
    std::uint64_t sequence = 0;
    std::string command = "observe.screenshot";
    MacScreenshotRequest screenshot;
    std::uint32_t timeout_ms = kMacVBlankDefaultTimeoutMs;
  };

  static Result<std::unique_ptr<MacVBlankController>> create(
      IMacVmVBlank* vblank,
      IMacVmRawCatalog* raw_catalog,
      MacObserveController* observe,
      MacControlPlane* control_plane);

  ~MacVBlankController() override = default;
  MacVBlankController(const MacVBlankController&) = delete;
  MacVBlankController& operator=(const MacVBlankController&) = delete;

  // True when the backend can observe VBlank edges.
  bool available() const;

  // The number of VBlank edges observed so far.
  std::uint64_t sequence() const;

  // The topic of the wait command.
  static bool is_vblank_topic(const std::string& topic);

  // Dispatches the wait command. The reply of a wait is deferred: it is
  // delivered when the awaited edge arrives (or when the wait times out).
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);

  // Arms a deferred catalog read at the next VBlank edge.
  bool arm_catalog_read(const CatalogReadRequest& request);

  // Arms a deferred screenshot at the next VBlank edge.
  bool arm_screenshot(const ScreenshotRequest& request);

  // IMacStepHooks: the timeout check of the pending acquisitions.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

 private:
  MacVBlankController(IMacVmVBlank* vblank,
                      IMacVmRawCatalog* raw_catalog,
                      MacObserveController* observe,
                      MacControlPlane* control_plane);

  void deliver(const std::string& command,
               const std::string& request_id,
               std::uint64_t sequence,
               const std::string& payload);

  IMacVmVBlank* vblank_ = nullptr;
  IMacVmRawCatalog* raw_catalog_ = nullptr;
  MacObserveController* observe_ = nullptr;
  MacControlPlane* control_plane_ = nullptr;
  MacVBlankService service_;
};

}  // namespace neo::mac
