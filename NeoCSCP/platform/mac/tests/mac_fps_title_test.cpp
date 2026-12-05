// The unit tests of the window title and of the measured frame rate
// (TEM-0192).
//
// The tests cover three things:
//   * the text of the title (the base form and the form with the frame rate),
//   * the throttle of the title updates of the meter,
//   * the persistence of the FPS display in the [mac] section of the ini
//     file of the machine.
//
// The last part of the file is a fixture: it drives the meter with a real
// monotonic clock and prints the titles it produced, so the measured values
// can be read from the output of the test.

#include "mac_config.hpp"
#include "mac_fps_title.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
  }
}

void check_equal(const std::string& actual, const std::string& expected,
                 const std::string& what) {
  if (actual != expected) {
    std::fprintf(stderr, "FAIL: %s: expected \"%s\", got \"%s\"\n", what.c_str(),
                 expected.c_str(), actual.c_str());
    ++failures;
  }
}

std::uint64_t now_us() {
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(since).count());
}

// The tests of the text of the title per machine (TEM-0247).
void test_title_text() {
  struct MachineTitleCase {
    const char* machine;
    const char* device_name;
    const char* expected_base;
    const char* expected_fps;
    const char* expected_active;
  };
  const MachineTitleCase cases[] = {
      {"x1turbo", "SHARP X1turbo", "SHARP X1turbo Emulator",
       "SHARP X1turbo Emulator - 59.9 FPS",
       "SHARP X1turbo Emulator emulation active"},
      {"pc8801ma", "NEC PC-8801MA", "NEC PC-8801MA Emulator",
       "NEC PC-8801MA Emulator - 59.9 FPS",
       "NEC PC-8801MA Emulator emulation active"},
      {"mz700", "SHARP MZ-700 (NTSC)", "SHARP MZ-700 (NTSC) Emulator",
       "SHARP MZ-700 (NTSC) Emulator - 59.9 FPS",
       "SHARP MZ-700 (NTSC) Emulator emulation active"},
  };
  for (const auto& c : cases) {
    const std::string tag = std::string(c.machine) + ": ";
    check_equal(neo::mac::mac_window_title_base(c.device_name), c.expected_base,
                tag + "base form of the title");
    check_equal(neo::mac::mac_window_title_text(c.device_name, 0.0, false),
                c.expected_base, tag + "title with FPS off (0.0)");
    check_equal(neo::mac::mac_window_title_text(c.device_name, 59.94, true),
                c.expected_fps, tag + "title with FPS on");
    check_equal(neo::mac::mac_window_title_text(c.device_name, 59.94, false),
                c.expected_base, tag + "title with FPS off (59.94)");
    check_equal(neo::mac::mac_emulation_active_text(c.device_name),
                c.expected_active, tag + "emulation active text");
  }
  check_equal(neo::mac::mac_window_title_base(""), "Emulator",
              "empty device name fallback");
}

// The tests of the throttle of the updates.
void test_meter_throttle() {
  neo::mac::MacFpsTitleMeter meter;
  check(meter.update_interval_us() == 500000,
        "the update interval of the meter is 500 ms");
  // 60 frames per second: one frame every 16666 us.
  std::uint64_t clock = 1000000;
  meter.reset(clock);
  int updates = 0;
  double measured = 0.0;
  for (int frame = 1; frame <= 120; ++frame) {
    clock += 16667;
    if (meter.note_frames(clock, 1)) {
      ++updates;
      measured = meter.fps();
    }
  }
  // 120 frames are two seconds: four updates of 500 ms.
  check(updates == 4, "the meter published four updates in two seconds");
  check(std::fabs(measured - 60.0) < 1.0,
        "the measured frame rate is close to 60 frames per second");
  check(meter.has_fps(), "the meter holds a measured frame rate");

  // No frames: no update.
  const std::uint64_t updates_before = meter.update_count();
  for (int i = 0; i != 10; ++i) clock += 16667;
  check(!meter.note_frames(clock, 0), "no update without new frames");
  check(meter.update_count() == updates_before,
        "the update counter does not move without new frames");
}

// The tests of the persistence of the setting.
void test_config_persistence(const std::string& directory) {
  const std::string path = directory + "/x1turbo.ini";
  {
    std::ofstream file(path);
    file << "[mac]\n"
         << "machine = x1turbo\n"
         << "show_fps = false\n"
         << "[core]\n"
         << "keep = yes\n";
  }
  neo::mac::MacShellConfig config;
  std::string error;
  const neo::Status loaded = neo::mac::load_mac_shell_config(path, &config, &error);
  check(loaded.ok(), "the ini file of the machine is readable");
  check(!config.show_fps, "show_fps = false is read");
  check(config.machine == "x1turbo", "the machine name is read");

  config.show_fps = true;
  const neo::Status saved = neo::mac::save_mac_shell_config(path, config, &error);
  check(saved.ok(), "the ini file of the machine is writable");

  neo::mac::MacShellConfig reloaded;
  const neo::Status loaded_again = neo::mac::load_mac_shell_config(path, &reloaded, &error);
  check(loaded_again.ok(), "the saved ini file of the machine is readable");
  check(reloaded.show_fps, "show_fps = true is read back");
  std::ifstream file(path);
  std::string content((std::istreambuf_iterator<char>(file)),
                      std::istreambuf_iterator<char>());
  check(content.find("show_fps = true") != std::string::npos,
        "the ini file of the machine holds the show_fps key");
  check(content.find("[core]") != std::string::npos,
        "the other sections of the ini file of the machine are preserved");

  // The default is on: a machine without the key shows the frame rate.
  const std::string plain = directory + "/plain.ini";
  { std::ofstream file(plain); file << "[mac]\nmachine = x1turbo\n"; }
  neo::mac::MacShellConfig plain_config;
  const neo::Status plain_loaded = neo::mac::load_mac_shell_config(plain, &plain_config, &error);
  check(plain_loaded.ok(), "an ini file without the show_fps key is readable");
  check(plain_config.show_fps, "the FPS display is on by default");
}

// The fixture: the meter driven by a real monotonic clock.
//
// The frames are produced at the rate of the machine (60 per second) and
// the titles are printed, so the measured values and the updates can be
// read from the output.
void fixture_real_clock() {
  neo::mac::MacFpsTitleMeter meter;
  const std::uint64_t start = now_us();
  meter.reset(start);
  const std::string fixture_device = "SHARP X1turbo";
  std::printf("fixture: title base = %s\n",
              neo::mac::mac_window_title_base(fixture_device).c_str());
  std::printf("fixture: update interval = %llu us\n",
              static_cast<unsigned long long>(meter.update_interval_us()));
  const std::uint64_t frame_period_us = 16667;
  int updates = 0;
  for (int frame = 1; frame <= 300; ++frame) {
    const std::uint64_t due = start + static_cast<std::uint64_t>(frame) * frame_period_us;
    std::this_thread::sleep_for(std::chrono::microseconds(
        due > now_us() ? due - now_us() : 0));
    if (meter.note_frames(now_us(), 1)) {
      ++updates;
      std::printf("fixture: update %d at %.3f s: %s (measured %.2f fps)\n", updates,
                  static_cast<double>(now_us() - start) / 1000000.0,
                  neo::mac::mac_window_title_text(fixture_device, meter.fps(), true).c_str(),
                  meter.fps());
    }
  }
  std::printf("fixture: updates = %d\n", updates);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string directory = argc > 1 ? std::string(argv[1]) : std::string(".");
  test_title_text();
  test_meter_throttle();
  test_config_persistence(directory);
  fixture_real_clock();
  if (failures != 0) {
    std::fprintf(stderr, "mac_fps_title_test: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("mac_fps_title_test: all checks passed\n");
  return 0;
}
