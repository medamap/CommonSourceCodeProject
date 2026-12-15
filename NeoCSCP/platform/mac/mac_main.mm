// The thin AppKit layer of the Mac version.
//
// This file is the only place that talks to AppKit and to the display
// synchronization of the machine. It owns the window, the view and the
// display link, and it owns no loop: every tick of the display
// synchronization drives exactly one step of the shell.
//
// The logic of the Mac version lives in the C++ modules of the port:
// the initialization path and the step hook belong to the shell
// (mac_shell.cpp), the configuration to mac_config.cpp, the VM to mac_vm.cpp
// and the render chain to mac_switch.cpp and osd_screen.cpp.

#import <Cocoa/Cocoa.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/CADisplayLink.h>
#import <QuartzCore/QuartzCore.h>

#include "mac_main.hpp"
#include "mac_cp_base.hpp"
#include "mac_shell.hpp"
#include "mac_board_window_probe.hpp"
#include "mac_events.hpp"
#include "mac_events_appkit.hpp"
#include "mac_menu_view.hpp"
#include "mac_state.hpp"
#include "mac_state_grid.hpp"
#include "mac_home.hpp"
#include "mac_home_appkit.hpp"
#include "mac_assets_appkit.hpp"
#include "mac_fps_title.hpp"
#include "mac_strings.hpp"
#include "mac_locale_appkit.hpp"
#include "osd_input.hpp"
#include "present_host_appkit.hpp"
#include "software_surface.hpp"
#include "mac_sleep_inhibitor.hpp"

#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <mach-o/dyld.h>
#include <memory>
#include <set>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

@class MacHostDelegate;

// The state of the host. It is shared by the delegate of AppKit and by the
// host itself.
struct MacHostState {
  neo::mac::MacShellOptions options;
  std::unique_ptr<neo::mac::MacShell> shell;
  NSWindow* window = nil;
  NSView* view = nil;
  MacHostDelegate* delegate = nil;
  id display_link = nil;
  CVDisplayLinkRef cv_display_link = nullptr;
  std::atomic<bool> alive{true};
  std::atomic<bool> cv_tick_pending{false};
  std::uint64_t ticks = 0;
  std::uint64_t step_failures = 0;
  std::string last_step_error;
  // The measured frame rate and the throttle of the title updates
  // (TEM-0192).  The meter counts the frames the machine produced; the
  // window title is refreshed at most once per update interval.
  neo::mac::MacFpsTitleMeter fps_meter;
  std::uint64_t measured_frames = 0;
  bool show_fps = true;
  std::uint64_t last_title_log_us = 0;
  NSMenuItem* fps_menu_item = nil;
  // The items of the window scale menu (TEM-0193): one per scale.
  NSMenuItem* window_scale_menu_items[neo::mac::kMacMaxWindowScale] = {nil};
  std::uint64_t resize_events = 0;
  std::uint64_t live_resize_saves = 0;
  std::uint64_t move_saves = 0;
  std::uint64_t exit_saves = 0;
  bool quit_requested = false;
  bool window_opened = false;
  bool exit_saved = false;
  // TEM-0194: the native fullscreen of the window.  The transition flag is
  // true from the moment the window announces the transition until it ends,
  // so the geometry of the window is not recorded while the window changes
  // its size for the transition.
  bool fullscreen_transition = false;
  std::uint64_t fullscreen_transitions = 0;
  // TEM-0194: the chord of the fullscreen (Control+Command+F) belongs to the
  // host of the port.  The flag tells that the key of the chord is down, so
  // the key up of the chord is consumed as well.
  bool fullscreen_key_down = false;
  std::function<void(std::uint32_t, std::uint32_t, std::uint32_t, bool)> on_window_resize;
  std::function<void()> on_window_end_live_resize;
  std::function<void()> on_window_move;
  std::function<void()> on_window_exit;
};

// TEM-0296: Host-side UI tap audio feedback via AppKit NSSound.
// Independent of the emulated sound device (MacSound/CoreAudioDevice) and
// independent of display presentation.  Missing system sounds or unavailable
// audio devices are ignored without blocking or stopping tap gestures.
static void play_host_tap_sound(neo::mac::MacTapSoundEvent event) {
  const char* name = neo::mac::MacTapGestureRecognizer::sound_system_name(event);
  const float volume = neo::mac::MacTapGestureRecognizer::sound_volume(event);
  if (name == nullptr || name[0] == '\0' || volume <= 0.0f) return;

  void (^play_block)(void) = ^{
    @autoreleasepool {
      @try {
        NSString* ns_name = [NSString stringWithUTF8String:name];
        if (ns_name == nil) return;
        NSSound* sound = [NSSound soundNamed:ns_name];
        if (sound == nil) return;
        [sound stop];
        [sound setVolume:volume];
        (void)[sound play];
      } @catch (NSException*) {
        // Never allow host UI sound errors to interrupt tap gestures.
      }
    }
  };

  if ([NSThread isMainThread]) {
    play_block();
  } else {
    dispatch_async(dispatch_get_main_queue(), play_block);
  }
}

// The delegate of the host: it receives the ticks of the display
// synchronization and the events of the window.
@interface MacHostDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, assign) MacHostState* state;
- (void)quitFromApplicationMenu:(id)sender;
- (void)toggleFpsDisplay:(id)sender;
- (void)setWindowScale:(id)sender;
@end

// Custom NSWindow subclass so both titled and borderless fullscreen windows
// can become key/main and receive physical keyboard input (TEM-0128).
@interface MacHostWindow : NSWindow
@end

@implementation MacHostWindow
- (BOOL)canBecomeKeyWindow {
  return YES;
}
- (BOOL)canBecomeMainWindow {
  return YES;
}
- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen*)screen {
  if ((self.styleMask & NSWindowStyleMaskBorderless) != 0) {
    return frameRect;
  }
  return [super constrainFrameRect:frameRect toScreen:screen];
}
@end

namespace neo::mac {
namespace {

NSString* mac_apply_window_title(MacHostState* state);
void mac_update_fps_menu_state(MacHostState* state);
void mac_update_window_scale_menu_state(MacHostState* state);
void mac_log_window_state(MacHostState* state, const char* prefix);

void install_application_menu(NSApplication* application, MacHostDelegate* delegate,
                              NSString* name, MacHostState* host_state) {
  NSMenu* menu_bar = [[NSMenu alloc] initWithTitle:@""];
  NSMenuItem* root = [[NSMenuItem alloc] initWithTitle:name action:nil keyEquivalent:@""];
  [menu_bar addItem:root];

  NSMenu* app_menu = [[NSMenu alloc] initWithTitle:name];
  NSMenuItem* about = [app_menu addItemWithTitle:[@"About " stringByAppendingString:name]
                                         action:@selector(orderFrontStandardAboutPanel:)
                                  keyEquivalent:@""];
  about.target = application;
  NSMenuItem* quit = [app_menu addItemWithTitle:[@"Quit " stringByAppendingString:name]
                                        action:@selector(quitFromApplicationMenu:)
                                 keyEquivalent:@"q"];
  quit.target = delegate;
  // The FPS display is a Mac host preference: the item lives in the
  // application menu of the host, beside the other Mac only settings.
  NSMenuItem* fps = [app_menu addItemWithTitle:@"FPS Display"
                                         action:@selector(toggleFpsDisplay:)
                                  keyEquivalent:@""];
  fps.target = delegate;
  if (host_state != nullptr) {
    host_state->fps_menu_item = fps;
    mac_update_fps_menu_state(host_state);
  }
  // The window scale (TEM-0193) is a Mac host preference too: the item
  // lives in the application menu of the host, beside the other Mac only
  // settings.  The scales are the ones the port offers (1x up to 4x).
  NSMenuItem* scale = [app_menu addItemWithTitle:@"Window Scale"
                                          action:nil
                                   keyEquivalent:@""];
  NSMenu* scale_menu = [[NSMenu alloc] initWithTitle:@"Window Scale"];
  for (std::uint32_t value = kMacMinWindowScale; value <= kMacMaxWindowScale; ++value) {
    NSMenuItem* item = [scale_menu addItemWithTitle:[NSString stringWithFormat:@"%ux", value]
                                              action:@selector(setWindowScale:)
                                       keyEquivalent:@""];
    item.target = delegate;
    item.tag = static_cast<NSInteger>(value);
    if (host_state != nullptr) {
      host_state->window_scale_menu_items[value - kMacMinWindowScale] = item;
    }
  }
  scale.submenu = scale_menu;
  if (host_state != nullptr) {
    mac_update_window_scale_menu_state(host_state);
  }
  root.submenu = app_menu;
  application.mainMenu = menu_bar;
}

// The monotonic clock of the host, in microseconds.
std::uint64_t mac_steady_now_us() {
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(since).count());
}

// Resolves the running machine's DEVICE_NAME from the initialized shell/VM,
// falling back to the app bundle's CFBundleDisplayName / CFBundleName (which
// mac_app_bundle.py populates from the same DEVICE_NAME derivation chain).
std::string mac_resolved_device_name(const MacHostState* state) {
  if (state != nullptr && state->shell != nullptr) {
    std::string name = state->shell->machine_device_name();
    if (!name.empty()) return name;
  }
  NSBundle* main_bundle = [NSBundle mainBundle];
  if (main_bundle != nil) {
    NSString* display = [main_bundle objectForInfoDictionaryKey:@"CFBundleDisplayName"];
    if ([display isKindOfClass:[NSString class]] && display.length > 0) {
      return std::string([display UTF8String]);
    }
    NSString* bundle_name = [main_bundle objectForInfoDictionaryKey:@"CFBundleName"];
    if ([bundle_name isKindOfClass:[NSString class]] && bundle_name.length > 0) {
      return std::string([bundle_name UTF8String]);
    }
  }
  return {};
}

// The text of the title of the window: the base form, with the measured
// frame rate appended while the FPS display is on.
std::string mac_window_title_text_of(MacHostState* state) {
  const std::string device_name = mac_resolved_device_name(state);
  if (state == nullptr || !state->fps_meter.has_fps()) {
    return neo::mac::mac_window_title_base(device_name);
  }
  return neo::mac::mac_window_title_text(device_name, state->fps_meter.fps(), state->show_fps);
}

// Writes the title of the window and returns the title the window holds
// afterwards, so the diagnostic line shows the title AppKit really has.
NSString* mac_apply_window_title(MacHostState* state) {
  if (state == nullptr || state->window == nil) return nil;
  const std::string title = mac_window_title_text_of(state);
  [state->window setTitle:[NSString stringWithUTF8String:title.c_str()]];
  return [state->window title];
}

// Reflects the FPS display in the menu.
void mac_update_fps_menu_state(MacHostState* state) {
  if (state == nullptr || state->fps_menu_item == nil) return;
  const bool on = state->show_fps;
  [state->fps_menu_item setState:(on ? NSControlStateValueOn : NSControlStateValueOff)];
}

// Reflects the window scale (TEM-0193) in the menu: the item of the current
// scale is marked.
void mac_update_window_scale_menu_state(MacHostState* state) {
  if (state == nullptr || state->shell == nullptr) return;
  const std::uint32_t current = state->shell->window_scale();
  for (std::uint32_t value = kMacMinWindowScale; value <= kMacMaxWindowScale; ++value) {
    NSMenuItem* item = state->window_scale_menu_items[value - kMacMinWindowScale];
    if (item == nil) continue;
    const bool on = value == current;
    [item setState:(on ? NSControlStateValueOn : NSControlStateValueOff)];
  }
}

// TEM-0194: the state of the native fullscreen of the window.
//
// The window is the owner of the state: the notifications of AppKit report
// that the transition ended, and the value is written into the shell and
// persisted in the ini file of the machine, so the next launch opens the
// window in the same state.
void mac_apply_fullscreen_state(MacHostState* state, bool fullscreen) {
  if (state == nullptr || state->shell == nullptr) return;
  state->fullscreen_transition = false;
  const neo::Status st = state->shell->set_fullscreen_enabled(fullscreen);
  if (!st.ok()) {
    std::fprintf(stderr, "mac_main: could not save the fullscreen state: %s\n",
                 st.detail.c_str());
  }
  mac_log_window_state(state, "window state");
}

// TEM-0194: the readout of the state of the window.
//
// The line carries the state of the fullscreen, the style mask of the window
// and its frame, so the transition of the window can be measured from the log
// of the app.  The flag of the fullscreen is read from the style mask, which
// is the state of the window itself.
void mac_log_window_state(MacHostState* state, const char* label) {
  if (state == nullptr || state->window == nil) return;
  const NSUInteger mask = state->window.styleMask;
  const NSRect frame = state->window.frame;
  const bool fullscreen = (mask & NSWindowStyleMaskFullScreen) != 0;
  std::fprintf(stderr,
               "mac_main: %s: fullscreen = %s, styleMask = 0x%lx, frame = %.0f,%.0f %.0fx%.0f\n",
               label != nullptr ? label : "window state", fullscreen ? "true" : "false",
               static_cast<unsigned long>(mask), frame.origin.x, frame.origin.y,
               frame.size.width, frame.size.height);
  std::fflush(stderr);
}

// TEM-0194: the state of the window as AppKit sees it.
//
// The style mask of the window carries the fullscreen bit, and the bit is
// already set while the window is resized for the transition, so the state
// of the window is known before the notification of the end of the
// transition arrives.
bool mac_window_is_fullscreen(MacHostState* state) {
  if (state == nullptr || state->window == nil) return false;
  return (state->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
}

// TEM-0194: runs the native transition of the fullscreen of the window.
//
// The transition belongs to AppKit: the window grows to the screen of the
// display and the notifications of the transition report the new state.  The
// transition starts on the next turn of the run loop of the main thread, so
// it never runs in the middle of a tick of the machine.
void mac_toggle_fullscreen(MacHostState* state) {
  if (state == nullptr || state->window == nil) return;
  NSWindow* window = state->window;
  dispatch_async(dispatch_get_main_queue(), ^{
    [window toggleFullScreen:nil];
  });
}

// TEM-0194: the chord of the fullscreen of the window.
//
// The chord is Control+Command+F, the chord of the fullscreen of macOS.  It
// belongs to the host of the port, so it never reaches the machine: the key
// down runs the native transition of the window and the key up of the chord
// is consumed as well, so the machine never sees the release of a key it
// never saw.
bool mac_handle_host_key(MacHostState* state, const neo::mac::MacHostKeyEvent& key) {
  if (state == nullptr || state->shell == nullptr) return false;
  const std::uint32_t chord = NSEventModifierFlagControl | NSEventModifierFlagCommand;
  const bool chord_down =
      (key.modifiers & chord) == chord && key.native_code == neo::mac::mac_key::kF;
  if (key.phase == neo::KeyPhase::Down) {
    if (!chord_down || key.repeat) return false;
    state->fullscreen_key_down = true;
    mac_toggle_fullscreen(state);
    return true;
  }
  if (state->fullscreen_key_down) {
    state->fullscreen_key_down = false;
    return true;
  }
  return false;
}

// Measures the frame rate and refreshes the title when the update interval
// of the meter elapsed.
//
// The measured frames are the frames the emulated machine produced, so the
// value in the title is the frame rate of the machine itself.  The title is
// refreshed twice a second at most, which is fast enough to look alive and
// slow enough that the title bar does not flicker.
void mac_update_window_title(MacHostState* state) {
  if (state == nullptr || state->shell == nullptr || state->window == nil) return;
  const std::uint64_t frames = state->shell->frame_count();
  const std::uint64_t produced =
      frames >= state->measured_frames ? frames - state->measured_frames : 0;
  state->measured_frames = frames;
  const std::uint64_t now_us = mac_steady_now_us();
  if (!state->fps_meter.note_frames(now_us, produced)) return;
  mac_apply_window_title(state);
  // The diagnostic line is rate limited: the title itself is refreshed
  // twice a second, the log once every thirty seconds.
  if (state->last_title_log_us == 0 ||
      now_us - state->last_title_log_us >= 30000000) {
    state->last_title_log_us = now_us;
    NSString* title = [state->window title];
    const char* utf8 = title != nil ? [title UTF8String] : "";
    std::fprintf(stderr, "mac_main: window title = %s\n", utf8);
  }
}

Status mailbox_reply_status(const std::string& command, const std::string& payload) {
  const bool catalog_list_command =
      command == "catalog.devices" || command == "catalog.list" ||
      command == "device.catalog";
  if (catalog_list_command &&
      payload.find("\"device_count\":") != std::string::npos &&
      payload.find("\"devices\":[") != std::string::npos) {
    return Status{};
  }
  if (payload.find("\"status\":\"ok\"") != std::string::npos) return Status{};
  if (payload.find("\"status\":\"timeout\"") != std::string::npos) {
    return {Status::Unavailable, "the VBlank edge did not arrive within the timeout"};
  }
  if (payload.find("stale_generation") != std::string::npos) {
    return {Status::StaleGeneration, "mailbox controller reported stale generation"};
  }
  if (payload.find("unsupported") != std::string::npos) {
    return {Status::Unsupported, "mailbox controller reported unsupported command"};
  }
  if (payload.find("direct_disabled") != std::string::npos) {
    return {Status::Unsupported,
            "direct access mode is disabled; opt in with machine-catalog.direct-mode"};
  }
  return {Status::InvalidArgument, "mailbox controller reported an error"};
}

template <typename Controller, std::size_t N>
void register_mailbox_topics(MacControlPlane* control_plane, Controller* controller,
                             const std::array<const char*, N>& topics) {
  if (control_plane == nullptr || controller == nullptr) return;
  for (const char* topic : topics) {
    const std::string command(topic);
    (void)control_plane->register_handler(
        command, [controller, command](const MacControlContext& ctx) {
          const MacControlMessage message = controller->dispatch_message(
              MacControlMessage{command, ctx.request.payload, ctx.request.request_id,
                                ctx.request.sequence},
              ctx.frame.index);
          MacControlEnvelope reply;
          reply.command = ctx.request.command;
          const Status status = mailbox_reply_status(command, message.payload);
          reply.status_code = status.code;
          reply.status_detail = status.detail;
          reply.payload = message.payload;
          // TEM-0229: a deferred acquisition (a VBlank wait) produces its
          // reply later; the producer of the reply delivers it through the
          // control plane.
          reply.is_deferred = message.deferred;
          return reply;
        });
  }
}

// The tick of the display synchronization.
//
// Display sync drives the paced shell tick: VM progression follows the
// emulated machine's frame timing (independent of host refresh rate), and
// idle static screens omit redundant draw/present work while keeping mailbox
// control-plane inputs responsive.
void mac_host_tick(MacHostState* state) {
  if (state == nullptr) return;
  ++state->ticks;
  if (state->shell == nullptr) return;
  // GUI dialogs are atomic VM pauses.  Menu visibility is level 0; the
  // in-canvas media picker is the existing Change Disk Please equivalent at
  // level 2.  Closing either surface clears only the GUI pause source.
  const bool menu_open = state->shell->menu() != nullptr && state->shell->menu()->visible();
  const bool picker_open = state->shell->media() != nullptr && state->shell->media()->picker_open();
  const bool pause = (menu_open && state->shell->dialog_stops(false, 0)) ||
                     (picker_open && state->shell->dialog_stops(false, 2));
  state->shell->set_gui_dialog_paused(pause);
  const Status status = state->shell->tick();
  if (!status.ok()) {
    ++state->step_failures;
    state->last_step_error = status.detail;
  }
  // The frame rate of the machine is measured on the ticks of the display
  // synchronization, and the title of the window is refreshed when the
  // update interval of the meter elapsed.
  mac_update_window_title(state);
}

// The display synchronization of the machines that have no AppKit display
// link. It is the fallback of the AppKit display link. Coalesced onto the
// main queue so AppKit / VM / presenter state has zero cross-thread races.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
CVReturn mac_cv_display_link(CVDisplayLinkRef, const CVTimeStamp*, const CVTimeStamp*,
                              CVOptionFlags, CVOptionFlags*, void* user_info) {
  auto* state = static_cast<MacHostState*>(user_info);
  if (state != nullptr && state->alive.load(std::memory_order_acquire) &&
      !state->cv_tick_pending.exchange(true, std::memory_order_acq_rel)) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (state->alive.load(std::memory_order_acquire)) {
        mac_host_tick(state);
      }
      state->cv_tick_pending.store(false, std::memory_order_release);
    });
  }
  return kCVReturnSuccess;
}
#pragma clang diagnostic pop

} // namespace
} // namespace neo::mac

@implementation MacHostDelegate

- (void)displayTick:(id)sender {
  (void)sender;
  neo::mac::mac_host_tick(self.state);
}

- (void)quitFromApplicationMenu:(id)sender {
  (void)sender;
  MacHostState* state = self.state;
  if (state == nullptr || state->shell == nullptr || state->quit_requested) return;
  state->shell->request_exit();
}

// Turns the frame rate display of the title bar on or off.
//
// The setting is persisted to the [mac] section of the ini file of the
// machine, so the choice survives the next launch.
// Changes the magnification of the window (TEM-0193).
//
// The scale is saved to the [mac] section of the ini file of the machine,
// so the window opens with the same magnification at the next launch.
- (void)setWindowScale:(id)sender {
  MacHostState* state = self.state;
  if (state == nullptr || state->shell == nullptr || sender == nil) return;
  const NSInteger tag = [sender tag];
  const neo::Status st =
      state->shell->set_window_scale(static_cast<std::uint32_t>(tag));
  if (!st.ok()) {
    std::fprintf(stderr, "mac_main: could not save the window scale: %s\n",
                 st.detail.c_str());
    return;
  }
  // The window follows the new scale: the shell answers the plain size of
  // the window multiplied with the scale.
  if (state->window != nil && !state->shell->config().fullscreen) {
    const std::uint32_t width = state->shell->window_width();
    const std::uint32_t height = state->shell->window_height();
    [state->window setContentSize:NSMakeSize(static_cast<CGFloat>(width),
                                             static_cast<CGFloat>(height))];
  }
  neo::mac::mac_update_window_scale_menu_state(state);
  std::fprintf(stderr, "mac_main: window scale = %u, window = %ux%u points\n",
               state->shell->window_scale(), state->shell->window_width(),
               state->shell->window_height());
}

- (void)toggleFpsDisplay:(id)sender {
  (void)sender;
  MacHostState* state = self.state;
  if (state == nullptr || state->shell == nullptr) return;
  const bool enabled = !state->shell->show_fps_enabled();
  const neo::Status st = state->shell->set_show_fps_enabled(enabled);
  if (!st.ok()) {
    std::fprintf(stderr, "mac_main: could not save the FPS display setting: %s\n",
                 st.detail.c_str());
    return;
  }
  state->show_fps = enabled;
  neo::mac::mac_update_fps_menu_state(state);
  NSString* title = neo::mac::mac_apply_window_title(state);
  const char* utf8 = title != nil ? [title UTF8String] : "";
  std::fprintf(stderr, "mac_main: window title = %s\n", utf8);
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
  (void)sender;
  if (self.state != nullptr) {
    if (self.state->on_window_exit) self.state->on_window_exit();
    self.state->quit_requested = true;
  }
  return NSTerminateNow;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr || self.state->window == nil) return;
  [self.state->window makeKeyAndOrderFront:nil];
  if (self.state->view != nil) {
    [self.state->window makeFirstResponder:self.state->view];
  }
}

- (void)applicationDidBecomeActive:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr || self.state->window == nil) return;
  if (![self.state->window isKeyWindow]) {
    [self.state->window makeKeyAndOrderFront:nil];
  }
  if (self.state->view != nil && self.state->window.firstResponder != self.state->view) {
    [self.state->window makeFirstResponder:self.state->view];
  }
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  if (self.state != nullptr) {
    if (self.state->on_window_exit) self.state->on_window_exit();
    self.state->quit_requested = true;
  }
}

- (void)windowDidResize:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr || self.state->window == nil || !self.state->on_window_resize) return;
  NSView* content = [self.state->window contentView];
  const NSRect bounds = content != nil ? content.bounds : [self.state->window contentLayoutRect];
  const CGFloat scale = self.state->window.backingScaleFactor > 0.0
                            ? self.state->window.backingScaleFactor
                            : 1.0;
  const auto width_pt = static_cast<std::uint32_t>(bounds.size.width > 0.0 ? bounds.size.width + 0.5 : 0.0);
  const auto height_pt = static_cast<std::uint32_t>(bounds.size.height > 0.0 ? bounds.size.height + 0.5 : 0.0);
  const auto backing = static_cast<std::uint32_t>(scale >= 1.0 ? scale + 0.5 : 1.0);
  const bool in_live_resize = [self.state->window inLiveResize] == YES;
  self.state->on_window_resize(width_pt, height_pt, backing, in_live_resize);
}

- (void)windowDidEndLiveResize:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr || self.state->window == nil) return;
  if (self.state->on_window_end_live_resize) {
    self.state->on_window_end_live_resize();
  }
}

- (void)windowDidMove:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr || self.state->window == nil) return;
  if ([self.state->window inLiveResize] == YES) return;
  if (self.state->on_window_move) {
    self.state->on_window_move();
  }
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
  [self windowDidResize:notification];
}

// TEM-0194: the notifications of the native fullscreen of the window.
//
// The window owns the state of the fullscreen: the transition is announced
// before it starts and reported when it ends, so the size of the window is
// never recorded for the transition.
- (void)windowWillEnterFullScreen:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr) return;
  self.state->fullscreen_transition = true;
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr) return;
  ++self.state->fullscreen_transitions;
  neo::mac::mac_apply_fullscreen_state(self.state, true);
}

- (void)windowWillExitFullScreen:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr) return;
  self.state->fullscreen_transition = true;
}

- (void)windowDidExitFullScreen:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr) return;
  ++self.state->fullscreen_transitions;
  neo::mac::mac_apply_fullscreen_state(self.state, false);
}

- (void)windowDidFailToEnterFullScreen:(NSNotification*)notification {
  (void)notification;
  if (self.state == nullptr) return;
  // The transition failed, so the window stays in the state it had.
  neo::mac::mac_apply_fullscreen_state(self.state, false);
}

@end

namespace neo::mac {

namespace {

using IOPMAssertionCreateWithNameFunction =
    std::int32_t (*)(CFStringRef, std::uint32_t, CFStringRef, std::uint32_t*);
using IOPMAssertionReleaseFunction = std::int32_t (*)(std::uint32_t);

constexpr const char* kIOKitPath =
    "/System/Library/Frameworks/IOKit.framework/IOKit";
constexpr std::uint32_t kIOPMAssertionLevelOnValue = 255;

} // namespace

MacSleepInhibitor::~MacSleepInhibitor() {
  if (assertion_id_ != 0 && release_function_ != nullptr) {
    auto release = reinterpret_cast<IOPMAssertionReleaseFunction>(release_function_);
    (void)release(assertion_id_);
    assertion_id_ = 0;
  }
  if (iokit_handle_ != nullptr) {
    dlclose(iokit_handle_);
    iokit_handle_ = nullptr;
  }
}

Status MacSleepInhibitor::set_enabled(bool enabled) {
  if (enabled == (assertion_id_ != 0)) return Status{};

  if (iokit_handle_ == nullptr) {
    iokit_handle_ = dlopen(kIOKitPath, RTLD_LAZY | RTLD_LOCAL);
    if (iokit_handle_ == nullptr) {
      const char* detail = dlerror();
      return {Status::Unavailable,
              std::string("cannot load IOKit: ") +
                  (detail != nullptr ? detail : "unknown error")};
    }
    release_function_ = dlsym(iokit_handle_, "IOPMAssertionRelease");
    if (release_function_ == nullptr) {
      return {Status::Unavailable, "IOKit has no IOPMAssertionRelease"};
    }
  }

  auto release = reinterpret_cast<IOPMAssertionReleaseFunction>(release_function_);
  if (!enabled) {
    const std::int32_t result = release(assertion_id_);
    if (result != 0) {
      return {Status::Unavailable,
              "IOPMAssertionRelease failed: " + std::to_string(result)};
    }
    assertion_id_ = 0;
    return Status{};
  }

  auto create = reinterpret_cast<IOPMAssertionCreateWithNameFunction>(
      dlsym(iokit_handle_, "IOPMAssertionCreateWithName"));
  if (create == nullptr) {
    return {Status::Unavailable, "IOKit has no IOPMAssertionCreateWithName"};
  }
  std::uint32_t created = 0;
  const std::string activity_text =
      assertion_name_.empty() ? mac_emulation_active_text("") : assertion_name_;
  CFStringRef cf_activity = CFStringCreateWithCString(
      kCFAllocatorDefault, activity_text.c_str(), kCFStringEncodingUTF8);
  const std::int32_t result = create(
      CFSTR("PreventUserIdleDisplaySleep"), kIOPMAssertionLevelOnValue,
      cf_activity != nullptr ? cf_activity : CFSTR("Emulator emulation active"),
      &created);
  if (cf_activity != nullptr) CFRelease(cf_activity);
  if (result != 0 || created == 0) {
    return {Status::Unavailable,
            "IOPMAssertionCreateWithName failed: " + std::to_string(result)};
  }
  assertion_id_ = created;
  return Status{};
}

// The handler of the menu of the emulator (TEM-0129 Android interaction parity).
//
// Grammar matched to Android reference (android_main.cpp + EmulatorActivity.java
// + custom_dialog_layout.xml + 追補2):
//   * Closed menu: the taps are counted by the recognizer of the shell
//     (TEM-0231); a committed sequence of three taps opens the Root menu.
//   * Open menu:
//     - Fixed [BACK] button returns 1 hierarchy level up (or closes at Root).
//     - Fixed [CANCEL] button closes menu immediately.
//     - Single tap on a row highlights/selects only (misoperation guard).
//     - A native double-click or a pair of taps within 500ms on the same row
//       opens a submenu or activates a command.
//     - Outside tap does NOT close menu (dialog.setCancelable(false) parity).
class MacMenuHandler final : public neo::mac::IWsObjectHandler {
 public:
  static constexpr std::uint64_t kDoubleTapTimeoutMs = 500u;

  MacMenuHandler(neo::mac::MacMenuController* menu, neo::mac::MacShell* shell)
      : menu_(menu), shell_(shell) {}

  bool pointer(const neo::mac::MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override {
    (void)object_id;
    (void)region;
    if (menu_ == nullptr) return false;

    if (!menu_->visible()) {
      if (event.phase == neo::mac::MacPointerPhase::Up) {
        // TEM-0231: the taps of the canvas are counted by the recognizer of
        // the shell.  The menu opens only when the sequence commits (three
        // taps and the pause of one second), so the menu never appears at
        // the third tap and eats the taps that follow.
        if (shell_ != nullptr) {
          shell_->handle_tap_gesture_tap(
              static_cast<std::int64_t>(event_time_ms(event)));
        }
      }
      return false;
    }

    // Menu is visible (modal: consume pointer events so clicks do not leak underneath).
    if (event.phase != neo::mac::MacPointerPhase::Down) return true;

    // TEM-0184: the STATE thumbnail grid sits beside the panel while
    // a Save State / Load State page is open.  A tap on a cell follows
    // the grammar of a tap on a row: the first tap selects the slot, a
    // second tap within the timeout (or a native double-click) activates
    // it.  A cell of an empty slot only selects (LOAD) or selects and
    // can activate like its enabled row (SAVE), like its row.
    MacStateMenuAction page_action = MacStateMenuAction::Save;
    const int slot = state_grid_slot_at(event.x, event.y, &page_action);
    if (slot >= 0) {
      const std::string wanted =
          (page_action == MacStateMenuAction::Load ? "ID_LOAD_STATE" : "ID_SAVE_STATE") +
          std::to_string(slot);
      for (const neo::mac::MacMenuRowInfo& row : menu_->rows()) {
        if (menu_->command_of(row.id) != wanted) continue;
        const std::uint64_t now_ms = event_time_ms(event);
        const bool native_double_click =
            last_grid_click_count_ == 1 && event.native_click_count == 2;
        const bool timed_double_tap = now_ms >= last_grid_tap_ms_ &&
                                      now_ms - last_grid_tap_ms_ <= kDoubleTapTimeoutMs;
        const bool activate = last_grid_slot_ == slot &&
                              (native_double_click || timed_double_tap);
        menu_->select(row.id);
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        if (activate) {
          last_grid_slot_ = -1;
          last_grid_tap_ms_ = 0;
          if (menu_->is_row_enabled(row.id)) (void)menu_->activate_item(row.id);
        } else {
          last_grid_slot_ = slot;
          last_grid_tap_ms_ = now_ms;
          last_grid_click_count_ = event.native_click_count;
        }
        return true;
      }
    }

    const MacMenuHitResult hit = menu_->hit_test(event.x, event.y);
    switch (hit.kind) {
      case MacMenuHitKind::BackButton:
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        menu_->go_back();
        return true;
      case MacMenuHitKind::CancelButton:
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        menu_->cancel();
        return true;
      case MacMenuHitKind::Row: {
        last_grid_slot_ = -1;
        last_grid_tap_ms_ = 0;
        const std::uint64_t now_ms = event_time_ms(event);
        // AppKit has already applied the system's double-click speed and
        // movement tolerance. Keep the 500 ms rule for the tap sequence.
        const bool native_double_click =
            last_row_click_count_ == 1 && event.native_click_count == 2;
        const bool timed_double_tap = now_ms >= last_row_tap_ms_ &&
                                      now_ms - last_row_tap_ms_ <= kDoubleTapTimeoutMs;
        const bool activate = last_row_id_ == hit.row_id &&
                              (native_double_click || timed_double_tap);
        menu_->select(hit.row_id);
        if (activate) {
          last_row_id_.clear();
          last_row_tap_ms_ = 0;
          // The activation of an item that carries a state keeps the menu
          // open, so that the new state is seen in place.
          (void)menu_->activate_item(hit.row_id);
        } else {
          last_row_id_ = hit.row_id;
          last_row_tap_ms_ = now_ms;
          last_row_click_count_ = event.native_click_count;
        }
        return true;
      }
      case MacMenuHitKind::OutsidePanel:
      case MacMenuHitKind::None:
        // Android dialog.setCancelable(false): outside tap does not close menu.
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        return true;
    }
    return true;
  }

  bool scroll(const neo::mac::MacScrollIntent& intent, const std::string& object_id) override {
    (void)object_id;
    if (menu_ == nullptr || !menu_->visible()) return false;
    // The scroll intent is positive up and the offset of the panel grows
    // down, so the sign of the intent is turned here.
    menu_->scroll(-intent.dy);
    return true;
  }

  bool key(const neo::mac::MacHostKeyEvent& event, const std::string& object_id) override {
    (void)object_id;
    if (menu_ == nullptr) return false;
    if (!menu_->visible()) {
      // A key stroke whose press closed the menu (Escape, BackSpace at the
      // root, a picker handoff) must not leak its release to the VM either:
      // the stroke began while the menu was modal, so the menu consumes
      // both halves of it.
      if (event.phase == neo::KeyPhase::Up && swallow_release_ &&
          event.native_code == swallow_release_code_) {
        swallow_release_ = false;
        return true;
      }
      return false;
    }
    // The menu is modal: every key of the host is consumed while the menu is
    // open, so that no key leaks to the VM.
    if (event.phase != neo::KeyPhase::Down) return true;
    switch (event.native_code) {
      case neo::mac::mac_key::kUpArrow:
        menu_->move_selection(-1);
        break;
      case neo::mac::mac_key::kDownArrow:
        menu_->move_selection(1);
        break;
      case neo::mac::mac_key::kReturn:
      case neo::mac::mac_key::kKeypadEnter:
        // The activation of the selected item: a submenu opens, a command is
        // performed and a state item changes its state and keeps the menu
        // open.
        (void)menu_->activate_selected();
        break;
      case neo::mac::mac_key::kDelete:
        // BackSpace: one level up, or the menu is closed at the root.
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        menu_->go_back();
        break;
      case neo::mac::mac_key::kEscape:
        // Escape is the cancel of the menu: it closes the menu at once,
        // from any depth.  BackSpace keeps the one-level-up behavior.
        last_row_id_.clear();
        last_row_tap_ms_ = 0;
        menu_->cancel();
        break;
      default:
        break;
    }
    if (!menu_->visible()) {
      swallow_release_ = true;
      swallow_release_code_ = event.native_code;
    }
    return true;
  }

 private:
  static std::uint64_t event_time_ms(const neo::mac::MacPointerEvent& event) {
    if (event.timestamp_ms != 0) return event.timestamp_ms;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
  }

  // The slot of the STATE thumbnail grid under a point, or -1
  // when the grid is not up or the point is outside every cell.  The
  // grid is up while a Save State / Load State page is open; the page
  // action is the action of the first command in the current level
  // that parses as a state menu command, matching the draw side.  The
  // geometry is the one the overlay draws (mac_state_grid.hpp), laid
  // out from the panel of the menu's last draw.
  int state_grid_slot_at(std::int32_t x, std::int32_t y,
                         MacStateMenuAction* out_action) const {
    MacStateMenuAction page_action = MacStateMenuAction::Save;
    bool found = false;
    for (const auto& id : menu_->current_level_ids()) {
      const auto parsed = neo::mac::parse_state_menu_command(menu_->command_of(id));
      if (parsed.has_value()) {
        page_action = parsed->action;
        found = true;
        break;
      }
    }
    if (!found) return -1;
    if (out_action != nullptr) *out_action = page_action;
    const neo::Rect panel = menu_->last_panel_rect();
    if (panel.width <= 0 || panel.height <= 0) return -1;
    const neo::mac::StateGridLayout grid =
        neo::mac::layout_state_grid(neo::mac::viewport_for_panel(panel), panel);
    return neo::mac::state_grid_hit(grid, x, y);
  }

  neo::mac::MacMenuController* menu_ = nullptr;
  // TEM-0231: the shell that counts the taps of the recovery gestures.
  neo::mac::MacShell* shell_ = nullptr;
  bool swallow_release_ = false;
  std::uint32_t swallow_release_code_ = 0;
  std::string last_row_id_;
  std::uint64_t last_row_tap_ms_ = 0;
  std::uint64_t last_row_click_count_ = 0;
  int last_grid_slot_ = -1;
  std::uint64_t last_grid_tap_ms_ = 0;
  std::uint64_t last_grid_click_count_ = 0;
};

// Routes physical keyboard events from MacEventRouter into the active VM via
// the shared MacInput native->legacy key translation table (TEM-0128).
class MacVmKeyHandler final : public neo::mac::IWsObjectHandler {
 public:
  explicit MacVmKeyHandler(neo::mac::MacShell* shell) : shell_(shell) {}

  bool pointer(const neo::mac::MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override {
    (void)object_id;
    (void)region;
    if (shell_ == nullptr || !shell_->mouse_enabled()) return false;
    if (!shell_->mouse_captured()) {
      if (event.phase == neo::mac::MacPointerPhase::Down) {
        if (shell_->set_mouse_captured(true).ok()) {
          last_pointer_x_ = event.x;
          last_pointer_y_ = event.y;
          has_last_pointer_ = true;
          return true;
        }
      }
      return false;
    }
    std::int32_t raw_dx = 0;
    std::int32_t raw_dy = 0;
    if (event.has_delta) {
      raw_dx = event.dx;
      raw_dy = event.dy;
    } else if (has_last_pointer_) {
      raw_dx = event.x - last_pointer_x_;
      raw_dy = event.y - last_pointer_y_;
    }
    last_pointer_x_ = event.x;
    last_pointer_y_ = event.y;
    has_last_pointer_ = true;

    float sensitivity = 1.0f;
    if (shell_->menu_actions() != nullptr) {
      const std::int32_t level = shell_->menu_actions()->config().mouse_sensitivity;
      if (level >= 0 && level <= 10) {
        sensitivity = 0.1f * static_cast<float>(level + 1);
      }
    }
    const auto dx = static_cast<std::int32_t>(std::lround(static_cast<float>(raw_dx) * sensitivity));
    const auto dy = static_cast<std::int32_t>(std::lround(static_cast<float>(raw_dy) * sensitivity));
    (void)shell_->route_mouse_input(dx, dy, event.buttons, event.pointer_id);
    return true;
  }

  bool key(const neo::mac::MacHostKeyEvent& event, const std::string& object_id) override {
    (void)object_id;
    if (shell_ == nullptr) return false;
    if (event.phase == neo::KeyPhase::Down && !event.repeat && shell_->mouse_enabled()) {
      if (event.native_code == 53u) {
        if (shell_->mouse_captured()) {
          // Escape is release-only: release active mouse capture and restore the host cursor.
          (void)shell_->set_mouse_captured(false);
          return true;
        }
      } else if (!shell_->mouse_captured()) {
        (void)shell_->set_mouse_captured(true);
      }
    }
    if (shell_->route_host_key(event).ok()) {
      return true;
    }
    return false;
  }

  void release_held_keys() {
    if (shell_ == nullptr) return;
    (void)shell_->release_host_keys();
  }

 private:
  neo::mac::MacShell* shell_ = nullptr;
  std::int32_t last_pointer_x_ = 0;
  std::int32_t last_pointer_y_ = 0;
  bool has_last_pointer_ = false;
};

struct MacMainHost::Impl {
  MacHostState state;
  MacSleepInhibitor sleep_inhibitor;
  bool cursor_hidden = false;
  std::unique_ptr<MacAlertGatedFileSpoolControlTransport> mailbox_transport;
  // The software window system of the host: the object tree and the router
  // that captures and consumes the events of the machine.
  std::unique_ptr<neo::mac::WsObject> event_root;
  std::unique_ptr<neo::mac::WsObject> menu_object;
  std::unique_ptr<neo::mac::MacEventRouter> router;
  const MacBoardViewLayer* board_event_source = nullptr;
  Generation board_event_generation = 0;
  std::unique_ptr<neo::mac::MacAppKitEventLayer> event_layer;
};

MacMainHost::MacMainHost() : impl_(new Impl()) {}

MacMainHost::~MacMainHost() {
  MacHostState& state = impl_->state;
  state.alive.store(false, std::memory_order_release);
  // Explicit shutdown release; the member's destructor retries on any
  // later/exceptional teardown path.
  if (impl_->cursor_hidden) {
    CGAssociateMouseAndMouseCursorPosition(true);
    CGDisplayShowCursor(kCGDirectMainDisplay);
    [NSCursor unhide];
    impl_->cursor_hidden = false;
  }
  (void)impl_->sleep_inhibitor.set_enabled(false);
  if (state.window != nil && !state.exit_saved && state.on_window_exit) {
    state.on_window_exit();
  }
  if (impl_->event_layer) impl_->event_layer->uninstall();
  impl_->event_layer.reset();
  impl_->router.reset();
  impl_->menu_object.reset();
  impl_->event_root.reset();
  if (state.display_link != nil) {
    if ([state.display_link respondsToSelector:@selector(invalidate)]) {
      [state.display_link invalidate];
    }
    state.display_link = nil;
  }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  if (state.cv_display_link != nullptr) {
    CVDisplayLinkStop(state.cv_display_link);
    CVDisplayLinkRelease(state.cv_display_link);
    state.cv_display_link = nullptr;
  }
#pragma clang diagnostic pop
  if (state.shell != nullptr) {
    (void)state.shell->shutdown();
  }
  if (state.window != nil) {
    [state.window setDelegate:nil];
    if ([state.window isVisible]) {
      [state.window orderOut:nil];
    }
    [state.window close];
  }
  NSApplication* application = [NSApplication sharedApplication];
  if (application != nil && application.delegate == state.delegate) {
    application.delegate = nil;
  }
  if (state.delegate != nil) {
    state.delegate.state = nullptr;
  }
  state.window = nil;
  state.view = nil;
  state.delegate = nil;
}

Result<std::unique_ptr<MacMainHost>> MacMainHost::create(const MacShellOptions& options,
                                                          std::string* error) {
  auto shell = MacShell::create(options);
  if (!shell.status.ok()) return {shell.status, std::nullopt};
  if (!shell.value.has_value()) {
    return {Status{Status::Unsupported, "the shell could not be created"}, std::nullopt};
  }
  if (error != nullptr) error->clear();
  auto host = std::unique_ptr<MacMainHost>(new MacMainHost());
  host->impl_->state.options = options;
  host->impl_->state.shell = std::move(*shell.value);
  host->impl_->state.shell->set_open_folder_handler(
      [](const std::string& path) { mac_open_folder_in_finder(path); });
  // The software window system of the host: the root object covers the
  // surface and the router captures and consumes the events of the machine.
  host->impl_->event_root = std::unique_ptr<neo::mac::WsObject>(new neo::mac::WsObject(
      "surface", neo::Rect{0, 0, static_cast<std::int32_t>(options.default_width),
                            static_cast<std::int32_t>(options.default_height)},
      nullptr));
  host->impl_->event_root->set_interactive(false);
  host->impl_->router = std::unique_ptr<neo::mac::MacEventRouter>(new neo::mac::MacEventRouter());
  host->impl_->router->set_root(host->impl_->event_root.get());
  MacMainHost* raw_host = host.get();
  host->impl_->state.on_window_resize = [raw_host](std::uint32_t w_pt, std::uint32_t h_pt,
                                                   std::uint32_t scale, bool in_live_resize) {
    const Status resized = raw_host->handle_window_resize(w_pt, h_pt, scale);
    if (resized.ok() && !in_live_resize) {
      if (raw_host->save_window_geometry_now().ok()) {
        ++raw_host->impl_->state.live_resize_saves;
      }
    }
  };
  host->impl_->state.on_window_end_live_resize = [raw_host]() {
    std::uint32_t w_pt = 0;
    std::uint32_t h_pt = 0;
    if (raw_host->window_content_points(&w_pt, &h_pt) && w_pt > 0 && h_pt > 0) {
      const CGFloat scale = raw_host->impl_->state.window != nil &&
                                    raw_host->impl_->state.window.backingScaleFactor > 0.0
                                ? raw_host->impl_->state.window.backingScaleFactor
                                : 1.0;
      const auto backing = static_cast<std::uint32_t>(scale >= 1.0 ? scale + 0.5 : 1.0);
      (void)raw_host->handle_window_resize(w_pt, h_pt, backing);
      if (raw_host->save_window_geometry_now().ok()) {
        ++raw_host->impl_->state.live_resize_saves;
      }
    }
  };
  host->impl_->state.on_window_move = [raw_host]() {
    if (raw_host->save_window_geometry_now().ok()) {
      ++raw_host->impl_->state.move_saves;
    }
  };
  host->impl_->state.on_window_exit = [raw_host]() {
    if (raw_host->impl_->state.exit_saved) return;
    raw_host->impl_->state.exit_saved = true;
    if (raw_host->save_window_geometry_now().ok()) {
      ++raw_host->impl_->state.exit_saves;
    }
  };
  return {Status{}, std::move(host)};
}

Status MacMainHost::initialize() {
  const Status init = impl_->state.shell->initialize();
  if (!init.ok()) return init;
  impl_->sleep_inhibitor.set_assertion_name(
      mac_emulation_active_text(mac_resolved_device_name(&impl_->state)));
  impl_->state.shell->set_sleep_inhibit_handler([this](bool enabled) {
    return impl_->sleep_inhibitor.set_enabled(enabled);
  });
  // TEM-0194: the shell asks the host to run the native transition of the
  // fullscreen of the window (the item of the menu and the chord of the
  // keys), and the host writes the state of the window back into the shell.
  impl_->state.shell->set_fullscreen_toggle_handler([this]() {
    return toggle_fullscreen_now();
  });
  // TEM-0296: Host-side UI tap audio feedback (tick per counted tap + distinct
  // 3/5/10+ confirm sounds) via AppKit NSSound, decoupled from rendering and
  // emulated sound devices.
  impl_->state.shell->set_tap_sound_sink([](neo::mac::MacTapSoundEvent event) {
    play_host_tap_sound(event);
  });
  const Status sleep_inhibit = impl_->sleep_inhibitor.set_enabled(
      impl_->state.shell->sleep_inhibit_enabled());
  if (!sleep_inhibit.ok()) return sleep_inhibit;
  if (!impl_->state.options.mailbox_dir.empty()) {
    const std::filesystem::path mailbox(impl_->state.options.mailbox_dir);
    const std::filesystem::path inbox = mailbox / "inbox";
    const std::filesystem::path outbox = mailbox / "outbox";
    const std::filesystem::path alert = mailbox / "alert";
    std::error_code ec;
    std::filesystem::create_directories(inbox, ec);
    if (ec) return {Status::Unavailable, "failed to create mailbox inbox: " + ec.message()};
    std::filesystem::create_directories(outbox, ec);
    if (ec) return {Status::Unavailable, "failed to create mailbox outbox: " + ec.message()};
    std::filesystem::create_directories(alert, ec);
    if (ec) return {Status::Unavailable, "failed to create mailbox alert: " + ec.message()};
    MacControlPlane* control_plane = impl_->state.shell->control_plane();
    if (control_plane == nullptr) {
      return {Status::Unavailable, "mailbox requested but control plane is unavailable"};
    }
    const std::filesystem::path inbox_spool = inbox / "commands.jsonl";
    const std::filesystem::path outbox_spool = outbox / "replies.jsonl";
    // Create the audit files here so a newly attached mailbox is observable
    // before its first command, while retaining append-only spool semantics.
    std::ofstream(inbox_spool, std::ios::app).close();
    std::ofstream(outbox_spool, std::ios::app).close();
    impl_->mailbox_transport.reset(new MacAlertGatedFileSpoolControlTransport(
        inbox_spool.string(), outbox_spool.string(), alert.string()));
    impl_->mailbox_transport->set_virtual_time_provider([shell = impl_->state.shell.get()]() {
      return shell != nullptr ? shell->virtual_us() : 0;
    });
    impl_->mailbox_transport->set_alert_condition([shell = impl_->state.shell.get()](
        const std::string& kind, const std::string& target) {
      // A restarted process has no in-memory dialog condition.  The lifecycle
      // therefore moves its old pending alert to interrupted, while a live
      // dialog remains gated until the app resolves it.
      return shell != nullptr && kind == "dialog" && !target.empty() && shell->dialog_paused();
    });
    impl_->mailbox_transport->set_alert_resolved([shell = impl_->state.shell.get()](
        const std::string& kind, const std::string&, const std::string&, const std::string&) {
      if (shell != nullptr && kind == "dialog") shell->set_headless_dialog_paused(false);
    });
    control_plane->set_transport(impl_->mailbox_transport.get());
    // TEM-0231: the pointer of the canvas.  The tap reaches the GUI of the
    // app through the same path as the tap of the mouse, so an operator who
    // reaches the app through the mailbox can drive the recovery gestures of
    // the configuration (and read the counter indicator back through the
    // presented frame).
    {
      MacShell* pointer_shell = impl_->state.shell.get();
      (void)control_plane->register_handler("control.pointer",
          [pointer_shell](const MacControlContext& ctx) {
        MacControlEnvelope reply;
        reply.request_id = ctx.request.request_id;
        reply.command = ctx.request.command;
        reply.sequence = ctx.request.sequence;
        reply.frame_index = ctx.frame.index;
        reply.is_reply = true;
        const std::string& payload = ctx.request.payload;
        const auto field = [&payload](const std::string& key, std::string* out) {
          const std::size_t at = payload.find(key + "=");
          if (at == std::string::npos) return false;
          std::size_t begin = at + key.size() + 1;
          std::size_t end = payload.find_first_of(" \t\r\n", begin);
          if (end == std::string::npos) end = payload.size();
          if (out != nullptr) *out = payload.substr(begin, end - begin);
          return true;
        };
        std::string action = "tap";
        std::string x_text;
        std::string y_text;
        std::string stamp_text;
        (void)field("action", &action);
        const bool has_x = field("x", &x_text);
        const bool has_y = field("y", &y_text);
        const bool has_stamp = field("timestamp_ms", &stamp_text);
        const std::int32_t x = has_x ? static_cast<std::int32_t>(std::strtol(x_text.c_str(), nullptr, 10)) : 0;
        const std::int32_t y = has_y ? static_cast<std::int32_t>(std::strtol(y_text.c_str(), nullptr, 10)) : 0;
        const std::uint64_t stamp = has_stamp
            ? static_cast<std::uint64_t>(std::strtoull(stamp_text.c_str(), nullptr, 10))
            : 0;
        if (pointer_shell == nullptr) {
          reply.status_code = Status::Unavailable;
          reply.status_detail = "the shell is not attached";
          reply.payload = "{\"status\":\"error\"}";
          return reply;
        }
        neo::mac::MacPointerEvent down;
        down.pointer_id = 1;
        down.x = x;
        down.y = y;
        down.phase = neo::mac::MacPointerPhase::Down;
        down.buttons = 1u;
        down.timestamp_ms = stamp;
        Status status = pointer_shell->handle_ui_pointer(down);
        if (status.ok() && (action == "tap" || action == "down")) {
          neo::mac::MacPointerEvent up = down;
          up.phase = neo::mac::MacPointerPhase::Up;
          up.buttons = 0u;
          status = pointer_shell->handle_ui_pointer(up);
        }
        std::ostringstream oss;
        oss << "{\"status\":\"" << (status.ok() ? "ok" : "error") << "\""
            << ",\"command\":\"control.pointer\""
            << ",\"request_id\":\"" << ctx.request.request_id << "\""
            << ",\"x\":" << x << ",\"y\":" << y
            << ",\"timestamp_ms\":" << stamp
            // TEM-0231: the state of the recovery gestures, so the operator
            // (and the check of the ticket) can read what the taps did.
            << ",\"menu_present\":"
            << (pointer_shell->menu() != nullptr ? "true" : "false")
            << ",\"menu_visible\":"
            << ((pointer_shell->menu() != nullptr && pointer_shell->menu()->visible())
                    ? "true" : "false")
            << ",\"tap_count\":" << pointer_shell->tap_gestures().count()
            << ",\"indicator_visible\":"
            << (pointer_shell->tap_indicator().visible() ? "true" : "false")
            << ",\"tap_sound_total\":" << pointer_shell->tap_audio().total_events()
            << ",\"tap_sound_last\":\""
            << neo::mac::MacTapGestureRecognizer::sound_event_name(
                   pointer_shell->tap_audio().last_event())
            << "\""
            << "}";
        reply.payload = oss.str();
        if (!status.ok()) {
          reply.status_code = status.code;
          reply.status_detail = status.detail;
        }
        return reply;
      });
      // TEM-0296: observe emitted host-side tap audio events without injecting
      // another pointer event (allows verifying post-commit confirm sounds).
      (void)control_plane->register_handler("observe.tap_audio",
          [pointer_shell](const MacControlContext& ctx) {
        MacControlEnvelope reply;
        reply.request_id = ctx.request.request_id;
        reply.command = ctx.request.command;
        reply.sequence = ctx.request.sequence;
        reply.frame_index = ctx.frame.index;
        reply.is_reply = true;
        if (pointer_shell == nullptr) {
          reply.status_code = Status::Unavailable;
          reply.status_detail = "shell is unavailable";
          reply.payload = "{\"status\":\"error\"}";
          return reply;
        }
        const auto& audio = pointer_shell->tap_audio();
        std::ostringstream oss;
        oss << "{\"status\":\"ok\""
            << ",\"command\":\"observe.tap_audio\""
            << ",\"request_id\":\"" << ctx.request.request_id << "\""
            << ",\"total\":" << audio.total_events()
            << ",\"ticks\":" << audio.tick_count()
            << ",\"confirm_config_menu\":" << audio.confirm_config_menu_count()
            << ",\"confirm_maximize\":" << audio.confirm_maximize_count()
            << ",\"confirm_undo_config\":" << audio.confirm_undo_config_count()
            << ",\"last_event\":\""
            << neo::mac::MacTapGestureRecognizer::sound_event_name(audio.last_event()) << "\""
            << ",\"last_system_sound\":\""
            << neo::mac::MacTapGestureRecognizer::sound_system_name(audio.last_event()) << "\""
            << ",\"last_volume\":"
            << neo::mac::MacTapGestureRecognizer::sound_volume(audio.last_event())
            << ",\"recent_events\":[";
        const auto& recent = audio.recent_events();
        for (std::size_t i = 0; i < recent.size(); ++i) {
          if (i > 0) oss << ",";
          oss << "\""
              << neo::mac::MacTapGestureRecognizer::sound_event_name(recent[i]) << "\"";
        }
        oss << "]}";
        reply.payload = oss.str();
        return reply;
      });
    }
    // Headless dialog contract.  Producers use this host-level event rather
    // than presenting AppKit UI: a threshold hit is durably announced before
    // the loop is stopped; a non-hit remains an auditable default action.
    MacShell* dialog_shell = impl_->state.shell.get();
    MacAlertGatedFileSpoolControlTransport* alert_transport = impl_->mailbox_transport.get();
    // TEM-0261: dialog stop thresholds are development/test controls removed
    // from the user-facing AppKit application menu; expose them via the
    // mailbox control plane alongside --dialog-threshold and [mac] ini keys.
    (void)control_plane->register_handler("dialog.set_threshold",
        [dialog_shell](const MacControlContext& ctx) {
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id;
      reply.command = ctx.request.command;
      reply.sequence = ctx.request.sequence;
      reply.frame_index = ctx.frame.index;
      reply.is_reply = true;
      const std::string& payload = ctx.request.payload;
      const std::size_t mode_pos = payload.find("mode=");
      const std::size_t level_pos = payload.find("level=");
      bool headless = false;
      bool mode_ok = false;
      if (mode_pos != std::string::npos) {
        const std::string rest = payload.substr(mode_pos + 5);
        if (rest.rfind("headless", 0) == 0) {
          headless = true;
          mode_ok = true;
        } else if (rest.rfind("gui", 0) == 0) {
          headless = false;
          mode_ok = true;
        }
      }
      int level = -1;
      if (level_pos != std::string::npos && level_pos + 6 < payload.size()) {
        const char ch = payload[level_pos + 6];
        const bool next_ok = (level_pos + 7 == payload.size()) ||
                             !std::isdigit(static_cast<unsigned char>(payload[level_pos + 7]));
        if (ch >= '0' && ch <= '3' && next_ok) {
          level = ch - '0';
        }
      }
      if (dialog_shell == nullptr || !mode_ok || level < 0 || level > 3) {
        reply.status_code = Status::InvalidArgument;
        reply.status_detail = "dialog.set_threshold requires mode=gui|headless and level=0..3";
        reply.payload = "{\"status\":\"error\"}";
        return reply;
      }
      const Status st = dialog_shell->set_dialog_threshold(
          headless, static_cast<std::uint32_t>(level));
      if (!st.ok()) {
        reply.status_code = st.code;
        reply.status_detail = st.detail;
        reply.payload = "{\"status\":\"error\"}";
        return reply;
      }
      reply.status_code = Status::Ok;
      reply.status_detail = "dialog threshold updated";
      reply.payload = std::string("{\"status\":\"ok\",\"mode\":\"") +
          (headless ? "headless" : "gui") + "\",\"threshold\":" +
          std::to_string(dialog_shell->dialog_threshold(headless)) + "}";
      return reply;
    });
    (void)control_plane->register_handler("dialog.raise",
        [dialog_shell, outbox, alert_transport](const MacControlContext& ctx) {
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id;
      reply.command = ctx.request.command;
      reply.sequence = ctx.request.sequence;
      reply.frame_index = ctx.frame.index;
      reply.is_reply = true;
      const std::string& payload = ctx.request.payload;
      const std::size_t pos = payload.find("level=");
      const int level = pos == std::string::npos ? -1 : std::atoi(payload.c_str() + pos + 6);
      if (dialog_shell == nullptr || level < 0 || level > 3) {
        reply.status_code = Status::InvalidArgument;
        reply.status_detail = "dialog.raise requires level=0..3";
        reply.payload = "{\"status\":\"error\"}";
        return reply;
      }
      const bool stop = dialog_shell->dialog_stops(true, static_cast<std::uint32_t>(level));
      const std::string event = std::string("{\"event\":\"dialog\",\"mode\":\"headless\",\"level\":") +
          std::to_string(level) + ",\"threshold\":" +
          std::to_string(dialog_shell->dialog_threshold(true)) +
          ",\"action\":\"" + (stop ? "stopped" : "default") + "\"}\n";
      std::ofstream(outbox / "replies.jsonl", std::ios::app) << event;
      if (stop) {
        // Level 0 is deliberately silent: it still stops, but has no alert.
        if (level != 0) {
          const Status published = alert_transport->raise_alert(
              "dialog", "headless-level-" + std::to_string(level),
              "The headless dialog threshold was reached at level " + std::to_string(level) +
                  ". Choose whether to resume the emulator or cancel this request.",
              {{"resume", "Resume the emulator after acknowledging the dialog."},
               {"cancel", "Cancel this dialog request and resume the emulator."}});
          if (!published.ok()) {
            reply.status_code = published.code;
            reply.status_detail = published.detail;
            reply.payload = "{\"status\":\"error\"}";
            return reply;
          }
        }
        dialog_shell->set_headless_dialog_paused(true);
      }
      reply.status_code = Status::Ok;
      reply.status_detail = stop ? "dialog threshold stopped the main loop" : "default action recorded";
      reply.payload = std::string("{\"status\":\"ok\",\"action\":\"") +
          (stop ? "stopped" : "default") + "\"}";
      return reply;
    });
    (void)control_plane->register_handler("dialog.resume",
        [dialog_shell](const MacControlContext& ctx) {
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id;
      reply.command = ctx.request.command;
      reply.sequence = ctx.request.sequence;
      reply.frame_index = ctx.frame.index;
      reply.is_reply = true;
      if (dialog_shell == nullptr) {
        reply.status_code = Status::Unavailable;
        reply.status_detail = "dialog shell is unavailable";
        reply.payload = "{\"status\":\"error\"}";
      } else {
        dialog_shell->set_headless_dialog_paused(false);
        reply.status_code = Status::Ok;
        reply.status_detail = "headless dialog pause cleared";
        reply.payload = "{\"status\":\"ok\",\"action\":\"resumed\"}";
      }
      return reply;
    });
    // TEM-0206 mailbox-only controls.  They intentionally live at the host
    // seam: GUI menu speed behavior remains unchanged.
    MacShell* shell = impl_->state.shell.get();
    (void)control_plane->register_handler("control.speed", [shell](const MacControlContext& ctx) {
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id; reply.command = ctx.request.command;
      reply.sequence = ctx.request.sequence; reply.frame_index = ctx.frame.index;
      reply.is_reply = true;
      const bool one_x = ctx.request.payload == "1x" || ctx.request.payload == "speed=1x";
      const bool no_wait = ctx.request.payload == "no-wait" || ctx.request.payload == "speed=no-wait";
      if (shell == nullptr || (!one_x && !no_wait)) {
        reply.status_code = Status::InvalidArgument;
        reply.status_detail = "speed must be 1x or no-wait";
      } else {
        shell->set_speed_mode(one_x ? MacSpeedMode::RealTime : MacSpeedMode::FullSpeed);
        reply.status_code = Status::Ok;
      }
      reply.payload = std::string("{\"speed\":\"") +
          (shell != nullptr && shell->speed_mode() == MacSpeedMode::FullSpeed ? "no-wait" : "1x") + "\"}";
      return reply;
    });
    (void)control_plane->register_handler("control.drive", [shell](const MacControlContext& ctx) {
      MacControlEnvelope reply;
      reply.request_id = ctx.request.request_id; reply.command = ctx.request.command;
      reply.sequence = ctx.request.sequence; reply.frame_index = ctx.frame.index;
      reply.is_reply = true;
      const std::string& p = ctx.request.payload;
      if (shell == nullptr) { reply.status_code = Status::Unavailable; }
      else if (p == "free-run" || p == "mode=free-run") {
        shell->set_drive_mode(MacDriveMode::FreeRun); reply.status_code = Status::Ok;
      } else if (p == "frame-step" || p == "mode=frame-step") {
        shell->set_drive_mode(MacDriveMode::FrameStep); reply.status_code = Status::Ok;
      } else if (p.rfind("step", 0) == 0) {
        std::uint64_t frames = 1;
        const std::size_t pos = p.find("frames=");
        if (pos != std::string::npos) frames = std::strtoull(p.c_str() + pos + 7, nullptr, 10);
        if (frames == 0) frames = 1;
        shell->request_drive_steps(frames); reply.status_code = Status::Ok;
      } else { reply.status_code = Status::InvalidArgument; reply.status_detail = "use free-run, frame-step, or step frames=N"; }
      reply.payload = std::string("{\"drive_mode\":\"") +
          (shell != nullptr ? to_string(shell->drive_mode()) : "unknown") + "\"}";
      return reply;
    });
    if (MacObserveController* observe = impl_->state.shell->observe(); observe != nullptr) {
      const std::filesystem::path artifacts = outbox / "artifacts";
      std::filesystem::create_directories(artifacts, ec);
      if (ec) return {Status::Unavailable, "failed to create mailbox artifacts: " + ec.message()};
      observe->set_artifact_dir(artifacts.string());
    }
    // The file transport terminates at MacControlPlane.  Reuse the already
    // initialized controllers as their synchronous frame-boundary entrypoints
    // so external mailbox commands share the GUI's media, key and common-op
    // paths without changing any controller's command semantics.
    register_mailbox_topics(
        control_plane, impl_->state.shell->observe(),
        std::array<const char*, 7>{"observe.memory", "memory.read", "observe.screenshot",
                                   "screenshot", "observe.shell.screenshot",
                                   "observe.targets", "observe.list"});
    register_mailbox_topics(
        control_plane, impl_->state.shell->device_catalog(),
        std::array<const char*, 10>{"catalog.devices", "catalog.list", "device.catalog",
                                    "catalog.describe", "device.describe",
                                    "catalog.dump", "device.dump", "catalog.decode",
                                    "catalog.refresh", "device.catalog.refresh"});
    register_mailbox_topics(
        control_plane, impl_->state.shell->raw_catalog(),
        std::array<const char*, 6>{"machine-catalog.list", "machine-catalog.read",
                                   "machine-catalog.write", "machine-catalog.direct-mode",
                                   "machine-catalog.direct.read",
                                   "machine-catalog.direct.write"});
    // TEM-0229: the VBlank wait of the mailbox (the evidence line of the
    // acquisition; the gRPC subscription is the primary line).
    register_mailbox_topics(
        control_plane, impl_->state.shell->vblank(),
        std::array<const char*, 1>{"control.wait_vblank"});
    register_mailbox_topics(
        control_plane, impl_->state.shell->control(),
        std::array<const char*, 20>{"control.key", "key.send", "control.key_send",
                                    // TEM-0411: text streams through native AutoKey.
                                    "control.text_send", "control.text_status",
                                    "control.text_stop",
                                    "control.reset", "vm.reset",
                                    // TEM-0291: the injection of a pad event.
                                    "control.joystick", "joystick.inject",
                                    // TEM-0233: the injection of a mouse event,
                                    // the state of the mouse and the state of
                                    // the I/O ports of the PSG.
                                    "control.mouse", "mouse.inject",
                                    "control.mouse.state", "mouse.state",
                                    "control.mouse.toggle", "mouse.toggle",
                                    "control.mouse.capture", "mouse.capture",
                                    "control.psg.port", "psg.state"});
    register_mailbox_topics(
        control_plane, impl_->state.shell->common_ops(),
        std::array<const char*, 31>{
            "menu.invoke", "menu.click", "menu.command", "menu.execute", "menu.query",
            "menu.state", "menu.status", "param.get", "config.get", "control.param.get",
            "param.set", "config.set", "control.param.set", "param.list", "config.list",
            "control.param.list", "media.mount", "media.open", "media.insert",
            "media.eject", "media.close", "media.status", "media.list",
            "media.state", "media.query", "media.slots", "media.unmount", "media.recent",
            // TEM-0254: the icon tap of the mailbox: the menu of a media
            // opens, exactly as the tap of the icon on the screen opens it.
            "media.menu", "media.open_menu", "icon.tap"});
  }
  if (impl_->state.shell->media() == nullptr) {
    IMacVmMedia* vm_media = impl_->state.shell->vm_media();
    if (vm_media != nullptr && vm_media->media_port() != nullptr) {
      MacMediaOptions media_options;
      const std::string& home = impl_->state.shell->home_folder();
      if (!home.empty()) {
        // TEM-0250: the picker of a media kind opens on the folder of the
        // home that carries the name of the kind (DISK / HDD / CD / QD /
        // TAPE / CART / BUBBLE / BIN), the way the original names the
        // folders after the media kinds (src/Android/android_main.cpp).
        // The controller computes the folder of the kind of the slot; the
        // home itself is the fallback when the folder does not exist.
        media_options.home_directory = home;
        std::error_code ec;
        if (std::filesystem::is_directory(home, ec)) {
          media_options.initial_directory = home;
        }
      }
      const Status media_ok = impl_->state.shell->enable_media(
          vm_media->media_profile(), vm_media->media_port(), media_options);
      if (!media_ok.ok()) return media_ok;
    } else if (impl_->state.shell->icons_wallpaper() == nullptr) {
      const Status icons_ok =
          impl_->state.shell->enable_icons_wallpaper(gui::MachineIconCapabilities{});
      if (!icons_ok.ok()) return icons_ok;
    }
  }
  // TEM-0409: enable_media() above creates the media_control controller.
  register_mailbox_topics(
      impl_->state.shell->control_plane(), impl_->state.shell->media_control(),
      std::array<const char*, 1>{"media.create"});
  if (impl_->event_root) {
    std::uint32_t w = impl_->state.shell->window_width();
    std::uint32_t h = impl_->state.shell->window_height();
    (void)impl_->state.shell->screen().draw_size(&w, &h);
    impl_->event_root->set_bounds(
        neo::Rect{0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)});
    (void)sync_vm_keyboard_events();
    (void)sync_board_events();
    (void)sync_icons_wallpaper_events();
    (void)sync_menu_events();
    (void)sync_media_events();
  }
  if (impl_->router) {
    MacEventRouter* raw_router = impl_->router.get();
    impl_->state.shell->set_ui_pointer_handler(
        [this, raw_router](const MacPointerEvent& event) {
          // Composition may update the board transform after a resize callback.
          // Refresh hit controls before input, using the last presented layout.
          (void)sync_board_events();
          return raw_router->pointer(event);
        });
  }
  MacMainHost* raw_host = this;
  MacShell* raw_shell = impl_->state.shell.get();
  if (impl_->router) impl_->router->set_wheel_sensitivity_reader([raw_shell]() {
    return raw_shell->menu_actions() ? raw_shell->menu_actions()->config().wheel_sensitivity : 5;
  });
  if (impl_->router) {
    // TEM-0241: the home folder wizard is a modal of the canvas too.  It
    // comes first: it asks for the home folder before the machine runs.
    impl_->router->set_modal_handlers(
        [raw_shell]() {
          return raw_shell->home_wizard_open() || raw_shell->quit_confirmation_open() ||
                 raw_shell->joy_to_key_dialog_open() || raw_shell->joystick_dialog_open() ||
                 raw_shell->screen_margin_dialog().is_open() || raw_shell->mouse_settings_dialog().is_open() ||
                 raw_shell->volume_dialog_open() || raw_shell->font_dialog().is_open() || raw_shell->pad_assignment_dialog().is_open();
        },
        [raw_shell](const MacHostKeyEvent& event) {
          if (raw_shell->home_wizard_open()) {
            return raw_shell->handle_home_wizard_key(event);
          }
          // TEM-0291: the dialogs of the Host > Input items.
          if (raw_shell->joy_to_key_dialog_open() || raw_shell->joystick_dialog_open() ||
                 raw_shell->screen_margin_dialog().is_open() || raw_shell->mouse_settings_dialog().is_open() ||
                 raw_shell->volume_dialog_open() || raw_shell->font_dialog().is_open() || raw_shell->pad_assignment_dialog().is_open()) {
            return raw_shell->handle_input_dialog_key(event);
          }
          return raw_shell->handle_quit_confirmation_key(event);
        },
        [raw_shell](const MacPointerEvent& event) {
          if (raw_shell->home_wizard_open()) {
            return raw_shell->handle_home_wizard_pointer(event);
          }
          // TEM-0291: the dialogs of the Host > Input items.
          if (raw_shell->joy_to_key_dialog_open() || raw_shell->joystick_dialog_open() ||
                 raw_shell->screen_margin_dialog().is_open() || raw_shell->mouse_settings_dialog().is_open() ||
                 raw_shell->volume_dialog_open() || raw_shell->font_dialog().is_open() || raw_shell->pad_assignment_dialog().is_open()) {
            return raw_shell->handle_input_dialog_pointer(event);
          }
          return raw_shell->handle_quit_confirmation_pointer(event);
        },
        [raw_shell](const MacScrollIntent& intent) {
          if (raw_shell->home_wizard_open()) {
            return raw_shell->handle_home_wizard_scroll(intent);
          }
          // TEM-0291: the dialogs of the Host > Input items.
          if (raw_shell->joy_to_key_dialog_open() || raw_shell->joystick_dialog_open() ||
                 raw_shell->screen_margin_dialog().is_open() || raw_shell->mouse_settings_dialog().is_open() ||
                 raw_shell->volume_dialog_open() || raw_shell->font_dialog().is_open() || raw_shell->pad_assignment_dialog().is_open()) {
            return raw_shell->handle_input_dialog_scroll(intent);
          }
          return raw_shell->handle_quit_confirmation_scroll(intent);
        });
  }
  if (MacControlController* control = raw_shell->control()) {
    control->set_ui_key_handler([raw_shell](const MacHostKeyEvent& event) {
      if (raw_shell->home_wizard_open()) {
        return raw_shell->handle_home_wizard_key(event);
      }
      // TEM-0291: the dialogs of the Host > Input items.
      if (raw_shell->joy_to_key_dialog_open() || raw_shell->joystick_dialog_open() ||
                 raw_shell->screen_margin_dialog().is_open() || raw_shell->mouse_settings_dialog().is_open() ||
                 raw_shell->volume_dialog_open() || raw_shell->font_dialog().is_open() || raw_shell->pad_assignment_dialog().is_open()) {
        return raw_shell->handle_input_dialog_key(event);
      }
      if (raw_shell->media() != nullptr && raw_shell->media()->create_dialog_open()) {
        return raw_shell->media()->key(event, "");
      }
      return raw_shell->handle_quit_confirmation_key(event);
    });
  }
  raw_shell->set_mouse_capture_callback([raw_host](bool captured) {
    if (raw_host == nullptr || raw_host->impl_ == nullptr) return;
    if (captured && !raw_host->impl_->cursor_hidden) {
      [NSCursor hide];
      CGDisplayHideCursor(kCGDirectMainDisplay);
      CGAssociateMouseAndMouseCursorPosition(false);
      raw_host->impl_->cursor_hidden = true;
    } else if (!captured && raw_host->impl_->cursor_hidden) {
      CGAssociateMouseAndMouseCursorPosition(true);
      CGDisplayShowCursor(kCGDirectMainDisplay);
      [NSCursor unhide];
      raw_host->impl_->cursor_hidden = false;
    }
  });
  raw_shell->set_quit_dialog_started_handler([raw_host, raw_shell]() {
    (void)raw_shell->set_mouse_captured(false);
    if (raw_host->impl_->event_root != nullptr) {
      auto* handler = dynamic_cast<MacVmKeyHandler*>(raw_host->impl_->event_root->handler());
      if (handler != nullptr) handler->release_held_keys();
    }
    if (MacControlController* control = raw_shell->control()) {
      (void)control->release_all_keys();
    }
  });
  raw_shell->set_exit_handler([raw_host]() { raw_host->request_quit(); });
  // A draw method switch replaces the surface of the chain: the window of the
  // host has to show the frames of the new surface, so its view is rebound to
  // it. Without the rebinding the window keeps the view of the old candidate
  // and no frame of the new candidate reaches the screen.
  impl_->state.shell->set_presentation_changed_handler([raw_host]() {
    // A mailbox launch has no window: there is nothing to rebind.
    if (!raw_host->window_opened()) return;
    const Status rebound = raw_host->rebind_present_view();
    if (!rebound.ok()) {
      std::fprintf(stderr, "mac_main: the presentation could not be rebound: %s\n",
                   rebound.detail.c_str());
    }
  });
  return Status{};
}

Status MacMainHost::rebind_present_view() {
  MacHostState& state = impl_->state;
  if (state.window == nil) {
    return {Status::Unavailable, "the window of the host is not open"};
  }
  if (state.shell == nullptr) {
    return {Status::Unavailable, "the shell of the host is missing"};
  }
  ISurfacePort* surface = state.shell->active_surface();
  if (surface == nullptr) {
    return {Status::NoSurface, "the render chain of the shell has no surface"};
  }
  NSView* view = nil;
  const Status rebound = rebind_mac_present_view(state.window, *surface, &view);
  if (!rebound.ok()) return rebound;
  state.view = view;
  // TEM-0325: Reinstall the AppKit event layer onto the newly bound content
  // view so hit-testing (is_canvas_point / surface_point) never stays attached
  // to the detached previous view after a Draw Method switch.
  if (impl_->event_layer != nullptr && state.view != nil) {
    const Status reinstalled = impl_->event_layer->install((__bridge void*)state.view);
    if (!reinstalled.ok()) return reinstalled;
  }
  // TEM-0230: A macOS 15+ view-bound CADisplayLink stops firing once its
  // owning NSView is detached by [window setContentView:]. Invalidate the old
  // link and re-attach a fresh CADisplayLink to the new content view (falling
  // back to CVDisplayLink if unavailable).
  if (state.display_link != nil) {
    if ([state.display_link respondsToSelector:@selector(invalidate)]) {
      [state.display_link invalidate];
    }
    state.display_link = nil;
    if (state.delegate == nil) {
      state.delegate = [[MacHostDelegate alloc] init];
      state.delegate.state = &state;
    }
    if (@available(macOS 15.0, *)) {
      if (state.view != nil &&
          [state.view respondsToSelector:@selector(displayLinkWithTarget:selector:)]) {
        CADisplayLink* link = [state.view displayLinkWithTarget:state.delegate
                                                        selector:@selector(displayTick:)];
        if (link != nil) {
          [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
          state.display_link = link;
        }
      }
    }
    if (state.display_link == nil && state.cv_display_link == nullptr) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      CVDisplayLinkRef link = nullptr;
      if (CVDisplayLinkCreateWithActiveCGDisplays(&link) == kCVReturnSuccess && link != nullptr) {
        CVDisplayLinkSetOutputCallback(link, mac_cv_display_link, &state);
        if (CVDisplayLinkStart(link) == kCVReturnSuccess) {
          state.cv_display_link = link;
        } else {
          CVDisplayLinkRelease(link);
        }
      }
#pragma clang diagnostic pop
    }
    if (state.display_link == nil && state.cv_display_link == nullptr) {
      return {Status::Unavailable, "no display synchronization is available after presentation rebind"};
    }
  }
  return Status{};
}

Status MacMainHost::open_window() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized()) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  ISurfacePort* surface = state.shell->active_surface();
  if (surface == nullptr) {
    return {Status::NoSurface, "the render chain of the shell has no surface"};
  }

  // The FPS display of the title comes from the [mac] section of the ini
  // file of the machine; the measurement starts with the window.
  state.show_fps = state.shell->show_fps_enabled();
  state.measured_frames = state.shell->frame_count();
  state.fps_meter.reset(mac_steady_now_us());

  NSApplication* application = [NSApplication sharedApplication];
  if (state.delegate == nil) {
    state.delegate = [[MacHostDelegate alloc] init];
    state.delegate.state = &state;
  }
  if (application != nil) {
    application.delegate = state.delegate;
    [application setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSBundle* main_bundle = [NSBundle mainBundle];
    NSString* app_name = [main_bundle objectForInfoDictionaryKey:@"CFBundleName"];
    if (app_name.length > 0) {
      install_application_menu(application, state.delegate, app_name, &state);
    }
    static bool app_launched = false;
    if (!app_launched) {
      [application finishLaunching];
      app_launched = true;
    }
    NSString* icon_name = [[main_bundle infoDictionary] objectForKey:@"CFBundleIconFile"];
    if ([icon_name isKindOfClass:[NSString class]] && [icon_name length] > 0) {
      NSString* icon_path = [main_bundle pathForResource:icon_name ofType:@"icns"];
      if (icon_path == nil) {
        icon_path = [main_bundle pathForResource:icon_name ofType:nil];
      }
      if (icon_path != nil) {
        NSImage* bundle_icon = [[NSImage alloc] initWithContentsOfFile:icon_path];
        if (bundle_icon != nil) {
          [application setApplicationIconImage:bundle_icon];
        }
      }
    }
  }

  // TEM-0194: the state of the fullscreen is the state of the window, so
  // the window is always opened with the ordinary titled style and the
  // native transition is requested afterwards.  The persisted state asks for
  // the transition at the opening of the window.
  const bool fullscreen = state.shell->config().fullscreen;
  NSScreen* screen = [NSScreen mainScreen];
  const CGFloat scale = screen != nil && screen.backingScaleFactor > 0.0
                            ? screen.backingScaleFactor
                            : 1.0;
  const auto backing = static_cast<std::uint32_t>(scale >= 1.0 ? scale + 0.5 : 1.0);
  // The window restores the saved logical content points (or defaults to
  // 960x640 landscape when no record exists) and scales the backing surface
  // by `backing`.  The native fullscreen enlarges the window afterwards, and
  // the resize of the window follows the ordinary path of the resize.
  const std::uint32_t content_width_pt = state.shell->window_width();
  const std::uint32_t content_height_pt = state.shell->window_height();
  std::uint32_t pixel_width = content_width_pt * backing;
  std::uint32_t pixel_height = content_height_pt * backing;
  const NSRect frame = NSMakeRect(0.0, 0.0, content_width_pt, content_height_pt);
  {
    std::uint32_t cur_w = 0;
    std::uint32_t cur_h = 0;
    (void)state.shell->screen().draw_size(&cur_w, &cur_h);
    const auto cur_layout = state.shell->layout_state();
    const std::uint32_t cur_scale = cur_layout ? cur_layout->retina_scale : 1u;
    if (cur_w != pixel_width || cur_h != pixel_height || cur_scale != backing) {
      const Status resized =
          state.shell->resize_window_points(content_width_pt, content_height_pt, backing);
      if (!resized.ok()) return resized;
      surface = state.shell->active_surface();
      if (surface == nullptr) {
        return {Status::NoSurface, "the render chain lost its surface during initial window scale"};
      }
    }
  }

  const NSRect view_bounds = NSMakeRect(0.0, 0.0, frame.size.width, frame.size.height);
  auto view = create_mac_present_view(*surface, view_bounds);
  if (!view.status.ok()) return view.status;
  if (!view.value.has_value() || *view.value == nil) {
    return {Status::NoSurface, "the view of the render chain could not be created"};
  }

  // TEM-0194: the window keeps the ordinary titled style, so the native
  // fullscreen of macOS is always possible (a borderless window cannot
  // enter the fullscreen).
  const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
  NSWindow* window = [[MacHostWindow alloc] initWithContentRect:frame
                                                      styleMask:style
                                                        backing:NSBackingStoreBuffered
                                                          defer:NO];
  if (window == nil) {
    return {Status::NoSurface, "the window could not be created"};
  }
  [window setReleasedWhenClosed:NO];
  [window setContentMinSize:NSMakeSize(240.0, 240.0)];
  if (state.shell->has_saved_window_position()) {
    [window setFrameOrigin:NSMakePoint(static_cast<CGFloat>(state.shell->saved_window_x()),
                                       static_cast<CGFloat>(state.shell->saved_window_y()))];
  } else {
    [window center];
  }
  // The view is put into the window before the surface is bound to it: the
  // surface is resized to the pixel size of the window of the view.
  [window setContentView:*view.value];
  const Status attached = attach_mac_present_view(*surface, *view.value);
  if (!attached.ok()) return attached;

  state.view = *view.value;
  state.window = window;
  state.window_opened = true;
  state.exit_saved = false;
  [window setDelegate:state.delegate];
  // The title of the window: the base form of the machine, with the
  // measured frame rate appended once the first measurement is published.
  mac_apply_window_title(&state);
  mac_update_fps_menu_state(&state);

  // Activate the application and promote the window to key/first-responder.
  // For unbundled CLI binaries, setActivationPolicy(Regular) completes
  // asynchronously in WindowServer; pump pending AppKit events briefly and
  // re-assert activation once the policy transform settles (TEM-0128).
  auto request_activation = [&]() {
    if (application != nil) {
      if ([application activationPolicy] != NSApplicationActivationPolicyRegular) {
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
      }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      [[NSRunningApplication currentApplication]
          activateWithOptions:(NSApplicationActivateAllWindows |
                               NSApplicationActivateIgnoringOtherApps)];
      [application activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
      if (@available(macOS 14.0, *)) {
        [application activate];
      }
    }
    [window orderFrontRegardless];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:*view.value];
  };

  request_activation();
  if (application != nil && (![application isActive] || ![window isKeyWindow])) {
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:0.5];
    NSDate* next_reassert = [NSDate dateWithTimeIntervalSinceNow:0.05];
    while ((![application isActive] || ![window isKeyWindow]) &&
           [deadline timeIntervalSinceNow] > 0.0) {
      @autoreleasepool {
        NSEvent* event =
            [application nextEventMatchingMask:NSEventMaskAny
                                     untilDate:[NSDate dateWithTimeIntervalSinceNow:0.015]
                                        inMode:NSDefaultRunLoopMode
                                       dequeue:YES];
        while (event != nil) {
          [application sendEvent:event];
          if ([application isActive] && [window isKeyWindow]) break;
          event = [application nextEventMatchingMask:NSEventMaskAny
                                           untilDate:[NSDate distantPast]
                                              inMode:NSDefaultRunLoopMode
                                             dequeue:YES];
        }
        [application updateWindows];
      }
      if ((![application isActive] || ![window isKeyWindow]) &&
          [next_reassert timeIntervalSinceNow] <= 0.0) {
        request_activation();
        next_reassert = [NSDate dateWithTimeIntervalSinceNow:0.05];
      }
    }
  }

  // TEM-0194: the persisted state asks for the native fullscreen at the
  // opening of the window.  The transition belongs to AppKit, and the
  // notification of its end writes the state back into the shell.
  mac_log_window_state(&state, "window opened");
  if (fullscreen) {
    mac_toggle_fullscreen(&state);
    std::fprintf(stderr, "mac_main: the native fullscreen is requested at the opening\n");
  }

  // The thin AppKit layer of the event handler is installed on the view of
  // the host: every event of the machine is translated into the neutral
  // events of the software window system.
  if (impl_->event_root) {
    impl_->event_root->set_bounds(
        neo::Rect{0, 0, static_cast<std::int32_t>(pixel_width),
                  static_cast<std::int32_t>(pixel_height)});
    (void)sync_vm_keyboard_events();
    (void)sync_board_events();
    (void)sync_icons_wallpaper_events();
    (void)sync_menu_events();
    (void)sync_media_events();
  }
  auto layer = neo::mac::MacAppKitEventLayer::create(impl_->router.get());
  if (!layer.status.ok() || !layer.value.has_value()) {
    return layer.status.ok() ? Status{Status::Unavailable,
                                       "the event layer could not be created"}
                              : layer.status;
  }
  impl_->event_layer = std::move(*layer.value);
  // TEM-0194: the keys of the host of the port (the chord of the fullscreen)
  // are taken by the layer, so they never reach the machine.
  impl_->event_layer->set_host_key_handler(
      [this](const neo::mac::MacHostKeyEvent& key) { return mac_handle_host_key(&impl_->state, key); });
  const Status installed = impl_->event_layer->install((__bridge void*)state.view);
  if (!installed.ok()) return installed;
  return Status{};
}

Status MacMainHost::start_display_sync() {
  MacHostState& state = impl_->state;
  if (!state.window_opened) {
    return {Status::InvalidArgument, "the window is not open"};
  }
  if (state.display_link != nil || state.cv_display_link != nullptr) return Status{};

  NSApplication* application = [NSApplication sharedApplication];
  if (application == nil) {
    return {Status::Unavailable, "the AppKit application is not available"};
  }
  if (state.delegate == nil) {
    state.delegate = [[MacHostDelegate alloc] init];
    state.delegate.state = &state;
  }

  // The AppKit display link of the view is the display synchronization of the
  // machine: it fires in the run loop of the main thread, once per frame of
  // the display.
  if (@available(macOS 15.0, *)) {
    if ([state.view respondsToSelector:@selector(displayLinkWithTarget:selector:)]) {
      CADisplayLink* link = [state.view displayLinkWithTarget:state.delegate
                                                      selector:@selector(displayTick:)];
      if (link != nil) {
        [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        state.display_link = link;
      }
    }
  }

  // The machines without the AppKit display link use the display link of
  // CoreVideo.
  if (state.display_link == nil) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CVDisplayLinkRef link = nullptr;
    if (CVDisplayLinkCreateWithActiveCGDisplays(&link) == kCVReturnSuccess && link != nullptr) {
      CVDisplayLinkSetOutputCallback(link, mac_cv_display_link, &state);
      if (CVDisplayLinkStart(link) == kCVReturnSuccess) {
        state.cv_display_link = link;
      } else {
        CVDisplayLinkRelease(link);
      }
    }
#pragma clang diagnostic pop
  }

  if (state.display_link == nil && state.cv_display_link == nullptr) {
    return {Status::Unavailable, "no display synchronization is available"};
  }
  return Status{};
}

Status MacMainHost::pump_events(const std::function<bool()>& stop) {
  MacHostState& state = impl_->state;
  NSApplication* application = [NSApplication sharedApplication];
  const NSTimeInterval idle_wait_sec = (stop == nullptr) ? 0.25 : 0.025;
  // The mouse down of the chrome of the window that waits for the next mouse
  // event of the system (see the loop below).  The local keeps the event
  // alive while it waits: the event is dequeued from the queue of the
  // application, so nothing else holds it.
  NSEvent* held_mouse_down = nil;
  while (stop == nullptr || !stop()) {
    if (state.quit_requested) break;
    @autoreleasepool {
      if (application != nil) {
        NSEvent* event = held_mouse_down != nil
                             ? held_mouse_down
                             : [application nextEventMatchingMask:NSEventMaskAny
                                                      untilDate:[NSDate dateWithTimeIntervalSinceNow:idle_wait_sec]
                                                         inMode:NSDefaultRunLoopMode
                                                        dequeue:YES];
        held_mouse_down = nil;
        bool handled_event = false;
        while (event != nil) {
          // The mouse down of the chrome of the window (the resize border of
          // the frame, the corners of the frame, the title bar) belongs to the
          // window of the host: AppKit answers it with a hysteresis check that
          // waits for the next mouse event of the system *inside* the delivery
          // of the mouse down.  The wait ends at once when the next mouse
          // event is already in the queue, so the mouse down is delivered only
          // then.  Without the wait the delivery of the mouse down and the
          // mouse up wait for each other when the mouse up is posted after
          // the delivery has returned, and the event loop of the host hangs.
          if (impl_->event_layer != nullptr &&
              impl_->event_layer->chrome_mouse_down((__bridge void*)event)) {
            NSEvent* pending = [application nextEventMatchingMask:NSEventMaskLeftMouseDragged |
                                                                 NSEventMaskLeftMouseUp
                                                      untilDate:[NSDate distantPast]
                                                         inMode:NSDefaultRunLoopMode
                                                        dequeue:NO];
            if (pending == nil) {
              held_mouse_down = event;
              [NSThread sleepForTimeInterval:0.002];
              break;
            }
          }
          handled_event = true;
          // Let the native key equivalent run before the emulator's local
          // event monitor consumes the key.
          if (event.type != NSEventTypeKeyDown ||
              ![application.mainMenu performKeyEquivalent:event]) {
            [application sendEvent:event];
          }
          if (state.quit_requested || (stop != nullptr && stop())) break;
          event = [application nextEventMatchingMask:NSEventMaskAny
                                           untilDate:[NSDate distantPast]
                                              inMode:NSDefaultRunLoopMode
                                             dequeue:YES];
        }
        if (handled_event) {
          [application updateWindows];
        }
      } else {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                 beforeDate:[NSDate dateWithTimeIntervalSinceNow:idle_wait_sec]];
      }
    }
  }
  return Status{};
}

Status MacMainHost::run_until_quit() {
  return pump_events(nullptr);
}

Status MacMainHost::run_mailbox_until_quit() {
  MacHostState& state = impl_->state;
  while (!state.quit_requested) {
    const Status st = state.shell->tick();
    if (!st.ok()) return st;
    // A real-time mailbox launch has no display link to pace it.
    if (state.shell->speed_mode() == MacSpeedMode::RealTime) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  return Status{};
}

void MacMainHost::request_quit() {
  impl_->state.quit_requested = true;
  NSApplication* application = [NSApplication sharedApplication];
  if (application != nil) {
    NSEvent* wakeup = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                         location:NSZeroPoint
                                    modifierFlags:0
                                        timestamp:0
                                     windowNumber:0
                                          context:nil
                                          subtype:0
                                            data1:0
                                            data2:0];
    if (wakeup != nil) {
      [application postEvent:wakeup atStart:YES];
    }
  }
}

bool MacMainHost::window_opened() const { return impl_->state.window_opened; }

bool MacMainHost::window_visible() const {
  MacHostState& state = impl_->state;
  return state.window != nil && [state.window isVisible];
}

bool MacMainHost::app_active() const {
  NSApplication* application = [NSApplication sharedApplication];
  return application != nil && [application isActive];
}

bool MacMainHost::window_is_key() const {
  MacHostState& state = impl_->state;
  return state.window != nil && [state.window isKeyWindow];
}

bool MacMainHost::window_frame_points(std::uint32_t* width_pt, std::uint32_t* height_pt) const {
  MacHostState& state = impl_->state;
  if (state.window == nil || width_pt == nullptr || height_pt == nullptr) return false;
  const NSRect frame = [state.window frame];
  *width_pt = static_cast<std::uint32_t>(frame.size.width > 0.0 ? frame.size.width + 0.5 : 0.0);
  *height_pt = static_cast<std::uint32_t>(frame.size.height > 0.0 ? frame.size.height + 0.5 : 0.0);
  return true;
}

bool MacMainHost::window_content_points(std::uint32_t* width_pt, std::uint32_t* height_pt) const {
  MacHostState& state = impl_->state;
  if (state.window == nil || width_pt == nullptr || height_pt == nullptr) return false;
  NSView* content = [state.window contentView];
  const NSRect bounds = content != nil ? content.bounds : [state.window contentLayoutRect];
  *width_pt = static_cast<std::uint32_t>(bounds.size.width > 0.0 ? bounds.size.width + 0.5 : 0.0);
  *height_pt = static_cast<std::uint32_t>(bounds.size.height > 0.0 ? bounds.size.height + 0.5 : 0.0);
  return true;
}

bool MacMainHost::window_origin_points(std::int32_t* x_pt, std::int32_t* y_pt) const {
  MacHostState& state = impl_->state;
  if (state.window == nil || x_pt == nullptr || y_pt == nullptr) return false;
  const NSRect frame = [state.window frame];
  *x_pt = static_cast<std::int32_t>(std::llround(frame.origin.x));
  *y_pt = static_cast<std::int32_t>(std::llround(frame.origin.y));
  return true;
}

bool MacMainHost::window_is_resizable() const {
  MacHostState& state = impl_->state;
  if (state.window == nil) return false;
  return (state.window.styleMask & NSWindowStyleMaskResizable) != 0;
}

Status MacMainHost::set_window_content_points(std::uint32_t width_pt, std::uint32_t height_pt) {
  MacHostState& state = impl_->state;
  if (state.window == nil) {
    return {Status::InvalidArgument, "the window is not open"};
  }
  if (width_pt == 0 || height_pt == 0) {
    return {Status::InvalidArgument, "window size must be positive"};
  }
  [state.window setContentSize:NSMakeSize(static_cast<CGFloat>(width_pt),
                                          static_cast<CGFloat>(height_pt))];
  return Status{};
}

Status MacMainHost::set_window_origin_points(std::int32_t x_pt, std::int32_t y_pt) {
  MacHostState& state = impl_->state;
  if (state.window == nil) {
    return {Status::InvalidArgument, "the window is not open"};
  }
  [state.window setFrameOrigin:NSMakePoint(static_cast<CGFloat>(x_pt),
                                           static_cast<CGFloat>(y_pt))];
  return Status{};
}

// TEM-0194: runs the native transition of the fullscreen of the window.
//
// The transition belongs to AppKit: the window grows to the screen of the
// display, and the notifications of the transition write the new state back
// into the shell.
Status MacMainHost::toggle_fullscreen_now() {
  MacHostState& state = impl_->state;
  if (state.window == nil) {
    return {Status::InvalidArgument, "the window is not open"};
  }
  mac_toggle_fullscreen(&state);
  return Status{};
}

// TEM-0194: the state of the window as AppKit sees it.
bool MacMainHost::window_is_fullscreen() const {
  return mac_window_is_fullscreen(&impl_->state);
}

Status MacMainHost::save_window_geometry_now() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized()) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  // TEM-0194: the size of the window is not recorded while the window is in
  // the fullscreen and while the native transition runs, so the size of the
  // windowed mode in the ini file of the machine stays the size of the
  // window.
  if (mac_window_is_fullscreen(&state) || state.fullscreen_transition) {
    return Status{};
  }
  if (state.window != nil) {
    std::uint32_t w_pt = 0;
    std::uint32_t h_pt = 0;
    std::int32_t x_pt = 0;
    std::int32_t y_pt = 0;
    const bool has_size = window_content_points(&w_pt, &h_pt);
    const bool has_origin = window_origin_points(&x_pt, &y_pt);
    if (has_size || has_origin) {
      state.shell->record_window_geometry(has_size ? w_pt : 0u, has_size ? h_pt : 0u,
                                          has_origin, x_pt, y_pt);
    }
  }
  return state.shell->save_shell_config();
}

bool MacMainHost::main_screen_points(std::uint32_t* width_pt, std::uint32_t* height_pt) {
  if (width_pt == nullptr || height_pt == nullptr) return false;
  NSScreen* screen = [NSScreen mainScreen];
  if (screen == nil) return false;
  const NSRect frame = screen.frame;
  *width_pt = static_cast<std::uint32_t>(frame.size.width > 0.0 ? frame.size.width + 0.5 : 0.0);
  *height_pt = static_cast<std::uint32_t>(frame.size.height > 0.0 ? frame.size.height + 0.5 : 0.0);
  return *width_pt > 0 && *height_pt > 0;
}

bool MacMainHost::quit_requested() const { return impl_->state.quit_requested; }

std::uint64_t MacMainHost::display_sync_ticks() const { return impl_->state.ticks; }

std::uint64_t MacMainHost::step_failures() const { return impl_->state.step_failures; }

std::uint64_t MacMainHost::frame_count() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->frame_count() : 0;
}

std::uint64_t MacMainHost::skipped_frames() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->skipped_frames() : 0;
}

std::uint64_t MacMainHost::paced_skipped_ticks() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->paced_skipped_ticks() : 0;
}

std::uint64_t MacMainHost::idle_skipped_presents() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->idle_skipped_presents() : 0;
}

PresentationPath MacMainHost::active_render_backend() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->active_path() : PresentationPath::Direct;
}

std::string MacMainHost::render_backend_summary() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->render_backend_summary() : std::string("active=Direct requested=auto source=auto fallback_reasons=0");
}

std::string MacMainHost::probe_window_content_json() const {
  const MacHostState& state = impl_->state;
  const MacShell* shell = state.shell.get();
  NSWindow* window = state.window;
  NSView* content_view = window != nil ? window.contentView : nil;
  CALayer* layer = content_view != nil ? content_view.layer : nil;

  auto escape_json = [](const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
      if (c == '"' || c == '\\') out.push_back('\\');
      if (static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
    }
    return out;
  };

  std::uint32_t shell_draw_w = 0, shell_draw_h = 0;
  if (shell != nullptr) {
    (void)shell->screen().draw_size(&shell_draw_w, &shell_draw_h);
  }
  std::uint32_t surf_metrics_w = 0, surf_metrics_h = 0;
  if (shell != nullptr && shell->active_surface() != nullptr) {
    const auto m = shell->active_surface()->metrics();
    if (m.status.ok() && m.value.has_value()) {
      surf_metrics_w = m.value->width_px;
      surf_metrics_h = m.value->height_px;
    }
  }

  const std::string view_class =
      content_view != nil ? std::string([NSStringFromClass([content_view class]) UTF8String]) : "";
  const std::string layer_class =
      layer != nil ? std::string([NSStringFromClass([layer class]) UTF8String]) : "";
  const double backing_scale =
      window != nil ? static_cast<double>(window.backingScaleFactor) : 0.0;
  const double view_w = content_view != nil ? static_cast<double>(content_view.bounds.size.width) : 0.0;
  const double view_h = content_view != nil ? static_cast<double>(content_view.bounds.size.height) : 0.0;
  const double layer_w = layer != nil ? static_cast<double>(layer.bounds.size.width) : 0.0;
  const double layer_h = layer != nil ? static_cast<double>(layer.bounds.size.height) : 0.0;
  const double layer_scale = layer != nil ? static_cast<double>(layer.contentsScale) : 0.0;
  const bool layer_opaque = layer != nil && layer.opaque;
  const bool wants_layer = content_view != nil && content_view.wantsLayer;
  const bool view_needs_display = content_view != nil && [content_view needsDisplay];
  const bool layer_needs_display = layer != nil && [layer needsDisplay];
  const bool view_matches = (content_view != nil && content_view == state.view);

  bool layer_has_contents = false;
  bool layer_contents_is_cgimage = false;
  std::uint32_t cg_w = 0, cg_h = 0;
  std::uint64_t cg_non_black = 0, cg_total = 0;

  if (layer != nil && layer.contents != nil) {
    layer_has_contents = true;
    CFTypeRef ref = (__bridge CFTypeRef)layer.contents;
    if (ref != nullptr && CFGetTypeID(ref) == CGImageGetTypeID()) {
      layer_contents_is_cgimage = true;
      CGImageRef img = (CGImageRef)ref;
      cg_w = static_cast<std::uint32_t>(CGImageGetWidth(img));
      cg_h = static_cast<std::uint32_t>(CGImageGetHeight(img));
      if (cg_w > 0 && cg_h > 0) {
        std::vector<std::uint8_t> buf(static_cast<std::size_t>(cg_w) * cg_h * 4, 0);
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        if (cs != nullptr) {
          CGContextRef ctx = CGBitmapContextCreate(
              buf.data(), cg_w, cg_h, 8, static_cast<std::size_t>(cg_w) * 4, cs,
              static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big));
          if (ctx != nullptr) {
            CGContextDrawImage(ctx, CGRectMake(0, 0, cg_w, cg_h), img);
            CGContextRelease(ctx);
            cg_total = static_cast<std::uint64_t>(cg_w) * cg_h;
            for (std::size_t i = 0; i + 3 < buf.size(); i += 4) {
              if (buf[i] != 0 || buf[i + 1] != 0 || buf[i + 2] != 0) ++cg_non_black;
            }
          }
          CGColorSpaceRelease(cs);
        }
      }
    }
  }

  std::uint32_t render_w = 0, render_h = 0;
  std::uint64_t render_non_black = 0, render_total = 0;
  if (layer != nil && layer_w > 0.0 && layer_h > 0.0) {
    render_w = static_cast<std::uint32_t>(layer_w);
    render_h = static_cast<std::uint32_t>(layer_h);
    if (render_w > 0 && render_h > 0) {
      std::vector<std::uint8_t> buf(static_cast<std::size_t>(render_w) * render_h * 4, 0);
      CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
      if (cs != nullptr) {
        CGContextRef ctx = CGBitmapContextCreate(
            buf.data(), render_w, render_h, 8, static_cast<std::size_t>(render_w) * 4, cs,
            static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big));
        if (ctx != nullptr) {
          [layer renderInContext:ctx];
          CGContextRelease(ctx);
          render_total = static_cast<std::uint64_t>(render_w) * render_h;
          for (std::size_t i = 0; i + 3 < buf.size(); i += 4) {
            if (buf[i] != 0 || buf[i + 1] != 0 || buf[i + 2] != 0) ++render_non_black;
          }
        }
        CGColorSpaceRelease(cs);
      }
    }
  }

  std::uint64_t sw_presented_frames = 0;
  std::uint32_t sw_w = 0, sw_h = 0;
  std::uint64_t sw_non_black = 0, sw_total = 0;
  bool sw_active = false;
  bool sw_readback_ok = false;
  if (shell != nullptr) {
    if (auto* sw = dynamic_cast<SoftwareSurface*>(shell->active_surface())) {
      sw_active = true;
      sw_presented_frames = sw->presented_frames();
      auto rb = sw->read_back_last_present(&sw_w, &sw_h);
      if (rb.status.ok() && rb.value.has_value()) {
        sw_readback_ok = true;
        sw_total = static_cast<std::uint64_t>(sw_w) * sw_h;
        const auto& px = *rb.value;
        for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
          if (px[i] != 0 || px[i + 1] != 0 || px[i + 2] != 0) ++sw_non_black;
        }
      }
    }
  }

  std::ostringstream oss;
  oss << "{"
      << "\"window_open\":" << (state.window_opened ? "true" : "false") << ","
      << "\"window_visible\":" << ((window != nil && [window isVisible]) ? "true" : "false") << ","
      << "\"window_backing_scale\":" << backing_scale << ","
      << "\"display_link_attached\":" << (state.display_link != nil ? "true" : "false") << ","
      << "\"cv_display_link_attached\":" << (state.cv_display_link != nullptr ? "true" : "false") << ","
      << "\"ticks\":" << state.ticks << ","
      << "\"step_failures\":" << state.step_failures << ","
      << "\"last_step_error\":\"" << escape_json(state.last_step_error) << "\","
      << "\"shell_presented_frames\":" << (shell != nullptr ? shell->presented_frames() : 0ull) << ","
      << "\"shell_draw_size\":[" << shell_draw_w << "," << shell_draw_h << "],"
      << "\"surface_metrics_size\":[" << surf_metrics_w << "," << surf_metrics_h << "],"
      << "\"active_backend\":\"" << to_string(active_render_backend()) << "\","
      << "\"render_backend_summary\":\"" << escape_json(render_backend_summary()) << "\","
      << "\"content_view_class\":\"" << escape_json(view_class) << "\","
      << "\"state_view_matches_content_view\":" << (view_matches ? "true" : "false") << ","
      << "\"wants_layer\":" << (wants_layer ? "true" : "false") << ","
      << "\"view_needs_display\":" << (view_needs_display ? "true" : "false") << ","
      << "\"view_bounds\":[" << view_w << "," << view_h << "],"
      << "\"layer_class\":\"" << escape_json(layer_class) << "\","
      << "\"layer_bounds\":[" << layer_w << "," << layer_h << "],"
      << "\"layer_contents_scale\":" << layer_scale << ","
      << "\"layer_opaque\":" << (layer_opaque ? "true" : "false") << ","
      << "\"layer_needs_display\":" << (layer_needs_display ? "true" : "false") << ","
      << "\"layer_has_contents\":" << (layer_has_contents ? "true" : "false") << ","
      << "\"layer_contents_is_cgimage\":" << (layer_contents_is_cgimage ? "true" : "false") << ","
      << "\"layer_cgimage_size\":[" << cg_w << "," << cg_h << "],"
      << "\"layer_cgimage_non_black\":" << cg_non_black << ","
      << "\"layer_cgimage_total\":" << cg_total << ","
      << "\"layer_render_size\":[" << render_w << "," << render_h << "],"
      << "\"layer_render_non_black\":" << render_non_black << ","
      << "\"layer_render_total\":" << render_total << ","
      << "\"software_surface_active\":" << (sw_active ? "true" : "false") << ","
      << "\"software_surface_readback_ok\":" << (sw_readback_ok ? "true" : "false") << ","
      << "\"software_surface_presented_frames\":" << sw_presented_frames << ","
      << "\"software_surface_size\":[" << sw_w << "," << sw_h << "],"
      << "\"software_surface_non_black\":" << sw_non_black << ","
      << "\"software_surface_total\":" << sw_total
      << "}";
  return oss.str();
}

bool MacMainHost::sound_streaming() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr && shell->sound_streaming();
}

SoundMetrics MacMainHost::sound_metrics() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->sound_metrics() : SoundMetrics{};
}

std::string MacMainHost::sound_summary() const {
  MacShell* shell = impl_->state.shell.get();
  return shell != nullptr ? shell->sound_summary() : std::string("wired=false streaming=false muted=false");
}

double MacMainHost::display_refresh_hz() const {
  NSScreen* screen = impl_->state.window != nil ? impl_->state.window.screen : [NSScreen mainScreen];
  if (screen == nil) screen = [NSScreen mainScreen];
  if (screen != nil) {
    if (@available(macOS 12.0, *)) {
      const NSInteger max_fps = [screen maximumFramesPerSecond];
      if (max_fps > 0) return static_cast<double>(max_fps);
    }
  }
  return 0.0;
}

bool MacMainHost::push_control_message(const std::string& topic,
                                        const std::string& payload) {
  MacShell* shell = impl_->state.shell.get();
  if (shell == nullptr) return false;
  MacMessageQueue* inbox = shell->inbox();
  if (inbox == nullptr) return false;
  MacControlMessage message;
  message.topic = topic;
  message.payload = payload;
  return inbox->push(std::move(message));
}

MacShell* MacMainHost::shell() const { return impl_->state.shell.get(); }

MacEventRouter* MacMainHost::events() const { return impl_->router.get(); }

WsObject* MacMainHost::event_root() const { return impl_->event_root.get(); }

std::uint64_t MacMainHost::resize_events() const { return impl_->state.resize_events; }

std::uint64_t MacMainHost::live_resize_saves() const { return impl_->state.live_resize_saves; }

std::uint64_t MacMainHost::move_saves() const { return impl_->state.move_saves; }

std::uint64_t MacMainHost::exit_saves() const { return impl_->state.exit_saves; }

Status MacMainHost::handle_window_resize(std::uint32_t width_pt, std::uint32_t height_pt,
                                         std::uint32_t backing_scale) {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized()) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  ++state.resize_events;
  const Status resized = state.shell->resize_window_points(width_pt, height_pt, backing_scale);
  if (!resized.ok()) return resized;

  // TEM-0194: the size of the window is recorded only when the window is
  // neither in the fullscreen nor in the middle of the native transition:
  // the transition resizes the window to the screen of the display, and that
  // size is not the size of the windowed mode.
  if (!mac_window_is_fullscreen(&state) && !state.fullscreen_transition) {
    std::int32_t x_pt = 0;
    std::int32_t y_pt = 0;
    const bool has_origin = window_origin_points(&x_pt, &y_pt);
    state.shell->record_window_geometry(width_pt, height_pt, has_origin, x_pt, y_pt);
  }

  // Cancel stale captures on resize/orientation change (TEM-0033 §5.9 / M4 §4).
  if (impl_->router) {
    (void)impl_->router->cancel();
  }
  const std::uint32_t pixel_width = width_pt * backing_scale;
  const std::uint32_t pixel_height = height_pt * backing_scale;
  if (impl_->event_root) {
    const neo::Rect viewport{0, 0, static_cast<std::int32_t>(pixel_width),
                             static_cast<std::int32_t>(pixel_height)};
    impl_->event_root->set_bounds(viewport);
    if (WsObject* icons_obj = impl_->event_root->child("icons_wallpaper")) {
      icons_obj->set_bounds(viewport);
    }
    if (WsObject* menu_obj = impl_->event_root->child("menu")) {
      menu_obj->set_bounds(viewport);
    }
    if (WsObject* picker_obj = impl_->event_root->child("media_picker")) {
      picker_obj->set_bounds(viewport);
    }
    (void)sync_board_events();
  }
  if (state.view != nil) {
    if (ISurfacePort* surface = state.shell->active_surface()) {
      (void)attach_mac_present_view(*surface, state.view);
    }
  }
  return Status{};
}

Status MacMainHost::sync_vm_keyboard_events() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized() || !impl_->event_root) {
    return {Status::InvalidArgument, "the host is not initialized"};
  }
  auto handler = std::make_shared<MacVmKeyHandler>(state.shell.get());
  impl_->event_root->set_handler(handler.get());
  impl_->event_root->own_handler(handler);
  impl_->event_root->set_interactive(true);
  impl_->event_root->set_key_enabled(true);
  return Status{};
}

Status MacMainHost::sync_board_events() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized() || !impl_->event_root) {
    return {Status::InvalidArgument, "the host is not initialized"};
  }
  MacBoardViewLayer* board_view = state.shell->board_view();
  if (board_view == nullptr || !board_view->ready()) return Status{};

  std::uint32_t w = state.shell->window_width();
  std::uint32_t h = state.shell->window_height();
  (void)state.shell->screen().draw_size(&w, &h);
  if (!board_view->has_transform() && w > 0 && h > 0) {
    SurfaceMetrics metrics{};
    metrics.width_px = w;
    metrics.height_px = h;
    metrics.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(w),
                                static_cast<std::int32_t>(h)};
    metrics.orientation = Orientation::Portrait;
    (void)board_view->update_transform(metrics, metrics.safe_rect_px);
  }
  if (impl_->board_event_source == board_view &&
      impl_->board_event_generation == board_view->transform_generation() &&
      impl_->event_root->child("board") != nullptr) return Status{};
  // A capture points into the old tree. Cancel it before replacing controls.
  if (impl_->event_root->child("board") != nullptr && impl_->router)
    (void)impl_->router->cancel();
  std::unique_ptr<WsObject> board_obj = board_view->build_ws_object(nullptr);
  if (!board_obj) return Status{};
  impl_->event_root->replace_child("board", std::move(board_obj));
  impl_->board_event_source = board_view;
  impl_->board_event_generation = board_view->transform_generation();
  return Status{};
}

Status MacMainHost::sync_icons_wallpaper_events() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized() || !impl_->event_root) {
    return {Status::InvalidArgument, "the host is not initialized"};
  }
  MacIconsWallpaperLayer* layer = state.shell->icons_wallpaper();
  if (layer == nullptr) return Status{};

  std::uint32_t w = state.shell->window_width();
  std::uint32_t h = state.shell->window_height();
  (void)state.shell->screen().draw_size(&w, &h);
  const neo::Rect bounds{0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
  impl_->event_root->set_bounds(bounds);

  if (WsObject* existing = impl_->event_root->child("icons_wallpaper")) {
    existing->set_bounds(bounds);
    existing->set_handler(layer);
    existing->set_interactive(true);
    return Status{};
  }
  auto obj = std::unique_ptr<WsObject>(new WsObject("icons_wallpaper", bounds, layer));
  obj->set_interactive(true);
  impl_->event_root->add_child(std::move(obj));
  return Status{};
}

Status MacMainHost::sync_menu_events() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized() || !impl_->event_root) {
    return {Status::InvalidArgument, "the host is not initialized"};
  }
  neo::mac::MacMenuController* menu = state.shell->menu();
  if (menu == nullptr) return Status{};

  std::uint32_t w = state.shell->window_width();
  std::uint32_t h = state.shell->window_height();
  (void)state.shell->screen().draw_size(&w, &h);
  const neo::Rect viewport{0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
  impl_->event_root->set_bounds(viewport);

  if (WsObject* existing = impl_->event_root->child("menu")) {
    existing->set_bounds(viewport);
    existing->set_interactive(true);
    existing->set_key_enabled(true);
    existing->set_focusable(true);
    return Status{};
  }
  auto handler = std::make_shared<MacMenuHandler>(menu, state.shell.get());
  auto object = std::unique_ptr<neo::mac::WsObject>(
      new neo::mac::WsObject("menu", viewport, handler.get()));
  object->set_interactive(true);
  object->set_key_enabled(true);
  object->set_focusable(true);
  object->own_handler(handler);
  impl_->event_root->add_child(std::move(object));
  return Status{};
}

Status MacMainHost::sync_media_events() {
  MacHostState& state = impl_->state;
  if (state.shell == nullptr || !state.shell->initialized() || !impl_->event_root) {
    return {Status::InvalidArgument, "the host is not initialized"};
  }
  MacMediaController* media = state.shell->media();
  if (media == nullptr) return Status{};

  std::uint32_t w = state.shell->window_width();
  std::uint32_t h = state.shell->window_height();
  (void)state.shell->screen().draw_size(&w, &h);
  const neo::Rect bounds{0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
  impl_->event_root->set_bounds(bounds);
  media->set_viewport(bounds);

  if (WsObject* existing = impl_->event_root->child("media_picker")) {
    existing->set_bounds(bounds);
    existing->set_handler(media);
    existing->set_interactive(true);
    existing->set_key_enabled(true);
    existing->set_focusable(true);
    return Status{};
  }
  auto obj = std::unique_ptr<WsObject>(new WsObject("media_picker", bounds, media));
  obj->set_interactive(true);
  obj->set_key_enabled(true);
  obj->set_focusable(true);
  impl_->event_root->add_child(std::move(obj));
  return Status{};
}

} // namespace neo::mac

#if !defined(NEO_MAC_MAIN_NO_ENTRY)
namespace {

// The path of the running executable (the restart after the home folder
// was chosen, TEM-0241).
std::string mac_main_executable_path() {
  char buffer[1024];
  std::uint32_t size = sizeof(buffer);
  if (_NSGetExecutablePath(buffer, &size) != 0) return std::string();
  return std::string(buffer);
}

}  // namespace

// The entry point of the Mac version.
//
// The entry point only wires the modules of the port together: it reads the
// options, runs the initialization path of the shell, opens the window and
// starts the display synchronization. The frames are produced by the display
// synchronization, not here.
int main(int argc, char** argv) {
  neo::mac::MacShellOptions options;
  std::string error;
  std::vector<const char*> shell_argv;
  bool headless_mailbox = false;
  shell_argv.reserve(static_cast<std::size_t>(argc));
  shell_argv.push_back(argv[0]);
  for (int i = 1; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--headless") {
      headless_mailbox = true;
      continue;
    }
    if (arg == "--mailbox-dir") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "mac_main: --mailbox-dir requires a path\n");
        return 2;
      }
      options.mailbox_dir = argv[i];
      continue;
    }
    if (arg == "--speed") {
      if (++i >= argc || (std::string(argv[i]) != "1x" && std::string(argv[i]) != "no-wait")) {
        std::fprintf(stderr, "mac_main: --speed requires 1x or no-wait\n"); return 2;
      }
      options.speed_mode = argv[i];
      continue;
    }
    if (arg == "--drive-mode") {
      if (++i >= argc || (std::string(argv[i]) != "frame-step" && std::string(argv[i]) != "free-run")) {
        std::fprintf(stderr, "mac_main: --drive-mode requires frame-step or free-run\n"); return 2;
      }
      options.drive_mode = argv[i];
      continue;
    }
    if (arg == "--dialog-threshold") {
      if (++i >= argc || argv[i][0] < '0' || argv[i][0] > '3' || argv[i][1] != '\0') {
        std::fprintf(stderr, "mac_main: --dialog-threshold requires 0, 1, 2, or 3\n");
        return 2;
      }
      options.dialog_threshold_headless_overridden = true;
      options.dialog_threshold_headless_override = static_cast<std::uint32_t>(argv[i][0] - '0');
      continue;
    }
    shell_argv.push_back(argv[i]);
  }
  const neo::Status parsed = neo::mac::parse_mac_shell_options(
      static_cast<int>(shell_argv.size()), shell_argv.data(), &options, &error);
  if (!parsed.ok()) {
    std::fprintf(stderr, "mac_main: %s\n", error.c_str());
    return 2;
  }
  if ((!options.speed_mode.empty() || !options.drive_mode.empty()) && options.mailbox_dir.empty()) {
    std::fprintf(stderr, "mac_main: --speed and --drive-mode require --mailbox-dir\n"); return 2;
  }
  if (options.dialog_threshold_headless_overridden && options.mailbox_dir.empty()) {
    std::fprintf(stderr, "mac_main: --dialog-threshold requires --mailbox-dir\n"); return 2;
  }
  if (headless_mailbox && options.mailbox_dir.empty()) {
    std::fprintf(stderr, "mac_main: --headless requires --mailbox-dir\n"); return 2;
  }
  // Home folder resolution (TEM-0155, TEM-0241). The launcher passes
  // --home-ini; when the ini records a home that still exists it
  // is used as-is, otherwise the first-run wizard asks. The wizard is the
  // app's own GUI now: it is drawn into the overlay of the canvas by the
  // shell and it is driven by the keys and the pointer of the host. Until a
  // home is chosen nothing else starts (the screen stays dark); cancelling
  // the wizard quits.
  std::string resolved_home;
  std::string resolved_machine;
  if (!options.home_ini_path.empty()) {
    std::string machine = options.machine;
    if (machine.empty()) {
      const std::string& ini = options.home_ini_path;
      const std::size_t slash = ini.find_last_of('/');
      std::string leaf = slash == std::string::npos ? ini : ini.substr(slash + 1);
      if (leaf.size() > 4 && leaf.substr(leaf.size() - 4) == ".ini") {
        leaf = leaf.substr(0, leaf.size() - 4);
      }
      machine = leaf;
    }
    const std::string user_home = neo::mac::mac_user_home_directory();
    options.user_home = user_home;
    std::string home;
    if (!neo::mac::mac_home_resolve(options.home_ini_path, &home)) {
      // The verification seam of the wizard (the headless path): the choice
      // of the seam is applied here, before the VM is created, so the machine
      // starts with the home the seam names.  Without the seam the wizard
      // opens in the GUI overlay of the shell.
      const char* scripted_env = std::getenv("NEO_CSCP_HOME_CHOICE");
      const std::string scripted = scripted_env != nullptr ? scripted_env : "";
      if (scripted == "cancel") {
        std::fprintf(stderr,
                     "mac_main: no home folder was chosen: the wizard was cancelled\n");
        return 0;
      }
      bool applied = false;
      if (scripted == "documents") {
        home = neo::mac::mac_home_documents_default(user_home, machine);
        applied = true;
      } else if (scripted == "appsupport") {
        home = neo::mac::mac_home_appsupport_default(user_home, machine);
        applied = true;
      } else if (scripted.rfind("custom:", 0) == 0 && scripted.size() > 7) {
        home = scripted.substr(7);
        applied = true;
      } else if (!scripted.empty()) {
        std::fprintf(stderr, "mac_main: unknown NEO_CSCP_HOME_CHOICE: %s\n",
                     scripted.c_str());
        return 0;
      }
      if (applied) {
        std::string error;
        if (!neo::mac::mac_home_ensure_tree(home, &error) ||
            !neo::mac::mac_home_write_recorded(options.home_ini_path, home,
                                               &error)) {
          std::fprintf(stderr,
                       "mac_main: the home folder could not be prepared: %s\n",
                       error.c_str());
          return 0;
        }
      } else {
        // The wizard is pending: the shell opens it in its GUI overlay. The
        // provisional home keeps the machine alive while the wizard is open.
        home = neo::mac::mac_home_documents_default(user_home, machine);
      }
    } else {
      // TEM-0250: the home carries one folder per media kind (DISK / HDD /
      // CD / QD / TAPE / CART / BUBBLE / BIN); the picker of a kind opens on
      // the folder of its kind.  The tree of a home that was created by an
      // older version is completed here (only the folders that are missing
      // are created).  A failure is not fatal: the picker of a kind falls
      // back to the home itself.
      std::string error;
      if (!neo::mac::mac_home_ensure_tree(home, &error)) {
        std::fprintf(stderr,
                     "mac_main: the home tree could not be completed: %s\n",
                     error.c_str());
      }
    }
    setenv("NEO_CSCP_X1_ROM_HOME", home.c_str(), 1);
    resolved_home = home;
    resolved_machine = machine;
  }
  // The missing-assets check (TEM-0173, TEM-0240, TEM-0241) runs in the
  // shell now: the guidance for the missing ROM/FONT files is drawn by the
  // wizard of the app's own GUI, not by a native alert.  The compatible
  // ROM/FONT download is not offered any more.
  auto host = neo::mac::MacMainHost::create(options, &error);
  if (!host.status.ok() || !host.value.has_value()) {
    std::fprintf(stderr, "mac_main: the host could not be created: %s\n",
                 host.status.detail.c_str());
    return 1;
  }
  // TEM-0241: the context of the home folder wizard of the app's own GUI.
  if (neo::mac::MacShell* shell = (*host.value)->shell()) {
    neo::mac::MacShell::HomeWizardContext context;
    context.ini_path = options.home_ini_path;
    context.machine = resolved_machine;
    context.user_home = options.user_home;
    shell->set_home_wizard_context(context);
    shell->set_home_open_folder_handler([](const std::string& path) {
      neo::mac::mac_open_folder_in_finder(path);
    });
    // The machine starts with the chosen home: the application starts again
    // after the wizard is done (the headless path keeps running instead).
    neo::mac::MacMainHost* restart_host = (*host.value).get();
    const std::string executable = mac_main_executable_path();
    shell->set_home_restart_handler([restart_host, executable, argv]() {
      if (const char* restarted = std::getenv("NEO_CSCP_HOME_RESTARTED");
          restarted != nullptr && restarted[0] != '\0') {
        return;
      }
      if (!restart_host->window_opened()) return;
      if (executable.empty()) return;
      setenv("NEO_CSCP_HOME_RESTARTED", "1", 1);
      execv(executable.c_str(), argv);
      std::fprintf(stderr,
                   "mac_main: the application could not start again: %s\n",
                   executable.c_str());
    });
  }
  const neo::Status initialized = (*host.value)->initialize();
  if (!initialized.ok()) {
    std::fprintf(stderr, "mac_main: the initialization path failed: %s\n",
                 initialized.detail.c_str());
    return 1;
  }
  if (!options.mailbox_dir.empty()) {
    (*host.value)->shell()->set_speed_mode(options.speed_mode == "1x" ? neo::mac::MacSpeedMode::RealTime
                                                                        : neo::mac::MacSpeedMode::FullSpeed);
    (*host.value)->shell()->set_drive_mode(options.drive_mode == "frame-step" ? neo::mac::MacDriveMode::FrameStep
                                                                                 : neo::mac::MacDriveMode::FreeRun);
  }
  if (headless_mailbox) {
    const neo::Status ran = (*host.value)->run_mailbox_until_quit();
    if (!ran.ok()) std::fprintf(stderr, "mac_main: mailbox run failed: %s\n", ran.detail.c_str());
    return ran.ok() ? 0 : 1;
  }
  std::printf("mac_main: render_backend %s\n",
              (*host.value)->render_backend_summary().c_str());
  std::printf("mac_main: sound %s\n",
              (*host.value)->sound_summary().c_str());
  std::fflush(stdout);
  const neo::Status opened = (*host.value)->open_window();
  if (!opened.ok()) {
    std::fprintf(stderr, "mac_main: the window could not be opened: %s\n",
                 opened.detail.c_str());
    return 1;
  }
  const neo::Status sync = (*host.value)->start_display_sync();
  if (!sync.ok()) {
    std::fprintf(stderr, "mac_main: the display synchronization failed: %s\n",
                 sync.detail.c_str());
    return 1;
  }
  // TEM-0352 opt-in real-window transport probe, using the production media
  // manager, live VM port, frame loop, and presented-window capture path.
  if (const char* tape = std::getenv("NEOCSCP_WINDOW_PROBE_TAPE_PATH"); tape && *tape) {
    auto* shell = (*host.value)->shell();
    auto* media = shell ? shell->media() : nullptr;
    if (!media) return 1;
    const auto opened = media->open_media(neo::media::MediaKind::Tape, 0, tape);
    if (!opened.ok()) { std::fprintf(stderr,"tape probe open: %s\n",opened.detail.c_str()); return 1; }
    const auto transport = media->push_tape_transport(neo::mac::MacTapeTransport::FastForward, 0);
    if (!transport.ok()) return 1;
    const auto started = std::chrono::steady_clock::now();
    (void)(*host.value)->pump_events([&]() {
      const auto progress=media->tape_progress();
      return (progress.visible && progress.percent >= 10) ||
          std::chrono::steady_clock::now()-started > std::chrono::seconds(15);
    });
    const auto progress=media->tape_progress();
    shell->update_media_progress();
    std::printf("tape probe: visible=%d percent=%u window_visible=%d\n",
                progress.visible,progress.percent,(*host.value)->window_visible());
    std::fflush(stdout);
    if (!progress.visible || progress.percent == 0) return 1;
  }
  if (const char* capture_env = std::getenv("NEOCSCP_CAPTURE_PRESENTED_PNG");
      capture_env != nullptr && capture_env[0] != '\0') {
    const std::string capture_path(capture_env);
    const char* quit_env = std::getenv("NEOCSCP_CAPTURE_QUIT");
    const bool quit_after = (quit_env != nullptr && std::string(quit_env) == "1");
    neo::mac::MacMainHost* raw_host = (*host.value).get();
    neo::mac::MacShell* raw_shell = raw_host->shell();
    const auto started = std::chrono::steady_clock::now();
    (void)raw_host->pump_events([raw_host, raw_shell, started]() {
      if (raw_host->quit_requested()) return true;
      if (raw_shell != nullptr && raw_shell->presented_frames() >= 1u &&
          raw_shell->step_count() >= 10u && raw_host->window_visible()) {
        return true;
      }
      return std::chrono::steady_clock::now() - started >= std::chrono::seconds(8);
    });
    if (raw_shell != nullptr) {
      const neo::Status cap = raw_shell->capture_presented_window_png(capture_path);
      const neo::mac::MacBoardViewLayer* bv = raw_shell->board_view();
      const neo::Rect vp = (bv != nullptr && bv->has_transform())
                               ? bv->transform().viewport
                               : raw_shell->last_vm_screen_rect();
      std::printf(
          "mac_main: presented_window_capture status=%s path=%s presented_frames=%llu "
          "window_visible=%s board_ready=%s board_variant=%s board_source=%s "
          "board_viewport=%d,%d,%d,%d\n",
          cap.ok() ? "ok" : cap.detail.c_str(),
          capture_path.c_str(),
          static_cast<unsigned long long>(raw_shell->presented_frames()),
          raw_host->window_visible() ? "true" : "false",
          (bv != nullptr && bv->ready()) ? "true" : "false",
          (bv != nullptr) ? bv->variant().c_str() : "",
          (bv != nullptr) ? bv->paths().source.c_str() : "",
          vp.x, vp.y, vp.width, vp.height);
      std::fflush(stdout);
      if (!cap.ok()) return 1;
    }
    if (quit_after) {
      raw_host->request_quit();
      return 0;
    }
  }
  if (const char* board_probe = std::getenv("NEOCSCP_WINDOW_PROBE_BOARD_DIR");
      board_probe != nullptr && board_probe[0] != '\0') {
    const auto result = neo::mac::capture_board_window_probe(**host.value, board_probe);
    std::fprintf(stdout, "Board window probe: %s\n",
                 result.ok() ? "PASS" : result.detail.c_str());
    (*host.value)->request_quit();
    return result.ok() ? 0 : 1;
  }
  if (const char* probe_env = std::getenv("NEOCSCP_WINDOW_PROBE_JSON");
      probe_env != nullptr && probe_env[0] != '\0') {
    const std::string probe_path(probe_env);
    const char* switch_env = std::getenv("NEOCSCP_WINDOW_PROBE_SWITCH_TO");
    const std::string switch_to = (switch_env != nullptr) ? std::string(switch_env) : std::string();
    const char* quit_env = std::getenv("NEOCSCP_WINDOW_PROBE_QUIT");
    const bool quit_after = (quit_env != nullptr && std::string(quit_env) == "1");
    neo::mac::MacMainHost* raw_host = (*host.value).get();
    neo::mac::MacShell* raw_shell = raw_host->shell();

    const auto initial_start = std::chrono::steady_clock::now();
    (void)raw_host->pump_events([raw_host, raw_shell, initial_start]() {
      if (raw_host->quit_requested()) return true;
      if (raw_host->display_sync_ticks() >= 20u && raw_shell != nullptr &&
          raw_shell->presented_frames() >= 3u) {
        return true;
      }
      return std::chrono::steady_clock::now() - initial_start >= std::chrono::seconds(3);
    });
    const std::string initial_json = raw_host->probe_window_content_json();

    // Read successive presentations of one VM frame, without advancing
    // emulation between menu commands (avoid boot animation differences).
    if (const char* dir = std::getenv("NEOCSCP_WINDOW_PROBE_FILTER_DIR"); dir && *dir) {
      if (!raw_shell || !raw_host->window_visible() || !raw_shell->menu()) return 1;
      auto capture = [&](const char* item, const char* name) {
        const std::string command = std::string("ID_FILTER_") + item;
        if (!raw_shell->invoke_menu_command(command).ok() ||
            !raw_shell->screen().draw_screen_if_dirty().ok()) return false;
        const auto& screen = raw_shell->screen();
        const auto rect = raw_shell->last_vm_screen_rect();
        std::printf("filter %s backend=%s effect=%s sampling=%s shader=%d rect=%d,%d,%d,%d\n",
                    name, raw_shell->draw_method_active().c_str(),
                    screen.effective_filters().effective.effect.c_str(),
                    raw_shell->display_filter_effective_name().c_str(),
                    screen.backend_capabilities().shader_effects,
                    rect.x, rect.y, rect.width, rect.height);
        return raw_shell->capture_presented_window_png(
            std::string(dir) + "/" + name + ".png").ok();
      };
      if (!capture("NONE", "none") || !capture("BLUR", "blur") ||
          !capture("RGB", "rgb") || !capture("GREEN", "green") ||
          !capture("NONE", "reset") || !capture("DOT", "dot") ||
          !capture("DOT", "restored") || !capture("SUPERIMPOSE", "key") ||
          !capture("SUPERIMPOSE", "half") || !capture("SUPERIMPOSE", "off")) return 1;
    }

    // TEM-0364: opt-in real-window probe, with local canvas input only.
    if (const char* dir = std::getenv("NEOCSCP_WINDOW_PROBE_FONT_DIR");
        dir != nullptr && dir[0] != '\0') {
      using namespace neo::mac;
      if (!raw_shell || !raw_host->window_visible() || !raw_shell->menu()) return 1;
      auto* menu = raw_shell->menu();
      const std::string before = raw_shell->config().menu_font_path;
      const auto before_height = menu->atlas().height();
      const auto open = [&]() {
        const auto id = menu->node_id_for_command(kMacFontDialogCommand);
        menu->open_root();
        return !id.empty() && menu->activate_item(id) && raw_shell->font_dialog().is_open();
      };
      const auto frame = [&](const char* suffix) {
        const auto n = raw_shell->presented_frames();
        const auto start = std::chrono::steady_clock::now();
        (void)raw_host->pump_events([&]() {
          return raw_host->quit_requested() || raw_shell->presented_frames() > n ||
                 std::chrono::steady_clock::now() - start >= std::chrono::seconds(4);
        });
        return raw_host->window_visible() && raw_shell->presented_frames() > n &&
            raw_shell->capture_presented_window_png(std::string(dir) + "/" + suffix + ".png").ok();
      };
      const auto key = [&](std::uint32_t code) {
        MacHostKeyEvent e;
        e.native_code = code;
        return raw_shell->handle_input_dialog_key(e);
      };
      const auto& dialog = raw_shell->font_dialog();
      if (!open() || !frame("opened")) return 1;
      std::printf("font probe: initial %s atlas=1024x%u\n", before.c_str(), before_height);
      for (const auto& candidate : dialog.choices())
        std::printf("font probe: candidate %s\n", candidate.id.c_str());
      if (const char* want = std::getenv("NEOCSCP_WINDOW_PROBE_FONT_SELECT")) {
        int index = -1;
        for (int i = 0; i < dialog.count(); ++i)
          if (dialog.choices()[i].id == want) index = i;
        if (index < 0) return 1;
        const auto select = [&]() {
          for (int i = 0; i < dialog.count() && dialog.selected() != index; ++i)
            if (!key(dialog.selected() < index ? 125 : 126)) return false;
          return dialog.selected() == index;
        };
        if (!select() || !key(48) || dialog.focus() != dialog.count() ||
            !key(48) || dialog.focus() != index || !key(53) || dialog.is_open() ||
            raw_shell->config().menu_font_path != before || raw_shell->font_atlas_switches() != 0)
          return 1;
        std::printf("font probe: HTAB groups and cancel unchanged\n");
        if (!open() || !select()) return 1;
        const auto expected = dialog.choice()->path;
        std::uint32_t w = 0, h = 0;
        if (!raw_shell->screen().draw_size(&w, &h).ok()) return 1;
        const auto layout = dialog.layout({0, 0, static_cast<int>(w), static_cast<int>(h)});
        MacPointerEvent e;
        e.phase = MacPointerPhase::Down;
        e.buttons = 1;
        e.x = layout.buttons[0].x + layout.buttons[0].width / 2;
        e.y = layout.buttons[0].y + layout.buttons[0].height / 2;
        if (!raw_shell->handle_input_dialog_pointer(e)) return 1;
        const bool fail = std::getenv("NEOCSCP_WINDOW_PROBE_FONT_EXPECT_SAVE_FAILURE") != nullptr;
        if (fail) {
          if (!dialog.is_open() || !dialog.failed() || raw_shell->config().menu_font_path != before ||
              raw_shell->font_atlas_switches() != 0 || menu->atlas().height() != before_height ||
              !frame("save-error")) return 1;
          std::printf("font probe: save failure left UI open, config and atlas unchanged\n");
          if (!key(53)) return 1;
        } else {
          if (dialog.is_open() || raw_shell->config().menu_font_path != expected ||
              raw_shell->font_atlas_switches() != 1 || !frame("applied") ||
              !open() || !dialog.choice() || dialog.choice()->id != want ||
              !frame("reopened") || !key(53)) return 1;
          std::printf("font probe: applied %s atlas=1024x%u switches=1\n",
                      expected.c_str(), menu->atlas().height());
        }
      } else {
        if (const auto* choice = dialog.choice())
          std::printf("font probe: %s row %s\n",
                      choice->path == before ? "restored" : "suggested", choice->id.c_str());
        if (!key(53)) return 1;
      }
      std::fflush(stdout);
    }

    // The opt-in window probe can capture the production Volume canvas without
    // sending desktop-wide input or changing the ordinary GUI/mailbox modes.
    if (const char* volume_png = std::getenv("NEOCSCP_WINDOW_PROBE_VOLUME_PNG");
        volume_png != nullptr && volume_png[0] != '\0') {
      if (raw_shell == nullptr || !raw_host->window_visible()) return 1;
      const auto opened = raw_shell->invoke_menu_command("volume_dialog");
      if (!opened.ok()) {
        std::fprintf(stderr, "Volume window probe: %s\n", opened.detail.c_str());
        return 1;
      }
      const auto first_frame = raw_shell->presented_frames();
      const auto started = std::chrono::steady_clock::now();
      (void)raw_host->pump_events([&]() {
        return raw_host->quit_requested() || raw_shell->presented_frames() > first_frame ||
            std::chrono::steady_clock::now() - started >= std::chrono::seconds(5);
      });
      if (!raw_host->window_visible() || !raw_shell->volume_dialog_open() ||
          raw_shell->presented_frames() <= first_frame) {
        std::fprintf(stderr, "Volume window probe: visible=%d open=%d frames=%llu previous=%llu\n",
                     raw_host->window_visible(), raw_shell->volume_dialog_open(),
                     static_cast<unsigned long long>(raw_shell->presented_frames()),
                     static_cast<unsigned long long>(first_frame));
        return 1;
      }
      const auto captured = raw_shell->capture_presented_window_png(volume_png);
      if (!captured.ok()) {
        std::fprintf(stderr, "Volume window capture: %s\n", captured.detail.c_str());
        return 1;
      }
      std::printf("Volume window probe: visible, presented, %zu devices\n",
                  raw_shell->volume_dialog().names().size());
      std::fflush(stdout);
    }

    std::ostringstream report_oss;
    report_oss << "{\"initial\":" << initial_json;
    if (!switch_to.empty() && raw_shell != nullptr) {
      const neo::Status sw_st = raw_shell->set_draw_method(switch_to);
      const std::uint64_t ticks_at_switch = raw_host->display_sync_ticks();
      const std::uint64_t frames_at_switch = raw_shell->presented_frames();
      const auto switch_start = std::chrono::steady_clock::now();
      (void)raw_host->pump_events([raw_host, raw_shell, ticks_at_switch, frames_at_switch, switch_start]() {
        if (raw_host->quit_requested()) return true;
        if (raw_host->display_sync_ticks() >= ticks_at_switch + 20u &&
            raw_shell->presented_frames() >= frames_at_switch + 3u) {
          return true;
        }
        return std::chrono::steady_clock::now() - switch_start >= std::chrono::seconds(3);
      });
      const std::string after_json = raw_host->probe_window_content_json();
      std::string sw_detail;
      for (char c : sw_st.detail) {
        if (c == '"' || c == '\\') sw_detail.push_back('\\');
        if (static_cast<unsigned char>(c) >= 0x20) sw_detail.push_back(c);
      }
      report_oss << ",\"switch_to\":\"" << switch_to << "\""
                 << ",\"switch_ok\":" << (sw_st.ok() ? "true" : "false")
                 << ",\"switch_detail\":\"" << sw_detail << "\""
                 << ",\"ticks_at_switch\":" << ticks_at_switch
                 << ",\"frames_at_switch\":" << frames_at_switch
                 << ",\"after_switch\":" << after_json;
    }
    report_oss << "}\n";
    const std::string report_str = report_oss.str();
    if (probe_path == "-") {
      std::fputs(report_str.c_str(), stdout);
    } else {
      std::ofstream out(probe_path, std::ios::binary | std::ios::trunc);
      if (!out.is_open()) {
        std::fprintf(stderr, "mac_main: could not open probe output: %s\n", probe_path.c_str());
        return 1;
      }
      out.write(report_str.data(), static_cast<std::streamsize>(report_str.size()));
      out.close();
    }
    std::printf("mac_main: window_probe_written path=%s\n", probe_path.c_str());
    std::fflush(stdout);
    if (quit_after) {
      raw_host->request_quit();
      return 0;
    }
  }
  (*host.value)->run_until_quit();
  return 0;
}
#endif
