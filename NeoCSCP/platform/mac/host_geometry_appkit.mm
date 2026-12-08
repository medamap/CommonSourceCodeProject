#import <Cocoa/Cocoa.h>

#include "host_geometry_appkit.hpp"

namespace neo::mac {

Status MacAppKitGeometry::host_pixel_size(bool fullscreen, std::uint32_t* width,
                                           std::uint32_t* height) const {
  if (width == nullptr || height == nullptr) {
    return {Status::InvalidArgument, "the size of the host window is missing"};
  }
  if (!fullscreen) {
    // The size of a windowed host is the default size of the shell.
    *width = 960;
    *height = 640;
    return Status{};
  }
  NSScreen* screen = [NSScreen mainScreen];
  if (screen == nil) return {Status::Unavailable, "the machine has no screen"};
  const NSRect frame = screen.frame;
  const CGFloat scale = screen.backingScaleFactor > 0.0 ? screen.backingScaleFactor : 1.0;
  *width = static_cast<std::uint32_t>(frame.size.width * scale);
  *height = static_cast<std::uint32_t>(frame.size.height * scale);
  if (*width == 0 || *height == 0) {
    return {Status::Unavailable, "the screen of the machine has no size"};
  }
  return Status{};
}

} // namespace neo::mac
