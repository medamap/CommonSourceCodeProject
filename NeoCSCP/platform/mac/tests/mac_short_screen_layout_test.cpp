// Unit test for TEM-0284: the icons must not be squashed on a vertically
// short screen.
//
//   A. a vertically short screen (the X-07 aspect): the vertical icon columns
//      of the landscape layout do not fit into the height of the emulator
//      screen -> the layout computation switches to the portrait layout;
//   B. a portrait layout whose horizontal icon row does not fit into the
//      width of the emulator screen -> the icon size is stepped down on the
//      TEM-0033 icon size table until the row fits;
//   C. a normal, wide screen (the x1turbo aspect): the layout is unchanged.
//
// The test reads only the layout of the product code; it never writes a
// configuration file.

#include "mac_layout.hpp"

#include <iostream>
#include <string>
#include <vector>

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

using neo::mac::MacIconPlacement;
using neo::Rect;
using neo::mac::calculate_mac_layout_px;
using neo::LayoutPolicy;
using neo::mac::MacLayoutState;
using neo::mac::MacSurfacePolicy;

bool rects_intersect(const Rect& a, const Rect& b) {
  return !(a.x + a.width <= b.x || b.x + b.width <= a.x ||
           a.y + a.height <= b.y || b.y + b.height <= a.y);
}

// The icons of one band must not overlap each other.
bool icons_do_not_overlap(const MacLayoutState& state, std::string* why) {
  std::vector<MacIconPlacement> system;
  std::vector<MacIconPlacement> file;
  for (const MacIconPlacement& icon : state.icons) {
    if (icon.kind == neo::mac::MacIconBandKind::System) {
      system.push_back(icon);
    } else {
      file.push_back(icon);
    }
  }
  for (const std::vector<MacIconPlacement>* band : {&system, &file}) {
    for (std::size_t i = 1; i < band->size(); ++i) {
      if (rects_intersect((*band)[i - 1].rect, (*band)[i].rect)) {
        if (why != nullptr) *why = "two icons of one band overlap";
        return false;
      }
    }
  }
  return true;
}

// Every icon of the layout must lie inside the viewport (nothing is clipped).
bool icons_are_not_clipped(const MacLayoutState& state, std::string* why) {
  for (const MacIconPlacement& icon : state.icons) {
    if (icon.rect.x != icon.clipped_rect.x || icon.rect.y != icon.clipped_rect.y ||
        icon.rect.width != icon.clipped_rect.width ||
        icon.rect.height != icon.clipped_rect.height) {
      if (why != nullptr) *why = "an icon is clipped by the viewport";
      return false;
    }
  }
  return true;
}

// The row of a band must stay inside the viewport: the icons of the top row
// are placed from the right edge to the left, the icons of the bottom row
// from the left edge to the right.
bool rows_stay_inside(const MacLayoutState& state, std::string* why) {
  for (const MacIconPlacement& icon : state.icons) {
    if (icon.kind == neo::mac::MacIconBandKind::System) {
      if (icon.rect.x < state.viewport_rect.x) {
        if (why != nullptr) *why = "a top row icon leaves the viewport on the left";
        return false;
      }
    } else {
      if (icon.rect.x + icon.rect.width >
          state.viewport_rect.x + state.viewport_rect.width) {
        if (why != nullptr) *why = "a bottom row icon leaves the viewport on the right";
        return false;
      }
    }
  }
  return true;
}

}  // namespace

int main() {
  // ---------------------------------------------------------------- A. X-07
  // The X-07 shows 256x192; the surface of the window is 512x384 (the retina
  // scale of 2).  The window is wider than high, so the orientation decision
  // of the surface policy picks the landscape layout, but the vertical icon
  // columns do not fit into the height of the emulator screen.
  {
    LayoutPolicy policy = neo::mac::make_default_layout_policy();
    MacSurfacePolicy surface{};
    surface.retina_scale = 1;
    surface.orientation_lock = neo::mac::MacOrientationLock::Auto;

    const auto result = calculate_mac_layout_px(512, 384, 256, 192, policy, surface, 4, 11, 1);
    check(result.status.ok() && result.value.has_value(), "A: the X-07 layout succeeds");
    if (!result.status.ok() || !result.value.has_value()) return 1;
    const MacLayoutState& state = *result.value;

    check(!state.is_landscape, "A: the layout is portrait");
    check(state.forced_portrait, "A: the portrait layout is the forced one");
    check(state.landscape_column_overflow,
          "A: the reason (the landscape column does not fit) is recorded");
    // The icon size was stepped down (the effective step is observable) but
    // the configured policy of the caller is untouched.
    check(state.system_band.band_px <= policy.vertical_system_icon,
          "A: the effective system band never exceeds the configured one");
    check(state.system_band.band_px == policy.vertical_system_icon - state.system_band.step_down * neo::mac::kIconBandStepPx, "A: the effective step is observable");
    check(state.policy.vertical_system_icon == policy.vertical_system_icon &&
              state.policy.vertical_media_icon == policy.vertical_media_icon,
          "A: the configured icon sizes are not rewritten");

    std::string why;
    check(icons_are_not_clipped(state, &why), "A: no icon is clipped (" + why + ")");
    check(icons_do_not_overlap(state, &why), "A: no two icons overlap (" + why + ")");
    check(rows_stay_inside(state, &why), "A: both rows stay inside the viewport (" + why + ")");
    check(state.system_band.required_extent_px <= state.real_screen_width,
          "A: the top system row fits into the width of the emulator screen");
    check(state.file_band.required_extent_px <= state.real_screen_width,
          "A: the bottom media row fits into the width of the emulator screen");
  }

  // ------------------------------------------------------- B. portrait step
  // A portrait surface with the largest icon size of the table: the top
  // system row does not fit into the width of the emulator screen, so the
  // icon size has to be stepped down until it fits.
  {
    LayoutPolicy policy = neo::mac::make_default_layout_policy();
    policy.vertical_system_icon = 61;  // the index 7 of the icon size table
    policy.vertical_media_icon = 61;
    policy.digest.clear();

    MacSurfacePolicy surface{};
    surface.retina_scale = 1;
    surface.orientation_lock = neo::mac::MacOrientationLock::Auto;

    const auto result = calculate_mac_layout_px(320, 640, 256, 192, policy, surface, 4, 11, 1);
    check(result.status.ok() && result.value.has_value(), "B: the portrait layout succeeds");
    if (!result.status.ok() || !result.value.has_value()) return 1;
    const MacLayoutState& state = *result.value;

    check(!state.is_landscape, "B: the layout is portrait");
    check(!state.forced_portrait, "B: the portrait layout is the natural one");
    check(state.system_band.band_px < 61, "B: the icon size was stepped down");
    check(state.system_band.step_down > 0, "B: the effective step is observable");
    check(state.system_band.band_px ==
              61u - state.system_band.step_down * neo::mac::kIconBandStepPx,
          "B: the effective band is the configured band minus the steps");
    check(state.policy.vertical_system_icon == 61,
          "B: the configured icon size of the ini is not rewritten");
    check(state.system_band.required_extent_px <= state.real_screen_width,
          "B: the top system row fits into the width of the emulator screen");
    check(state.file_band.required_extent_px <= state.real_screen_width,
          "B: the bottom media row fits into the width of the emulator screen");

    std::string why;
    check(rows_stay_inside(state, &why), "B: both rows stay inside the viewport (" + why + ")");
  }

  // ------------------------------------------------------- C. x1turbo (wide)
  // The window of the x1turbo is wide: the layout must stay the landscape one
  // TEM-0352 reserves bands across the full margin interior and retains
  // landscape when its non-overlapping square icon columns fit.
  {
    LayoutPolicy policy = neo::mac::make_default_layout_policy();
    MacSurfacePolicy surface{};
    surface.retina_scale = 1;
    surface.orientation_lock = neo::mac::MacOrientationLock::Auto;

    const auto result = calculate_mac_layout_px(2518, 1624, 640, 400, policy, surface, 4, 11, 1);
    check(result.status.ok() && result.value.has_value(), "C: the x1turbo layout succeeds");
    if (!result.status.ok() || !result.value.has_value()) return 1;
    const MacLayoutState& state = *result.value;

    check(state.is_landscape, "C: the normal X1 window stays landscape");
    check(!state.forced_portrait, "C: the fitting column does not force portrait");
    check(state.system_band.band_px == 54 && state.file_band.band_px == 54,
          "C: the icon bands are the configured ones");
    check(state.system_band.step_down == 0 && state.file_band.step_down == 0,
          "C: no icon size step was applied");
    check(state.real_screen_width == 2518 && state.real_screen_height == 1474,
          "C: the composite uses the entire margin interior");
    check(state.viewport_rect.x == 0 && state.viewport_rect.y == 90 &&
              state.viewport_rect.width == 2518 && state.viewport_rect.height == 1474,
          "C: margins anchor the composite");
    check(state.system_band.icon_size_px > 0 && state.system_band.icon_pitch_px >= state.system_band.icon_size_px,
          "C: square icons have a non-overlapping pitch");
    check(state.icons.size() == 15, "C: every icon is placed");
    std::string why;
    check(icons_are_not_clipped(state, &why), "C: no icon is clipped (" + why + ")");
  }

  if (g_failures == 0) {
    std::cout << "RESULT: PASS\n";
    return 0;
  }
  std::cout << "RESULT: FAIL\n";
  return 1;
}
