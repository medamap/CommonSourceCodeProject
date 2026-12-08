#pragma once

// AppKit binding of the CoreGraphics presentation.
//
// This header is Objective-C++ only: it is the place where the Mac window
// system (the mac_main.mm shell) hands its view to the CoreGraphics surface.
// The surface owns the frames; the view only draws them.

#import <Cocoa/Cocoa.h>

#include "cg_present.hpp"

namespace neo::mac {

// Binds a CoreGraphics surface to an AppKit view.
class CoreGraphicsViewBinder {
 public:
  // Creates the AppKit view that shows the frames of the surface. The caller
  // owns the view; the surface does not keep it alive.
  static NSView* create_view(CoreGraphicsSurface& surface, NSRect frame);

  // Attaches the surface to an AppKit view. The view must be a view of
  // create_view; the call fails otherwise.
  static Status attach(CoreGraphicsSurface& surface, NSView* view);
};

} // namespace neo::mac
