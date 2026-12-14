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

#include <algorithm>
#include <cmath>
#include <cstdint>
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

bool same_rect(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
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

bool icons_stay_outside_vm(const MacLayoutState& state, std::string* why) {
  for (const MacIconPlacement& icon : state.icons) {
    if (icon.visible_in_viewport && rects_intersect(icon.clipped_rect, state.vm_screen_rect)) {
      if (why != nullptr) *why = "an icon overlaps the guest viewport";
      return false;
    }
  }
  return true;
}

Rect expected_android_rect(const MacLayoutState& state,
                           long double x0, long double y0,
                           long double x1, long double y1) {
  const auto px_x = [&state](long double x) {
    return static_cast<std::int32_t>(state.viewport_rect.x +
        std::llround((1.0L + x) * state.viewport_rect.width / 2.0L));
  };
  const auto px_y = [&state](long double y) {
    return static_cast<std::int32_t>(state.viewport_rect.y +
        std::llround((1.0L + y) * state.viewport_rect.height / 2.0L));
  };
  const std::int32_t left = px_x(x0), right = px_x(x1);
  const std::int32_t top = px_y(y0), bottom = px_y(y1);
  return Rect{std::min(left, right), std::min(top, bottom),
              std::abs(right - left), std::abs(bottom - top)};
}

Rect expected_android_vm_rect(const MacLayoutState& state) {
  const long double half_w = static_cast<long double>(state.emu_width) / 2.0L;
  const long double half_h = static_cast<long double>(state.emu_height) / 2.0L;
  const long double left = -1.0L + static_cast<long double>(state.left_offset_icon) /
      (half_w + state.left_offset_icon);
  const long double right = 1.0L - static_cast<long double>(state.right_offset_icon) /
      (half_w + state.right_offset_icon);
  const std::uint32_t file_band = state.is_landscape ? 0u : state.bottom_offset_icon;
  const std::uint32_t system_band = state.is_landscape ? 0u : state.top_offset_icon;
  const long double top = 1.0L -
      static_cast<long double>(file_band + state.top_offset_progress) /
          (half_h + file_band + state.top_offset_progress);
  const long double bottom = -1.0L + static_cast<long double>(system_band) /
      (half_h + system_band);
  return expected_android_rect(state, left, bottom, right, top);
}

Rect expected_android_progress_rect(const MacLayoutState& state) {
  const long double half_w = static_cast<long double>(state.emu_width) / 2.0L;
  const long double half_h = static_cast<long double>(state.emu_height) / 2.0L;
  const long double left = -1.0L + static_cast<long double>(state.left_offset_icon) /
      (half_w + state.left_offset_icon);
  const long double right = 1.0L - static_cast<long double>(state.right_offset_icon) /
      (half_w + state.right_offset_icon);
  const std::uint32_t file_band = state.is_landscape ? 0u : state.bottom_offset_icon;
  const long double progress = 1.0L - static_cast<long double>(state.top_offset_progress) /
      (half_h + file_band + state.top_offset_progress);
  return expected_android_rect(state, left, progress, right, 1.0L);
}

bool media_row_meets_progress(const MacLayoutState& state, std::string* why) {
  for (const MacIconPlacement& icon : state.icons) {
    if (icon.kind != neo::mac::MacIconBandKind::File || !icon.visible_in_viewport) continue;
    if (icon.rect.y + icon.rect.height != state.progress_bar_rect.y) {
      if (why != nullptr) *why = "media row does not meet the progress-bar edge";
      return false;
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
    check(same_rect(state.vm_screen_rect, expected_android_vm_rect(state)),
          "A: VM rectangle matches Android NDC reservation formulas");
    check(same_rect(state.progress_bar_rect, expected_android_progress_rect(state)),
          "A: progress rectangle matches Android NDC endpoint");
    check(icons_stay_outside_vm(state, &why), "A: no icon overlaps the VM rectangle (" + why + ")");
    check(media_row_meets_progress(state, &why), "A: media row meets the progress edge (" + why + ")");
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
    check(same_rect(state.vm_screen_rect, expected_android_vm_rect(state)),
          "B: VM rectangle matches Android NDC reservation formulas");
    check(same_rect(state.progress_bar_rect, expected_android_progress_rect(state)),
          "B: progress rectangle matches Android NDC endpoint");

    std::string why;
    check(rows_stay_inside(state, &why), "B: both rows stay inside the viewport (" + why + ")");
    check(icons_stay_outside_vm(state, &why), "B: no icon overlaps the VM rectangle (" + why + ")");
    check(media_row_meets_progress(state, &why), "B: media row meets the progress edge (" + why + ")");
  }

  // ------------------------------------------------------- C. x1turbo (wide)
  // The window of the x1turbo is wide: the layout must stay the landscape one
  // Android scales the VM and both side bands as a single composite viewport.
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
    const std::uint64_t expected_width = static_cast<std::uint64_t>(state.emu_width) *
        state.screen_rate.numerator / state.screen_rate.denominator;
    const std::uint64_t expected_height = static_cast<std::uint64_t>(state.emu_height) *
        state.screen_rate.numerator / state.screen_rate.denominator;
    check(state.real_screen_width == expected_width && state.real_screen_height == expected_height,
          "C: composite pixel size is Android emu dimensions times screenRate");
    check(state.viewport_rect.x == (2518 - static_cast<std::int32_t>(expected_width)) / 2 &&
              state.viewport_rect.y == 90 &&
              state.viewport_rect.width == static_cast<std::int32_t>(expected_width) &&
              state.viewport_rect.height == static_cast<std::int32_t>(expected_height),
          "C: composite is centered horizontally and starts at the top margin");
    check(state.system_band.icon_height_px > 0 &&
              state.system_band.icon_pitch_px >= state.system_band.icon_height_px,
          "C: landscape icons retain Android's NDC-square aspect and column pitch");
    check(state.icons.size() == 15, "C: every icon is placed");
    std::string why;
    check(icons_are_not_clipped(state, &why), "C: no icon is clipped (" + why + ")");
    check(same_rect(state.vm_screen_rect, expected_android_vm_rect(state)),
          "C: VM rectangle matches Android NDC reservation formulas");
    check(same_rect(state.progress_bar_rect, expected_android_progress_rect(state)),
          "C: progress rectangle matches Android NDC endpoint");
    check(icons_stay_outside_vm(state, &why), "C: no icon overlaps the VM rectangle (" + why + ")");
  }

  // --------------------------------------------------- D. fixed width, taller
  // At a width-limited portrait size, growing only the window height must not
  // move the composite; only the blank area below it grows.
  {
    LayoutPolicy policy = neo::mac::make_default_layout_policy();
    MacSurfacePolicy surface{};
    surface.retina_scale = 1;
    surface.orientation_lock = neo::mac::MacOrientationLock::Auto;
    const auto short_result = calculate_mac_layout_px(320, 640, 640, 400, policy, surface, 4, 11, 1);
    const auto tall_result = calculate_mac_layout_px(320, 1000, 640, 400, policy, surface, 4, 11, 1);
    check(short_result.status.ok() && short_result.value.has_value(), "D: short portrait succeeds");
    check(tall_result.status.ok() && tall_result.value.has_value(), "D: tall portrait succeeds");
    if (short_result.status.ok() && short_result.value.has_value() &&
        tall_result.status.ok() && tall_result.value.has_value()) {
      const MacLayoutState& short_state = *short_result.value;
      const MacLayoutState& tall_state = *tall_result.value;
      check(same_rect(short_state.viewport_rect, tall_state.viewport_rect),
            "D: fixed-width composite does not move or resize when height grows");
      check(same_rect(short_state.vm_screen_rect, tall_state.vm_screen_rect),
            "D: guest block stays fixed when only window height grows");
      check(same_rect(short_state.progress_bar_rect, tall_state.progress_bar_rect),
            "D: progress block stays fixed when only window height grows");
      check(short_state.icons.size() == tall_state.icons.size(), "D: icon count stays fixed");
      bool same_icons = short_state.icons.size() == tall_state.icons.size();
      for (std::size_t i = 0; same_icons && i < short_state.icons.size(); ++i) {
        same_icons = same_rect(short_state.icons[i].rect, tall_state.icons[i].rect);
      }
      check(same_icons, "D: all icon positions stay fixed when only window height grows");
      check(tall_state.viewport_rect.y + tall_state.viewport_rect.height < 1000 - 60,
            "D: extra height is left below the top-anchored composite");
    }
  }

  if (g_failures == 0) {
    std::cout << "RESULT: PASS\n";
    return 0;
  }
  std::cout << "RESULT: FAIL\n";
  return 1;
}
