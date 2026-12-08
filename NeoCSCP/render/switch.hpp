#pragma once

#include "backend.hpp"
#include "neo/render.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::backend {

// Switch transaction states (TEM-0026 design §8):
// Active -> PreparingCandidate -> QuiescingOld -> Commit -> Active
// failure: -> Abort -> OldActive
enum class SwitchState {
  Active,
  PreparingCandidate,
  QuiescingOld,
  Commit,
  Abort,
  OldActive
};

const char* to_string(SwitchState state);

// A backend that can be quiesced before a switch. The accepted common
// interface has no quiesce verbs, so the switch layer declares its own
// extension instead of changing the accepted header.
class ISwitchableBackend : public IRenderBackend {
 public:
  // Stops accepting new submits for the currently active frame.
  virtual Status stop_new_submits() = 0;
  // Restores submissions to a usable backend after a rolled back switch.
  virtual void resume_submits() {}
  // True when the fence of the last submitted frame has completed.
  virtual bool fence_complete() const = 0;
};

// Host owner of the native surface.
//
// The surface belongs to a candidate backend: the chain has one surface per
// candidate (the Metal layer, the CoreGraphics backing store, the software
// buffer), so the host is asked for the surface of a named candidate and
// releases it again by that name.
//
// The host owns the surface. The controller keeps a shared handle to it, so
// the surface stays alive while the backend that drives it is still open.
class ISurfaceHost {
 public:
  virtual ~ISurfaceHost() = default;
  // Creates the surface of the candidate backend.
  virtual Result<std::shared_ptr<ISurfacePort>> create_surface_for(BackendId id,
                                                                    const SurfaceMetrics& metrics) = 0;
  // Releases the surface of a candidate that is not used any more. The
  // surface dies when the last handle to it is gone.
  virtual Status release_surface(BackendId id) = 0;
  // False when the native surface cannot be owned by two backends at the same
  // time. The adapter declares this constraint.
  virtual bool allows_concurrent_surfaces() const = 0;
};

// Continuity witness for the parts of the runtime that a backend switch must
// not restart: VM state, master clock and audio.
class IRuntimeContinuity {
 public:
  virtual ~IRuntimeContinuity() = default;
  virtual std::uint64_t vm_state_generation() const = 0;
  virtual std::uint64_t clock_epoch() const = 0;
  virtual std::uint64_t audio_epoch() const = 0;
};

// Canonical CPU frame and layout snapshot that a candidate has to reproduce.
class IFrameSource {
 public:
  virtual ~IFrameSource() = default;
  virtual Result<FramePacket> current_packet() const = 0;
  // Identity of the layout and frame snapshot that must be preserved across
  // the switch.
  virtual std::uint64_t layout_generation() const = 0;
  virtual std::uint64_t frame_sequence() const = 0;
};

struct SwitchRequest {
  BackendRequest backend{};
  RenderPlatform platform = RenderPlatform::Unspecified;
  BackendChainProfile profile{};
  RequiredCapabilities required{};
  SurfaceMetrics metrics{};
  // Continues the chain behind this backend. Used after a device loss.
  std::optional<BackendId> after;
};

struct SwitchDeps {
  // The provider is only observed, never modified: the probe observations are
  // const, so the switch keeps a const pointer to the provider of the host.
  const IBackendProbeProvider* provider = nullptr;
  IBackendFactory* factory = nullptr;
  ISurfaceHost* host = nullptr;
  IRuntimeContinuity* continuity = nullptr;
  IFrameSource* frames = nullptr;
};

// Drives one switch transaction. The controller owns the currently active
// backend and keeps it alive until the candidate has committed, so a failed
// switch can roll back to the old backend.
class SwitchController {
 public:
  // `generation_seed` is the generation of the backend that is already in
  // charge: the candidates are opened with the generations after it, so the
  // generation of a backend never goes backwards.
  SwitchController(SwitchDeps deps, std::shared_ptr<ISwitchableBackend> active, BackendId active_id,
                   Generation generation_seed = 0);

  // Starts a transaction. Active -> PreparingCandidate.
  Status begin(const SwitchRequest& request);
  // Performs exactly one state transition.
  Status step();
  // Runs until the transaction reaches Active, OldActive or fails.
  Status run();

  SwitchState state() const { return state_; }
  Status status() const { return status_; }
  const SelectionOutcome& selection() const { return selection_; }
  // The persisted request. A failed or fallback attempt never overwrites it.
  const BackendRequest& requested() const { return requested_; }
  // The backend that is actually in charge.
  BackendId effective_backend() const { return effective_; }
  const std::vector<std::string>& fallback_reasons() const { return selection_.fallback_reasons; }
  // True while the previous backend is still retained and can be restored.
  bool old_backend_retained() const { return old_backend_ != nullptr; }
  Generation active_backend_generation() const { return active_generation_; }
  // The surface the active backend presents on.
  ISurfacePort* active_surface() const { return active_surface_.get(); }
  // The backend that is in charge.
  IRenderBackend* active_backend() const { return active_.get(); }
  // The metrics the active backend was opened with.
  const SurfaceMetrics& active_metrics() const { return active_metrics_; }
  // Handles the loss of the active device. Starts a new transaction that
  // continues behind the lost backend in the chain.
  Status on_device_lost();

 private:
  Status prepare_candidate();
  Status quiesce_old();
  Status commit_candidate();
  Status abort(const Status& reason);
  void discard_candidate();
  void retire_lost_backend();

  SwitchDeps deps_;
  SwitchState state_ = SwitchState::Active;
  Status status_{};
  SelectionOutcome selection_{};
  BackendRequest requested_{};
  std::optional<BackendId> failed_preferred_;
  std::optional<BackendId> attempted_id_;
  std::optional<BackendId> candidate_id_;
  BackendId effective_ = BackendId::Direct;
  BackendId effective_before_ = BackendId::Direct;
  RequiredCapabilities required_{};
  SurfaceMetrics metrics_{};
  RenderPlatform platform_ = RenderPlatform::Unspecified;
  BackendChainProfile profile_{};
  bool old_device_lost_ = false;
  std::uint64_t continuity_before_vm_ = 0, continuity_before_clock_ = 0, continuity_before_audio_ = 0;
  std::uint64_t layout_generation_before_ = 0;
  std::uint64_t frame_sequence_before_ = 0;
  std::shared_ptr<ISwitchableBackend> active_;
  std::shared_ptr<ISwitchableBackend> candidate_;
  std::shared_ptr<ISwitchableBackend> old_backend_;
  std::shared_ptr<ISurfacePort> active_surface_;
  std::shared_ptr<ISurfacePort> candidate_surface_;
  SurfaceMetrics active_metrics_{};
  SurfaceMetrics candidate_metrics_{};
  Generation active_generation_ = 0;
  Generation candidate_generation_ = 0;
  Generation open_counter_ = 0;
  bool recreate_transaction_ = false;
};

} // namespace neo::backend
