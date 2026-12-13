#include "present_chain.hpp"

#include "cg_present.hpp"
#include "metal_present.hpp"
#include "software_surface.hpp"

#include "render/direct.hpp"
#include "render/metal.hpp"

#import <CoreGraphics/CoreGraphics.h>

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// True when CoreGraphics can really rasterize into a backing store of the
// given size. The check is a runtime observation: the context is created and
// released again.
bool core_graphics_can_present(std::uint32_t width, std::uint32_t height) {
  const std::size_t stride = static_cast<std::size_t>(width) * 4;
  if (stride == 0 || height == 0 || height > std::numeric_limits<std::size_t>::max() / stride) {
    return false;
  }
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  if (space == nullptr) return false;
  CGContextRef context = CGBitmapContextCreate(
      nullptr, width, height, 8, stride, space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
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

const std::vector<MacChainEntry>& mac_chain() {
  // The chain of the Mac platform: Metal -> CoreGraphics -> Direct.
  //
  // This mapping is exercised against the shared selector by the fixture.
  static const std::vector<MacChainEntry> chain = {
      MacChainEntry{BackendId::Metal, PresentationPath::Metal, true},
      MacChainEntry{BackendId::CoreGraphicsQuartz, PresentationPath::CoreGraphics, true},
      MacChainEntry{BackendId::Direct, PresentationPath::Direct, true},
  };
  return chain;
}

std::vector<BackendId> mac_chain_backend_ids() {
  std::vector<BackendId> ids;
  ids.reserve(mac_chain().size());
  for (const MacChainEntry& entry : mac_chain()) ids.push_back(entry.backend);
  return ids;
}

bool mac_chain_matches_default_chain() {
  return mac_chain_backend_ids() == backend::default_chain(backend::RenderPlatform::Mac);
}

PresentationPath mac_path_of(BackendId id) {
  for (const MacChainEntry& entry : mac_chain()) {
    if (entry.backend == id) return entry.path;
  }
  return PresentationPath::Direct;
}

Result<std::unique_ptr<ISurfacePort>> create_mac_surface(PresentationPath path,
                                                          std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::string* error) {
  std::string reason;
  std::unique_ptr<ISurfacePort> surface;
  switch (path) {
    case PresentationPath::Metal:
      surface = MetalSurface::create(width, height, &reason);
      break;
    case PresentationPath::CoreGraphics:
      surface = CoreGraphicsSurface::create(width, height, &reason);
      break;
    case PresentationPath::Direct:
      surface = SoftwareSurface::create(width, height, &reason);
      break;
    default:
      return {status(Status::InvalidArgument, "the presentation path is unknown"), std::nullopt};
  }
  if (surface) return {Status{}, std::move(surface)};
  if (reason.empty()) reason = "the presentation surface could not be created";
  if (error != nullptr) *error = reason;
  return {Status{Status::NoRenderableBackend, std::move(reason)}, std::nullopt};
}

std::unique_ptr<IRenderBackend> create_mac_backend(BackendId id) {
  switch (id) {
    case BackendId::Metal:
      return metal::make_backend();
    case BackendId::CoreGraphicsQuartz:
    case BackendId::Direct:
      // The CoreGraphics candidate and the Direct candidate compose the frame
      // on the CPU. Only the presentation differs.
      return direct::make_backend();
    default:
      // The candidates that are not part of the Mac chain have no pixel
      // generator here. GLES in particular never enters the Mac chain.
      return nullptr;
  }
}

backend::BackendProbeReport MacProbeProvider::probe(BackendId id,
                                                    const SurfaceMetrics& metrics) const {
  backend::BackendProbeReport report;
  switch (id) {
    case BackendId::Metal: {
      // The Metal candidate of the Mac chain: the report of the accepted
      // Metal backend, which asks the machine for a real device.
      report = metal::probe_report(metrics);
      // The common VM filter stage does not require native effect shaders.
      report.capabilities.shader_effects = false;
      return report;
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
    // The candidates are built from the chain definition: the pixel generator
    // and the surface of the candidate come from the same entry of the chain.
    present.path = mac_path_of(chosen);
    auto surface = create_mac_surface(present.path, width, height, &reason);
    if (surface.status.ok() && surface.value.has_value()) {
      present.surface = std::move(*surface.value);
      present.backend = create_mac_backend(chosen);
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
  ISurfacePort* raw_surface = present.surface.get();
  config->surface_resizer = [raw_surface](std::uint32_t w, std::uint32_t h) {
    return resize_mac_surface(raw_surface, w, h);
  };
  return Status{};
}

Status resize_mac_surface(ISurfacePort* surface, std::uint32_t width, std::uint32_t height) {
  if (surface == nullptr) {
    return status(Status::InvalidArgument, "the presentation surface is missing");
  }
  if (auto* metal = dynamic_cast<MetalSurface*>(surface)) {
    return metal->resize(width, height);
  }
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(surface)) {
    return quartz->resize(width, height);
  }
  if (auto* software = dynamic_cast<SoftwareSurface*>(surface)) {
    return software->resize(width, height);
  }
  return status(Status::Unsupported, "the surface does not belong to the Mac chain");
}

} // namespace neo::mac
