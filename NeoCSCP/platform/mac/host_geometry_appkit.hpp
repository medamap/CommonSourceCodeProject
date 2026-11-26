#pragma once

// The geometry of the AppKit host window.
//
// This header is Objective-C++ only: it is the place where the Mac window
// system answers the size of the window it opens. The shell asks for that
// size before the render chain is opened, because the chain is opened on a
// surface of that size.

#include "mac_shell.hpp"

namespace neo::mac {

// The geometry of the window of the AppKit host.
//
// A fullscreen host answers the size of the screen of the machine in pixels.
// A windowed host answers the size of its window in pixels.
class MacAppKitGeometry final : public IMacHostGeometry {
 public:
  Status host_pixel_size(bool fullscreen, std::uint32_t* width,
                          std::uint32_t* height) const override;
};

} // namespace neo::mac
