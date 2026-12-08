#pragma once

#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

namespace neo::mac {

// The clock of the step boundary.
//
// The step boundary asks the clock for the time of the machine. The
// production build uses the steady clock of the system; the verification
// harness uses a manual clock, so the timing of the step is measurable and
// reproducible.
class IMacClock {
 public:
  virtual ~IMacClock() = default;

  // The time of the machine in milliseconds. The origin is arbitrary, but the
  // values must never go backwards.
  virtual std::uint64_t now_ms() const = 0;

  // High-resolution monotonic time in microseconds. Defaults to now_ms()*1000
  // for manual test clocks that only implement millisecond resolution.
  virtual std::uint64_t now_us() const { return now_ms() * 1000u; }
};

// The steady clock of the system.
//
// The origin is the start of the process, so the values are small and the
// arithmetic of the step boundary stays inside 64 bits for a long time.
class MacSystemClock final : public IMacClock {
 public:
  std::uint64_t now_ms() const override;
  std::uint64_t now_us() const override;
};

// The speed control of the step boundary.
//
// The two modes are the two states of the timing control of the core:
//
//   * RealTime follows the real time of the machine. A frame that is due is
//     presented, a frame the machine is late for is skipped. The rule is the
//     one of the timing control of src/win32/winmain.cpp and of the main loop
//     of src/Android/android_main.cpp.
//   * FullSpeed drops the real time tracking: every frame the host asks for is
//     presented. The rule is the one of config.full_speed of the core.
enum class MacSpeedMode {
  RealTime,
  FullSpeed,
};

// The name of a speed mode.
const char* to_string(MacSpeedMode mode);

// Mailbox execution policy.  FreeRun advances whenever the host calls tick;
// FrameStep only advances after an explicit request_step().
enum class MacDriveMode { FreeRun, FrameStep };
const char* to_string(MacDriveMode mode);

// The message of the control plane.
//
// The control plane is the seam of the tickets that sit on the step boundary:
// the host puts its messages into the inbox of the step, the step puts the
// messages it produced into the outbox.
struct MacControlMessage {
  // The subject of the message.
  std::string topic;
  // The body of the message. The format is the one of the control plane.
  std::string payload;
  // TEM-0229: the identity of the request the message belongs to. It is
  // empty for the messages that are not bound to a request. A deferred
  // acquisition (a VBlank wait) uses it to correlate its late reply with
  // the request that armed it.
  std::string request_id = "";
  // TEM-0229: the sequence number of the request (0 when unknown).
  std::uint64_t sequence = 0;
  // TEM-0229: true when the reply of the message is produced later (a
  // deferred VBlank acquisition). The producer of the deferred reply
  // delivers it through the control plane.
  bool deferred = false;
};

// The queue of the control plane.
//
// The inbox carries the messages of the host to the step, the outbox carries
// the messages of the step to the host. Both are drained and filled at the
// boundary of the frame, never inside it.
class MacMessageQueue {
 public:
  // Appends a message to the queue. Returns false when the message has no
  // topic.
  bool push(MacControlMessage message);

  // Takes the oldest message of the queue. Returns false when the queue is
  // empty.
  bool pop(MacControlMessage* message);

  // The number of messages in the queue.
  std::size_t size() const { return messages_.size(); }

  // True when the queue holds no message.
  bool empty() const { return messages_.empty(); }

  // Drops every message of the queue.
  void clear() { messages_.clear(); }

 private:
  std::deque<MacControlMessage> messages_;
};

// The state of one frame boundary.
//
// The frame describes the single frame the step drove: its number, the time
// of the machine when the boundary was entered, the virtual time the machine
// had at the end of the frame and the decision of the speed control.
struct MacStepFrame {
  // The number of the frame. The first frame of a stepper is 1.
  std::uint64_t index = 0;
  // The time of the machine when the boundary was entered.
  std::uint64_t now_ms = 0;
  // The virtual time of the machine at the end of the frame.
  std::uint64_t virtual_ms = 0;
  std::uint64_t virtual_us = 0;
  // True when the frame was presented.
  bool presented = false;
  // True when the frame was skipped.
  bool skipped = false;
  // The speed control that was in charge.
  MacSpeedMode mode = MacSpeedMode::RealTime;
};

// The hooks of the step boundary.
//
// The hooks are called at the boundary of the frame: the frame is opened
// before the VM runs and closed after the frame was presented. The inbox is
// handed to the hook at the opening, the outbox at the closing. They are the
// points where the control plane is served.
class IMacStepHooks {
 public:
  virtual ~IMacStepHooks() = default;

  // The hook at the opening of the frame boundary. The inbox of the step is
  // handed to the hook here: the host messages are read here.
  virtual void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) = 0;

  // The hook at the closing of the frame boundary. The outbox of the step is
  // handed to the hook here: the messages of the frame are read here.
  virtual void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) = 0;
};

// The VM the step boundary drives.
//
// The step boundary drives the VM by one frame per step. The VM of the
// Mac shell (IMacVm) is adapted to this interface by the shell
// (mac_shell.cpp).
class IMacStepVm {
 public:
  virtual ~IMacStepVm() = default;

  // Advances the VM by one frame.
  virtual Status run_frame() = 0;

  // The duration of one frame of the machine, in 1/1024 of a millisecond.
  // Zero means the VM does not report its own timing.
  virtual std::uint32_t frame_interval() const { return 0; }

  // The rate of the frames of the machine. Zero means the VM does not report
  // its own timing.
  virtual std::uint32_t frame_rate() const { return 0; }
};

// The timing of the frames of the machine.
//
// The core reports the duration of a frame in 1/1024 of a millisecond
// (emu->get_frame_interval of src/win32/winmain.cpp) and the rate of the
// frames of the machine (emu->get_frame_rate). A VM that implements this
// interface hands its own timing to the step boundary; a VM that does not
// leaves the step boundary with the timing it was configured with.
class IMacFrameTiming {
 public:
  virtual ~IMacFrameTiming() = default;

  virtual std::uint32_t frame_interval() const = 0;
  virtual std::uint32_t frame_rate() const = 0;
};

// The presenter of the step boundary.
//
// The presenter shows the current frame of the VM. The screen layer of the
// Mac shell (MacScreen) is adapted to this interface by the shell
// (mac_shell.cpp).
class IMacStepPresenter {
 public:
  virtual ~IMacStepPresenter() = default;

  // Presents the current frame of the VM.
  virtual Status present_frame() = 0;

  // Presents the current frame only when the VM framebuffer or GUI/overlay
  // state changed since the last present. Defaults to unconditional present.
  virtual Status present_frame_if_needed(bool* presented_out) {
    const Status st = present_frame();
    if (presented_out != nullptr) *presented_out = st.ok();
    return st;
  }

  // The number of frames presented so far.
  virtual std::uint64_t presented_frames() const { return 0; }
};

// The stepper: the step based main loop of the Mac version.
//
// The stepper owns no loop. Its step() is the whole main loop of one frame:
//
//   1. the boundary opens: the hooks are called and the inbox is served,
//   2. the VM is driven by one frame,
//   3. the speed control decides whether the frame is presented or skipped,
//   4. the frame is presented,
//   5. the boundary closes: the outbox is filled and the hooks are called.
//
// The display synchronization of the host calls step() once per tick. The
// timing rules are the ones of the main loop of src/win32/winmain.cpp and of
// src/Android/android_main.cpp, moved to the boundary of the frame and with
// the sleep of the loop left out: the display synchronization of the host
// paces the steps.
//
// The real time tracking accumulates the virtual time of the machine and
// advances the deadline of the next presentation with it. A frame the machine
// is not due for yet is skipped, a frame that is due is presented. The full
// speed mode drops the tracking: every frame the host asks for is presented.
class MacStepper {
 public:
  // The dependencies of the stepper.
  struct Deps {
    // Required. The VM the step drives.
    IMacStepVm* vm = nullptr;
    // Required. The presenter that shows the frame.
    IMacStepPresenter* presenter = nullptr;
    // Optional. The clock of the step. The system clock is used when it is
    // missing.
    IMacClock* clock = nullptr;
    // Optional. The hooks of the step boundary.
    IMacStepHooks* hooks = nullptr;
    // The duration of one frame of the machine in 1/1024 of a millisecond,
    // used when the VM does not report its own timing. The default is the
    // duration of a frame of a 60 Hz machine.
    std::uint32_t frame_interval = 17066;
    // The rate of the frames of the machine, used when the VM does not report
    // its own timing.
    std::uint32_t frame_rate = 60;
    // When true, idle frames with unchanged visual state omit draw/present.
    bool idle_skip_present = true;
    // Optional callback returning true when an external control-plane transport
    // has inbound messages waiting to be serviced even on a paced-skipped tick.
    std::function<bool()> has_pending_control;
  };

  explicit MacStepper(const Deps& deps);

  // Drives one frame of the VM and crosses the frame boundary once.
  //
  // The call returns when the frame is done. Direct callers and deterministic
  // verification fixtures invoke step() to advance exactly one VM frame.
  Status step();

  // Paced display-synchronization entry point.
  //
  // Accumulates elapsed real time from the clock and advances the VM according
  // to the emulated machine's frame_interval() (in 1/1024 ms), independent of
  // the host display's refresh rate (60Hz / 120Hz / 240Hz). When no VM frame
  // is due yet, skips VM execution while still servicing pending control-plane
  // mailbox messages immediately.
  Status tick();

  // Services control-plane traffic without running a VM frame.  The Mac
  // dialog gate uses this while an operator-facing alert has paused the VM.
  Status service_control();

  // The inbox of the step: the messages of the host, read at the opening of
  // the frame boundary.
  MacMessageQueue& inbox() { return inbox_; }

  // The outbox of the step: the messages of the step, written at the closing
  // of the frame boundary.
  MacMessageQueue& outbox() { return outbox_; }

  // The speed control of the step.
  MacSpeedMode speed_mode() const { return mode_; }
  void set_speed_mode(MacSpeedMode mode) { mode_ = mode; }
  MacDriveMode drive_mode() const { return drive_mode_; }
  void set_drive_mode(MacDriveMode mode) { drive_mode_ = mode; }
  void request_step(std::uint64_t frames = 1) { step_budget_ += frames; }

  // Idle draw/present suppression control.
  bool idle_skip_present() const { return deps_.idle_skip_present; }
  void set_idle_skip_present(bool enabled) { deps_.idle_skip_present = enabled; }

  // The number of frames the VM ran.
  std::uint64_t frame_count() const { return frame_count_; }

  // The number of frames the step presented.
  std::uint64_t presented_frames() const { return presented_frames_; }

  // The number of frames the speed control skipped.
  std::uint64_t skipped_frames() const { return skipped_frames_; }

  // The number of display-sync ticks skipped because the VM was not due yet.
  std::uint64_t paced_skipped_ticks() const { return paced_skipped_ticks_; }

  // The number of presents skipped because VM & GUI visual state was unchanged.
  std::uint64_t idle_skipped_presents() const { return idle_skipped_presents_; }

  // Total number of tick() calls received from display synchronization.
  std::uint64_t tick_count() const { return tick_count_; }

  // Most recent VM run_frame() and present durations in microseconds.
  std::uint64_t last_vm_run_us() const { return last_vm_run_us_; }
  std::uint64_t last_present_us() const { return last_present_us_; }

  // The virtual time of the machine, in milliseconds.
  std::uint64_t virtual_ms() const { return virtual_ms_; }
  std::uint64_t virtual_us() const { return virtual_us_; }

  // The frame of the last step.
  const MacStepFrame& last_frame() const { return last_frame_; }

 private:
  // Executes one VM frame boundary, optionally allowing presentation.
  Status run_one_frame(std::uint64_t now_ms, bool allow_present, bool use_speed_decide);
  // Services control-plane inbox/outbox hooks without advancing the VM.
  Status service_control_only(std::uint64_t now_ms);
  // Effective emulated frame interval in 1/1024 ms.
  std::uint32_t current_frame_interval() const;
  // The decision of the speed control for one frame.
  bool decide(std::uint64_t now_ms);

  Deps deps_{};
  IMacClock* clock_ = nullptr;
  MacSpeedMode mode_ = MacSpeedMode::RealTime;
  MacDriveMode drive_mode_ = MacDriveMode::FreeRun;
  std::uint64_t step_budget_ = 0;
  MacMessageQueue inbox_{};
  MacMessageQueue outbox_{};
  MacStepFrame last_frame_{};
  std::uint64_t frame_count_ = 0;
  std::uint64_t presented_frames_ = 0;
  std::uint64_t skipped_frames_ = 0;
  std::uint64_t paced_skipped_ticks_ = 0;
  std::uint64_t idle_skipped_presents_ = 0;
  std::uint64_t tick_count_ = 0;
  std::uint64_t last_vm_run_us_ = 0;
  std::uint64_t last_present_us_ = 0;
  std::uint64_t virtual_ms_ = 0;
  std::uint64_t virtual_us_ = 0;
  std::uint32_t virtual_us_remainder_ = 0;
  // High-resolution pacing accumulator for tick(), in 1/1024 ms units.
  bool has_last_tick_us_ = false;
  std::uint64_t last_tick_us_ = 0;
  std::uint64_t pace_budget_1024ms_ = 0;
  // The deadline of the next presentation, in the milliseconds of the clock.
  std::uint64_t deadline_ = 0;
  bool has_deadline_ = false;
  // The number of frames skipped since the last presentation.
  std::uint32_t skip_run_ = 0;
};

} // namespace neo::mac
