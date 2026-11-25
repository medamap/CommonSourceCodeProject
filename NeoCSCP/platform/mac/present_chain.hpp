#pragma once

#include "neo/render.hpp"

#include "osd_screen.hpp"
#include "render/backend.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// The presentation paths of the Mac draw chain.
//
// The chain of the Mac platform is Metal -> CoreGraphics -> Direct: the
// frames are presented by Metal when the machine has a Metal device, by
// CoreGraphics (Quartz) when it has none, and by the software path when
// CoreGraphics cannot present either. GLES is not part of the Mac chain.
enum class PresentationPath { Metal, CoreGraphics, Direct };

// Name of a presentation path.
const char* to_string(PresentationPath path);

// The presentation bundle of the Mac platform: the surface the frames are
// presented on and the backend that composes them.
struct MacPresent {
  // The path that was chosen.
  PresentationPath path = PresentationPath::Direct;
  // The surface the frames are presented on.
  std::unique_ptr<ISurfacePort> surface;
  // The backend that composes the frames.
  std::unique_ptr<IRenderBackend> backend;
  // Why the candidates in front of the chosen one were not used.
  std::vector<std::string> fallback_reasons;
};

// Probe provider of the Mac chain.
//
// The observations are runtime observations: a Metal device is created and
// asked for, a CoreGraphics backing store is created and asked for. Nothing
// is inferred from the name of the operating system.
class MacProbeProvider final : public backend::IBackendProbeProvider {
 public:
  backend::BackendProbeReport probe(BackendId id,
                                    const SurfaceMetrics& metrics) const override;
};

// Creates the presentation bundle of the Mac platform for a presented size in
// pixels.
//
// The candidates of the chain are tried in the order of the chain. The first
// candidate that probes Ready and that really presents wins. `error` receives
// a human readable reason when no candidate works.
Result<MacPresent> create_mac_present(std::uint32_t width, std::uint32_t height,
                                       std::string* error);

#if defined(NEO_CG_TEST_SEAM)
// Test seam: creates the presentation bundle with an injected probe provider.
//
// The provider lets the verification harness walk the fallback order of the
// chain on a machine that really has a Metal device. It does not fake a
// device: the surface of the chosen path is still the real one of this
// machine. The production build has no such entry point.
Result<MacPresent> create_mac_present_with_provider(
    std::uint32_t width, std::uint32_t height,
    const backend::IBackendProbeProvider& provider, std::string* error);
#endif

// Connects the Mac presentation to the Mac screen layer.
//
// The configuration refers to the objects owned by `present`, so `present`
// must outlive the screen that uses the configuration. The frame source and
// the host window size stay the caller's.
Status configure_mac_screen(const MacPresent& present, ScreenConfig* config);

} // namespace neo::mac
