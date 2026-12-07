#pragma once

// The thin AppKit layer of the event handler.
//
// The layer translates the native events of the window into the neutral
// events of the software window system and hands them to the router.  It
// owns no logic of its own: the hit test, the capture and the consumption
// belong to the router (mac_events.cpp), and the objects of the software
// window system belong to the tree of the host.
//
// The header stays free of Cocoa, so the C++ modules of the port can use it.
// The view of the host is handed over as an opaque pointer.

#include "mac_events.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace neo::mac {

class MacAppKitEventLayer {
 public:
  ~MacAppKitEventLayer();
  MacAppKitEventLayer(const MacAppKitEventLayer&) = delete;
  MacAppKitEventLayer& operator=(const MacAppKitEventLayer&) = delete;

  // Creates the layer for a router.  The router must outlive the layer.
  static Result<std::unique_ptr<MacAppKitEventLayer>> create(MacEventRouter* router);

  // Installs the layer on the view of the host.  The view is the NSView of
  // the host, as an opaque pointer.
  Status install(void* ns_view);

  // Removes the layer from the window.
  void uninstall();

  // True when the layer is installed on a view.
  bool installed() const;

  // The number of native events the layer translated.
  std::uint64_t native_events() const;

  // TEM-0194: the handler of the keys that belong to the host of the port
  // (the chord of the fullscreen).  The handler answers true when it took
  // the key: the key is consumed and never reaches the machine.
  using HostKeyHandler = std::function<bool(const MacHostKeyEvent&)>;
  void set_host_key_handler(HostKeyHandler handler);

  // Hands a native event to the layer.  The event is an NSEvent, as an
  // opaque pointer.  The monitor of the layer calls this; the verification
  // fixture calls it with a synthesized event.
  Status dispatch_native_event(void* ns_event);

  // True when the event is a mouse down of the chrome of the window: the
  // resize border of the frame, the corners of the frame or the title bar.
  // The events of the chrome belong to the window of the host, not to the
  // canvas of the emulator.  The event is an NSEvent, as an opaque pointer.
  bool chrome_mouse_down(void* ns_event) const;

  // The state of the layer.  It is defined in the AppKit layer.
  struct Impl;

 private:
  MacAppKitEventLayer();

  std::unique_ptr<Impl> impl_;
};

}  // namespace neo::mac
