// The window title of the Mac version and the measured frame rate.
//
// The title base form is "{DEVICE_NAME} Emulator" (TEM-0247), where
// DEVICE_NAME comes from the running machine's generated/VM configuration,
// and the measured frame rate is appended to it while the FPS display is on
// (TEM-0192).  The module is header only on purpose: it holds the formatting
// and the measuring rules only, so the host (mac_main.mm) and the fixtures
// (tests/mac_fps_title_test.cpp) share exactly one implementation.

#ifndef NEO_MAC_FPS_TITLE_HPP
#define NEO_MAC_FPS_TITLE_HPP

#include <cstdint>
#include <cstdio>
#include <string>

namespace neo::mac {

// The base form of the title of the window: "{DEVICE_NAME} Emulator".
inline std::string mac_window_title_base(const std::string& device_name) {
  if (device_name.empty()) return "Emulator";
  return device_name + " Emulator";
}

// Builds the text of the title.
//
// With the FPS display off the title is the base form alone.  With the FPS
// display on the measured frame rate is appended as " - <value> FPS"; the
// value has one decimal so that the title does not change its width (and
// does not flicker) on small frame rate differences.
inline std::string mac_window_title_text(const std::string& device_name,
                                         double fps, bool show_fps) {
  std::string text = mac_window_title_base(device_name);
  if (!show_fps) return text;
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), " - %.1f FPS", fps);
  text += buffer;
  return text;
}

// The display-sleep / accessibility activity text for the running machine:
// "{DEVICE_NAME} Emulator emulation active".
inline std::string mac_emulation_active_text(const std::string& device_name) {
  return mac_window_title_base(device_name) + " emulation active";
}

// Measures the frame rate of the machine and throttles the title updates.
//
// The meter counts the frames the machine produced inside a measurement
// window.  When the window is longer than the update interval the measured
// rate is published and the window restarts, so the title is refreshed at
// most once per interval.  The timestamps are microseconds of a monotonic
// clock and are supplied by the caller, which keeps the meter free of any
// clock of its own (and testable).
class MacFpsTitleMeter {
 public:
  // The title is refreshed twice a second.  It is fast enough to look
  // alive, and slow enough that the title bar does not flicker.
  static constexpr std::uint64_t kDefaultUpdateIntervalUs = 500000;

  explicit MacFpsTitleMeter(std::uint64_t update_interval_us = kDefaultUpdateIntervalUs)
      : update_interval_us_(update_interval_us == 0 ? kDefaultUpdateIntervalUs : update_interval_us) {}

  // Starts a new measurement window.
  void reset(std::uint64_t now_us) {
    window_start_us_ = now_us;
    window_frames_ = 0;
    started_ = true;
    fps_ = 0.0;
    has_fps_ = false;
  }

  // Records `frames` produced frames and reports whether the title is due.
  //
  // The measured rate is the number of the frames of the window divided by
  // the length of the window.
  bool note_frames(std::uint64_t now_us, std::uint64_t frames) {
    if (!started_) reset(now_us);
    if (frames == 0) return false;
    window_frames_ += frames;
    const std::uint64_t elapsed = now_us >= window_start_us_ ? now_us - window_start_us_ : 0;
    if (elapsed < update_interval_us_) return false;
    fps_ = static_cast<double>(window_frames_) * 1000000.0 / static_cast<double>(elapsed);
    has_fps_ = true;
    window_frames_ = 0;
    window_start_us_ = now_us;
    ++update_count_;
    return true;
  }

  // The last measured frame rate, in frames per second.
  double fps() const { return fps_; }

  // Whether a frame rate was measured at least once.
  bool has_fps() const { return has_fps_; }

  // The number of the published measurements.
  std::uint64_t update_count() const { return update_count_; }

  // The interval of the title updates, in microseconds.
  std::uint64_t update_interval_us() const { return update_interval_us_; }

 private:
  std::uint64_t update_interval_us_ = kDefaultUpdateIntervalUs;
  std::uint64_t window_start_us_ = 0;
  std::uint64_t window_frames_ = 0;
  std::uint64_t update_count_ = 0;
  double fps_ = 0.0;
  bool started_ = false;
  bool has_fps_ = false;
};

}  // namespace neo::mac

#endif  // NEO_MAC_FPS_TITLE_HPP
