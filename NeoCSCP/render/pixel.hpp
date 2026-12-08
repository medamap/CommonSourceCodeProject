#pragma once

#include "neo/render.hpp"

#include <cstddef>
#include <cstdint>

namespace neo::pixel {

// Canonical image bytes are always top-left, row-major [R,G,B,A], sRGB encoded
// and premultiplied. VM formats below are opaque and therefore produce A=255.
struct Rgba8 {
  std::uint8_t red = 0;
  std::uint8_t green = 0;
  std::uint8_t blue = 0;
  std::uint8_t alpha = 0;
};

// Converts an explicitly byte-addressed little-endian VM image. Only the two
// 16-bit formats are accepted here; legacy _RGB888 values use the numeric API.
Result<ByteBuffer> convert_little_endian(const ImageView& image);

// Converts numeric legacy _RGB888 values (0xAARRGGBB). The values pointer is
// an array of numbers, not a byte view; no host-memory byte order is observed.
Result<ByteBuffer> convert_legacy_argb8888_values(
    const std::uint32_t* values, std::size_t value_count,
    std::uint32_t width, std::uint32_t height, std::uint32_t stride_values);

// Premultiplies straight RGBA in place exactly once. Each color channel uses
// round-to-nearest with half-up integer rounding: (c*a + 127) / 255.
Status premultiply_rgba(Rgba8* pixels, std::size_t pixel_count);

// Both inputs and the result are premultiplied sRGB RGBA8.
Rgba8 source_over(Rgba8 src, Rgba8 dst);

} // namespace neo::pixel
