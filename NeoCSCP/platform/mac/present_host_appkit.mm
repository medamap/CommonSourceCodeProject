#import <Cocoa/Cocoa.h>

#include "present_host_appkit.hpp"

#include "cg_present.hpp"
#include "cg_present_appkit.hpp"
#include "metal_present.hpp"
#include "metal_present_appkit.hpp"
#include "software_surface.hpp"

namespace neo::mac {

Result<NSView*> create_mac_present_view(ISurfacePort& surface, NSRect frame) {
  if (dynamic_cast<MetalSurface*>(&surface) != nullptr) {
    NSView* view = [[NSView alloc] initWithFrame:frame];
    return {Status{}, view};
  }
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(&surface)) {
    NSView* view = CoreGraphicsViewBinder::create_view(*quartz, frame);
    if (view == nil) {
      return {Status{Status::NoSurface, "the CoreGraphics view could not be created"},
              std::nullopt};
    }
    return {Status{}, view};
  }
  if (auto* software = dynamic_cast<SoftwareSurface*>(&surface)) {
    (void)software;
    // The software surface presents its frames in the software buffer of the
    // port. The window shows the plain background of the view.
    NSView* view = [[NSView alloc] initWithFrame:frame];
    return {Status{}, view};
  }
  return {Status{Status::NoSurface, "the surface of the chain is unknown"},
          std::nullopt};
}

Status attach_mac_present_view(ISurfacePort& surface, NSView* view) {
  if (view == nil) {
    return {Status::InvalidArgument, "the view of the surface is missing"};
  }
  if (auto* metal = dynamic_cast<MetalSurface*>(&surface)) {
    return MetalViewBinder::attach(*metal, view);
  }
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(&surface)) {
    return CoreGraphicsViewBinder::attach(*quartz, view);
  }
  // The software surface presents its frames in the software buffer of the
  // port, so the view needs no surface.
  return Status{};
}

} // namespace neo::mac
