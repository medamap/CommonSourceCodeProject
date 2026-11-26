#pragma once

// AppKit binding of the presentation of the Mac chain.
//
// This header is Objective-C++ only: it is the place where the Mac window
// system (the mac_main.mm shell) asks for the view that shows the frames of
// the surface of the chain.

#import <Cocoa/Cocoa.h>

#include "neo/render.hpp"

namespace neo::mac {

// Creates the AppKit view that shows the frames of the surface.
//
// The Metal surface of the chain is hosted by a plain view that carries the
// CAMetalLayer of the surface. The CoreGraphics surface of the chain has its
// own view. The software surface of the chain has no view: the frames stay
// in the software buffer of the port.
//
// The caller owns the view.
//
// The view is not bound to the surface yet: the caller puts it into its
// window first, so the surface is resized to the pixel size of the window.
Result<NSView*> create_mac_present_view(ISurfacePort& surface, NSRect frame);

// Binds the surface to the view.
//
// The view must be in its window: the surface is resized to the pixel size of
// the window of the view.
Status attach_mac_present_view(ISurfacePort& surface, NSView* view);

} // namespace neo::mac
