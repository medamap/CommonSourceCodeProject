#include "mac_step.hpp"

#include <chrono>
#include <string>

namespace neo::mac {

std::uint64_t MacSystemClock::now_ms() const {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

const char* to_string(MacSpeedMode mode) {
  switch (mode) {
    case MacSpeedMode::RealTime: return "realtime";
    case MacSpeedMode::FullSpeed: return "fullspeed";
  }
  return "unknown";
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
    accum_ += interval;
    elapsed = accum_ >> 10;
    accum_ -= elapsed << 10;
  }
  virtual_ms_ += elapsed;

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

Status MacStepper::step() {
  if (deps_.vm == nullptr) {
    return {Status::InvalidArgument, "the step has no VM"};
  }
  if (deps_.presenter == nullptr) {
    return {Status::InvalidArgument, "the step has no presenter"};
  }

  const std::uint64_t now = clock_->now_ms();

  MacStepFrame frame;
  frame.index = frame_count_ + 1;
  frame.now_ms = now;
  frame.mode = mode_;

  // 1. The boundary opens. The hooks serve the inbox of the host.
  if (deps_.hooks != nullptr) deps_.hooks->on_frame_begin(frame, &inbox_);

  // 2. The VM is driven by one frame.
  const Status run = deps_.vm->run_frame();
  if (!run.ok()) {
    last_frame_ = frame;
    return run;
  }
  ++frame_count_;

  // 3. The speed control decides whether the frame is presented.
  const bool present = decide(now);

  // 4. The frame is presented.
  if (present) {
    const Status presented = deps_.presenter->present_frame();
    if (!presented.ok()) {
      last_frame_ = frame;
      return presented;
    }
    ++presented_frames_;
  } else {
    ++skipped_frames_;
  }

  frame.presented = present;
  frame.skipped = !present;
  frame.virtual_ms = virtual_ms_;
  last_frame_ = frame;

  // 5. The boundary closes. The outbox carries the result of the frame.
  MacControlMessage message;
  message.topic = "frame";
  message.payload = "index=" + std::to_string(frame.index) +
                    " presented=" + (present ? "1" : "0") +
                    " virtual_ms=" + std::to_string(frame.virtual_ms);
  outbox_.push(std::move(message));

  if (deps_.hooks != nullptr) deps_.hooks->on_frame_end(frame, &outbox_);
  return Status{};
}

} // namespace neo::mac
