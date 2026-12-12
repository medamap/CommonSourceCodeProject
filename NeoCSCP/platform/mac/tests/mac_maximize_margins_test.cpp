// Unit test for TEM-0256: five-tap maximize rendering and left/right margins.

#include "mac_layout.hpp"
#include "mac_menu_config.hpp"

#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& name) {
  if (!ok) {
    ++g_failures;
    std::cout << "FAIL: " << name << "\n";
    return;
  }
  std::cout << "PASS: " << name << "\n";
}

}  // namespace

int main(int argc, char** argv) {
  const std::string ini_path = (argc > 1) ? argv[1] : "";

  // 1. Normal vs maximized layout with all four margins.
  {
    neo::LayoutPolicy policy = neo::mac::make_default_layout_policy();
    policy.top_margin = 90;
    policy.bottom_margin = 60;

    neo::mac::MacSurfacePolicy surface{};
    surface.retina_scale = 1;
    surface.safe_inset_left = 30;
    surface.safe_inset_right = 60;
    surface.maximized = false;

    const auto normal = neo::mac::calculate_mac_layout_px(
        960, 640, 640, 400, policy, surface, 4, 11, 1);
    check(normal.status.ok() && normal.value.has_value(), "normal layout succeeds");
    check(!normal.value->icons.empty(), "normal layout has icons");
    check(normal.value->progress_bar_rect.width > 0 &&
              normal.value->progress_bar_rect.height > 0,
          "normal layout has progress bar");
    check(normal.value->safe_rect_px.x == 30 &&
              normal.value->safe_rect_px.width == 960 - 30 - 60,
          "normal layout respects left and right margins via safe_rect");
    check(normal.value->vm_screen_rect.x >= 30 &&
              normal.value->vm_screen_rect.x + normal.value->vm_screen_rect.width <= 900,
          "normal layout guest screen stays within left/right margins");

    surface.maximized = true;
    const auto maximized = neo::mac::calculate_mac_layout_px(
        960, 640, 640, 400, policy, surface, 4, 11, 2);
    check(maximized.status.ok() && maximized.value.has_value(), "maximized layout succeeds");
    check(maximized.value->icons.empty(), "maximized layout has no icons");
    check(maximized.value->progress_bar_rect.width == 0 &&
              maximized.value->progress_bar_rect.height == 0,
          "maximized layout has no progress bar");
    check(maximized.value->vm_screen_rect.x == maximized.value->viewport_rect.x &&
              maximized.value->vm_screen_rect.y == maximized.value->viewport_rect.y &&
              maximized.value->vm_screen_rect.width == maximized.value->viewport_rect.width &&
              maximized.value->vm_screen_rect.height == maximized.value->viewport_rect.height,
          "maximized layout guest screen fills viewport");
    check(maximized.value->vm_screen_rect.width > normal.value->vm_screen_rect.width ||
              maximized.value->vm_screen_rect.height > normal.value->vm_screen_rect.height,
          "maximized layout expands guest screen compared to normal");
    check(maximized.value->vm_screen_rect.x >= 30 &&
              maximized.value->vm_screen_rect.x + maximized.value->vm_screen_rect.width <= 900,
          "maximized layout respects left and right margins");
    check(maximized.value->vm_screen_rect.y >= 90 &&
              maximized.value->vm_screen_rect.y + maximized.value->vm_screen_rect.height <= 640 - 60,
          "maximized layout respects top and bottom margins");

    // Aspect ratio preservation (stretch keeps aspect, empty space allowed).
    // Interior is 870x490; guest is 640x400 (1.6:1). 490 * 1.6 = 784 <= 870, so width=784, height=490.
    check(maximized.value->vm_screen_rect.height == 490,
          "maximized layout fills interior height");
    const auto aspect=neo::mac::compute_stretched_vm_rect(
        maximized.value->screen_area_rect,640,400,640,480,neo::mac::FullscreenStretch::Stretch);
    check(aspect.width == 784 && aspect.height == 490,
          "maximized layout preserves 640:400 aspect ratio with horizontal letterbox");

    // Changing left/right margins moves placement.
    neo::mac::MacSurfacePolicy shifted = surface;
    shifted.safe_inset_left = 120;
    shifted.safe_inset_right = 0;
    const auto moved = neo::mac::calculate_mac_layout_px(
        960, 640, 640, 400, policy, shifted, 4, 11, 3);
    check(moved.status.ok() && moved.value.has_value(), "shifted layout succeeds");
    check(moved.value->vm_screen_rect.x != maximized.value->vm_screen_rect.x,
          "changing left/right margins moves guest placement");
  }

  // 2. INI persistence for ScreenLeftMargin and ScreenRightMargin.
  if (!ini_path.empty()) {
    neo::mac::MacMenuConfig cfg;
    cfg.screen_left_margin = 60;
    cfg.screen_right_margin = 120;
    const auto write_st = neo::mac::write_mac_menu_config(ini_path, cfg);
    check(write_st.ok(), "write_mac_menu_config_filtered succeeds");

    neo::mac::MacMenuConfig loaded;
    const auto read_st = neo::mac::read_mac_menu_config(ini_path, &loaded);
    check(read_st.ok(), "read_mac_menu_config succeeds");
    check(loaded.screen_left_margin == 60, "ScreenLeftMargin round-trips via ini");
    check(loaded.screen_right_margin == 120, "ScreenRightMargin round-trips via ini");
  }

  if (g_failures != 0) {
    std::cout << "FAIL: " << g_failures << " checks failed\n";
    return 1;
  }
  std::cout << "PASS: TEM-0256 maximize rendering and left/right margins\n";
  return 0;
}
