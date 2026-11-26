#pragma once

#include "neo/render.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace neo::backend {

// Probe outcome of a single backend candidate. A backend is only Ready when the
// runtime probe actually observed the required capability; the mere presence of
// an API or an OS name is never sufficient (TEM-0026 design §8).
enum class BackendProbeState {
  CompiledOut,
  Unavailable,
  UnsupportedSurface,
  MissingCapability,
  Ready,
  DeviceLost
};

const char* to_string(BackendProbeState state);

// Name of a backend id. "CoreGraphicsQuartz" is one candidate, not two.
const char* to_string(BackendId id);

// Render platforms whose fallback chain is specified by the design. Linux,
// Wasm and bare-metal are deliberately absent: their chain is unspecified and
// requires an explicitly approved profile input.
enum class RenderPlatform {
  Mac,
  IOS,
  Android,
  Windows,
  Linux,
  Wasm,
  BareMetal,
  Unspecified
};

const char* to_string(RenderPlatform platform);

// True when the design fixes the chain order for this platform.
bool chain_is_specified(RenderPlatform platform);

// Strictly ordered fallback chain. Empty for platforms whose chain is not
// specified by the design.
std::vector<BackendId> default_chain(RenderPlatform platform);

// True when the id appears in the given chain.
bool chain_contains(const std::vector<BackendId>& chain, BackendId id);

// Capability set a candidate must satisfy before it may be selected.
struct RequiredCapabilities {
  bool shader_effects = false;
  bool bilinear = false;
  bool alpha = false;
  bool per_pixel_mask = false;
  std::uint32_t min_texture_width = 0;
  std::uint32_t min_texture_height = 0;
};

// Raw runtime observations of one candidate. The mechanism, not the candidate,
// turns these into a BackendProbeState.
struct BackendProbeReport {
  // Build-time availability. False means the backend is not part of this build.
  bool compiled_in = false;
  // Runtime observation of the platform API / device. Never inferred from the
  // OS name alone by this layer.
  bool runtime_api_available = false;
  // Runtime observation that the current surface can be driven by the backend.
  bool surface_supported = false;
  // The device backing this candidate was lost.
  bool device_lost = false;
  Capabilities capabilities{};
  // Capabilities the candidate itself reports as absent.
  std::vector<std::string> missing_capabilities;
  std::string detail;
};

// Maps a raw report to a probe state and writes a human readable reason.
// Precedence: CompiledOut, DeviceLost, Unavailable, UnsupportedSurface,
// MissingCapability, Ready.
BackendProbeState classify_probe(const BackendProbeReport& report,
                                 const RequiredCapabilities& required,
                                 std::string& reason);

// Source of runtime probe observations for every candidate backend.
class IBackendProbeProvider {
 public:
  virtual ~IBackendProbeProvider() = default;
  virtual BackendProbeReport probe(BackendId id, const SurfaceMetrics& metrics) const = 0;
};

// Explicitly approved chain input for platforms whose chain is unspecified.
// It is never derived from another platform's chain.
struct BackendChainProfile {
  RenderPlatform platform = RenderPlatform::Unspecified;
  std::vector<BackendId> chain;
  bool approved = false;
};

// A selection request. `request` follows the design contract: automatic=true
// with preferred=null means auto, automatic=false with a non-null preferred
// means an explicit choice; every other combination is InvalidArgument.
struct BackendSelectionRequest {
  BackendRequest request{};
  RenderPlatform platform = RenderPlatform::Unspecified;
  BackendChainProfile profile{};
  RequiredCapabilities required{};
  // When set, the search starts after this backend in the chain. Used to build
  // the next candidate after a device loss.
  std::optional<BackendId> after;
  // A preferred candidate already tried before the automatic chain.
  std::optional<BackendId> skip;
};

// One probed candidate, in the order it was tried.
struct BackendCandidateAttempt {
  BackendId id = BackendId::Direct;
  BackendProbeState state = BackendProbeState::Unavailable;
  std::string reason;
};

// Result of a selection. `requested` is preserved verbatim even when the
// selection failed; `effective` is empty on failure. The two are never
// conflated and a failure never overwrites the persisted request.
struct SelectionOutcome {
  Status status{};
  BackendRequest requested{};
  std::optional<BackendId> effective;
  std::vector<std::string> fallback_reasons;
  std::vector<BackendCandidateAttempt> attempts;
};

// Runs the chain selection for one request.
SelectionOutcome select_backend(const BackendSelectionRequest& request,
                                 const IBackendProbeProvider& provider,
                                 const SurfaceMetrics& metrics);

// Maps the outcome onto the accepted common selection record.
BackendSelection to_common_selection(const SelectionOutcome& outcome);

// Parses a backend name. Unknown names are InvalidArgument. "GLES30" is not
// resolved (Q-GLES-01) and is never silently mapped onto GLES31.
Result<BackendId> backend_from_name(const std::string& name);

} // namespace neo::backend
