// The thin AppKit layer of the event handler.
//
// This file is the only place of the event wiring that talks to AppKit.  It
// translates the native events of the window into the neutral events of the
// software window system and hands them to the router.  The hit test, the
// capture and the consumption belong to the router (mac_events.cpp): the
// layer has no rules of its own.

#import <Cocoa/Cocoa.h>

#include "mac_events_appkit.hpp"

#include <cmath>

namespace neo::mac {
namespace {

// The events the layer takes.  The window of the host uses no native
// control, so every event of the machine belongs to the software window
// system.
NSEventMask layer_mask() {
  return NSEventMaskLeftMouseDown | NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp |
         NSEventMaskMouseMoved | NSEventMaskScrollWheel | NSEventMaskKeyDown |
         NSEventMaskKeyUp;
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
};

namespace {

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
    case NSEventTypeMouseMoved: {
      MacPointerEvent pointer;
      pointer.pointer_id = impl->pointer_id;
      pointer.buttons = core_buttons([NSEvent pressedMouseButtons]);
      if (event.timestamp > 0.0) {
        pointer.timestamp_ms = static_cast<std::uint64_t>(event.timestamp * 1000.0);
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
    case NSEventTypeKeyDown:
    case NSEventTypeKeyUp: {
      MacHostKeyEvent key;
      key.native_code = static_cast<std::uint32_t>(event.keyCode);
      key.phase = event.type == NSEventTypeKeyDown ? neo::KeyPhase::Down : neo::KeyPhase::Up;
      key.repeat = event.type == NSEventTypeKeyDown && event.isARepeat;
      key.modifiers = static_cast<std::uint32_t>(event.modifierFlags);
      key.source_id = event.keyCode;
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
  Impl* impl = impl_.get();
  impl_->monitor = [NSEvent addLocalMonitorForEventsMatchingMask:layer_mask()
                                                          handler:^NSEvent*(NSEvent* event) {
    if (event == nil) return nil;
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

bool MacAppKitEventLayer::installed() const {
  return impl_->monitor != nil && impl_->view != nil;
}

std::uint64_t MacAppKitEventLayer::native_events() const { return impl_->native_events; }

Status MacAppKitEventLayer::dispatch_native_event(void* ns_event) {
  return dispatch_event(impl_.get(), (__bridge NSEvent*)ns_event);
}

}  // namespace neo::mac
