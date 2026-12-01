#pragma once

// The scale of the interface of a surface.
//
// The dimensions of the interface of the Mac port are derived from the size
// of the surface: the surface of the reference is 960x640, and a surface of
// another size scales the whole interface (the rows of the menu, the rows of
// the media picker, the letters of both) by the ratio of the surface to the
// reference.
//
// This header is the single source of the ratio of a surface to the reference
// surface, and of the derivation for the media picker (TEM-0142), which still
// reads this header.
//
// The shared base multiplier below stays at 1.5 (the atlas of DotGothic16 is
// 16 pixels, so the letters derived from this header on the reference surface
// are 24 pixels).  TEM-0140 did not raise this shared multiplier.
//
// The letters of the Mac menu do not use this shared base multiplier: the Mac
// port applies its own base multiplier, kMacBaseGlyphScale in
// platform/mac/mac_ui_scale.hpp (introduced in TEM-0140 and revised in
// TEM-0163).  That constant is authoritative for the Mac menu letters, so its
// numeric value is deliberately not duplicated here.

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
