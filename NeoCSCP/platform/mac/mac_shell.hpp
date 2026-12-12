#pragma once

#include "mac_board_view.hpp"
#include "mac_config.hpp"
#include "mac_cp_base.hpp"
#include "mac_cp_common_ops.hpp"
#include "mac_cp_control.hpp"
#include "mac_cp_device_catalog.hpp"
#include "mac_cp_media.hpp"
#include "mac_cp_observe.hpp"
#include "mac_cp_raw_catalog.hpp"
#include "mac_cp_vblank.hpp"
#include "mac_icons_wallpaper.hpp"
#include "mac_media.hpp"
#include "mac_menu_actions.hpp"
#include "mac_menu_view.hpp"
#include "mac_home_wizard.hpp"
#include "mac_input_dialogs.hpp"
#include "mac_screen_margin_dialog.hpp"
#include "mac_mouse_settings_dialog.hpp"
#include "mac_volume_dialog.hpp"
#include "mac_font_dialog.hpp"
#include "mac_pad_assignment_dialog.hpp"
#include "mac_joystick.hpp"
#include "mac_quit_confirmation.hpp"
#include "mac_state.hpp"
#include "mac_step.hpp"
#include "mac_tap_gestures.hpp"
#include "mac_vm.hpp"
#include "osd_sound.hpp"
#include "neo/render.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// The geometry of the host window.
//
// The shell needs the size of the host window before the window is opened:
// the render chain is opened on a surface of that size. The host answers the
// size of the window it will open.
class IMacHostGeometry {
 public:
  virtual ~IMacHostGeometry() = default;

  // The size of the host window in pixels.
  //
  // A fullscreen host answers the size of the screen in pixels, a windowed
  // host the size of its window in pixels.
  virtual Status host_pixel_size(bool fullscreen, std::uint32_t* width,
                                  std::uint32_t* height) const = 0;
};

// The options of the Mac shell.
struct MacShellOptions {
  // Path of the configuration file of the shell. Empty means the defaults.
  std::string config_path;
  // Optional directory holding `{machine}.ini` (defaults to the directory of
  // `config_path` when empty).
  std::string machine_config_dir;
  // Optional explicit `{machine}.ini` path overriding directory + machine name.
  std::string machine_config_path;
  // Optional app-level mailbox root.  Parsed by mac_main.mm so the existing
  // shell option parser remains untouched; an empty value preserves the
  // ordinary GUI startup path.
  std::string mailbox_dir;
  // Mailbox-only CLI overrides. Empty retains the GUI defaults.
  std::string speed_mode;
  std::string drive_mode;
  // Temporary headless-only override.  It is intentionally never copied to
  // MacShellConfig, so --dialog-threshold cannot mutate the saved ini value.
  bool dialog_threshold_headless_overridden = false;
  std::uint32_t dialog_threshold_headless_override = 0;
  // Path of the home-resolution ini (TEM-0155), passed by the
  // launcher. Empty disables home resolution (development runs).
  std::string home_ini_path;
  // The home directory of the user (TEM-0241). The home folder wizard
  // browses it; empty means the folder of the temporary directory.
  std::string user_home;
  // The machine the shell runs. Empty means the machine of the configuration.
  std::string machine;
  // The size of the window in pixels when the configuration names none and
  // the host has no geometry.
  std::uint32_t default_width = 960;
  std::uint32_t default_height = 640;
  // Backing scale factor (1 = non-Retina, 2 = Retina).
  std::uint32_t backing_scale = 1;
  // Number of icons laid out in the file and system bands (TEM-0033 §6).
  std::uint32_t file_icon_count = 0;
  std::uint32_t system_icon_count = kDefaultSystemIconCount;
  // True when the window covers the whole screen.
  bool fullscreen = false;
  // True when the command line explicitly overrode the fullscreen mode (e.g. --windowed).
  bool fullscreen_overridden = false;
  // Requested render backend ("auto", "metal", "coregraphics", "direct").
  std::string render_backend;
  // True when the command line explicitly specified --backend / --render-backend.
  bool render_backend_overridden = false;
  // The UI locale setting of the shell (TEM-0156): "system", "ja" or
  // "en", and whether it was explicitly specified.
  std::string ui_locale;
  bool ui_locale_overridden = false;
  // The system language to resolve "system" against (a BCP-47 string
  // such as "ja-JP").  Empty asks the system at startup.  The
  // verification harness sets it to make the resolution measurable.
  std::string system_language;
  // Optional. The geometry of the host window.
  const IMacHostGeometry* geometry = nullptr;
  // Optional. The clock of the step boundary. The clock of the system is
  // used when it is missing. The verification harness puts a manual clock
  // here, so the timing of the step is measurable.
  IMacClock* clock = nullptr;

  // Optional. The hooks of the step boundary. The hooks are called at the
  // opening and at the closing of every frame boundary.
  IMacStepHooks* hooks = nullptr;

  // Optional. Overrides the audio output device used by MacSound (when null,
  // MacShell obtains the registered CoreAudio device via create_mac_audio_device()).
  IAudioDevice* audio_device = nullptr;
};

// Reads the options of the shell from the command line.
//
// The switches are "--config <path>", "--machine <name>", "--width <points>",
// "--height <points>" and "--windowed". A switch that is not known is an
// error.
Status parse_mac_shell_options(int argc, const char* const* argv,
                               MacShellOptions* options, std::string* error);

// The steps of the initialization path of the shell.
enum class MacInitStep {
  // The configuration of the shell was read.
  Config,
  // The VM was created.
  Vm,
  // The render chain was initialized.
  Render,
};

// The name of a step of the initialization path.
const char* to_string(MacInitStep step);

// The shell of the Mac version.
//
// The shell owns the initialization path of the Mac version and the step
// hook. The initialization path runs in this order:
//
//   1. the configuration of the shell is read (mac_config.cpp),
//   2. the VM is created (mac_vm.cpp),
//   3. the render chain is initialized (mac_switch.cpp, osd_screen.cpp).
//
// The AppKit layer of mac_main.mm owns none of this. It opens the window,
// hosts the surface of the chain and drives the step hook from the display
// synchronization.
class MacShell {
 public:
  ~MacShell();
  MacShell(const MacShell&) = delete;
  MacShell& operator=(const MacShell&) = delete;

  // Creates the shell. The shell is not initialized yet.
  static Result<std::unique_ptr<MacShell>> create(const MacShellOptions& options);

  // Runs the initialization path. The steps run in the order of the design:
  // the configuration is read, the VM is created and the render chain is
  // initialized. The trace of the steps that ran is kept for the report.
  Status initialize();

  // The step hook of the shell: it advances the VM by one frame and presents
  // the frame of the VM.
  //
  // The hook is the step of the stepper (mac_step.cpp): the VM drive, the
  // frame boundary, the speed control and the control plane are all inside
  // the step.
  Status step();

  // Paced display-sync entry point: advances the VM according to the emulated
  // machine's frame timing (independent of host display refresh rate) and
  // suppresses redundant draw/present work while idle.
  Status tick();

  // Marks the visual presentation dirty so the next frame will redraw/present
  // even if the VM framebuffer pixels did not change.
  void mark_visual_dirty();

  // Computes a fingerprint of the current VM frame + GUI/overlay visual state
  // used to detect idle static screens.
  std::uint64_t visual_state_hash() const;

  // The stepper of the shell: the step based main loop of the Mac version.
  // It is null until the initialization path ran.
  const MacStepper* stepper() const { return stepper_.get(); }

  // The inbox of the step: the messages of the host, read at the opening of
  // the frame boundary.
  MacMessageQueue* inbox();

  // The outbox of the step: the messages of the step, written at the closing
  // of the frame boundary.
  MacMessageQueue* outbox();

  // The speed control of the step: the real time tracking or the full speed.
  MacSpeedMode speed_mode() const;
  void set_speed_mode(MacSpeedMode mode);
  MacDriveMode drive_mode() const;
  void set_drive_mode(MacDriveMode mode);
  void request_drive_steps(std::uint64_t frames = 1);

  // The number of frames the VM ran in the steps of the shell.
  std::uint64_t frame_count() const;

  // The number of frames the speed control skipped.
  std::uint64_t skipped_frames() const;

  // The number of display-sync ticks skipped because the VM was not due yet.
  std::uint64_t paced_skipped_ticks() const;

  // The number of presents skipped because VM & GUI visual state was unchanged.
  std::uint64_t idle_skipped_presents() const;

  // The virtual time of the machine, in milliseconds.
  std::uint64_t virtual_ms() const;
  std::uint64_t virtual_us() const;

  // Releases the VM and the render chain. The shell can be initialized again
  // after the shutdown.
  Status shutdown();

  // True when the initialization path ran to its end.
  bool initialized() const { return initialized_; }

  // The resolved home folder of this launch (from the
  // NEO_CSCP_X1_ROM_HOME environment the launcher / wizard set).
  // Empty when no home was resolved.
  const std::string& home_folder() const { return home_folder_; }

  // Handler for the Mac-only "open the home folder in Finder"
  // menu command. The host wires it to NSWorkspace; without a
  // handler the command reports Unavailable.
  using OpenFolderHandler = std::function<void(const std::string&)>;
  void set_open_folder_handler(OpenFolderHandler handler) {
    open_folder_handler_ = std::move(handler);
  }

  // The steps of the initialization path that ran, in order.
  const std::vector<MacInitStep>& init_trace() const { return init_trace_; }

  // The reason of the last failed step of the shell.
  const std::string& last_error() const { return last_error_; }

  // The number of frames the step hook produced.
  std::uint64_t step_count() const { return step_count_; }

  // The number of frames the screen layer presented.
  std::uint64_t presented_frames() const { return screen_.presented_frames(); }

  // The surface the frames are presented on. It is null until the render
  // chain is initialized.
  ISurfacePort* active_surface() const;

  // The human-readable device name of the running machine (DEVICE_NAME from
  // the core VM), or empty before the VM is created.
  std::string machine_device_name() const;

  // The path the frames are presented on.
  PresentationPath active_path() const;

  // Requested render backend ("auto", "metal", "coregraphics", "direct") and
  // where the request came from ("cli", "config", "auto").
  const std::string& render_backend_requested() const { return render_backend_requested_; }
  const std::string& render_backend_source() const { return render_backend_source_; }
  // Single-line external observation summary of the selected render backend.
  std::string render_backend_summary() const;

  // The configuration of the shell after the configuration was read.
  const MacShellConfig& config() const { return config_; }

  // The menu of the emulator, or null when the menu is disabled or when the
  // font of the menu could not be read.
  //
  // The menu is a drawing object of the software window system: the host
  // routes the pointer and the wheel events of the machine to it.
  MacMenuController* menu() const { return menu_.get(); }

  // The reason why the menu is not there, when it is not there.
  const std::string& menu_error() const { return menu_error_; }

  // The click handling of the menu of the emulator.
  //
  // The handling owns the configuration the menu writes and the file of the
  // configuration of the machine.
  MacMenuActions* menu_actions() const { return menu_actions_.get(); }

  // Sets the optional target that receives menu command actions and host
  // effects triggered through the menu.
  void set_menu_action_target(MacMenuActionTarget* target) {
    menu_action_target_ = target;
  }
  MacMenuActionTarget* menu_action_target() const { return menu_action_target_; }

  // The size of the window in points the shell opens.
  std::uint32_t window_width() const;
  std::uint32_t window_height() const;
  // The magnification of the window (TEM-0193): the saved window size is
  // multiplied with it, so the emulated screen is drawn at the matching
  // magnification.  The value is 1 when the window is shown plain.
  std::uint32_t window_scale() const { return config_.window_scale; }
  // Changes the magnification of the window and persists the setting to the
  // [mac] section of the ini file of the machine (boss rule for the Mac
  // settings), so the choice survives the next launch.
  Status set_window_scale(std::uint32_t scale);
  bool has_saved_window_size() const;
  bool has_saved_window_position() const { return config_.has_window_position; }
  std::int32_t saved_window_x() const { return config_.window_x; }
  std::int32_t saved_window_y() const { return config_.window_y; }
  const std::string& shell_config_path() const { return options_.config_path; }

  // Records the current windowed geometry (content size in logical points and
  // optional frame origin in logical points) into the shell configuration and
  // persists it to `options_.config_path` when save_shell_config() is called.
  void record_window_geometry(std::uint32_t width_pt, std::uint32_t height_pt,
                              bool has_position, std::int32_t x_pt, std::int32_t y_pt);
  Status save_shell_config();
  std::uint64_t shell_config_save_count() const { return shell_config_save_count_; }

  std::uint32_t dialog_threshold(bool headless) const;
  Status set_dialog_threshold(bool headless, std::uint32_t threshold);
  bool sleep_inhibit_enabled() const { return config_.sleep_inhibit; }
  using SleepInhibitHandler = std::function<Status(bool)>;
  void set_sleep_inhibit_handler(SleepInhibitHandler handler) {
    sleep_inhibit_handler_ = std::move(handler);
  }
  Status set_sleep_inhibit_enabled(bool enabled);
  bool query_sleep_inhibit_state(const std::string& command, bool* enabled,
                                 bool* checked, bool* radio) const;
  // Whether the measured frame rate is shown in the title bar of the window.
  bool show_fps_enabled() const { return config_.show_fps; }
  // Turns the frame rate display on or off and persists the setting to the
  // [mac] section of the ini file of the machine.
  Status set_show_fps_enabled(bool enabled);
  Status set_process_nice(std::int32_t value);
  bool query_process_nice_state(const std::string& command, bool* enabled,
                                bool* checked, bool* radio) const;
  // Whether a dialog at `level` stops the emulator in this launch mode.
  bool dialog_stops(bool headless, std::uint32_t level) const;
  // Pause sources are separate so closing a GUI menu cannot accidentally
  // resume an unresolved headless alert.
  void set_gui_dialog_paused(bool paused);
  void set_headless_dialog_paused(bool paused);
  bool dialog_paused() const { return gui_dialog_paused_ || headless_dialog_paused_; }

  // Live resize tracking (TEM-0033 §5.9 / §8.1): resizes the active render
  // chain surface and updates the layout snapshot.  Rejected sizes keep the
  // previous valid snapshot and surface intact.
  Status resize_pixels(std::uint32_t width_px, std::uint32_t height_px,
                       std::uint32_t retina_scale = 0);
  Status resize_window_points(std::uint32_t width_pt, std::uint32_t height_pt,
                              std::uint32_t retina_scale);

  // Runtime layout, scaling filter, color-vision mode, and progress controls.
  Status set_layout_policy(const LayoutPolicy& policy);
  Status apply_menu_layout_config();
  Status set_surface_policy(const MacSurfacePolicy& policy);
  Status set_filter_settings(const FilterSettings& settings);
  // The display filter of the platform menu (Mac > Display > Filter,
  // TEM-0161): the requested sampling, its effective form after the
  // negotiation with the backend capabilities, and whether the active
  // backend can sample bilinear at all.  The request is persisted in
  // the shell configuration; the menu and the mailbox share these.
  Sampling display_filter() const {
    return config_.display_filter == "nearest" ? Sampling::Nearest
                                               : Sampling::Bilinear;
  }
  Sampling effective_display_filter() const {
    return effective_filters().effective.sampling;
  }
  bool display_filter_bilinear_supported() const {
    return screen_.backend_capabilities().bilinear;
  }
  std::string display_filter_name() const {
    return display_filter() == Sampling::Bilinear ? "bilinear" : "nearest";
  }
  std::string display_filter_effective_name() const {
    return effective_display_filter() == Sampling::Bilinear ? "bilinear"
                                                            : "nearest";
  }
  Status set_display_filter(Sampling sampling);
  // Answers the menu state (enabled / checked / radio) of the display
  // filter commands; false for any other command.
  bool query_display_filter_state(const std::string& command, bool* enabled,
                                  bool* checked, bool* radio) const;

  // Stretch mode of the platform menu (TEM-0195): "dot_by_dot", "stretch",
  // "stretch_aspect", or "fill". Persisted in [mac] stretch_mode of {machine}.ini.
  FullscreenStretch stretch_mode() const;
  std::string stretch_mode_name() const;
  Status set_stretch_mode(FullscreenStretch mode);
  Status set_stretch_mode_by_name(const std::string& name);
  bool query_stretch_mode_state(const std::string& command, bool* enabled,
                                bool* checked, bool* radio) const;

  // TEM-0194: the native fullscreen of the host window.
  //
  // The state is the state of the window: the host runs the native
  // transition and the notifications of the host write the state back, so
  // the value in the ini file of the machine follows the window (the green
  // button and Esc leave the fullscreen).
  bool fullscreen_enabled() const { return config_.fullscreen; }
  // Writes the state of the window and persists it in the ini file of the
  // machine (the [mac] section).
  Status set_fullscreen_enabled(bool enabled);
  // The handler that runs the native transition of the window of the host.
  //
  // The handler answers the request; the state of the window is written back
  // by the host through set_fullscreen_enabled() when the transition ends.
  using FullscreenToggleHandler = std::function<Status()>;
  void set_fullscreen_toggle_handler(FullscreenToggleHandler handler) {
    fullscreen_toggle_handler_ = std::move(handler);
  }
  // Asks the host to run the native transition of the window.
  Status toggle_fullscreen();
  // The state of the item of the menu of the fullscreen (a check item).
  bool query_fullscreen_state(const std::string& command, bool* enabled, bool* checked,
                              bool* radio) const;
  Rect last_vm_screen_rect() const { return screen_.last_vm_screen_rect(); }

  // Draw Method of the platform menu (TEM-0158): the request in menu
  // terms (auto | metal | opengles30 | opengles20 | coregraphics |
  // direct), the active backend in config terms, and runtime switching
  // through the render switch. The request is kept even when a switch
  // falls back; the radio check follows the active backend.
  std::string draw_method_request() const { return render_backend_requested_; }

  // The UI locale of the shell (TEM-0156): the setting ("system" |
  // "ja" | "en") and the effective locale ("ja" | "en").
  const std::string& ui_locale_setting() const { return ui_locale_setting_; }
  const std::string& ui_locale() const { return ui_locale_; }
  Status set_ui_locale_setting(const std::string& setting);
  bool query_ui_locale_state(const std::string& command, bool* enabled,
                             bool* checked, bool* radio) const;
  std::string draw_method_active() const;
  bool draw_method_available(const std::string& name) const;
  Status set_draw_method(const std::string& name);
  // The handler that is told that the presentation path changed.
  //
  // A draw method switch replaces the surface of the chain: the window of the
  // host shows the frames of the new surface, so the host has to rebind its
  // view to it. The handler runs on the thread of the switch (the main thread
  // of the host).
  using PresentationChangedHandler = std::function<void()>;
  void set_presentation_changed_handler(PresentationChangedHandler handler) {
    presentation_changed_handler_ = std::move(handler);
  }
  bool query_draw_method_state(const std::string& command, bool* enabled,
                               bool* checked, bool* radio,
                               std::optional<std::string>* dynamic_label) const;
  Status set_color_vision_mode(MacColorVisionMode mode, bool apply_to_ui = false);
  void update_media_progress();
  void set_progress(bool visible, std::uint32_t percent);
  // Shows a short message over the canvas for a few seconds (TEM-0153),
  // for operations that have no other visible reaction.  Draw-only:
  // the toast never takes input.
  void show_toast(const std::string& text);

  // TEM-0231: the recovery of the configuration.
  //
  // "Undo Config" swaps the file of the configuration of the machine
  // ({machine}.ini) with its newest backup ({machine}.ini.0).  The undo and
  // the redo are the same operation, so the action can be pressed again to
  // go back.  The settings that have a live apply path (the draw method, the
  // display filter) are applied right away; the other settings take full
  // effect at the next boot.
  Status undo_config();

  // True when a backup of the configuration exists, so the action has
  // something to undo.
  bool undo_config_available() const;

  // TEM-0256: maximized rendering inside the window (owned centrally by MacShell).
  bool screen_maximized() const { return screen_maximized_; }
  Status set_screen_maximized(bool maximized);
  Status toggle_screen_maximized();

  // TEM-0231: the tap gestures of the recovery.
  //
  // The taps of the canvas are counted while the gap between two taps is at
  // most half a second; a sequence commits when a second passes with no tap
  // after the last one.  Exactly three taps open the config menu, ten taps
  // or more undo the configuration, the counts one and two and the counts
  // four to nine do nothing (the counts one and two are fully silent).
  void handle_tap_gesture_tap(std::int64_t now_ms);
  // The clock of the tap gestures: a sequence that has waited long enough
  // commits here.
  void update_tap_gestures(std::int64_t now_ms);
  // The counter indicator of the tap gestures (the GUI of the app draws it).
  const MacTapIndicator& tap_indicator() const { return tap_indicator_; }
  const MacTapGestureRecognizer& tap_gestures() const { return tap_gestures_; }
  // TEM-0296: Host-side tap audio feedback (tick per counted tap, distinct
  // confirm sounds for 3/5/10+ commits), decoupled from rendering and
  // emulated sound devices.
  void set_tap_sound_sink(MacTapAudioFeedback::Sink sink) {
    tap_audio_.set_sink(std::move(sink));
  }
  const MacTapAudioFeedback& tap_audio() const { return tap_audio_; }
  // Captures the current VM frame as a PNG in the snapshot folder
  // beside the state files and returns the saved path (TEM-0154).
  Result<std::string> take_screenshot();
  // Captures the exact last presented window surface (Metal / CoreGraphics /
  // Direct readback) as a PNG at `output_path` for real-window verification.
  Status capture_presented_window_png(const std::string& output_path);
  // Runs the user-facing screenshot operation: capture the PNG and show the
  // same saved/failed toast used by every screenshot trigger (TEM-0189).
  Status capture_screenshot_with_toast();

  MacScreen& screen() { return screen_; }
  const MacScreen& screen() const { return screen_; }
  std::shared_ptr<const MacLayoutState> layout_state() const { return screen_.layout_state(); }
  const FilterSelection& effective_filters() const { return screen_.effective_filters(); }

  // Enables TEM-0090 Neo GUI-layer icons, wallpaper, and lower VM-width progress
  // bar wiring on the shell's MacScreen (Metal -> CoreGraphics -> Direct).
  Status enable_icons_wallpaper(const gui::MachineIconCapabilities& capabilities);
  MacIconsWallpaperLayer* icons_wallpaper() { return icons_wallpaper_.get(); }
  const MacIconsWallpaperLayer* icons_wallpaper() const { return icons_wallpaper_.get(); }

  // TEM-0308: one-board microcomputer board_view wiring (non-null when the VM
  // is compiled with ONE_BOARD_MICRO_COMPUTER).
  MacBoardViewLayer* board_view() { return board_view_.get(); }
  const MacBoardViewLayer* board_view() const { return board_view_.get(); }
  const std::string& board_view_error() const { return board_view_error_; }

  // TEM-0255: the state of the joystick system icon.
  //
  // The icon carries a mode (not permitted / permitted / JoyKey) and the
  // connection state of the host joypad.  The mode is rotated by a click of
  // the icon, the connection state is read through a replaceable boundary
  // (IMacJoystickConnection), so the detection layer of the follow-up ticket
  // is plugged in without touching the icon logic.
  MacJoystickMode joystick_mode() const { return joystick_mode_; }
  bool joystick_connected() const { return joystick_connected_; }
  std::size_t host_pad_ports() const;
  const std::vector<MacHostPad>& host_pads() const;
  std::string host_pad_assignments() const;
  std::string host_pad_resolved() const;
  std::string host_pad_words(bool guest_core = false) const;
  const std::string& host_pad_toast() const { return host_pad_toast_; }
  Status set_host_pad_assignments(const std::string& value);
  Status set_host_pad_fixture(const std::string& value);
  const MacPadAssignmentDialog& pad_assignment_dialog() const { return pad_assignment_dialog_; }
  Status finish_pad_assignment_dialog(MacPadAssignmentDialog::Result result);
  // Rotates the mode of the joystick icon and reports the new mode with a
  // toast.  The mode is applied to the VM (the JoyKey mode turns the
  // keyboard input into joypad input there).
  Status rotate_joystick_mode();
  // Replaces the boundary of the connection state.  The shell keeps the
  // boundary alive; the caller keeps the ownership.
  Status set_joystick_connection(IMacJoystickConnection* connection);
  // The status word of the joypad the VM delivers to the core.
  std::uint32_t joystick_status() const;

  // TEM-0233: sets the mode of the joystick icon to an explicit mode.
  //
  // The mode is applied to the VM first (the JoyKey mode turns the keyboard
  // input into joypad input there), then the state of the icon follows.
  Status set_joystick_mode(MacJoystickMode mode);

  // TEM-0233: the mouse state of the core (the state the guest reads
  // through the mouse interface of the machine).
  MacVmMouseState mouse_state() const;

  // TEM-0233: the state of the two I/O ports of the PSG (the direction, the
  // input value and the output value of every port).
  std::vector<MacVmPsgPortState> psg_port_state() const;

  // TEM-0232: mouse on/off toggle (persisted to {machine}.ini under [Mouse]
  // MouseEnabled) and host-cursor capture control.
  bool mouse_enabled() const;
  bool mouse_captured() const;
  Status set_mouse_enabled(bool enabled, bool persist = true);
  Status toggle_mouse();
  Status set_mouse_captured(bool captured);
  Status toggle_mouse_capture();
  Status route_mouse_input(std::int32_t dx, std::int32_t dy,
                           std::uint32_t buttons, std::uint64_t source_id = 0);
  // TEM-0309: routes physical keyboard events and focus-loss releases through
  // MacControlController / MacInput (M4 key abstraction layer).
  Status route_host_key(const MacHostKeyEvent& event);
  Status release_host_keys();
  void set_mouse_capture_callback(std::function<void(bool captured)> cb) {
    mouse_capture_callback_ = std::move(cb);
  }

  // TEM-0255: the PCG system icon.
  //
  // The toggle reverses the bit of the core dipswitch the PCG of the machine
  // uses (src/Android/android_main.cpp, switchPCG) and the displayed state
  // follows the bit.
  Status toggle_pcg();

  // Activates a system icon (the action of a click on the icon).
  //
  // The mailbox uses it to tap an icon without a pointer, so the tap of the
  // mailbox and the click on the screen share one path.
  Status activate_system_icon(gui::SystemIconKind kind);

  // TEM-0255: the ids of the system icons of the machine.
  //
  // The set follows the definitions the core was compiled with, so the list
  // is the observable of the per machine derivation.
  std::vector<std::string> system_icon_ids() const;

  // Enables TEM-0092 media wiring connecting MediaManager + IMediaPort with
  // the icon band, menu open/close/recent actions, and in-canvas file picker.
  // Automatically enables icons_wallpaper from `profile` if not enabled yet.
  Status enable_media(const media::MediaMachineProfile& profile,
                      media::IMediaPort* port,
                      const MacMediaOptions& options = {});
  MacMediaController* media() { return media_.get(); }
  const MacMediaController* media() const { return media_.get(); }
  void sync_media_icons();

  // TEM-0254: opens the menu of a media slot ("Root > {media}").
  //
  // The menu of the media is the popup of the menu tree that carries the
  // commands of that media ("ID_OPEN_FD1" for the floppy slot 0, "ID_PLAY_TAPE1"
  // for the tape deck), so the machine specific name of the menu is found
  // through the commands and not through a table of names.  The menu is
  // opened at the Root level and the popup of the media is opened under it.
  //
  // It reports whether a menu was opened: a machine whose menu has no entry
  // for the media opens no menu.
  bool open_media_menu(media::MediaKind kind, std::uint32_t slot);

  // Enables TEM-0093 state save/load wiring (core FILEIO save_state/load_state,
  // Android-compatible .scr<slot> thumbnails, local datetime menu labels, and
  // menu preview). Auto-enabled during initialize() when the VM implements
  // IMacVmState; may also be reconfigured with custom options or an injected
  // IMacVmState backend.
  Status enable_state(const MacStateOptions& options = {});
  Status enable_state(IMacVmState* vm_state,
                      const IMacFrameProvider* frame_source,
                      const MacStateOptions& options = {});
  MacStateController* state() { return state_.get(); }
  const MacStateController* state() const { return state_.get(); }

  // Access to the active VM instance (null before initialize() or after shutdown()).
  IMacVm* vm() { return vm_.get(); }
  const IMacVm* vm() const { return vm_.get(); }

  // Access to the M4-generated core config seam when the VM implements IMacVmConfig.
  IMacVmConfig* vm_config() { return vm_config_; }
  const IMacVmConfig* vm_config() const { return vm_config_; }

  // Access to the raw VM memory seam when the VM implements IMacVmMemory (TEM-0096).
  IMacVmMemory* vm_memory() { return vm_memory_; }
  const IMacVmMemory* vm_memory() const { return vm_memory_; }

  // Access to the aggregated DEVICE semantic declaration seam when the VM
  // implements IMacVmSemantic (TEM-0098).
  IMacVmSemantic* vm_semantic() { return vm_semantic_; }
  const IMacVmSemantic* vm_semantic() const { return vm_semantic_; }
  IMacVmRawCatalog* vm_raw_catalog() { return vm_raw_catalog_; }
  MacRawCatalogController* raw_catalog() { return raw_catalog_.get(); }

  // TEM-0229: the VBlank acquisition seam of the VM and its controller.
  IMacVmVBlank* vm_vblank() { return vm_vblank_; }
  MacVBlankController* vblank() { return vblank_.get(); }

  // Access to the VM operation seam when the VM implements IMacVmControl (TEM-0097).
  IMacVmControl* vm_control() { return vm_control_; }
  const IMacVmControl* vm_control() const { return vm_control_; }

  // Access to the real media port seam when the VM implements IMacVmMedia (TEM-0126).
  IMacVmMedia* vm_media() { return vm_media_; }
  const IMacVmMedia* vm_media() const { return vm_media_; }

  // Access to the wired Mac sound layer (TEM-0134).
  IMacSound* sound() { return sound_.get(); }
  const IMacSound* sound() const { return sound_.get(); }
  bool sound_streaming() const;
  bool sound_muted() const { return sound_muted_; }
  void set_sound_muted(bool muted);
  bool toggle_sound_muted();
  SoundMetrics sound_metrics() const;
  const std::string& sound_error() const { return sound_error_; }
  std::string sound_summary() const;

  // Enables or reconfigures TEM-0095 control-plane inbox and outbox foundation
  // (swappable transport, contract-level sync, 9 dump commands, debugger core).
  // Auto-enabled during initialize().
  Status enable_control_plane(const MacControlPlaneOptions& options = {});
  MacControlPlane* control_plane() { return control_plane_.get(); }
  const MacControlPlane* control_plane() const { return control_plane_.get(); }

  // Enables or reconfigures TEM-0098 control-plane DEVICE catalog aggregation,
  // main-loop outbox publication, and declaration-driven dump decoding.
  // Auto-enabled during initialize() when the VM implements IMacVmSemantic.
  Status enable_device_catalog(const MacDeviceCatalogOptions& options = {});
  MacDeviceCatalogController* device_catalog() { return device_catalog_.get(); }
  const MacDeviceCatalogController* device_catalog() const { return device_catalog_.get(); }

  // Enables or reconfigures TEM-0096 control-plane observation commands
  // (memory read with DEVICE declaration loose coupling + raw fallback, and
  // staged 0.25/0.5/1.0 screenshot capture). Auto-enabled during initialize().
  Status enable_observe(const MacObserveOptions& options = {});
  MacObserveController* observe() { return observe_.get(); }
  const MacObserveController* observe() const { return observe_.get(); }

  // Enables or reconfigures TEM-0097 control-plane operation commands
  // (`control.key`, `control.reset`). Auto-enabled during initialize() when
  // the VM implements IMacVmControl.
  Status enable_control(const MacControlOptions& options = {});
  MacControlController* control() { return control_.get(); }
  const MacControlController* control() const { return control_.get(); }

  // Control-plane media mailbox controller (`media.mount`, `media.eject`,
  // `media.status`, `media.list`) backed by the shell's MacMediaController
  // (TEM-0126). Active whenever `enable_media(...)` has succeeded.
  MacMediaControlController* media_control() { return media_control_.get(); }
  const MacMediaControlController* media_control() const { return media_control_.get(); }

  // Platform-independent mailbox common operation layer thin Mac binder
  // (`menu.invoke`/`menu.query`, `param.get`/`param.set`/`param.list`,
  // `media.mount`/`media.eject`/`media.status`/`media.list`, TEM-0127).
  MacCommonOpsController* common_ops() { return common_ops_.get(); }
  const MacCommonOpsController* common_ops() const { return common_ops_.get(); }

  // Unified menu operation entry point shared by BOTH the GUI menu click hook
  // and the common mailbox layer (`menu.invoke` / `menu.query`).
  Status invoke_menu_command(const std::string& command,
                             bool* config_changed_out = nullptr);
  Status invoke_menu_command_id(std::int32_t command_id,
                                bool* config_changed_out = nullptr);
  bool query_menu_command(const std::string& command,
                          std::int32_t* id_out = nullptr,
                          bool* checked_out = nullptr) const;
  bool query_menu_command_id(std::int32_t command_id,
                             std::string* name_out = nullptr,
                             bool* checked_out = nullptr) const;
  // TEM-0231: the state of the recovery item of the menu ("Undo Config"):
  // it is available when a backup of the configuration exists.
  bool query_undo_config_state(const std::string& command, bool* enabled = nullptr,
                               bool* checked = nullptr, bool* radio = nullptr) const;
  // TEM-0256: Mac-local Host > Screen items (Maximize Screen, Screen Left/Right Margin).
  bool query_screen_maximize_state(const std::string& command, bool* enabled = nullptr,
                                   bool* checked = nullptr, bool* radio = nullptr) const;
  bool query_screen_lr_margin_state(const std::string& command, bool* enabled = nullptr,
                                    bool* checked = nullptr, bool* radio = nullptr) const;

  // Resolved `{machine}.ini` path bound to this shell (empty when in-memory only).
  const std::string& machine_config_path() const { return machine_ini_path_; }

  // Persists the active machine configuration (M4-generated core config +
  // frontend-only menu config) to `machine_config_path()`.
  Status save_machine_config();

  // Optional UI pointer handler wired by MacMainHost so control-plane
  // `control.pointer` messages in inbox route through MacEventRouter at frame
  // boundaries (TEM-0129).
  using UiPointerHandler = std::function<Status(const MacPointerEvent&)>;
  void set_ui_pointer_handler(UiPointerHandler handler);

  // TEM-0231: a pointer event of the canvas that comes from outside the
  // window (the mailbox).  The event reaches the GUI of the app through the
  // same path as the event of the mouse, so the recovery gestures of the
  // configuration can be driven by an operator who reaches the app through
  // the mailbox.
  Status handle_ui_pointer(const MacPointerEvent& event);

  // Optional exit callback triggered by the Exit system icon.
  using ExitHandler = std::function<void()>;
  void set_exit_handler(ExitHandler handler) { exit_handler_ = std::move(handler); }
  using QuitDialogStartedHandler = std::function<void()>;
  void set_quit_dialog_started_handler(QuitDialogStartedHandler handler) {
    quit_dialog_started_handler_ = std::move(handler);
  }
  bool quit_confirmation_open() const { return quit_confirmation_.is_open(); }

  // TEM-0241: the home folder wizard of the app's own GUI.
  //
  // The wizard is a modal overlay of the canvas: the cursor keys move its
  // selection, Enter decides, a double click decides, Esc cancels.  The
  // shell draws it into the GUI overlay and applies its decisions (the ini,
  // the folder tree, the Finder, the quit).
  struct HomeWizardContext {
    // The ini the chosen home is recorded in (empty: the home is not
    // recorded).
    std::string ini_path;
    // The machine the home belongs to.
    std::string machine;
    // The home directory of the user (the folder the wizard browses).
    std::string user_home;
  };
  void set_home_wizard_context(const HomeWizardContext& context);
  bool home_wizard_open() const { return home_wizard_.is_open(); }
  const MacHomeWizard& home_wizard() const { return home_wizard_; }
  bool handle_home_wizard_key(const MacHostKeyEvent& event);
  bool handle_home_wizard_pointer(const MacPointerEvent& event);
  bool handle_home_wizard_scroll(const MacScrollIntent& intent);
  // The handler that opens a folder in the Finder (the AppKit layer owns it).
  using HomeOpenFolderHandler = std::function<void(const std::string&)>;
  void set_home_open_folder_handler(HomeOpenFolderHandler handler) {
    home_open_folder_handler_ = std::move(handler);
  }
  // The handler that starts the application again after the home folder was
  // chosen (the machine then starts with the chosen home).
  using HomeRestartHandler = std::function<void()>;
  void set_home_restart_handler(HomeRestartHandler handler) {
    home_restart_handler_ = std::move(handler);
  }
  bool handle_quit_confirmation_key(const MacHostKeyEvent& event);
  bool handle_quit_confirmation_pointer(const MacPointerEvent& event);
  bool handle_quit_confirmation_scroll(const MacScrollIntent& intent);

  // TEM-0291: the in-app dialogs of the Host > Input items.
  //
  // "Joystick To Keyboard" opens the dialog of the conversion of the
  // joypad into key input, "Joystick #1" and "Joystick #2" open the dialog
  // of the assignment of the buttons of the pads of the machine.
  const MacScreenMarginDialog& screen_margin_dialog() const { return screen_margin_dialog_; }
  const MacMouseSettingsDialog& mouse_settings_dialog() const { return mouse_settings_dialog_; }
  const MacFontDialog& font_dialog() const { return font_dialog_; }
  Status finish_font_dialog(MacFontDialog::Result result);
  std::uint64_t font_atlas_switches() const { return font_atlas_switches_; }
  bool volume_dialog_open() const { return volume_dialog_.is_open(); }
  const MacVolumeDialog& volume_dialog() const { return volume_dialog_; }
  const IMacVmSound* volume_dialog_sound() const { return vm_sound_; }
  Status finish_volume_dialog(MacVolumeDialog::Result result);
  Status finish_mouse_settings_dialog(MacMouseSettingsDialog::Result result);
  Status finish_screen_margin_dialog(MacScreenMarginDialog::Result result);
  bool joy_to_key_dialog_open() const { return joy_to_key_dialog_.is_open(); }
  bool joystick_dialog_open() const { return joystick_dialog_.is_open(); }
  const MacJoyToKeyDialog& joy_to_key_dialog() const { return joy_to_key_dialog_; }
  const MacJoystickDialog& joystick_dialog() const { return joystick_dialog_; }
  bool handle_input_dialog_key(const MacHostKeyEvent& event);
  bool handle_input_dialog_pointer(const MacPointerEvent& event);
  bool handle_input_dialog_scroll(const MacScrollIntent& intent);
  // The joystick to key configuration of the machine (the core config).
  JoyToKeyConfig joy_to_key_config() const;
  // The assignment of the buttons of a pad of the machine (the core config).
  std::array<int, 16> joystick_mapping(int pad) const;
  // The number of the keys the conversion of the joypad delivered and the
  // legacy code of the last one.
  std::uint64_t joy_to_key_key_events() const;
  int joy_to_key_last_key() const;
  // The legacy key codes the core holds pressed (the VM side).
  std::vector<int> vm_held_keys() const;
  // Opens the two dialogs and writes their decisions into the configuration
  // of the machine.
  Status open_joy_to_key_dialog();
  Status open_joystick_dialog(int pad);
  Status apply_joy_to_key_config(const JoyToKeyConfig& config);
  Status apply_joystick_mapping(int pad, const std::array<int, 16>& buttons);
  bool exit_requested() const { return exit_requested_; }
  void request_exit();

 private:
  struct GuiOverlayState;
  class StepHooksBridge;
  class VmMediaActivityAdapter;
  class DefaultMenuActionTarget;
  class DefaultIconActionTarget;
  MacShell();
  // TEM-0231: the live apply of the draw method (without a write of the
  // file of the machine).
  Status apply_draw_method(const std::string& name);
  void refresh_menu_hooks();
  void bind_presented_screenshot_reader();
  std::vector<MacHomeWizard::Row> home_wizard_rows();
  std::string home_wizard_label(MacHomeWizard::RowKind kind,
                                const std::string& path);
  std::string home_app_folder() const;
  void refresh_home_wizard_title();
  std::string home_machine_name() const;
  void open_home_wizard();
  void check_home_assets(const std::string& home);
  void apply_home_choice(const std::string& home);
  void apply_home_wizard_decision(MacHomeWizard::Decision decision);
  // TEM-0255: the capabilities of the system icons of the machine.
  //
  // The set of the system icons is derived from the definitions the core was
  // compiled with (the VM reports them), so the icons follow the original
  // per machine.  The initial state of the toggles comes from the runtime:
  // the mouse from the input layer, the PCG from the dipswitch of the core.
  gui::MachineIconCapabilities machine_icon_capabilities(
      const gui::MachineIconCapabilities& capabilities) const;
  // Applies the color of the joystick icon (the mode and the connection
  // state decide it).
  void refresh_joystick_icon();
  // Reads the connection state of the host joypad and reports a change.
  void poll_joystick_connection();
  void refresh_host_pad_input();

  MacShellOptions options_;
  MacShellConfig config_{};
  LayoutPolicy layout_policy_{};
  MacSurfacePolicy surface_policy_{};
  FilterSettings filter_settings_{};
  std::unique_ptr<IMacVm> vm_;
  IMacVmConfig* vm_config_ = nullptr;
  IMacVmMemory* vm_memory_ = nullptr;
  IMacVmSemantic* vm_semantic_ = nullptr;
  IMacVmRawCatalog* vm_raw_catalog_ = nullptr;
  // TEM-0229: the VBlank seam of the VM and its control-plane controller.
  IMacVmVBlank* vm_vblank_ = nullptr;
  IMacVmControl* vm_control_ = nullptr;
  IMacVmMedia* vm_media_ = nullptr;
  IMacVmSound* vm_sound_ = nullptr;
  std::unique_ptr<IAudioDevice> owned_audio_device_;
  std::unique_ptr<IMacSound> sound_;
  bool sound_muted_ = false;
  std::string sound_error_;
  std::string machine_ini_path_;
  std::unique_ptr<MacRenderSwitch> chain_;
  std::unique_ptr<MacStepper> stepper_;
  std::unique_ptr<StepHooksBridge> step_hooks_bridge_;
  std::unique_ptr<MacControlPlane> control_plane_;
  std::unique_ptr<MacCommonOpsController> common_ops_;
  std::unique_ptr<MacDeviceCatalogController> device_catalog_;
  std::unique_ptr<MacRawCatalogController> raw_catalog_;
  std::unique_ptr<MacObserveController> observe_;
  std::unique_ptr<MacVBlankController> vblank_;
  std::unique_ptr<MacControlController> control_;
  std::unique_ptr<MacMediaControlController> media_control_;
  std::unique_ptr<VmMediaActivityAdapter> media_activity_adapter_;
  std::unique_ptr<MacMenuController> menu_;
  std::unique_ptr<MacMenuActions> menu_actions_;
  std::unique_ptr<MacMenuActionTarget> default_menu_target_;
  std::unique_ptr<IMacIconActionTarget> default_icon_target_;
  std::unique_ptr<MacIconsWallpaperLayer> icons_wallpaper_;
  std::unique_ptr<MacBoardViewLayer> board_view_;
  std::string board_view_error_;
  std::string home_folder_;
  OpenFolderHandler open_folder_handler_;
  std::unique_ptr<MacMediaController> media_;
  std::unique_ptr<MacStateController> state_;
  std::shared_ptr<GuiOverlayState> gui_overlay_;
  MacMenuActionTarget* menu_action_target_ = nullptr;
  UiPointerHandler ui_pointer_handler_;
  ExitHandler exit_handler_;
  QuitDialogStartedHandler quit_dialog_started_handler_;
  MacQuitConfirmation quit_confirmation_;
  // TEM-0231: the tap gestures of the recovery of the configuration and
  // their counter indicator.
  MacTapGestureRecognizer tap_gestures_;
  MacTapIndicator tap_indicator_;
  // TEM-0296: host-side tap audio feedback emitter/observer.
  MacTapAudioFeedback tap_audio_;
  // TEM-0241: the home folder wizard of the app's own GUI.
  MacHomeWizard home_wizard_;
  HomeWizardContext home_context_;
  HomeRestartHandler home_restart_handler_;
  HomeOpenFolderHandler home_open_folder_handler_;
  std::string home_before_wizard_;
  // TEM-0291: the in-app dialogs of the Host > Input items.
  MacScreenMarginDialog screen_margin_dialog_;
  MacMouseSettingsDialog mouse_settings_dialog_;
  MacVolumeDialog volume_dialog_;
  MacFontDialog font_dialog_;
  std::uint64_t font_atlas_switches_ = 0;
  MacJoyToKeyDialog joy_to_key_dialog_;
  MacJoystickDialog joystick_dialog_;
  SleepInhibitHandler sleep_inhibit_handler_;
  PresentationChangedHandler presentation_changed_handler_;
  // TEM-0194: the seam that runs the native fullscreen of the window of the
  // host.  The shell never touches AppKit, so it asks the host through this
  // handler and the host writes the result back with
  // set_fullscreen_enabled().
  FullscreenToggleHandler fullscreen_toggle_handler_;
  bool exit_requested_ = false;
  std::string menu_error_;
  std::unique_ptr<IMacStepVm> step_vm_;
  std::unique_ptr<IMacStepPresenter> step_presenter_;
  MacScreen screen_;
  MacContinuity continuity_;
  std::vector<MacInitStep> init_trace_;
  std::string last_error_;
  std::uint64_t step_count_ = 0;
  std::uint64_t shell_config_save_count_ = 0;
  bool gui_dialog_paused_ = false;
  bool headless_dialog_paused_ = false;
  std::string render_backend_requested_ = "auto";
  std::string ui_locale_setting_ = "system";
  std::string ui_locale_ = "en";
  std::string render_backend_source_ = "auto";
  bool window_geometry_dirty_ = false;
  bool initialized_ = false;
  // TEM-0256: maximized rendering inside the window (single owner: MacShell).
  bool screen_maximized_ = false;
  void bind_control_mouse_handlers();
  std::function<void(bool)> mouse_capture_callback_;
  // TEM-0255: the state of the joystick system icon.
  MacJoystickMode joystick_mode_ = MacJoystickMode::NotPermitted;
  bool joystick_connected_ = false;
  // The boundary of the connection state.  Until the detection layer of the
  // follow-up ticket exists, the shell owns the "no connection" boundary.
  std::unique_ptr<IMacJoystickConnection> owned_joystick_connection_;
  MacHostPads* physical_pads_ = nullptr;
  MacPadAssignmentDialog pad_assignment_dialog_;
  std::vector<std::string> pad_assignments_;
  std::vector<std::string> observed_pad_ids_;
  std::string host_pad_toast_;
  IMacJoystickConnection* joystick_connection_ = nullptr;
};

} // namespace neo::mac
