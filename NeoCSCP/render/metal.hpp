#pragma once

#include "backend.hpp"
#include "neo/render.hpp"

#include <memory>

// Metal backend.
//
// The header carries no GPU or OS handle type: Metal is an Objective-C API
// and every Metal object stays inside the implementation. The runtime device
// is created at runtime through MTLCreateSystemDefaultDevice(); it is never
// inferred from the operating system name.
//
// The backend is the Metal candidate of the Mac/iOS chain
// (Metal -> CoreGraphics/Quartz -> GLES31 -> GLES20 -> Direct, design §8).
// It is always compiled in; no build option selects or deselects it.
namespace neo::metal {

// Optional surface extension for zero-readback GPU-to-GPU Metal presentation.
// When an ISurfacePort also implements this interface and the Metal dispatch
// can expose its rendered GPU texture directly, the Metal backend hands the
// texture handle directly to the surface instead of reading pixels back to CPU
// memory and re-uploading them.
class IMetalTextureSurface {
 public:
  virtual ~IMetalTextureSurface() = default;
  virtual Status present_metal_texture(void* mtl_texture,
                                       std::uint32_t width,
                                       std::uint32_t height) = 0;
};

// Factory for the Metal backend. The backend is always compiled in; it is
// selected at runtime only when a real Metal device is present and its
// reported capabilities satisfy the surface requirements.
std::unique_ptr<IRenderBackend> make_backend();

// Runtime probe observations of this candidate, in the shape the backend
// selection base (neo::backend::BackendProbeReport) expects.
//
// compiled_in          : the backend is part of every build; no build option
//                        selects or deselects Metal.
// runtime_api_available : a real MTLDevice was created and the required
//                        capabilities were actually confirmed. It is never
//                        inferred from the operating system name.
// surface_supported    : the surface metrics can be driven by the backend.
// capabilities         : what the device guarantees.
// missing_capabilities : what the device does not provide.
backend::BackendProbeReport probe_report(const SurfaceMetrics& metrics);

// Probe provider that answers for every candidate id. Only BackendId::Metal
// is answered here; the other ids are reported as not compiled into this
// provider, so it can be combined with other providers by the caller.
class ProbeProvider final : public backend::IBackendProbeProvider {
 public:
  backend::BackendProbeReport probe(BackendId id,
                                    const SurfaceMetrics& metrics) const override;
};

} // namespace neo::metal
