// The thin AppKit layer of the event handler.
//
// This file is the only place of the event wiring that talks to AppKit.  It
// translates the native events of the window into the neutral events of the
// software window system and hands them to the router.  The hit test, the
// capture and the consumption belong to the router (mac_events.cpp): the
// layer has no rules of its own.

#import <Cocoa/Cocoa.h>

#include "mac_events_appkit.hpp"

#include "mac_key_aggregate.hpp"

#include <chrono>
#include <cmath>
#include <utility>

namespace neo::mac {
namespace {

// The events the layer takes.  The window of the host uses no native
// control, so every event of the machine belongs to the software window
// system.
NSEventMask layer_mask() {
  return NSEventMaskLeftMouseDown | NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp |
         NSEventMaskRightMouseDown | NSEventMaskRightMouseDragged | NSEventMaskRightMouseUp |
         NSEventMaskOtherMouseDown | NSEventMaskOtherMouseDragged | NSEventMaskOtherMouseUp |
         NSEventMaskMouseMoved | NSEventMaskScrollWheel | NSEventMaskKeyDown |
         NSEventMaskKeyUp | NSEventMaskFlagsChanged;
}

// The buttons of the native event in the bit order of the core's mouse
// buffer (bit0 left, bit1 right, bit2 middle).
std::uint32_t core_buttons(NSUInteger pressed) {
  std::uint32_t buttons = 0;
  if ((pressed & 1u) != 0) buttons |= 1u << 0;
  if ((pressed & 2u) != 0) buttons |= 1u << 1;
  if ((pressed & 4u) != 0) buttons |= 1u << 2;
  return buttons;
}

// The scale of the view: the number of pixels of the surface per point of
// the window.
CGFloat view_scale(NSView* view) {
  if (view == nil) return 1.0;
  if (view.window != nil && view.window.backingScaleFactor > 0.0) {
    return view.window.backingScaleFactor;
  }
  if (view.bounds.size.width > 0.0) {
    const NSRect backing = [view convertRectToBacking:view.bounds];
    if (backing.size.width > 0.0) return backing.size.width / view.bounds.size.width;
  }
  return 1.0;
}

// The position of a native event in surface pixels.
//
// The surface of the render chain has its origin in the top left corner and
// its y axis grows downwards, the origin of the rectangles of the drawing
// objects.  The origin of AppKit is the bottom left corner, so the y axis is
// flipped here.
bool surface_point(NSView* view, NSEvent* event, std::int32_t* x, std::int32_t* y) {
  if (view == nil || event == nil || x == nullptr || y == nullptr) return false;
  const NSPoint local = [view convertPoint:[event locationInWindow] fromView:nil];
  const CGFloat scale = view_scale(view);
  const CGFloat pixels_x = local.x * scale;
  const CGFloat pixels_y = local.y * scale;
  const CGFloat pixels_height = view.bounds.size.height * scale;
  *x = static_cast<std::int32_t>(std::llround(pixels_x));
  *y = static_cast<std::int32_t>(std::llround(pixels_height - pixels_y));
  return true;
}

}  // namespace

struct MacAppKitEventLayer::Impl {
  MacEventRouter* router = nullptr;
  NSView* view = nil;
  id monitor = nil;
  std::uint64_t native_events = 0;
  std::uint64_t pointer_id = 1;
  // True while the pointer drives the window itself (the resize grip, the
  // move of the window) instead of the canvas of the emulator.
  bool chrome_gesture = false;
  // TEM-0194: the handler of the keys that belong to the host of the port.
  MacAppKitEventLayer::HostKeyHandler host_key_handler;
};

namespace {

// True when the point of the event belongs to the canvas of the emulator.
//
// The window of the host has two regions: the canvas (the content view, where
// the emulator draws and where the objects of the software window system
// live) and the chrome of the window (the title bar and the resize grip, the
// small triangle in the corner of the frame).  The hit test of the frame view
// of the window tells the two apart: the frame view claims the points of the
// chrome and the content view claims the points of the canvas.
//
// The events of the chrome must not be swallowed: AppKit needs the mouse down
// of the resize grip to start the resize of the window, and a monitor that
// consumes it stops the resize before it begins.
bool is_canvas_point(NSView* view, NSEvent* event) {
  if (view == nil || event == nil) return false;
  NSView* frame_view = view.superview;
  if (frame_view == nil) return false;
  const NSPoint in_window = [event locationInWindow];
  const NSPoint in_frame = [frame_view convertPoint:in_window fromView:nil];
  NSView* hit = [frame_view hitTest:in_frame];
  if (hit == nil) return false;
  for (NSView* ancestor = hit; ancestor != nil; ancestor = ancestor.superview) {
    if (ancestor == view) return true;
  }
  return false;
}

// Translates NSEvent.timestamp (NSProcessInfo.systemUptime seconds) onto the
// std::chrono::steady_clock millisecond timeline shared by toast_now_ms() and
// MacShell::update_tap_gestures() (TEM-0325).  Preserves exact inter-event
// spacing for real hardware events and systemUptime-based synthetic events.
std::uint64_t event_timestamp_to_steady_ms(NSTimeInterval event_ts_sec) {
  const auto now_steady = std::chrono::steady_clock::now().time_since_epoch();
  const std::int64_t now_steady_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now_steady).count();
  if (event_ts_sec <= 0.0) {
    return now_steady_ms > 0 ? static_cast<std::uint64_t>(now_steady_ms) : 0u;
  }
  const double uptime_sec = [[NSProcessInfo processInfo] systemUptime];
  const double delta_ms = (event_ts_sec - uptime_sec) * 1000.0;
  // Guard against synthetic non-uptime timestamps far from current uptime.
  if (std::abs(delta_ms) > 60000.0) {
    return now_steady_ms > 0 ? static_cast<std::uint64_t>(now_steady_ms) : 0u;
  }
  const std::int64_t mapped = now_steady_ms + static_cast<std::int64_t>(std::llround(delta_ms));
  return mapped > 0 ? static_cast<std::uint64_t>(mapped) : 0u;
}

// Translates one native event and hands it to the router.
Status dispatch_event(MacAppKitEventLayer::Impl* impl, NSEvent* event) {
  if (impl == nullptr || impl->router == nullptr || event == nil) {
    return {Status::InvalidArgument, "the event layer has no router or no event"};
  }
  ++impl->native_events;
  switch (event.type) {
    case NSEventTypeLeftMouseDown:
    case NSEventTypeLeftMouseDragged:
    case NSEventTypeLeftMouseUp:
    case NSEventTypeRightMouseDown:
    case NSEventTypeRightMouseDragged:
    case NSEventTypeRightMouseUp:
    case NSEventTypeOtherMouseDown:
    case NSEventTypeOtherMouseDragged:
    case NSEventTypeOtherMouseUp:
    case NSEventTypeMouseMoved: {
      MacPointerEvent pointer;
      pointer.pointer_id = impl->pointer_id;
      pointer.dx = static_cast<std::int32_t>(std::llround(event.deltaX));
      pointer.dy = static_cast<std::int32_t>(std::llround(event.deltaY));
      pointer.has_delta = true;
      pointer.buttons = core_buttons([NSEvent pressedMouseButtons]);
      if (event.timestamp > 0.0) {
        pointer.timestamp_ms = event_timestamp_to_steady_ms(event.timestamp);
      }
      if (event.type == NSEventTypeLeftMouseDown) {
        pointer.phase = MacPointerPhase::Down;
        pointer.buttons |= 1u << 0;
        if (event.clickCount > 0) {
          pointer.native_click_count = static_cast<std::uint64_t>(event.clickCount);
        }
      } else if (event.type == NSEventTypeLeftMouseUp) {
        pointer.phase = MacPointerPhase::Up;
        pointer.buttons &= ~(1u << 0);
      } else if (event.type == NSEventTypeRightMouseDown) {
        pointer.phase = MacPointerPhase::Move;
        pointer.buttons |= 1u << 1;
      } else if (event.type == NSEventTypeRightMouseUp) {
        pointer.phase = MacPointerPhase::Move;
        pointer.buttons &= ~(1u << 1);
      } else if (event.type == NSEventTypeOtherMouseDown) {
        pointer.phase = MacPointerPhase::Move;
        if (event.buttonNumber == 2) pointer.buttons |= 1u << 2;
      } else if (event.type == NSEventTypeOtherMouseUp) {
        pointer.phase = MacPointerPhase::Move;
        if (event.buttonNumber == 2) pointer.buttons &= ~(1u << 2);
      } else {
        pointer.phase = MacPointerPhase::Move;
      }
      if (!surface_point(impl->view, event, &pointer.x, &pointer.y)) {
        return {Status::InvalidArgument, "the position of the event is unknown"};
      }
      return impl->router->pointer(pointer);
    }
    case NSEventTypeScrollWheel: {
      const auto delta_x = static_cast<std::int32_t>(std::llround(event.scrollingDeltaX));
      const auto delta_y = static_cast<std::int32_t>(std::llround(event.scrollingDeltaY));
      return impl->router->wheel(delta_x, delta_y, event.hasPreciseScrollingDeltas);
    }
    case NSEventTypeFlagsChanged: {
      // A modifier key never produces keyDown/keyUp on macOS; its
      // change arrives here (TEM-0152). The phase is the state of the
      // device dependent flag bit of the key that changed.
      const std::uint32_t mask =
          neo::mac::modifier_device_mask(static_cast<std::uint32_t>(event.keyCode));
      if (mask == 0) return Status{};
      MacHostKeyEvent key;
      key.native_code = static_cast<std::uint32_t>(event.keyCode);
      key.phase = (static_cast<std::uint32_t>(event.modifierFlags) & mask) != 0
                      ? neo::KeyPhase::Down
                      : neo::KeyPhase::Up;
      key.repeat = false;
      key.modifiers = static_cast<std::uint32_t>(event.modifierFlags);
      key.source_id = event.keyCode;
      if (event.type == NSEventTypeKeyDown && event.characters != nil) {
        key.text = event.characters.UTF8String != nullptr ? event.characters.UTF8String : "";
      }
      return impl->router->key(key);
    }
    case NSEventTypeKeyDown:
    case NSEventTypeKeyUp: {
      MacHostKeyEvent key;
      key.native_code = static_cast<std::uint32_t>(event.keyCode);
      key.phase = event.type == NSEventTypeKeyDown ? neo::KeyPhase::Down : neo::KeyPhase::Up;
      key.repeat = event.type == NSEventTypeKeyDown && event.isARepeat;
      key.modifiers = static_cast<std::uint32_t>(event.modifierFlags);
      key.source_id = event.keyCode;
      // TEM-0241: the text of the key (the printable characters) reaches the
      // GUI, so a self-drawn input line (the path of the home folder wizard)
      // can be typed into.
      if (event.type == NSEventTypeKeyDown && event.characters != nil) {
        key.text = event.characters.UTF8String != nullptr ? event.characters.UTF8String : "";
      }
      // TEM-0194: the keys that belong to the host of the port (the chord of
      // the fullscreen) are consumed here, so the machine never sees them.
      if (impl->host_key_handler != nullptr && impl->host_key_handler(key)) {
        return Status{};
      }
      return impl->router->key(key);
    }
    default:
      return Status{};
  }
}

}  // namespace

MacAppKitEventLayer::MacAppKitEventLayer() : impl_(new Impl()) {}

MacAppKitEventLayer::~MacAppKitEventLayer() { uninstall(); }

Result<std::unique_ptr<MacAppKitEventLayer>> MacAppKitEventLayer::create(MacEventRouter* router) {
  if (router == nullptr) {
    return {Status{Status::InvalidArgument, "the event layer needs a router"},
            std::nullopt};
  }
  std::unique_ptr<MacAppKitEventLayer> layer(new MacAppKitEventLayer());
  layer->impl_->router = router;
  return {Status{}, std::move(layer)};
}

Status MacAppKitEventLayer::install(void* ns_view) {
  if (impl_->router == nullptr) {
    return {Status::InvalidArgument, "the event layer has no router"};
  }
  if (ns_view == nullptr) {
    return {Status::InvalidArgument, "the event layer needs a view"};
  }
  uninstall();
  impl_->view = (__bridge NSView*)ns_view;
  impl_->chrome_gesture = false;
  Impl* impl = impl_.get();
  impl_->monitor = [NSEvent addLocalMonitorForEventsMatchingMask:layer_mask()
                                                          handler:^NSEvent*(NSEvent* event) {
    if (event == nil) return nil;
    // The window of the host has a canvas (the content view, where the
    // emulator draws) and a chrome (the title bar and the resize grip of the
    // window).  The events of the canvas belong to the software window system
    // and are consumed, so they travel no further.  The events of the chrome
    // belong to the window: AppKit needs the mouse down of the resize grip to
    // start the resize, so they travel further and AppKit handles them.
    // TEM-0325: chrome_gesture tracks window-chrome pointer drags only and
    // must never suppress keyboard delivery.  Also clear stale chrome_gesture
    // when AppKit's modal move/resize loop consumed LeftMouseUp internally.
    const NSEventType type = event.type;
    const bool is_key_event =
        (type == NSEventTypeKeyDown || type == NSEventTypeKeyUp ||
         type == NSEventTypeFlagsChanged);
    if (!is_key_event) {
      if (type == NSEventTypeLeftMouseDown) {
        // The gesture of the pointer keeps the region it began in: a drag that
        // began on the resize grip stays the resize of the window even when the
        // pointer leaves the grip, and a drag on the canvas stays the gesture of
        // the emulator.
        impl->chrome_gesture = !is_canvas_point(impl->view, event);
      } else if (impl->chrome_gesture &&
                 type != NSEventTypeLeftMouseUp &&
                 (([NSEvent pressedMouseButtons] & 1u) == 0)) {
        impl->chrome_gesture = false;
      }
      const bool chrome = impl->chrome_gesture;
      if (type == NSEventTypeLeftMouseUp) {
        impl->chrome_gesture = false;
      }
      if (chrome) {
        return event;
      }
      if ((type == NSEventTypeMouseMoved || type == NSEventTypeRightMouseDown ||
           type == NSEventTypeOtherMouseDown) &&
          !is_canvas_point(impl->view, event)) {
        // The pointer is over the chrome of the window: the event belongs to the
        // window, not to the canvas.
        return event;
      }
    }
    dispatch_event(impl, event);
    // The window of the host uses no native control: the software window
    // system consumed the event, so it does not travel any further.
    return nil;
  }];
  return Status{};
}

void MacAppKitEventLayer::uninstall() {
  if (impl_->monitor != nil) {
    [NSEvent removeMonitor:impl_->monitor];
    impl_->monitor = nil;
  }
  impl_->view = nil;
}

void MacAppKitEventLayer::set_host_key_handler(HostKeyHandler handler) {
  impl_->host_key_handler = std::move(handler);
}

bool MacAppKitEventLayer::installed() const {
  return impl_->monitor != nil && impl_->view != nil;
}

std::uint64_t MacAppKitEventLayer::native_events() const { return impl_->native_events; }

Status MacAppKitEventLayer::dispatch_native_event(void* ns_event) {
  return dispatch_event(impl_.get(), (__bridge NSEvent*)ns_event);
}

bool MacAppKitEventLayer::chrome_mouse_down(void* ns_event) const {
  NSEvent* event = (__bridge NSEvent*)ns_event;
  if (event == nil) return false;
  if (event.type != NSEventTypeLeftMouseDown) return false;
  return !is_canvas_point(impl_->view, event);
}

}  // namespace neo::mac
