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
// own view. The software surface of the chain has its own view too: it draws
// the last presented frame of the software buffer of the surface, so the
// Direct candidate presents in the window like the other candidates.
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

// Rebinds the presentation of a window to a surface.
//
// The window of a draw method switch gets a new surface: the content view of
// the window is replaced by the view of the new surface and the surface is
// bound to it. The view of the window is reported through `view_out` when it
// is not null.
//
// The old content view is released: the layer of the old surface (the
// CAMetalLayer of the Metal candidate) does not stay in the window of a
// candidate that is no longer in charge.
Status rebind_mac_present_view(NSWindow* window, ISurfacePort& surface, NSView** view_out);

} // namespace neo::mac
