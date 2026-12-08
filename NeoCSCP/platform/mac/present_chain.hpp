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
//
// Every candidate of the chain presents its frames in the window: the
// software path of the Direct candidate draws the software buffer of the
// port in the window (present_host_appkit.mm).
enum class PresentationPath { Metal, CoreGraphics, Direct };

// Name of a presentation path.
const char* to_string(PresentationPath path);

// One candidate of the Mac chain.
//
// The chain has two halves and the candidate carries both of them: the pixel
// generator that composes the frame and the surface the finished frame is
// presented on. Direct is a pixel generator, not a presentation means: its
// surface is the software buffer of the port, and the view of the window
// draws that buffer.
struct MacChainEntry {
  // The pixel generator of the candidate.
  BackendId backend = BackendId::Direct;
  // The path the candidate presents on.
  PresentationPath path = PresentationPath::Direct;
  // True when the frames of the candidate are shown in a window.
  bool presents_in_window = true;
};

// The candidates of the Mac chain, in chain order.
//
// The order is Metal -> CoreGraphics -> Direct. GLES is not a candidate of
// the Mac chain and never enters it.
const std::vector<MacChainEntry>& mac_chain();

// The chain of the Mac platform as the backend ids of the shared selection
// base (neo::backend). The order is the chain order.
std::vector<BackendId> mac_chain_backend_ids();

// True when the Mac chain and the chain of the shared selection base are the
// same sequence. The two definitions must not drift apart.
bool mac_chain_matches_default_chain();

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

// The presentation path of a candidate of the Mac chain.
PresentationPath mac_path_of(BackendId id);

// The surface of a candidate of the Mac chain.
//
// The Metal candidate presents on the CAMetalLayer of the machine, the
// CoreGraphics candidate on a CoreGraphics backing store and the Direct
// candidate on the software buffer of the port.
Result<std::unique_ptr<ISurfacePort>> create_mac_surface(PresentationPath path,
                                                          std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::string* error);

// The pixel generator of a candidate of the Mac chain.
//
// The Metal candidate composes the frame on the GPU (the M4 Metal backend),
// the CoreGraphics candidate and the Direct candidate compose it on the CPU
// (the reference backend of render/direct.cpp). Direct is the pixel
// generator of the last resort of the chain.
std::unique_ptr<IRenderBackend> create_mac_backend(BackendId id);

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

// Resizes any surface belonging to the Mac chain (Metal, CoreGraphics, Direct).
Status resize_mac_surface(ISurfacePort* surface, std::uint32_t width, std::uint32_t height);

} // namespace neo::mac
