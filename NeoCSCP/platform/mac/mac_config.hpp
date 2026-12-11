#pragma once

#include "neo/types.hpp"

#include <cstdint>
#include <string>

namespace neo::mac {

// The configuration of the Mac shell.
//
// The values are the settings of the shell itself: the machine the shell
// runs and the size of the window it opens. The configuration of the
// emulator is loaded by the config module of the core and is not read here.
//
// The settings live in the [mac] section of the machine ini
// ({machine}.ini, next to the bundle; the config/ folder is abolished,
// TEM-0242), alongside the configuration of the emulator
// (boss decision 2026-12-01: every setting changed from the menu belongs
// in {machine}.ini). The file is an ini file: "[section]" lines and
// "key = value" lines. The keys of the section "mac" are read, the other
// sections are ignored. A legacy mac_shell.ini next to the machine ini is
// still read when the machine ini holds no [mac] keys yet, and is removed
// on the first save into the machine ini.
struct MacShellConfig {
  // The machine the shell runs.
  std::string machine;
  // The size of the window in points. Zero means no saved size (use default 960x640).
  std::uint32_t window_width = 0;
  std::uint32_t window_height = 0;
  // Saved window frame origin in logical points (macOS screen coordinates).
  bool has_window_position = false;
  std::int32_t window_x = 0;
  std::int32_t window_y = 0;
  // True when the window covers the whole screen.
  //
  // The state is the native macOS fullscreen of the window (TEM-0194): the
  // host runs the transition and reports the result, so the value follows
  // the window (the green button and Esc leave the fullscreen) and the next
  // launch opens the window in the same state.
  bool fullscreen = false;
  // Requested presentation backend ("auto", "metal", "coregraphics", "direct").
  std::string render_backend = "auto";
  // The sampling of the display filter of the platform menu (Mac > Display
  // > Filter): "bilinear" (the default) or "nearest".  The effective
  // sampling falls back to nearest on a backend without the bilinear
  // capability; the request itself is what is persisted here.
  std::string display_filter = "bilinear";
  // The rendering stretch mode of the platform menu (TEM-0195, Mac > Display
  // > Stretch Mode): "dot_by_dot", "stretch" (default), "stretch_aspect", or
  // "fill".  Matches FullscreenStretch enum values.
  std::string stretch_mode = "stretch";
  bool has_stretch_mode = false;
  // The UI locale setting of the shell (TEM-0156): "system" follows
  // the system language, "ja" / "en" pin the UI language.
  std::string ui_locale = "system";
  // True when the menu of the emulator is drawn on the surface.
  bool menu_enabled = true;
  // The path of the font file of the menu.  DotGothic16 is the font of the
  // menu; the path is the path of the file of the port.  TEM-0242: the font
  // is inside the bundle, so the default is relative to the resources of the
  // bundle (the app resolves a relative path there).
  std::string menu_font_path = "font/DotGothic16-Regular.ttf";
  std::string host_pad_assignments;
  // The locale of the menu.  The locale names the character set of the font
  // atlas of the menu.
  std::string menu_locale = "en";
  // The size of the em box of the font of the menu, in pixels.
  std::uint32_t menu_pixel_size = 16;
  // Dialog stop thresholds are deliberately mode-specific.  Zero is the
  // strictest setting; the headless default is zero because it has no human
  // AppKit surface on which to answer a question.
  std::uint32_t dialog_threshold_gui = 1;
  std::uint32_t dialog_threshold_headless = 0;
  // Prevent display sleep while emulation is running.  This is a Mac host
  // preference and therefore lives beside the dialog thresholds in [mac].
  bool sleep_inhibit = true;
  // Show the measured frame rate in the title bar of the window.  The
  // setting is a Mac host preference and therefore lives in [mac].
  bool show_fps = true;
  // No key means inherit the launcher's priority, rather than forcing 0.
  bool has_process_nice = false;
  std::int32_t process_nice = 0;
  // The magnification of the window (TEM-0193).
  //
  // The value is the factor the saved window size is multiplied with: 1 is
  // the plain size, 2 is twice as large, and so on.  The emulated screen is
  // drawn at the matching magnification, because the layout of the port
  // scales the screen of the machine into the surface of the window.  The
  // scale is a Mac host preference and therefore lives in [mac].
  std::uint32_t window_scale = 1;
  // No key means the file named no scale (the plain size is used).
  bool has_window_scale = false;
};

// The window scales the port offers: 1x (plain) up to 4x.
inline constexpr std::uint32_t kMacMinWindowScale = 1;
inline constexpr std::uint32_t kMacMaxWindowScale = 4;

// Normalizes a window scale.
// The value must be kMacMinWindowScale..kMacMaxWindowScale.
bool normalize_mac_window_scale(std::uint32_t raw, std::uint32_t* canonical_out);

// The size in points of the window for a base size and a window scale.
//
// The base size is the size the ini file holds; the scale multiplies it.
// A scale of 1 keeps the base size.
std::uint32_t mac_scaled_window_size(std::uint32_t base_size, std::uint32_t scale);

// The base size in points of the window for a size that a scale produced.
//
// The inverse of mac_scaled_window_size: the size is divided by the scale,
// so the ini file keeps the plain size and the scale stays the only
// multiplier of the window.
std::uint32_t mac_unscaled_window_size(std::uint32_t scaled_size, std::uint32_t scale);

// Normalizes and validates a render backend name.
// Accepts "auto", "metal", "coregraphics" (aliases: "cg", "quartz"),
// and "direct" (aliases: "software", "cpu"), case-insensitively.
bool normalize_mac_render_backend(const std::string& raw, std::string* canonical_out);

// Normalizes and validates a display filter name.
// Accepts "bilinear" and "nearest", case-insensitively.
bool normalize_mac_display_filter(const std::string& raw, std::string* canonical_out);
// Normalizes and validates a stretch mode name (TEM-0195).
// Accepts "dot_by_dot", "stretch", "stretch_aspect", and "fill", case-insensitively.
bool normalize_mac_stretch_mode(const std::string& raw, std::string* canonical_out);
bool normalize_mac_ui_locale(const std::string& raw, std::string* canonical_out);

// Reads the configuration of the shell from `path`.
//
// An empty path is not an error: the defaults are kept. A path that names a
// file that cannot be read or that cannot be parsed is an error.
Status load_mac_shell_config(const std::string& path, MacShellConfig* config,
                              std::string* error);

// Saves the configuration of the shell to `path`, preserving any non-[mac]
// sections that already exist in the file.
Status save_mac_shell_config(const std::string& path, const MacShellConfig& config,
                              std::string* error);

} // namespace neo::mac
