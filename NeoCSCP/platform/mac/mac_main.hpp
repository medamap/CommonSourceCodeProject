#pragma once

#include "mac_events.hpp"
#include "mac_shell.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace neo::mac {

// The AppKit host of the Mac shell.
//
// The host owns the window, the view and the display synchronization. It owns
// no loop of its own: the display synchronization drives one step of the
// shell per tick, and the AppKit event pump only delivers the events of the
// window.
//
// The host is the thin layer of the Mac version. Everything it does is a
// call into the C++ modules of the port: the initialization path and the
// step hook belong to the shell (mac_shell.cpp).
class MacMainHost {
 public:
  ~MacMainHost();
  MacMainHost(const MacMainHost&) = delete;
  MacMainHost& operator=(const MacMainHost&) = delete;

  // Creates the host of the shell. The host is not initialized yet.
  static Result<std::unique_ptr<MacMainHost>> create(const MacShellOptions& options,
                                                      std::string* error);

  // Runs the initialization path of the shell: the configuration is read, the
  // VM is created and the render chain is initialized.
  Status initialize();

  // Opens the window and hosts the surface of the render chain in it.
  Status open_window();

  // Rebinds the view of the window to the active surface of the render chain.
  //
  // A draw method switch replaces the surface of the chain: the content view
  // of the window is replaced by the view of the new surface. Without the
  // rebinding the window keeps the view of the old candidate (the CAMetalLayer
  // of the Metal candidate) and no frame of the new candidate reaches the
  // screen.
  Status rebind_present_view();

  // Starts the display synchronization. Every tick of the display
  // synchronization drives one step of the shell.
  Status start_display_sync();

  // Runs the AppKit event pump until `stop` returns true.
  //
  // The pump delivers the events of the window. It produces no frame: the
  // frames are produced by the display synchronization.
  Status pump_events(const std::function<bool()>& stop);

  // Runs the AppKit event pump until the quit is requested.
  Status run_until_quit();

  // Explicit headless-mailbox execution loop. Unlike GUI display
  // synchronization it does not open a window; FreeRun/no-wait therefore
  // progresses as fast as the VM. Mailbox use alone still opens the window.
  Status run_mailbox_until_quit();

  // Asks the host to stop.
  void request_quit();

  // True when the window is open.
  bool window_opened() const;

  // True when the window of the host is on the screen.
  bool window_visible() const;

  // True when the AppKit application is active.
  bool app_active() const;

  // True when the host window is currently the key window receiving keyboard input.
  bool window_is_key() const;

  // Current host window size in logical points, if open.
  bool window_frame_points(std::uint32_t* width_pt, std::uint32_t* height_pt) const;

  // Current host window content rect size in logical points, if open.
  bool window_content_points(std::uint32_t* width_pt, std::uint32_t* height_pt) const;

  // Current host window frame origin in logical points (macOS screen coordinates), if open.
  bool window_origin_points(std::int32_t* x_pt, std::int32_t* y_pt) const;

  // True when the open window has NSWindowStyleMaskResizable enabled.
  bool window_is_resizable() const;

  // Programmatically resizes or moves the open NSWindow in logical points
  // (triggers real AppKit windowDidResize:/windowDidMove: notifications).
  Status set_window_content_points(std::uint32_t width_pt, std::uint32_t height_pt);
  Status set_window_origin_points(std::int32_t x_pt, std::int32_t y_pt);

  // Explicitly captures the open window's size and position and saves it to
  // the shell configuration file (also called automatically on end-live-resize,
  // move, and exit).
  Status save_window_geometry_now();

  // TEM-0194: runs the native transition of the fullscreen of the window
  // (the fullscreen of macOS).  The state of the window is written back into
  // the shell when the transition ends.
  Status toggle_fullscreen_now();

  // TEM-0194: true when the window of the host is in the native fullscreen.
  bool window_is_fullscreen() const;

  // Main display size in logical points, if a screen is attached.
  static bool main_screen_points(std::uint32_t* width_pt, std::uint32_t* height_pt);

  // Attaches/syncs the VM physical keyboard event handler on event_root.
  Status sync_vm_keyboard_events();

  // True when the quit was requested.
  bool quit_requested() const;

  // The number of ticks of the display synchronization.
  std::uint64_t display_sync_ticks() const;

  // The number of steps of the shell that failed.
  std::uint64_t step_failures() const;

  // The number of frames the VM ran in the steps of the shell.
  //
  // The counter is driven by the display synchronization: every tick of the
  // display synchronization runs one step of the shell.
  std::uint64_t frame_count() const;

  // The number of frames the speed control of the step skipped.
  std::uint64_t skipped_frames() const;

  // The number of display-sync ticks skipped because the VM was not due yet.
  std::uint64_t paced_skipped_ticks() const;

  // The number of idle frames where draw/present was skipped.
  std::uint64_t idle_skipped_presents() const;

  // Active presentation backend and external observation summary string.
  PresentationPath active_render_backend() const;
  std::string render_backend_summary() const;

  // Samples the real NSWindow / contentView / CALayer presented content and
  // surface readback statistics as a JSON object for verification.
  std::string probe_window_content_json() const;

  // Active sound wiring status and metrics (TEM-0134).
  bool sound_streaming() const;
  SoundMetrics sound_metrics() const;
  std::string sound_summary() const;

  // Reported nominal display refresh rate in Hz (0 if unavailable).
  double display_refresh_hz() const;

  // Puts a message of the control plane into the inbox of the step.
  //
  // The inbox is read at the opening of the frame boundary, so the message
  // is served by the step that follows. Returns false when the shell has no step
  // or when the message has no topic.
  bool push_control_message(const std::string& topic, const std::string& payload);

  // The event router of the host: the software window system the events of
  // the machine are captured by.
  //
  // The host owns the root of the object tree.  The objects of the GUI are
  // added to the tree by the module that owns the layout.
  MacEventRouter* events() const;

  // The root of the object tree of the host.
  WsObject* event_root() const;


  // The shell of the host.
  MacShell* shell() const;

  // Handles a window resize or backing-scale change from AppKit or tests:
  // updates the render chain, layout snapshot, view binding, and input bounds
  // while cancelling stale pointer captures (TEM-0033 §5.9 / §8.1).
  Status handle_window_resize(std::uint32_t width_pt, std::uint32_t height_pt,
                              std::uint32_t backing_scale);

  // Number of window resize notifications handled by the host.
  std::uint64_t resize_events() const;

  // Counters for window geometry saves triggered at resize commit, move, and exit.
  std::uint64_t live_resize_saves() const;
  std::uint64_t move_saves() const;
  std::uint64_t exit_saves() const;

  // Attaches/syncs the shell's TEM-0308 one-board WsObject hit-testing subtree
  // (built via make_board_object()) in event_root under icons/menu/media.
  Status sync_board_events();

  // Attaches/syncs the shell's TEM-0090 icons/wallpaper WsObject hit-testing
  // layer in event_root (under the menu overlay, above the bare surface).
  Status sync_icons_wallpaper_events();

  // Attaches/syncs the shell's menu WsObject in event_root (above icons,
  // under the modal media picker). Callable headlessly as well as on window open.
  Status sync_menu_events();

  // Attaches/syncs the shell's TEM-0092 in-canvas media picker WsObject as
  // the topmost modal layer in event_root.
  Status sync_media_events();

 private:
  MacMainHost();

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace neo::mac
