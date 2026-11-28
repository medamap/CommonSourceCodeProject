#pragma once

// The scale of the interface of a surface.
//
// The dimensions of the interface of the Mac port are derived from the size
// of the surface: the surface of the reference is 960x640, and a surface of
// another size scales the whole interface (the rows of the menu, the rows of
// the media picker, the letters of both) by the ratio of the surface to the
// reference.
//
// The formula and the constants live here so that every part of the port
// derives its dimensions from one source.  The menu (TEM-0136) and the media
// picker (TEM-0142) share this source, so the letters of the picker have the
// same size as the letters of the hierarchical menu.
//
// The base multiplier raises the letters of the reference surface above the
// size of the font atlas (the atlas of DotGothic16 is 16 pixels, so the
// letters of the reference surface are 24 pixels).  The multiplier is a
// constant of this header: TEM-0140 raises it from 1.5 to 2.0, and both the
// menu and the picker follow it because both read it here.

#include "types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace neo {

// The reference surface: the size of the window of the reference, in points.
inline constexpr std::int32_t kReferenceSurfaceWidth = 960;
inline constexpr std::int32_t kReferenceSurfaceHeight = 640;

// The base multiplier of the scale of the letters.
//
// The scale of the surface is the ratio of the surface to the reference
// surface; the base multiplier raises the letters above the size of the
// atlas.  This is the single place where the multiplier is written down.
inline constexpr double kBaseGlyphScale = 1.5;

// The scale of the interface for a viewport.
//
// The scale is bounded by both axes, so that a narrow or a shallow surface
// keeps a usable area for the interface.
inline double ui_scale_for_viewport(const Rect& viewport) {
  if (viewport.width <= 0 || viewport.height <= 0) return 0.0;
  const double ratio =
      std::min(static_cast<double>(viewport.width) / static_cast<double>(kReferenceSurfaceWidth),
               static_cast<double>(viewport.height) / static_cast<double>(kReferenceSurfaceHeight));
  return kBaseGlyphScale * ratio;
}

// A dimension of the reference surface, scaled by the scale of the surface.
inline std::int32_t scale_dimension(double pixels, double scale) {
  return std::max(1, static_cast<std::int32_t>(std::lround(pixels * scale)));
}

// A dimension of the reference surface, scaled by the scale of the surface,
// rounded without the lower bound (for the parts of the interface that may
// collapse to nothing).
inline std::int32_t scale_dimension_allow_zero(double pixels, double scale) {
  return static_cast<std::int32_t>(std::lround(pixels * scale));
}

}  // namespace neo
