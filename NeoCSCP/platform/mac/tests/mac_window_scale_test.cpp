// TEM-0193: the window scale of the Mac port.
//
// The test covers the three parts of the window scale:
//
//   1. the [mac] section of the ini file of the machine holds the scale and
//      restores it (persistence and restore),
//   2. the scale multiplies the size of the window in points,
//   3. the scale multiplies the magnification of the drawing: the layout of
//      the port draws the screen of the machine into the surface of the
//      window, so a bigger surface draws the screen bigger.
//
// The test writes its files into the directory it is given, so the run
// leaves no file in the checkout.
#include "mac_config.hpp"
#include "mac_layout.hpp"
#include "mac_ui_scale.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
int failures = 0;

void check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void write_file(const std::filesystem::path& path, const std::string& contents) {
  std::ofstream out(path, std::ios::trunc);
  out << contents;
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

// The size of the window in points for a scale, and the size of the surface
// in pixels that follows from it (the backing scale of the test is 1).
struct Measured {
  std::uint32_t window_width_pt = 0;
  std::uint32_t window_height_pt = 0;
  std::uint32_t surface_width_px = 0;
  std::uint32_t surface_height_px = 0;
  std::uint32_t real_screen_width_px = 0;
  std::uint32_t real_screen_height_px = 0;
  std::uint32_t rate_num = 0;
  std::uint32_t rate_den = 0;
  double glyph_scale = 0.0;
};

// Measures the window and the drawing for a base size and a window scale.
Measured measure(std::uint32_t base_width_pt, std::uint32_t base_height_pt,
                 std::uint32_t scale, std::uint32_t vm_width, std::uint32_t vm_height) {
  Measured out;
  out.window_width_pt = neo::mac::mac_scaled_window_size(base_width_pt, scale);
  out.window_height_pt = neo::mac::mac_scaled_window_size(base_height_pt, scale);
  out.surface_width_px = out.window_width_pt;
  out.surface_height_px = out.window_height_pt;

  neo::mac::MacLayoutController controller;
  neo::mac::MacSurfacePolicy policy;
  policy.retina_scale = 1;
  const auto result = controller.update_px(
      out.surface_width_px, out.surface_height_px, vm_width, vm_height,
      neo::mac::make_default_layout_policy(), policy, 0, 0);
  if (result.status.ok() && result.value.has_value()) {
    const auto& state = *result.value;
    out.real_screen_width_px = state->real_screen_width;
    out.real_screen_height_px = state->real_screen_height;
    out.rate_num = state->screen_rate.numerator;
    out.rate_den = state->screen_rate.denominator;
  }
  const neo::Rect viewport{0, 0, static_cast<std::int32_t>(out.surface_width_px),
                           static_cast<std::int32_t>(out.surface_height_px)};
  out.glyph_scale = neo::mac::mac_ui_scale_for_viewport(viewport);
  return out;
}

void test_size_mapping() {
  using namespace neo::mac;
  check(mac_scaled_window_size(960, 1) == 960, "scale 1 keeps the base width");
  check(mac_scaled_window_size(960, 2) == 1920, "scale 2 doubles the base width");
  check(mac_scaled_window_size(960, 3) == 2880, "scale 3 triples the base width");
  check(mac_scaled_window_size(640, 2) == 1280, "scale 2 doubles the base height");
  check(mac_unscaled_window_size(1920, 2) == 960, "the inverse of scale 2 is the base width");
  check(mac_unscaled_window_size(2880, 3) == 960, "the inverse of scale 3 is the base width");
  check(mac_unscaled_window_size(960, 1) == 960, "the inverse of scale 1 is the size");
  check(mac_scaled_window_size(0, 2) == 0, "a base size of zero stays zero");

  std::uint32_t canonical = 0;
  check(normalize_mac_window_scale(1, &canonical) && canonical == 1, "scale 1 is valid");
  check(normalize_mac_window_scale(4, &canonical) && canonical == 4, "scale 4 is valid");
  check(!normalize_mac_window_scale(0, &canonical), "scale 0 is invalid");
  check(!normalize_mac_window_scale(5, &canonical), "scale 5 is invalid");
}

void test_config_persistence(const std::filesystem::path& dir) {
  using namespace neo::mac;
  const auto path = dir / "window_scale.ini";
  write_file(path,
             "[mac]\nmachine = x1turbo\nwindow_width = 960\nwindow_height = 640\n"
             "window_scale = 2\n[core]\nkeep = me\n");
  std::string error;
  MacShellConfig config;
  auto status = load_mac_shell_config(path.string(), &config, &error);
  check(status.ok(), "the [mac] section with a window scale loads");
  check(config.has_window_scale, "the window scale is marked present");
  check(config.window_scale == 2, "the window scale is read");
  check(config.window_width == 960, "the plain window size is read");

  // A file without the key keeps the plain scale.
  const auto plain = dir / "window_scale_absent.ini";
  write_file(plain, "[mac]\nwindow_width = 960\n");
  config = MacShellConfig{};
  error.clear();
  status = load_mac_shell_config(plain.string(), &config, &error);
  check(status.ok(), "a [mac] section without a window scale loads");
  check(!config.has_window_scale, "a missing window scale is marked absent");
  check(config.window_scale == 1, "a missing window scale means the plain size");

  // An out of range scale is an error, like the other keys of the section.
  const auto invalid = dir / "window_scale_invalid.ini";
  for (const char* value : {"0", "5", "abc", "-1", "1.5"}) {
    write_file(invalid, std::string("[mac]\nwindow_scale = ") + value + "\n");
    config = MacShellConfig{};
    error.clear();
    status = load_mac_shell_config(invalid.string(), &config, &error);
    check(!status.ok(), std::string("the window scale '") + value + "' is rejected");
  }

  // Saving writes the scale and keeps the other sections.
  const auto saved_path = dir / "window_scale_saved.ini";
  write_file(saved_path, "[core]\ncore_setting = keep-me\n");
  MacShellConfig to_save;
  to_save.machine = "x1turbo";
  to_save.window_width = 960;
  to_save.window_height = 640;
  to_save.window_scale = 3;
  to_save.has_window_scale = true;
  error.clear();
  status = save_mac_shell_config(saved_path.string(), to_save, &error);
  check(status.ok(), "saving a window scale succeeds");
  const std::string saved = read_file(saved_path);
  check(saved.find("window_scale = 3") != std::string::npos,
        "the saved [mac] section names the window scale");
  check(saved.find("[core]\ncore_setting = keep-me") != std::string::npos,
        "saving keeps the other sections of the file");

  // The restore: the saved scale comes back with the next launch.
  MacShellConfig restored;
  error.clear();
  status = load_mac_shell_config(saved_path.string(), &restored, &error);
  check(status.ok(), "the saved file loads again");
  check(restored.has_window_scale && restored.window_scale == 3,
        "the next launch restores the window scale");
  check(mac_scaled_window_size(restored.window_width, restored.window_scale) == 2880,
        "the restored scale opens the window at the scaled size");
}

void test_rendering_scale(const std::filesystem::path& dir) {
  // The screen of the machine (the X1 turbo) and the plain window of the
  // port: 960x640 points (the default size of the shell).
  constexpr std::uint32_t kVmWidth = 640;
  constexpr std::uint32_t kVmHeight = 400;
  constexpr std::uint32_t kBaseWidth = 960;
  constexpr std::uint32_t kBaseHeight = 640;

  const Measured one = measure(kBaseWidth, kBaseHeight, 1, kVmWidth, kVmHeight);
  const Measured two = measure(kBaseWidth, kBaseHeight, 2, kVmWidth, kVmHeight);
  const Measured three = measure(kBaseWidth, kBaseHeight, 3, kVmWidth, kVmHeight);

  std::cout << "window scale measurement (base window " << kBaseWidth << "x"
            << kBaseHeight << " points, screen of the machine " << kVmWidth << "x"
            << kVmHeight << " pixels)\n";
  for (const auto& item : {std::make_pair(1u, one), std::make_pair(2u, two),
                           std::make_pair(3u, three)}) {
    std::cout << "  scale " << item.first << "x: window = " << item.second.window_width_pt
              << "x" << item.second.window_height_pt << " points, surface = "
              << item.second.surface_width_px << "x" << item.second.surface_height_px
              << " pixels, drawn screen = " << item.second.real_screen_width_px << "x"
              << item.second.real_screen_height_px << " pixels, drawing rate = "
              << item.second.rate_num << "/" << item.second.rate_den
              << ", menu glyph scale = " << item.second.glyph_scale << "\n";
  }

  check(one.window_width_pt == 960 && one.window_height_pt == 640,
        "scale 1 keeps the plain window size");
  check(two.window_width_pt == 1920 && two.window_height_pt == 1280,
        "scale 2 doubles the window size");
  check(three.window_width_pt == 2880 && three.window_height_pt == 1920,
        "scale 3 triples the window size");

  // The screen of the machine is drawn into the surface of the window, so a
  // bigger surface draws it bigger.  The icon bands of the layout keep their
  // size in the coordinates of the machine, so the magnification grows a
  // little more than the factor of the scale.
  const double rate_one = static_cast<double>(one.rate_num) / one.rate_den;
  const double rate_two = static_cast<double>(two.rate_num) / two.rate_den;
  const double rate_three = static_cast<double>(three.rate_num) / three.rate_den;
  check(one.rate_num != 0 && one.rate_den != 0, "the layout answers a drawing rate");
  check(rate_two >= 2.0 * rate_one, "the drawing rate doubles with the scale");
  check(rate_three >= 3.0 * rate_one, "the drawing rate triples with the scale");
  check(two.real_screen_width_px >= 2u * one.real_screen_width_px,
        "scale 2 draws the screen of the machine at least twice as wide");
  check(two.real_screen_height_px >= 2u * one.real_screen_height_px,
        "scale 2 draws the screen of the machine at least twice as high");
  check(three.real_screen_width_px >= 3u * one.real_screen_width_px,
        "scale 3 draws the screen of the machine at least three times as wide");
  check(two.glyph_scale > one.glyph_scale,
        "the menu of the port is drawn bigger with the scale");

  // The evidence of the measurement is written beside the test, so the run
  // keeps the numbers.
  const auto evidence = dir / "window_scale_measurement.txt";
  std::ofstream out(evidence, std::ios::trunc);
  out << "window scale measurement (base window " << kBaseWidth << "x" << kBaseHeight
      << " points, screen of the machine " << kVmWidth << "x" << kVmHeight << " pixels)\n";
  for (const auto& item : {std::make_pair(1u, one), std::make_pair(2u, two),
                           std::make_pair(3u, three)}) {
    out << "scale " << item.first << "x: window = " << item.second.window_width_pt << "x"
        << item.second.window_height_pt << " points, surface = "
        << item.second.surface_width_px << "x" << item.second.surface_height_px
        << " pixels, drawn screen = " << item.second.real_screen_width_px << "x"
        << item.second.real_screen_height_px << " pixels, drawing rate = "
        << item.second.rate_num << "/" << item.second.rate_den
        << ", menu glyph scale = " << item.second.glyph_scale << "\n";
  }
}
}  // namespace

int main(int argc, char** argv) {
  const std::filesystem::path dir =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::current_path();
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  test_size_mapping();
  test_config_persistence(dir);
  test_rendering_scale(dir);
  if (failures != 0) {
    std::cerr << failures << " test assertion(s) failed\n";
    return 1;
  }
  std::cout << "All mac_window_scale tests passed\n";
  return 0;
}
