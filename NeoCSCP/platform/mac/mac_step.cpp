#include "mac_step.hpp"

#include <chrono>
#include <string>

namespace neo::mac {
namespace {

std::uint64_t steady_now_us() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

} // namespace

std::uint64_t MacSystemClock::now_ms() const {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

std::uint64_t MacSystemClock::now_us() const {
  return steady_now_us();
}

const char* to_string(MacSpeedMode mode) {
  switch (mode) {
    case MacSpeedMode::RealTime: return "realtime";
    case MacSpeedMode::FullSpeed: return "fullspeed";
  }
  return "unknown";
}

const char* to_string(MacDriveMode mode) {
  return mode == MacDriveMode::FrameStep ? "frame-step" : "free-run";
}

bool MacMessageQueue::push(MacControlMessage message) {
  if (message.topic.empty()) return false;
  messages_.push_back(std::move(message));
  return true;
}

bool MacMessageQueue::pop(MacControlMessage* message) {
  if (message == nullptr) return false;
  if (messages_.empty()) return false;
  *message = std::move(messages_.front());
  messages_.pop_front();
  return true;
}

MacStepper::MacStepper(const Deps& deps) : deps_(deps) {
  if (deps_.clock != nullptr) {
    clock_ = deps_.clock;
  } else {
    static MacSystemClock system_clock;
    clock_ = &system_clock;
  }
}

bool MacStepper::decide(std::uint64_t now_ms) {
  std::uint32_t interval = deps_.vm != nullptr ? deps_.vm->frame_interval() : 0;
  if (interval == 0) interval = deps_.frame_interval;
  std::uint32_t rate = deps_.vm != nullptr ? deps_.vm->frame_rate() : 0;
  if (rate == 0) rate = deps_.frame_rate;

  // The virtual time of the machine advances with the duration of the frame.
  // The remainder is kept, so the sum of the durations is exact.
  std::uint32_t elapsed = 0;
  if (interval > 0) {
    virtual_us_remainder_ += interval * 1000u;
    const std::uint32_t elapsed_us = virtual_us_remainder_ >> 10;
    virtual_us_remainder_ -= elapsed_us << 10;
    virtual_us_ += elapsed_us;
    elapsed = elapsed_us / 1000u;
  }
  virtual_ms_ = virtual_us_ / 1000u;

  // The full speed mode drops the real time tracking: the host paces the
  // steps, so every frame the host asks for is presented.
  if (mode_ == MacSpeedMode::FullSpeed) return true;

  // The real time mode follows the rule of the main loop of
  // src/win32/winmain.cpp, with the sleep of the loop left out: the display
  // synchronization of the host paces the steps. The deadline of the next
  // presentation is advanced with the virtual time of the frame.
  if (!has_deadline_) {
    deadline_ = now_ms;
    has_deadline_ = true;
  }

  if (now_ms < deadline_) {
    // The display asked for a frame before the machine was due for it. The
    // frame is skipped: the screen keeps the picture of the last frame the
    // machine presented.
    ++skip_run_;
    if (rate > 0 && skip_run_ > rate) {
      // The display is much faster than the machine. The frame is presented
      // anyway, so the screen keeps moving, and the schedule starts again.
      // This is the rule of the main loop of src/win32/winmain.cpp, where a
      // frame is drawn at least once per second of the machine.
      skip_run_ = 0;
      deadline_ = now_ms + elapsed;
      return true;
    }
    return false;
  }

  // The frame is due. When the deadline is in the past, the machine is late
  // for its own schedule: the frame is presented and the schedule starts
  // again, so the machine gets a whole frame to catch up.
  skip_run_ = 0;
  deadline_ += elapsed;
  if (deadline_ <= now_ms) deadline_ = now_ms + elapsed;
  return true;
}

std::uint32_t MacStepper::current_frame_interval() const {
  std::uint32_t interval = deps_.vm != nullptr ? deps_.vm->frame_interval() : 0;
  if (interval == 0) interval = deps_.frame_interval;
  if (interval == 0) interval = 17066u;
  return interval;
}

Status MacStepper::service_control_only(std::uint64_t now_ms) {
  if (deps_.hooks == nullptr) return Status{};
  MacStepFrame frame;
  frame.index = frame_count_;
  frame.now_ms = now_ms;
  frame.virtual_ms = virtual_ms_;
  frame.virtual_us = virtual_us_;
  frame.mode = mode_;
  frame.presented = false;
  frame.skipped = true;

  deps_.hooks->on_frame_begin(frame, &inbox_);
  if (deps_.presenter != nullptr) {
    bool did_present = false;
    const Status p = deps_.idle_skip_present
                         ? deps_.presenter->present_frame_if_needed(&did_present)
                         : deps_.presenter->present_frame();
    if (!p.ok()) return p;
    if (did_present) {
      ++presented_frames_;
      frame.presented = true;
      frame.skipped = false;
    }
  }
  deps_.hooks->on_frame_end(frame, &outbox_);
  return Status{};
}

Status MacStepper::run_one_frame(std::uint64_t now_ms, bool allow_present, bool use_speed_decide) {
  if (deps_.vm == nullptr) {
    return {Status::InvalidArgument, "the step has no VM"};
  }
  if (deps_.presenter == nullptr) {
    return {Status::InvalidArgument, "the step has no presenter"};
  }

  MacStepFrame frame;
  frame.index = frame_count_ + 1;
  frame.now_ms = now_ms;
  frame.mode = mode_;

  // 1. The boundary opens. The hooks serve the inbox of the host.
  if (deps_.hooks != nullptr) deps_.hooks->on_frame_begin(frame, &inbox_);

  // 2. The VM is driven by one frame.
  const std::uint64_t t_vm0 = steady_now_us();
  const Status run = deps_.vm->run_frame();
  last_vm_run_us_ = steady_now_us() - t_vm0;
  if (!run.ok()) {
    last_frame_ = frame;
    return run;
  }
  ++frame_count_;

  // 3. Advance virtual time and decide whether this frame should present.
  bool want_present = allow_present;
  if (use_speed_decide) {
    want_present = decide(now_ms) && allow_present;
  } else {
    const std::uint32_t interval = current_frame_interval();
    virtual_us_remainder_ += interval * 1000u;
    const std::uint32_t elapsed_us = virtual_us_remainder_ >> 10;
    virtual_us_remainder_ -= elapsed_us << 10;
    virtual_us_ += elapsed_us;
    virtual_ms_ = virtual_us_ / 1000u;
  }

  // 4. Present the frame (skipping draw/present when visually unchanged & idle).
  bool did_present = false;
  last_present_us_ = 0;
  if (want_present) {
    const std::uint64_t t_p0 = steady_now_us();
    Status presented;
    if (deps_.idle_skip_present) {
      presented = deps_.presenter->present_frame_if_needed(&did_present);
    } else {
      presented = deps_.presenter->present_frame();
      did_present = presented.ok();
    }
    last_present_us_ = steady_now_us() - t_p0;
    if (!presented.ok()) {
      last_frame_ = frame;
      return presented;
    }
    if (did_present) {
      ++presented_frames_;
    } else {
      ++idle_skipped_presents_;
    }
  } else {
    ++skipped_frames_;
  }

  frame.presented = did_present;
  frame.skipped = !did_present;
  frame.virtual_ms = virtual_ms_;
  frame.virtual_us = virtual_us_;
  last_frame_ = frame;

  // 5. The boundary closes. The outbox carries the result of the frame.
  MacControlMessage message;
  message.topic = "frame";
  message.payload = "index=" + std::to_string(frame.index) +
                    " presented=" + (did_present ? "1" : "0") +
                    " virtual_ms=" + std::to_string(frame.virtual_ms);
  outbox_.push(std::move(message));

  if (deps_.hooks != nullptr) deps_.hooks->on_frame_end(frame, &outbox_);
  return Status{};
}

Status MacStepper::step() {
  if (deps_.vm == nullptr) {
    return {Status::InvalidArgument, "the step has no VM"};
  }
  if (deps_.presenter == nullptr) {
    return {Status::InvalidArgument, "the step has no presenter"};
  }
  const std::uint64_t now = clock_->now_ms();
  return run_one_frame(now, /*allow_present=*/true, /*use_speed_decide=*/true);
}

Status MacStepper::service_control() {
  return service_control_only(clock_->now_ms());
}

Status MacStepper::tick() {
  if (deps_.vm == nullptr) {
    return {Status::InvalidArgument, "the step has no VM"};
  }
  if (deps_.presenter == nullptr) {
    return {Status::InvalidArgument, "the step has no presenter"};
  }
  ++tick_count_;

  if (drive_mode_ == MacDriveMode::FrameStep) {
    if (step_budget_ == 0) return service_control_only(clock_->now_ms());
    --step_budget_;
    return run_one_frame(clock_->now_ms(), /*allow_present=*/true,
                         /*use_speed_decide=*/mode_ == MacSpeedMode::RealTime);
  }

  if (mode_ == MacSpeedMode::FullSpeed) {
    has_last_tick_us_ = false;
    pace_budget_1024ms_ = 0;
    return run_one_frame(clock_->now_ms(), /*allow_present=*/true, /*use_speed_decide=*/false);
  }

  const std::uint64_t now_us = clock_->now_us();
  const std::uint64_t now_ms = now_us / 1000u;
  const std::uint32_t interval = current_frame_interval();
  // Exact common-denominator units: 1 ms = 1,024,000 units.
  // dt_us microseconds = dt_us * 1024 units;
  // interval (in 1/1024 ms) = interval * 1000 units.
  const std::uint64_t interval_units = static_cast<std::uint64_t>(interval) * 1000u;

  if (!has_last_tick_us_) {
    has_last_tick_us_ = true;
    last_tick_us_ = now_us;
    pace_budget_1024ms_ = 0;
    return run_one_frame(now_ms, /*allow_present=*/true, /*use_speed_decide=*/false);
  }

  std::uint64_t dt_us = (now_us >= last_tick_us_) ? (now_us - last_tick_us_) : 0u;
  last_tick_us_ = now_us;
  // Clamp elapsed delta to 100ms to prevent burst catch-up after system sleep.
  constexpr std::uint64_t kMaxDeltaUs = 100000u;
  if (dt_us > kMaxDeltaUs) dt_us = kMaxDeltaUs;

  pace_budget_1024ms_ += dt_us * 1024u;

  if (pace_budget_1024ms_ < interval_units) {
    ++paced_skipped_ticks_;
    const bool control_pending =
        !inbox_.empty() ||
        (deps_.has_pending_control && deps_.has_pending_control());
    if (control_pending) {
      return service_control_only(now_ms);
    }
    return Status{};
  }

  constexpr std::uint32_t kMaxCatchupFrames = 2u;
  std::uint32_t due = static_cast<std::uint32_t>(pace_budget_1024ms_ / interval_units);
  if (due > kMaxCatchupFrames) {
    due = kMaxCatchupFrames;
    pace_budget_1024ms_ = interval_units * kMaxCatchupFrames;
  }

  for (std::uint32_t i = 0; i < due; ++i) {
    pace_budget_1024ms_ -= interval_units;
    const bool is_last = (i + 1 == due);
    const Status st = run_one_frame(now_ms, /*allow_present=*/is_last, /*use_speed_decide=*/false);
    if (!st.ok()) return st;
  }
  if (pace_budget_1024ms_ > interval_units * 2u) {
    pace_budget_1024ms_ = interval_units * 2u;
  }
  return Status{};
}

} // namespace neo::mac
