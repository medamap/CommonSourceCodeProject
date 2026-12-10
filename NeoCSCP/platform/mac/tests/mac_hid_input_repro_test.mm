// TEM-0325 S1: Automated HID input reproduction test.
//
// Feeds synthesized AppKit NSEvents (keyboard + pointer) directly into
// MacAppKitEventLayer::dispatch_native_event and the installed AppKit local
// event monitor path -> MacEventRouter -> handlers
// (MacControlController::inject_host_key / MacTapGestureRecognizer) and
// asserts VM sink delivery, tap count progression (1->2->3), and 3-tap
// kConfigMenu commit.

#import <Cocoa/Cocoa.h>

#include "mac_cp_control.hpp"
#include "mac_events.hpp"
#include "mac_events_appkit.hpp"
#include "mac_tap_gestures.hpp"
#include "osd_input.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

using neo::Status;
using neo::mac::IMacVmControl;
using neo::mac::MacAppKitEventLayer;
using neo::mac::MacControlController;
using neo::mac::MacControlOptions;
using neo::mac::MacEventRouter;
using neo::mac::MacHostKeyEvent;
using neo::mac::MacInput;
using neo::mac::MacPointerEvent;
using neo::mac::MacPointerPhase;
using neo::mac::MacTapAudioFeedback;
using neo::mac::MacTapGestureAction;
using neo::mac::MacTapGestureRecognizer;
using neo::mac::MacTapSoundEvent;
using neo::mac::WsObject;

struct RecordedKey {
  bool down = false;
  int code = -1;
  bool repeat = false;
};

class RecordingVmControl final : public IMacVmControl {
 public:
  Status vm_key_down(int code, bool repeat) override {
    events.push_back({true, code, repeat});
    if (code >= 0 && code < 256) pressed[static_cast<std::size_t>(code)] = true;
    return {};
  }
  Status vm_key_up(int code) override {
    events.push_back({false, code, false});
    if (code >= 0 && code < 256) pressed[static_cast<std::size_t>(code)] = false;
    return {};
  }
  Status vm_reset() override { return {}; }
  Status vm_special_reset() override { return {}; }
  bool vm_key_pressed(int code) const override {
    return code >= 0 && code < 256 && pressed[static_cast<std::size_t>(code)];
  }
  std::uint64_t vm_reset_count() const override { return 0; }

  std::vector<RecordedKey> events;
  bool pressed[256] = {};
};

// Mirrors toast_now_ms() in NeoCSCP/platform/mac/mac_shell.cpp
std::int64_t toast_now_ms() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

// Mirrors MacMenuHandler::event_time_ms() in NeoCSCP/platform/mac/mac_main.mm
std::uint64_t mirror_event_time_ms(const MacPointerEvent& event) {
  if (event.timestamp_ms != 0) return event.timestamp_ms;
  return static_cast<std::uint64_t>(toast_now_ms());
}

// Mirrors MacMenuHandler in mac_main.mm (closed-menu tap gesture path)
class MirrorMenuHandler final : public neo::mac::IWsObjectHandler {
 public:
  MirrorMenuHandler(MacTapGestureRecognizer* tap_gestures,
                    MacTapAudioFeedback* tap_audio)
      : tap_gestures_(tap_gestures), tap_audio_(tap_audio) {}

  bool pointer(const MacPointerEvent& event, const std::string&,
               const std::string&) override {
    ++pointer_calls;
    last_pointer = event;
    if (event.phase == MacPointerPhase::Up && tap_gestures_ != nullptr) {
      const std::int64_t t_ms = static_cast<std::int64_t>(mirror_event_time_ms(event));
      tap_timestamps.push_back(t_ms);
      tap_gestures_->tap(t_ms);
      if (tap_audio_ != nullptr) {
        tap_audio_->emit(MacTapGestureRecognizer::sound_of_tap());
      }
    }
    return false;
  }

  bool key(const MacHostKeyEvent&, const std::string&) override {
    ++key_calls;
    return false;
  }

  MacTapGestureRecognizer* tap_gestures_ = nullptr;
  MacTapAudioFeedback* tap_audio_ = nullptr;
  int pointer_calls = 0;
  int key_calls = 0;
  MacPointerEvent last_pointer{};
  std::vector<std::int64_t> tap_timestamps;
};

// Mirrors MacVmKeyHandler in mac_main.mm
class MirrorVmKeyHandler final : public neo::mac::IWsObjectHandler {
 public:
  explicit MirrorVmKeyHandler(MacControlController* control) : control_(control) {}

  bool key(const MacHostKeyEvent& event, const std::string&) override {
    ++key_calls;
    last_key = event;
    if (control_ == nullptr) return false;
    last_key_status = control_->inject_host_key(event);
    return last_key_status.ok();
  }

  MacControlController* control_ = nullptr;
  int key_calls = 0;
  MacHostKeyEvent last_key{};
  Status last_key_status{};
};

}  // namespace

int main() {
  @autoreleasepool {
    int failures = 0;

    // 0. Check default_profile diagnostics
    auto profile = MacInput::default_profile();
    std::printf("=== S1 CHECK 0: MacInput::default_profile diagnostics ===\n");
    std::printf("  profile diagnostics count = %zu\n", profile->diagnostics().size());

    // 1. Set up real NSWindow + NSView with backing pixel bounds (mirrors open_window)
    NSApplication* app = [NSApplication sharedApplication];
    const NSRect content_rect = NSMakeRect(0, 0, 640, 480);
    NSWindow* window = [[NSWindow alloc]
        initWithContentRect:content_rect
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    [window setReleasedWhenClosed:NO];
    NSView* view = [[NSView alloc] initWithFrame:content_rect];
    [window setContentView:view];

    const CGFloat scale = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
    const std::int32_t px_w = static_cast<std::int32_t>(std::llround(content_rect.size.width * scale));
    const std::int32_t px_h = static_cast<std::int32_t>(std::llround(content_rect.size.height * scale));
    const neo::Rect viewport{0, 0, px_w, px_h};
    std::printf("=== S1 SETUP: window=%dx%d pt, scale=%.1f, surface=%dx%d px ===\n",
                static_cast<int>(content_rect.size.width),
                static_cast<int>(content_rect.size.height),
                scale, px_w, px_h);

    RecordingVmControl vm_ctrl;
    MacControlOptions opts;
    auto created_ctrl = MacControlController::create(&vm_ctrl, nullptr, opts);
    if (!created_ctrl.status.ok() || !created_ctrl.value.has_value()) {
      std::fprintf(stderr, "FAIL: MacControlController::create failed: %s\n",
                   created_ctrl.status.detail.c_str());
      return 1;
    }
    auto control = std::move(*created_ctrl.value);

    MacTapGestureRecognizer tap_gestures;
    MacTapAudioFeedback tap_audio;
    MirrorVmKeyHandler vm_handler(control.get());
    MirrorMenuHandler menu_handler(&tap_gestures, &tap_audio);

    WsObject root("surface", viewport, &vm_handler);
    root.set_interactive(true);
    root.set_key_enabled(true);

    auto menu_obj = std::make_unique<WsObject>("menu", viewport, &menu_handler);
    menu_obj->set_interactive(true);
    menu_obj->set_key_enabled(true);
    menu_obj->set_focusable(true);
    root.add_child(std::move(menu_obj));

    MacEventRouter router;
    router.set_root(&root);

    auto created_layer = MacAppKitEventLayer::create(&router);
    if (!created_layer.status.ok() || !created_layer.value.has_value()) {
      std::fprintf(stderr, "FAIL: MacAppKitEventLayer::create failed\n");
      return 1;
    }
    auto layer = std::move(*created_layer.value);
    Status install_st = layer->install((__bridge void*)view);
    if (!install_st.ok()) {
      std::fprintf(stderr, "FAIL: MacAppKitEventLayer::install failed: %s\n",
                   install_st.detail.c_str());
      return 1;
    }

    const NSTimeInterval now_uptime = [[NSProcessInfo processInfo] systemUptime];

    // -----------------------------------------------------------------------
    // PART A1: Synthesized NSEvent keyboard -> dispatch_native_event -> VM sink
    // -----------------------------------------------------------------------
    std::printf("=== S1 PART A1: HID Keyboard via dispatch_native_event ===\n");
    struct KeyCase {
      unsigned short key_code;
      const char* chars;
      int expected_vk;
      const char* label;
    };
    const KeyCase cases[] = {
        {0x00, "a", 0x41, "VK_A"},
        {0x24, "\r", 0x0D, "VK_RETURN"},
        {0x31, " ", 0x20, "VK_SPACE"},
        {0x35, "\x1b", 0x1B, "VK_ESCAPE"},
    };
    for (const auto& tc : cases) {
      const std::size_t before = vm_ctrl.events.size();
      NSString* str = [NSString stringWithUTF8String:tc.chars];
      NSEvent* kd = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:str
                  charactersIgnoringModifiers:str
                                    isARepeat:NO
                                      keyCode:tc.key_code];
      NSEvent* ku = [NSEvent keyEventWithType:NSEventTypeKeyUp
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime + 0.03
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:str
                  charactersIgnoringModifiers:str
                                    isARepeat:NO
                                      keyCode:tc.key_code];
      Status st_d = layer->dispatch_native_event((__bridge void*)kd);
      Status st_u = layer->dispatch_native_event((__bridge void*)ku);
      const std::size_t got = vm_ctrl.events.size() - before;
      std::printf("  %s (native=0x%02X): dispatch=(%d,%d) status=(%d,'%s') vm_delta=%zu\n",
                  tc.label, tc.key_code, st_d.ok() ? 1 : 0, st_u.ok() ? 1 : 0,
                  static_cast<int>(vm_handler.last_key_status.code),
                  vm_handler.last_key_status.detail.c_str(), got);
      if (got != 2 || !vm_ctrl.events[before].down ||
          vm_ctrl.events[before].code != tc.expected_vk ||
          vm_ctrl.events[before + 1].down ||
          vm_ctrl.events[before + 1].code != tc.expected_vk) {
        std::fprintf(stderr, "FAIL[PART A1]: %s did not arrive cleanly at VM sink\n", tc.label);
        ++failures;
      }
    }

    // Also verify FlagsChanged (Left Shift 0x38 down + up) via dispatch_native_event
    {
      const std::size_t before = vm_ctrl.events.size();
      NSEvent* shift_down = [NSEvent keyEventWithType:NSEventTypeFlagsChanged
                                             location:NSMakePoint(100, 100)
                                        modifierFlags:(NSEventModifierFlagShift | 0x0002u)
                                            timestamp:now_uptime + 0.05
                                         windowNumber:window.windowNumber
                                              context:nil
                                           characters:@""
                          charactersIgnoringModifiers:@""
                                            isARepeat:NO
                                              keyCode:0x38];
      NSEvent* shift_up = [NSEvent keyEventWithType:NSEventTypeFlagsChanged
                                           location:NSMakePoint(100, 100)
                                      modifierFlags:0x100u
                                          timestamp:now_uptime + 0.08
                                       windowNumber:window.windowNumber
                                            context:nil
                                         characters:@""
                        charactersIgnoringModifiers:@""
                                          isARepeat:NO
                                            keyCode:0x38];
      (void)layer->dispatch_native_event((__bridge void*)shift_down);
      (void)layer->dispatch_native_event((__bridge void*)shift_up);
      const std::size_t got = vm_ctrl.events.size() - before;
      std::printf("  FlagsChanged LSHIFT (native=0x38): vm_delta=%zu (codes:", got);
      for (std::size_t i = before; i < vm_ctrl.events.size(); ++i) {
        std::printf(" %s:0x%02X", vm_ctrl.events[i].down ? "D" : "U", vm_ctrl.events[i].code);
      }
      std::printf(")\n");
      if (got < 2) {
        std::fprintf(stderr, "FAIL[PART A1-FlagsChanged]: LSHIFT did not reach VM sink\n");
        ++failures;
      }
    }

    // -----------------------------------------------------------------------
    // PART A2: Keyboard after pointer moves/drags outside canvas bounds
    //          (MacEventRouter::deliver_key uses candidates(pointer_.x, pointer_.y))
    // -----------------------------------------------------------------------
    std::printf("=== S1 PART A2: HID Keyboard after pointer leaves canvas bounds ===\n");
    {
      NSEvent* drag_out = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                             location:NSMakePoint(-10, 100)
                                        modifierFlags:0
                                            timestamp:now_uptime + 0.10
                                         windowNumber:window.windowNumber
                                              context:nil
                                          eventNumber:100
                                           clickCount:1
                                             pressure:0.0];
      (void)layer->dispatch_native_event((__bridge void*)drag_out);

      const std::size_t before = vm_ctrl.events.size();
      const int calls_before = vm_handler.key_calls;
      NSEvent* kd = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime + 0.12
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:@"a"
                  charactersIgnoringModifiers:@"a"
                                    isARepeat:NO
                                      keyCode:0x00];
      NSEvent* ku = [NSEvent keyEventWithType:NSEventTypeKeyUp
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime + 0.14
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:@"a"
                  charactersIgnoringModifiers:@"a"
                                    isARepeat:NO
                                      keyCode:0x00];
      (void)layer->dispatch_native_event((__bridge void*)kd);
      (void)layer->dispatch_native_event((__bridge void*)ku);
      const std::size_t got = vm_ctrl.events.size() - before;
      const int calls_delta = vm_handler.key_calls - calls_before;
      std::printf("  after pointer=(-20,760) outside [0..%d,0..%d]: key_calls_delta=%d vm_delta=%zu\n",
                  px_w, px_h, calls_delta, got);
      if (got != 2) {
        std::fprintf(stderr, "FAIL[PART A2]: key dropped when router pointer is outside bounds (key_calls_delta=%d, vm_delta=%zu)\n",
                     calls_delta, got);
        ++failures;
      }
      // Restore pointer inside canvas for subsequent tests
      NSEvent* back_in = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
                                            location:NSMakePoint(200, 200)
                                       modifierFlags:0
                                           timestamp:now_uptime + 0.15
                                        windowNumber:window.windowNumber
                                             context:nil
                                         eventNumber:101
                                          clickCount:0
                                            pressure:0.0];
      (void)layer->dispatch_native_event((__bridge void*)back_in);
    }

    // -----------------------------------------------------------------------
    // PART A3: AppKit local monitor check via [NSApplication sendEvent:]
    //          Test both normal key and key after chrome LeftMouseDown (stuck chrome_gesture)
    // -----------------------------------------------------------------------
    std::printf("=== S1 PART A3: AppKit local monitor via [NSApplication sendEvent:] ===\n");
    {
      const std::uint64_t native_before = layer->native_events();
      const std::size_t vm_before = vm_ctrl.events.size();
      NSEvent* kd = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime + 0.20
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:@"s"
                  charactersIgnoringModifiers:@"s"
                                    isARepeat:NO
                                      keyCode:0x01];  // kVK_ANSI_S -> VK_S (0x53)
      NSEvent* ku = [NSEvent keyEventWithType:NSEventTypeKeyUp
                                     location:NSMakePoint(100, 100)
                                modifierFlags:0x100
                                    timestamp:now_uptime + 0.22
                                 windowNumber:window.windowNumber
                                      context:nil
                                   characters:@"s"
                  charactersIgnoringModifiers:@"s"
                                    isARepeat:NO
                                      keyCode:0x01];
      [app sendEvent:kd];
      [app sendEvent:ku];
      const std::uint64_t norm_native = layer->native_events() - native_before;
      const std::size_t norm_vm = vm_ctrl.events.size() - vm_before;
      std::printf("  normal [app sendEvent] key S: native_events_delta=%llu vm_delta=%zu\n",
                  static_cast<unsigned long long>(norm_native), norm_vm);

      // Now simulate titlebar mouseDown (chrome point: y above contentView height 480)
      // without a matching mouseUp seen by monitor (AppKit window-drag loop behavior)
      NSEvent* chrome_down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                                location:NSMakePoint(200, 495)
                                           modifierFlags:0
                                               timestamp:now_uptime + 0.25
                                            windowNumber:window.windowNumber
                                                 context:nil
                                             eventNumber:102
                                              clickCount:1
                                                pressure:1.0];
      const bool is_chrome = layer->chrome_mouse_down((__bridge void*)chrome_down);
      [app sendEvent:chrome_down];

      const std::uint64_t native_after_chrome = layer->native_events();
      const std::size_t vm_after_chrome = vm_ctrl.events.size();
      NSEvent* kd2 = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                      location:NSMakePoint(100, 100)
                                 modifierFlags:0x100
                                     timestamp:now_uptime + 0.30
                                  windowNumber:window.windowNumber
                                       context:nil
                                    characters:@"d"
                   charactersIgnoringModifiers:@"d"
                                     isARepeat:NO
                                       keyCode:0x02];  // kVK_ANSI_D -> VK_D (0x44)
      NSEvent* ku2 = [NSEvent keyEventWithType:NSEventTypeKeyUp
                                      location:NSMakePoint(100, 100)
                                 modifierFlags:0x100
                                     timestamp:now_uptime + 0.32
                                  windowNumber:window.windowNumber
                                       context:nil
                                    characters:@"d"
                   charactersIgnoringModifiers:@"d"
                                     isARepeat:NO
                                       keyCode:0x02];
      [app sendEvent:kd2];
      [app sendEvent:ku2];
      const std::size_t vm_delta_chrome = vm_ctrl.events.size() - vm_after_chrome;
      std::printf("  after chrome_mouse_down (is_chrome=%d, no Up): key D native_delta=%llu vm_delta=%zu\n",
                  is_chrome ? 1 : 0,
                  static_cast<unsigned long long>(layer->native_events() - native_after_chrome),
                  vm_delta_chrome);
      if (norm_vm != 2) {
        std::fprintf(stderr, "FAIL[PART A3-normal]: [app sendEvent] key S did not reach VM sink (native_delta=%llu, vm_delta=%zu)\n",
                     static_cast<unsigned long long>(norm_native), norm_vm);
        ++failures;
      }
      if (vm_delta_chrome != 2) {
        std::fprintf(stderr, "FAIL[PART A3-chrome]: key dropped by stuck chrome_gesture in AppKit local monitor (vm_delta=%zu)\n",
                     vm_delta_chrome);
        ++failures;
      }
    }

    // -----------------------------------------------------------------------
    // PART B: Synthesized NSEvent pointer (3 taps) -> dispatch_native_event
    //         with real AppKit timestamp (systemUptime) + toast_now_ms() ticks
    // -----------------------------------------------------------------------
    std::printf("=== S1 PART B: HID Pointer 3-Tap via dispatch_native_event ===\n");
    const std::int64_t steady_t0 = toast_now_ms();
    const double uptime_t0 = [[NSProcessInfo processInfo] systemUptime];
    const std::int64_t uptime_ms_t0 = static_cast<std::int64_t>(uptime_t0 * 1000.0);
    std::printf("  clock check: toast_now_ms(steady_clock)=%lld ms, NSEvent.timestamp(systemUptime)=%lld ms, diff=%lld ms\n",
                static_cast<long long>(steady_t0),
                static_cast<long long>(uptime_ms_t0),
                static_cast<long long>(steady_t0 - uptime_ms_t0));

    int premature_commits = 0;
    for (int tap = 1; tap <= 3; ++tap) {
      const double t_sec = uptime_t0 + (tap - 1) * 0.100;
      NSEvent* md = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                       location:NSMakePoint(200, 200)
                                  modifierFlags:0
                                      timestamp:t_sec
                                   windowNumber:window.windowNumber
                                        context:nil
                                    eventNumber:tap * 2 - 1
                                     clickCount:tap
                                       pressure:1.0];
      NSEvent* mu = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
                                       location:NSMakePoint(200, 200)
                                  modifierFlags:0
                                      timestamp:t_sec + 0.020
                                   windowNumber:window.windowNumber
                                        context:nil
                                    eventNumber:tap * 2
                                     clickCount:tap
                                       pressure:0.0];
      (void)layer->dispatch_native_event((__bridge void*)md);
      (void)layer->dispatch_native_event((__bridge void*)mu);

      const int count_before_tick = tap_gestures.count();
      const std::int64_t frame_now = steady_t0 + (tap - 1) * 100 + 36;
      MacTapGestureAction act = MacTapGestureAction::kNone;
      int cnt = 0;
      const bool ticked_commit = tap_gestures.tick(frame_now, &act, &cnt);
      if (ticked_commit) ++premature_commits;
      std::printf("  tap %d: event_ts_ms=%lld frame_now_ms=%lld | count_before_tick=%d -> count_after_tick=%d | tick_sound=%llu | premature_commit=%d(cnt=%d)\n",
                  tap,
                  menu_handler.tap_timestamps.empty() ? 0LL : static_cast<long long>(menu_handler.tap_timestamps.back()),
                  static_cast<long long>(frame_now),
                  count_before_tick, tap_gestures.count(),
                  static_cast<unsigned long long>(tap_audio.tick_count()),
                  ticked_commit ? 1 : 0, cnt);
      if (tap_gestures.count() != tap) {
        std::fprintf(stderr, "FAIL[PART B]: after tap %d + frame tick, expected tap_count=%d, got %d (tick_sound=%llu)\n",
                     tap, tap, tap_gestures.count(),
                     static_cast<unsigned long long>(tap_audio.tick_count()));
        ++failures;
      }
    }

    const std::int64_t commit_now = steady_t0 + 200 + 600;
    MacTapGestureAction final_act = MacTapGestureAction::kNone;
    int final_cnt = 0;
    const bool final_committed = tap_gestures.tick(commit_now, &final_act, &final_cnt);
    std::printf("  after 600ms pause: committed=%d, action=%d (kConfigMenu=%d), count=%d, premature_commits=%d, total_tick_sounds=%llu\n",
                final_committed ? 1 : 0, static_cast<int>(final_act),
                static_cast<int>(MacTapGestureAction::kConfigMenu), final_cnt,
                premature_commits, static_cast<unsigned long long>(tap_audio.tick_count()));
    if (!final_committed || final_act != MacTapGestureAction::kConfigMenu || final_cnt != 3) {
      std::fprintf(stderr, "FAIL[PART B]: expected 3-tap kConfigMenu commit, got committed=%d act=%d cnt=%d\n",
                   final_committed ? 1 : 0, static_cast<int>(final_act), final_cnt);
      ++failures;
    } else {
      std::printf("  PASS[PART B]: 3-tap committed kConfigMenu\n");
    }

    layer->uninstall();
    [window close];
    std::printf("=== S1 SUMMARY: failures=%d ===\n", failures);
    return failures == 0 ? 0 : 1;
  }
}
