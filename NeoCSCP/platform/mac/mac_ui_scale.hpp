#pragma once

// The scale of the interface of the Mac port.
//
// The dimensions of the menu of the Mac version are derived from the size of
// the surface: the reference surface is 960x640 and a surface of another size
// scales the whole interface (the rows of the menu, the letters of the menu,
// the rectangles of the hit test) by the ratio of the surface to the
// reference.
//
// The base multiplier is the single place where the size of the letters of
// the reference surface is written down: the atlas of the font of the menu is
// 16 pixels, so the letters of the reference surface are 24 pixels
// (16 * kMacBaseGlyphScale) with the multiplier of this header.  TEM-0140
// raised it from 1.5 to 2.0, and TEM-0163 returned it to 1.5 (0.75x) after
// the boss found the letters too large on the real machine; a later change
// of the size of the letters is this one line.
//
// The reference surface itself (960x640) is the constant of the shared header
// `neo/scale.hpp`, so that the menu and the media picker of the port agree
// on the surface they are measured against.

#include "neo/scale.hpp"
#include "neo/types.hpp"

#include <algorithm>
#include <cstdint>

namespace neo::mac {

// The base multiplier of the scale of the letters of the Mac port.
//
// This is the only place where the multiplier is written down: the rows, the
// glyphs and the rectangles of the hit test of the menu all derive from the
// scale this multiplier produces.
inline constexpr double kMacBaseGlyphScale = 1.5;

// The scale of the interface of the Mac port for a viewport.
//
// The scale is bounded by both axes, so that a narrow or a shallow surface
// keeps a usable area for the interface.
inline double mac_ui_scale_for_viewport(const Rect& viewport) {
  if (viewport.width <= 0 || viewport.height <= 0) return 0.0;
  const double ratio =
      std::min(static_cast<double>(viewport.width) / static_cast<double>(neo::kReferenceSurfaceWidth),
               static_cast<double>(viewport.height) / static_cast<double>(neo::kReferenceSurfaceHeight));
  return kMacBaseGlyphScale * ratio;
}

}  // namespace neo::mac
