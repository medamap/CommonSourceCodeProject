#pragma once

// AppKit binding of the Metal presentation.
//
// This header is Objective-C++ only: it is the place where the Mac window
// system (the mac_main.mm shell) hands its view to the Metal surface. The
// surface owns the CAMetalLayer; the view only hosts it.

#import <Cocoa/Cocoa.h>

#include "metal_present.hpp"

namespace neo::mac {

// Binds a Metal surface to an AppKit view.
class MetalViewBinder {
 public:
  // Attaches the Metal layer of the surface to an AppKit view and sizes the
  // drawable to the bounds of the view. The frames of the surface become
  // visible in that view.
  static Status attach(MetalSurface& surface, NSView* view);
};

} // namespace neo::mac
