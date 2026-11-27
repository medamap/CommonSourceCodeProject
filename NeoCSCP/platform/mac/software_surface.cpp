#include "software_surface.hpp"

#include <cstring>
#include <limits>
#include <string>

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

} // namespace

SoftwareSurface::SoftwareSurface() = default;
SoftwareSurface::~SoftwareSurface() = default;

std::unique_ptr<SoftwareSurface> SoftwareSurface::create(std::uint32_t width,
                                                         std::uint32_t height,
                                                         std::string* error) {
  if (width == 0 || height == 0 ||
      width > std::numeric_limits<std::uint32_t>::max() / 4 ||
      height > std::numeric_limits<std::int32_t>::max()) {
    if (error != nullptr) *error = "the presented size exceeds software surface limits";
    return nullptr;
  }
  std::unique_ptr<SoftwareSurface> surface(new SoftwareSurface());
  surface->width_ = width;
  surface->height_ = height;
  return surface;
}

Result<SurfaceMetrics> SoftwareSurface::metrics() const {
  SurfaceMetrics metrics;
  metrics.width_px = width_;
  metrics.height_px = height_;
  metrics.logical_scale = Rational{1, 1};
  metrics.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(width_),
                               static_cast<std::int32_t>(height_)};
  return Result<SurfaceMetrics>{Status{}, metrics};
}

Status SoftwareSurface::present_cpu(ImageView image) {
  if (image.format != PixelFormat::Rgba8888) {
    return status(Status::UnsupportedFormat, "the presented image is not RGBA8");
  }
  if (image.width != width_ || image.height != height_) {
    return status(Status::InvalidArgument, "the presented image does not match the surface size");
  }
  const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4;
  if (image.stride_bytes < row_bytes || image.bytes.data == nullptr || image.bytes.size < row_bytes ||
      image.height - 1 > (image.bytes.size - row_bytes) / image.stride_bytes) {
    return status(Status::InvalidArgument, "the image bytes are shorter than the image");
  }
  try {
    if (height_ > pixels_.max_size() / row_bytes) {
      return status(Status::OutOfMemory, "the frame buffer size exceeds software surface limits");
    }
    pixels_.resize(row_bytes * height_);
  } catch (...) {
    return status(Status::OutOfMemory, "the frame buffer could not be allocated");
  }
  for (std::uint32_t y = 0; y < height_; ++y) {
    std::memcpy(pixels_.data() + static_cast<std::size_t>(y) * row_bytes,
                image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes,
                row_bytes);
  }
  ++presented_frames_;
  return Status{};
}

Status SoftwareSurface::resize(std::uint32_t width, std::uint32_t height) {
  if (width == 0 || height == 0 ||
      width > std::numeric_limits<std::uint32_t>::max() / 4 ||
      height > std::numeric_limits<std::int32_t>::max()) {
    return status(Status::InvalidArgument, "the presented size exceeds software surface limits");
  }
  width_ = width;
  height_ = height;
  pixels_.clear();
  return Status{};
}

} // namespace neo::mac
