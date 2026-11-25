#include "present_chain.hpp"

#include "cg_present.hpp"
#include "metal_present.hpp"

#include "render/direct.hpp"
#include "render/metal.hpp"

#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// The software presentation: the last resort of the Mac chain.
//
// The frames are copied into a buffer of the surface. Nothing of the machine
// is used, so this path works everywhere, but the frames are not shown in a
// window.
class SoftwareSurface final : public ISurfacePort {
 public:
  static std::unique_ptr<SoftwareSurface> create(std::uint32_t width,
                                                  std::uint32_t height,
                                                  std::string* error) {
    if (width == 0 || height == 0) {
      if (error != nullptr) *error = "the presented size is not positive";
      return nullptr;
    }
    std::unique_ptr<SoftwareSurface> surface(new SoftwareSurface());
    surface->width_ = width;
    surface->height_ = height;
    return surface;
  }

  Result<SurfaceMetrics> metrics() const override {
    SurfaceMetrics metrics;
    metrics.width_px = width_;
    metrics.height_px = height_;
    metrics.logical_scale = Rational{width_, width_ == 0 ? 1 : width_};
    metrics.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(width_),
                                 static_cast<std::int32_t>(height_)};
    return Result<SurfaceMetrics>{Status{}, metrics};
  }

  Status present_cpu(ImageView image) override {
    if (image.format != PixelFormat::Rgba8888) {
      return status(Status::UnsupportedFormat, "the presented image is not RGBA8");
    }
    if (image.width != width_ || image.height != height_) {
      return status(Status::InvalidArgument, "the presented image does not match the surface size");
    }
    const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4;
    if (image.stride_bytes < row_bytes || image.bytes.data == nullptr ||
        image.bytes.size < static_cast<std::size_t>(image.height) * image.stride_bytes) {
      return status(Status::InvalidArgument, "the image bytes are shorter than the image");
    }
    try {
      pixels_.assign(static_cast<std::size_t>(width_) * height_ * 4, 0);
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

#if defined(NEO_CG_TEST_SEAM)
  const std::vector<std::uint8_t>& pixels() const { return pixels_; }
#endif

 private:
  std::uint32_t width_ = 0, height_ = 0;
  std::vector<std::uint8_t> pixels_;
  std::uint64_t presented_frames_ = 0;
};

// True when CoreGraphics can really rasterize into a backing store of the
// given size. The check is a runtime observation: the context is created and
// released again.
bool core_graphics_can_present(std::uint32_t width, std::uint32_t height) {
  if (width == 0 || height == 0) return false;
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  if (space == nullptr) return false;
  const std::size_t bytes = static_cast<std::size_t>(width) * height * 4;
  void* buffer = std::calloc(1, bytes);
  if (buffer == nullptr) {
    CGColorSpaceRelease(space);
    return false;
  }
  CGContextRef context =
      CGBitmapContextCreate(buffer, width, height, 8, static_cast<std::size_t>(width) * 4,
                            space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
  std::free(buffer);
  CGColorSpaceRelease(space);
  if (context == nullptr) return false;
  CGContextRelease(context);
  return true;
}

} // namespace

const char* to_string(PresentationPath path) {
  switch (path) {
    case PresentationPath::Metal: return "Metal";
    case PresentationPath::CoreGraphics: return "CoreGraphics";
    case PresentationPath::Direct: return "Direct";
  }
  return "Unknown";
}

backend::BackendProbeReport MacProbeProvider::probe(BackendId id,
                                                    const SurfaceMetrics& metrics) const {
  backend::BackendProbeReport report;
  switch (id) {
    case BackendId::Metal: {
      // The Metal candidate of the Mac chain: the report of the accepted
      // Metal backend, which asks the machine for a real device.
      return metal::probe_report(metrics);
    }
    case BackendId::CoreGraphicsQuartz: {
      report.compiled_in = true;
      report.runtime_api_available = core_graphics_can_present(metrics.width_px, metrics.height_px);
      report.surface_supported = report.runtime_api_available;
      report.capabilities.alpha = true;
      report.capabilities.per_pixel_mask = true;
      report.capabilities.bilinear = false;
      report.capabilities.shader_effects = false;
      report.detail = report.runtime_api_available
                         ? "CoreGraphics can rasterize into a backing store of this size"
                         : "CoreGraphics cannot rasterize into a backing store of this size";
      return report;
    }
    case BackendId::Direct: {
      report.compiled_in = true;
      report.runtime_api_available = true;
      report.surface_supported = true;
      report.capabilities.alpha = true;
      report.capabilities.per_pixel_mask = true;
      report.capabilities.bilinear = false;
      report.capabilities.shader_effects = false;
      report.detail = "the CPU reference backend is always available";
      return report;
    }
    default: {
      // The other candidates are not part of the Mac chain. They are reported
      // as not compiled in, so the chain never selects them by accident.
      report.compiled_in = false;
      report.detail = "the candidate is not part of the Mac chain";
      return report;
    }
  }
}

namespace {

// The chain of the Mac platform, walked with the shared selection logic.
//
// The candidates are tried in the order of the chain. The first candidate
// that probes Ready and that really presents wins.
Result<MacPresent> create_mac_present_with(std::uint32_t width, std::uint32_t height,
                                            const backend::IBackendProbeProvider& provider,
                                            std::string* error) {
  if (width == 0 || height == 0) {
    if (error != nullptr) *error = "the presented size is not positive";
    return Result<MacPresent>{status(Status::InvalidArgument, "the presented size is not positive"),
                              std::nullopt};
  }
  SurfaceMetrics metrics;
  metrics.width_px = width;
  metrics.height_px = height;

  backend::BackendSelectionRequest request;
  request.request.automatic = true;
  request.platform = backend::RenderPlatform::Mac;
  request.required = backend::RequiredCapabilities{};

  std::vector<std::string> reasons;
  for (;;) {
    const backend::SelectionOutcome outcome =
        backend::select_backend(request, provider, metrics);
    for (const std::string& reason : outcome.fallback_reasons) reasons.push_back(reason);
    if (!outcome.effective.has_value()) {
      if (error != nullptr) {
        *error = outcome.status.detail.empty() ? "no candidate of the Mac chain can present"
                                               : outcome.status.detail;
      }
      return Result<MacPresent>{outcome.status.ok() ? status(Status::NoRenderableBackend,
                                                             "no candidate of the Mac chain can present")
                                                    : outcome.status,
                                std::nullopt};
    }
    const BackendId chosen = *outcome.effective;
    MacPresent present;
    present.fallback_reasons = reasons;
    std::string reason;
    if (chosen == BackendId::Metal) {
      present.path = PresentationPath::Metal;
      auto surface = MetalSurface::create(width, height, &reason);
      if (surface) {
        present.surface = std::move(surface);
        present.backend = metal::make_backend();
      }
    } else if (chosen == BackendId::CoreGraphicsQuartz) {
      present.path = PresentationPath::CoreGraphics;
      auto bundle = create_core_graphics_present(width, height, &reason);
      if (bundle.status.ok() && bundle.value.has_value()) {
        present.surface = std::move(bundle.value->surface);
        present.backend = std::move(bundle.value->backend);
      }
    } else if (chosen == BackendId::Direct) {
      present.path = PresentationPath::Direct;
      auto surface = SoftwareSurface::create(width, height, &reason);
      if (surface) {
        present.surface = std::move(surface);
        present.backend = direct::make_backend();
      }
    }
    if (present.surface && present.backend) {
      return Result<MacPresent>{Status{}, std::move(present)};
    }
    // The candidate probed Ready but it cannot present. The chain continues
    // behind it.
    reasons.push_back(std::string(backend::to_string(chosen)) +
                      ": the candidate probed Ready but it could not present: " + reason);
    request.after = chosen;
  }
}

} // namespace

Result<MacPresent> create_mac_present(std::uint32_t width, std::uint32_t height,
                                       std::string* error) {
  MacProbeProvider provider;
  return create_mac_present_with(width, height, provider, error);
}

#if defined(NEO_CG_TEST_SEAM)
Result<MacPresent> create_mac_present_with_provider(
    std::uint32_t width, std::uint32_t height,
    const backend::IBackendProbeProvider& provider, std::string* error) {
  return create_mac_present_with(width, height, provider, error);
}
#endif

Status configure_mac_screen(const MacPresent& present, ScreenConfig* config) {
  if (config == nullptr) return status(Status::InvalidArgument, "the screen configuration is missing");
  if (!present.surface || !present.backend) {
    return status(Status::InvalidArgument, "the Mac presentation is incomplete");
  }
  config->backend = present.backend.get();
  config->surface = present.surface.get();
  return Status{};
}

} // namespace neo::mac
