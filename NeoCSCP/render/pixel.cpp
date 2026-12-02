#include "pixel.hpp"

#include <limits>

namespace neo::pixel {
namespace {

bool checked_mul(std::size_t left, std::size_t right, std::size_t& result) {
  if (left != 0U && right > std::numeric_limits<std::size_t>::max() / left) {
    return false;
  }
  result = left * right;
  return true;
}

bool checked_add(std::size_t left, std::size_t right, std::size_t& result) {
  if (right > std::numeric_limits<std::size_t>::max() - left) {
    return false;
  }
  result = left + right;
  return true;
}

Status invalid(const char* detail) {
  return Status{Status::InvalidArgument, detail};
}

Status validate_geometry(std::uint32_t width, std::uint32_t height,
                         std::size_t stride, std::size_t bytes_per_pixel,
                         std::size_t available, std::size_t& row_bytes,
                         std::size_t& output_bytes) {
  if (width == 0U || height == 0U || bytes_per_pixel == 0U) {
    return invalid("dimensions and bytes per pixel must be non-zero");
  }
  if (!checked_mul(static_cast<std::size_t>(width), bytes_per_pixel,
                   row_bytes)) {
    return invalid("row-byte arithmetic overflow");
  }
  if (stride < row_bytes || stride % bytes_per_pixel != 0U) {
    return invalid("stride is too small or misaligned");
  }
  std::size_t last_row = 0U;
  if (!checked_mul(static_cast<std::size_t>(height - 1U), stride, last_row) ||
      !checked_add(last_row, row_bytes, last_row) || last_row > available) {
    return invalid("input is truncated or size arithmetic overflowed");
  }
  std::size_t pixel_count = 0U;
  if (!checked_mul(static_cast<std::size_t>(width),
                   static_cast<std::size_t>(height), pixel_count) ||
      !checked_mul(pixel_count, 4U, output_bytes)) {
    return invalid("output-size arithmetic overflow");
  }
  return Status{};
}

std::uint8_t expand5(std::uint8_t value) {
  return static_cast<std::uint8_t>((value << 3U) | (value >> 2U));
}

std::uint8_t expand6(std::uint8_t value) {
  return static_cast<std::uint8_t>((value << 2U) | (value >> 4U));
}

std::uint8_t clamp8(std::size_t value) {
  return static_cast<std::uint8_t>(value > 255U ? 255U : value);
}

} // namespace

Result<ByteBuffer> convert_little_endian(const ImageView& image) {
  Result<ByteBuffer> result;
  if (image.format != PixelFormat::Rgb565LE &&
      image.format != PixelFormat::Rgb555LE) {
    result.status = invalid("format is not an explicit little-endian 16-bit VM format");
    return result;
  }
  if (image.bytes.data == nullptr && image.bytes.size != 0U) {
    result.status = invalid("byte input pointer is null");
    return result;
  }
  std::size_t row_bytes = 0U;
  std::size_t output_bytes = 0U;
  result.status = validate_geometry(image.width, image.height,
                                    image.stride_bytes, 2U, image.bytes.size,
                                    row_bytes, output_bytes);
  if (!result.status.ok()) {
    return result;
  }
  try {
    result.value.emplace(output_bytes, 0U);
  } catch (...) {
    result.status = Status{Status::OutOfMemory, "canonical output allocation failed"};
    return result;
  }
  const bool rgb565 = image.format == PixelFormat::Rgb565LE;
  for (std::uint32_t y = 0U; y < image.height; ++y) {
    const std::uint8_t* row = image.bytes.data +
        static_cast<std::size_t>(y) * image.stride_bytes;
    for (std::uint32_t x = 0U; x < image.width; ++x) {
      const std::size_t input = static_cast<std::size_t>(x) * 2U;
      const std::uint16_t word = static_cast<std::uint16_t>(row[input]) |
          static_cast<std::uint16_t>(row[input + 1U] << 8U);
      const std::uint8_t r = static_cast<std::uint8_t>(
          (word >> (rgb565 ? 11U : 10U)) & 0x1fU);
      const std::uint8_t g = static_cast<std::uint8_t>(
          (word >> 5U) & (rgb565 ? 0x3fU : 0x1fU));
      const std::uint8_t b = static_cast<std::uint8_t>(word & 0x1fU);
      const std::size_t output =
          (static_cast<std::size_t>(y) * image.width + x) * 4U;
      (*result.value)[output] = expand5(r);
      (*result.value)[output + 1U] = rgb565 ? expand6(g) : expand5(g);
      (*result.value)[output + 2U] = expand5(b);
      (*result.value)[output + 3U] = 255U;
    }
  }
  return result;
}

Result<ByteBuffer> convert_legacy_argb8888_values(
    const std::uint32_t* values, std::size_t value_count,
    std::uint32_t width, std::uint32_t height, std::uint32_t stride_values) {
  Result<ByteBuffer> result;
  if (values == nullptr) {
    result.status = invalid("legacy numeric input pointer is null");
    return result;
  }
  std::size_t row_values = 0U;
  std::size_t output_bytes = 0U;
  result.status = validate_geometry(width, height, stride_values, 1U,
                                    value_count, row_values, output_bytes);
  if (!result.status.ok()) {
    return result;
  }
  try {
    result.value.emplace(output_bytes, 0U);
  } catch (...) {
    result.status = Status{Status::OutOfMemory, "canonical output allocation failed"};
    return result;
  }
  for (std::uint32_t y = 0U; y < height; ++y) {
    for (std::uint32_t x = 0U; x < width; ++x) {
      const std::uint32_t value = values[
          static_cast<std::size_t>(y) * stride_values + x];
      const std::size_t output =
          (static_cast<std::size_t>(y) * width + x) * 4U;
      (*result.value)[output] = static_cast<std::uint8_t>(value >> 16U);
      (*result.value)[output + 1U] = static_cast<std::uint8_t>(value >> 8U);
      (*result.value)[output + 2U] = static_cast<std::uint8_t>(value);
      (*result.value)[output + 3U] = 255U;
    }
  }
  return result;
}

Status premultiply_rgba(Rgba8* pixels, std::size_t pixel_count) {
  if (pixels == nullptr && pixel_count != 0U) {
    return invalid("premultiply input pointer is null");
  }
  for (std::size_t i = 0U; i < pixel_count; ++i) {
    const std::uint32_t alpha = pixels[i].alpha;
    pixels[i].red = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(pixels[i].red) * alpha + 127U) / 255U);
    pixels[i].green = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(pixels[i].green) * alpha + 127U) / 255U);
    pixels[i].blue = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(pixels[i].blue) * alpha + 127U) / 255U);
  }
  return Status{};
}

Rgba8 source_over(Rgba8 src, Rgba8 dst) {
  const std::size_t inverse = 255U - src.alpha;
  const auto blend = [inverse](std::uint8_t source, std::uint8_t dest) {
    const std::size_t value = static_cast<std::size_t>(source) +
        (static_cast<std::size_t>(dest) * inverse + 127U) / 255U;
    return clamp8(value);
  };
  return Rgba8{blend(src.red, dst.red), blend(src.green, dst.green),
               blend(src.blue, dst.blue), blend(src.alpha, dst.alpha)};
}

} // namespace neo::pixel
