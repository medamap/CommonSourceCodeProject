#pragma once

#include "backend.hpp"
#include "neo/render.hpp"

#include <memory>

// OpenGL ES 3.1 backend.
//
// The header carries no GPU or OS handle type: the runtime is loaded through
// an internal dispatch loader and is never exposed here.
//
// Q-GLES-01 is unresolved. This backend is the OpenGL ES 3.1 candidate and
// only the OpenGL ES 3.1 candidate. Nothing here renames, substitutes or
// silently accepts an ES 3.0 (or ES 2.0) runtime in place of ES 3.1.
namespace neo::gles31 {

// Factory for the GLES3.1 backend. The backend is always compiled in; it is
// selected at runtime only when an OpenGL ES 3.1 runtime is present and its
// reported capabilities satisfy the surface requirements.
std::unique_ptr<IRenderBackend> make_backend();

// Runtime probe observations of this candidate, in the shape the backend
// selection base (neo::backend::BackendProbeReport) expects.
//
// compiled_in          : the backend is part of every build; no build option
//                        selects or deselects GLES3.1 (nor GLES2/GLES3).
// runtime_api_available : an OpenGL ES 3.1 runtime was found and exports the
//                        entry points the backend needs. It is never inferred
//                        from the operating system name.
// surface_supported    : the surface metrics can be driven by the backend.
// capabilities         : what the runtime guarantees.
// missing_capabilities : what the runtime does not provide.
backend::BackendProbeReport probe_report(const SurfaceMetrics& metrics);

// Probe provider that answers for every candidate id. Only BackendId::GLES31
// is answered here; the other ids are reported as not compiled into this
// provider, so it can be combined with other providers by the caller.
class ProbeProvider final : public backend::IBackendProbeProvider {
 public:
  backend::BackendProbeReport probe(BackendId id,
                                    const SurfaceMetrics& metrics) const override;
};

} // namespace neo::gles31
