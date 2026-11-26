#include "switch.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace neo::backend {
namespace {

Status make_status(Status::Code code, std::string detail) { return Status{code, std::move(detail)}; }

// The candidate is presented with the metrics it was opened with.
//
// The frame source owns the content of the frame, but the surface metrics
// (the size and the generation of the surface the candidate was opened on)
// belong to the switch: the candidate has to present the very same frame
// snapshot on the very same layout as the backend that is in charge.
FramePacket with_metrics(const FramePacket& packet, const SurfaceMetrics& metrics) {
  FramePacket copy = packet;
  copy.metrics = metrics;
  if (packet.gui) {
    auto gui = std::make_shared<DrawList>(*packet.gui);
    gui->layout_generation = metrics.generation;
    copy.gui = std::move(gui);
  }
  return copy;
}

} // namespace

const char* to_string(SwitchState state) {
  switch (state) {
    case SwitchState::Active: return "Active";
    case SwitchState::PreparingCandidate: return "PreparingCandidate";
    case SwitchState::QuiescingOld: return "QuiescingOld";
    case SwitchState::Commit: return "Commit";
    case SwitchState::Abort: return "Abort";
    case SwitchState::OldActive: return "OldActive";
  }
  return "Unknown";
}

SwitchController::SwitchController(SwitchDeps deps, std::shared_ptr<ISwitchableBackend> active,
                                   BackendId active_id, Generation generation_seed)
    : deps_(std::move(deps)), effective_(active_id), active_(std::move(active)) {
  effective_before_ = active_id;
  requested_ = BackendRequest{false, active_id};
  status_ = Status{};
  open_counter_ = generation_seed;
  active_generation_ = generation_seed;
}

Status SwitchController::begin(const SwitchRequest& request) {
  if (state_ != SwitchState::Active && state_ != SwitchState::OldActive) {
    return make_status(Status::InvalidArgument, "a switch transaction is already in progress");
  }
  if (deps_.provider == nullptr || deps_.factory == nullptr || deps_.host == nullptr ||
      deps_.frames == nullptr) {
    return make_status(Status::InvalidArgument, "switch dependencies are incomplete");
  }
  // The requested backend is stored separately from the effective one and is
  // never overwritten by a failed or fallback attempt.
  requested_ = request.backend;
  failed_preferred_.reset();
  platform_ = request.platform;
  profile_ = request.profile;
  required_ = request.required;
  metrics_ = request.metrics;

  BackendSelectionRequest selection_request;
  selection_request.request = request.backend;
  selection_request.platform = request.platform;
  selection_request.profile = request.profile;
  selection_request.required = request.required;
  selection_request.after = request.after;

  selection_ = select_backend(selection_request, *deps_.provider, request.metrics);
  if (!selection_.status.ok() || !selection_.effective.has_value()) {
    status_ = selection_.status.ok()
                  ? make_status(Status::NoRenderableBackend, "no candidate backend is available")
                  : selection_.status;
    return status_;
  }
  candidate_id_ = selection_.effective;
  attempted_id_ = candidate_id_;
  state_ = SwitchState::PreparingCandidate;
  status_ = Status{};

  if (deps_.continuity != nullptr) {
    continuity_before_vm_ = deps_.continuity->vm_state_generation();
    continuity_before_clock_ = deps_.continuity->clock_epoch();
    continuity_before_audio_ = deps_.continuity->audio_epoch();
  }
  layout_generation_before_ = deps_.frames->layout_generation();
  frame_sequence_before_ = deps_.frames->frame_sequence();
  effective_before_ = effective_;
  old_backend_ = active_;
  return status_;
}

Status SwitchController::prepare_candidate() {
  // The candidate is probed again against the live surface and the required
  // capability set before it is opened.
  const BackendProbeReport report = deps_.provider->probe(candidate_id_.value(), metrics_);
  std::string reason;
  const BackendProbeState probe_state = classify_probe(report, required_, reason);
  if (probe_state != BackendProbeState::Ready) {
    std::ostringstream line;
    line << to_string(candidate_id_.value()) << ": " << to_string(probe_state) << " (" << reason << ")";
    selection_.fallback_reasons.push_back(line.str());
    selection_.attempts.push_back(BackendCandidateAttempt{candidate_id_.value(), probe_state, reason});
    return make_status(Status::Unsupported, line.str());
  }

  recreate_transaction_ = !deps_.host->allows_concurrent_surfaces();
  if (recreate_transaction_ && old_backend_) {
    // The native surface cannot be owned by two backends at the same time, so
    // the transaction falls back to a recreate transaction: the old surface is
    // released and a fresh one is created for the candidate.
    const Status released = deps_.host->release_surface(effective_before_);
    if (!released.ok()) return released;
  }

  auto surface = deps_.host->create_surface_for(candidate_id_.value(), metrics_);
  if (!surface.status.ok()) return surface.status;
  if (!surface.value || !*surface.value) {
    return make_status(Status::NoSurface, "candidate surface is missing");
  }
  candidate_surface_ = std::move(*surface.value);

  auto created = deps_.factory->create(candidate_id_.value(), *candidate_surface_);
  if (!created.status.ok()) return created.status;
  if (!created.value) return make_status(Status::NoRenderableBackend, "candidate backend is missing");

  std::shared_ptr<IRenderBackend> raw = std::move(*created.value);
  auto switchable = std::dynamic_pointer_cast<ISwitchableBackend>(raw);
  if (!switchable) {
    return make_status(Status::Unsupported, "backend does not support the switch extension");
  }
  candidate_ = std::move(switchable);

  ++open_counter_;
  candidate_generation_ = open_counter_;
  candidate_metrics_ = metrics_;
  candidate_metrics_.generation = candidate_generation_;
  const Status opened = candidate_->open(*candidate_surface_, candidate_metrics_, candidate_generation_);
  if (!opened.ok()) return opened;

  // The canonical CPU frame and layout are re-uploaded to the candidate
  // through the very same frame snapshot the old backend is presenting.
  auto packet = deps_.frames->current_packet();
  if (!packet.status.ok()) return packet.status;
  if (!packet.value) return make_status(Status::InvalidArgument, "the frame snapshot is missing");
  auto token = candidate_->render(with_metrics(*packet.value, candidate_metrics_));
  if (!token.status.ok()) return token.status;
  if (!token.value) return make_status(Status::InvalidArgument, "candidate present token is missing");
  const Status presented = candidate_->present(*token.value);
  if (!presented.ok()) return presented;
  return status_;
}

Status SwitchController::quiesce_old() {
  if (old_device_lost_ || old_backend_ == nullptr) {
    // The old backend cannot be used any more; there is nothing to wait for.
    return status_;
  }
  const Status stopped = old_backend_->stop_new_submits();
  if (!stopped.ok()) return stopped;
  if (!old_backend_->fence_complete()) {
    return make_status(Status::Backpressure, "the old backend has not completed its fence yet");
  }
  return status_;
}

Status SwitchController::commit_candidate() {
  if (candidate_ == nullptr) {
    return make_status(Status::InvalidArgument, "no candidate backend is prepared");
  }
  // The commit point is the moment the candidate can present the same layout
  // and frame snapshot as the active backend.
  if (deps_.frames->layout_generation() != layout_generation_before_ ||
      deps_.frames->frame_sequence() != frame_sequence_before_) {
    return make_status(Status::StaleGeneration, "layout or frame snapshot changed during the switch");
  }
  if (deps_.continuity != nullptr) {
    if (deps_.continuity->vm_state_generation() != continuity_before_vm_ ||
        deps_.continuity->clock_epoch() != continuity_before_clock_ ||
        deps_.continuity->audio_epoch() != continuity_before_audio_) {
      return make_status(Status::InvalidArgument, "VM state, clock or audio was restarted by the switch");
    }
  }

  // Commit: the old backend is released only now, after the candidate has
  // presented the same snapshot.
  if (old_backend_ != nullptr && old_backend_ != candidate_) {
    old_backend_->close();
  }
  // The surface of the backend that is no longer in charge is released here
  // and not earlier: the old backend kept it alive until it was closed.
  if (old_backend_ && *candidate_id_ != effective_before_) {
    deps_.host->release_surface(effective_before_);
  }
  old_backend_.reset();
  active_ = candidate_;
  candidate_.reset();
  active_surface_ = candidate_surface_;
  candidate_surface_.reset();
  active_metrics_ = candidate_metrics_;
  effective_ = candidate_id_.value();
  selection_.effective = effective_;
  candidate_id_.reset();
  active_generation_ = candidate_generation_;
  old_device_lost_ = false;
  state_ = SwitchState::Active;
  return status_;
}

void SwitchController::discard_candidate() {
  if (candidate_ != nullptr) {
    candidate_->close();
    candidate_.reset();
  }
  if (candidate_surface_ && candidate_id_ && (!active_ || *candidate_id_ != effective_before_)) {
    // The surface of the failed candidate is not kept: the old backend stays
    // in charge and its surface is untouched.
    deps_.host->release_surface(*candidate_id_);
  }
  candidate_surface_.reset();
  candidate_id_.reset();
}

Status SwitchController::abort(const Status& reason) {
  status_ = reason;
  discard_candidate();
  selection_.effective.reset();
  state_ = SwitchState::Abort;
  return reason;
}

Status SwitchController::step() {
  switch (state_) {
    case SwitchState::Active:
    case SwitchState::OldActive:
      return make_status(Status::InvalidArgument, "no switch transaction is in progress");
    case SwitchState::PreparingCandidate: {
      const Status result = prepare_candidate();
      if (result.ok()) {
        state_ = SwitchState::QuiescingOld;
        return result;
      }
      const BackendId failed = *attempted_id_;
      selection_.fallback_reasons.push_back(std::string(to_string(failed)) +
                                            ": preparation failed: " + result.detail);
      discard_candidate();

      // After a preferred candidate fails, the automatic order starts at the
      // head. Subsequent failures advance from that candidate in chain order.
      BackendSelectionRequest next;
      next.request = BackendRequest{true, std::nullopt};
      next.platform = platform_;
      next.profile = profile_;
      next.required = required_;
      if (!failed_preferred_ && failed == requested_.preferred) {
        failed_preferred_ = failed;
      } else {
        next.after = failed;
      }
      next.skip = failed_preferred_;
      const SelectionOutcome outcome = select_backend(next, *deps_.provider, metrics_);
      selection_.attempts.insert(selection_.attempts.end(), outcome.attempts.begin(), outcome.attempts.end());
      selection_.fallback_reasons.insert(selection_.fallback_reasons.end(),
                                          outcome.fallback_reasons.begin(), outcome.fallback_reasons.end());
      if (outcome.status.ok() && outcome.effective.has_value()) {
        candidate_id_ = outcome.effective;
        attempted_id_ = candidate_id_;
        return status_;
      }
      return abort(result);
    }
    case SwitchState::QuiescingOld: {
      const Status result = quiesce_old();
      if (result.ok()) {
        state_ = SwitchState::Commit;
        return result;
      }
      if (result.code == Status::Backpressure) return result;
      return abort(result);
    }
    case SwitchState::Commit: {
      const Status result = commit_candidate();
      if (!result.ok()) return abort(result);
      return result;
    }
    case SwitchState::Abort:
      // Rollback. The old backend is still retained, so the transaction ends in
      // OldActive with the previous backend still in charge.
      if (old_device_lost_) {
        retire_lost_backend();
      } else if (old_backend_ != nullptr) {
        old_backend_->resume_submits();
        active_ = old_backend_;
        effective_ = effective_before_;
      }
      state_ = SwitchState::OldActive;
      return status_;
  }
  return make_status(Status::InvalidArgument, "unknown switch state");
}

Status SwitchController::run() {
  for (int guard = 0; guard < 64; ++guard) {
    if (state_ == SwitchState::Active || state_ == SwitchState::OldActive) return status_;
    const Status result = step();
    if (!result.ok() && state_ == SwitchState::Abort) {
      // Drive the Abort -> OldActive rollback edge.
      const Status rollback = step();
      return rollback.ok() ? result : rollback;
    }
    if (result.code == Status::Backpressure) return result;
  }
  return make_status(Status::InvalidArgument, "switch transaction did not settle");
}

Status SwitchController::on_device_lost() {
  if (state_ != SwitchState::Active && state_ != SwitchState::OldActive) {
    return make_status(Status::InvalidArgument, "a switch transaction is already in progress");
  }
  const BackendRequest saved_request = requested_;
  // The old backend is unusable, so the next candidate is taken from behind
  // the lost backend in the same chain.
  SwitchRequest request;
  request.backend = BackendRequest{true, std::nullopt};
  request.platform = platform_;
  request.profile = profile_;
  request.required = required_;
  request.metrics = metrics_;
  request.after = effective_;
  const Status started = begin(request);
  requested_ = saved_request;
  selection_.requested = saved_request;
  // A later explicit or automatic recovery must also skip this lost fence.
  old_device_lost_ = true;
  if (!started.ok()) {
    retire_lost_backend();
    state_ = SwitchState::OldActive;
    status_ = started;
  }
  return started;
}

void SwitchController::retire_lost_backend() {
  if (active_) {
    active_->close();
    if (deps_.host) deps_.host->release_surface(effective_);
  }
  old_backend_.reset();
  active_.reset();
  active_surface_.reset();
  active_metrics_ = {};
  active_generation_ = 0;
}

} // namespace neo::backend
