#include "backend.hpp"

#include <algorithm>
#include <sstream>

namespace neo::backend {
namespace {

Status status(Status::Code code, std::string detail) { return Status{code, std::move(detail)}; }

std::string join(const std::vector<std::string>& parts, const char* separator) {
  std::string out;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i != 0) out += separator;
    out += parts[i];
  }
  return out;
}

bool capability_missing(const RequiredCapabilities& required, const Capabilities& capabilities) {
  if (required.shader_effects && !capabilities.shader_effects) return true;
  if (required.bilinear && !capabilities.bilinear) return true;
  if (required.alpha && !capabilities.alpha) return true;
  if (required.per_pixel_mask && !capabilities.per_pixel_mask) return true;
  if (required.min_texture_width != 0 && capabilities.max_texture_width < required.min_texture_width) return true;
  if (required.min_texture_height != 0 && capabilities.max_texture_height < required.min_texture_height) return true;
  return false;
}

} // namespace

const char* to_string(BackendProbeState state) {
  switch (state) {
    case BackendProbeState::CompiledOut: return "CompiledOut";
    case BackendProbeState::Unavailable: return "Unavailable";
    case BackendProbeState::UnsupportedSurface: return "UnsupportedSurface";
    case BackendProbeState::MissingCapability: return "MissingCapability";
    case BackendProbeState::Ready: return "Ready";
    case BackendProbeState::DeviceLost: return "DeviceLost";
  }
  return "Unknown";
}

const char* to_string(BackendId id) {
  switch (id) {
    case BackendId::Metal: return "Metal";
    case BackendId::CoreGraphicsQuartz: return "CoreGraphicsQuartz";
    case BackendId::GLES31: return "GLES31";
    case BackendId::GLES20: return "GLES20";
    case BackendId::Vulkan: return "Vulkan";
    case BackendId::DirectX: return "DirectX";
    case BackendId::OpenGL: return "OpenGL";
    case BackendId::Direct: return "Direct";
  }
  return "Unknown";
}

const char* to_string(RenderPlatform platform) {
  switch (platform) {
    case RenderPlatform::Mac: return "Mac";
    case RenderPlatform::IOS: return "IOS";
    case RenderPlatform::Android: return "Android";
    case RenderPlatform::Windows: return "Windows";
    case RenderPlatform::Linux: return "Linux";
    case RenderPlatform::Wasm: return "Wasm";
    case RenderPlatform::BareMetal: return "BareMetal";
    case RenderPlatform::Unspecified: return "Unspecified";
  }
  return "Unknown";
}

bool chain_is_specified(RenderPlatform platform) {
  switch (platform) {
    case RenderPlatform::Mac:
    case RenderPlatform::IOS:
    case RenderPlatform::Android:
    case RenderPlatform::Windows:
      return true;
    case RenderPlatform::Linux:
    case RenderPlatform::Wasm:
    case RenderPlatform::BareMetal:
    case RenderPlatform::Unspecified:
      return false;
  }
  return false;
}

std::vector<BackendId> default_chain(RenderPlatform platform) {
  switch (platform) {
    case RenderPlatform::Mac:
      // The Mac chain of TEM-0082: Metal -> CoreGraphics -> Direct. GLES is
      // not part of the Mac chain; the old Mac compatibility is out of scope.
      return {BackendId::Metal, BackendId::CoreGraphicsQuartz, BackendId::Direct};
    case RenderPlatform::IOS:
      return {BackendId::Metal, BackendId::CoreGraphicsQuartz, BackendId::GLES31,
              BackendId::GLES20, BackendId::Direct};
    case RenderPlatform::Android:
      return {BackendId::Vulkan, BackendId::GLES31, BackendId::GLES20, BackendId::Direct};
    case RenderPlatform::Windows:
      return {BackendId::DirectX, BackendId::OpenGL, BackendId::Direct};
    case RenderPlatform::Linux:
    case RenderPlatform::Wasm:
    case RenderPlatform::BareMetal:
    case RenderPlatform::Unspecified:
      break;
  }
  // The chain of these platforms is unspecified by the design. Nothing is
  // borrowed from another platform here.
  return {};
}

bool chain_contains(const std::vector<BackendId>& chain, BackendId id) {
  return std::find(chain.begin(), chain.end(), id) != chain.end();
}

BackendProbeState classify_probe(const BackendProbeReport& report,
                                 const RequiredCapabilities& required,
                                 std::string& reason) {
  if (!report.compiled_in) {
    reason = report.detail.empty() ? "backend is not compiled into this build"
                                   : report.detail;
    return BackendProbeState::CompiledOut;
  }
  if (report.device_lost) {
    reason = report.detail.empty() ? "device backing the backend was lost"
                                    : report.detail;
    return BackendProbeState::DeviceLost;
  }
  if (!report.runtime_api_available) {
    reason = report.detail.empty() ? "runtime API or device is not available"
                                    : report.detail;
    return BackendProbeState::Unavailable;
  }
  if (!report.surface_supported) {
    reason = report.detail.empty() ? "backend cannot drive the requested surface"
                                    : report.detail;
    return BackendProbeState::UnsupportedSurface;
  }
  if (!report.missing_capabilities.empty()) {
    reason = "missing capability: " + join(report.missing_capabilities, ",");
    return BackendProbeState::MissingCapability;
  }
  if (capability_missing(required, report.capabilities)) {
    reason = "required capability is not satisfied by the probed backend";
    return BackendProbeState::MissingCapability;
  }
  reason = report.detail.empty() ? "runtime probe succeeded" : report.detail;
  return BackendProbeState::Ready;
}

SelectionOutcome select_backend(const BackendSelectionRequest& request,
                                 const IBackendProbeProvider& provider,
                                 const SurfaceMetrics& metrics) {
  SelectionOutcome outcome;
  outcome.requested = request.request;

  // Request shape: auto is automatic=true/preferred=null, an explicit choice
  // is automatic=false/preferred!=null. Anything else is InvalidArgument.
  if (request.request.automatic && request.request.preferred.has_value()) {
    outcome.status = status(Status::InvalidArgument,
                            "automatic request must not carry a preferred backend");
    return outcome;
  }
  if (!request.request.automatic && !request.request.preferred.has_value()) {
    outcome.status = status(Status::InvalidArgument,
                            "explicit request must carry a preferred backend");
    return outcome;
  }

  std::vector<BackendId> chain;
  if (chain_is_specified(request.platform)) {
    chain = default_chain(request.platform);
  } else {
    // Unspecified chain: an explicitly approved profile is required and the
    // chain of another platform is never borrowed.
    if (!request.profile.approved) {
      outcome.status = status(Status::InvalidArgument,
                              "fallback chain for this platform is unspecified; "
                              "an explicitly approved profile is required");
      return outcome;
    }
    if (request.profile.platform != request.platform) {
      outcome.status = status(Status::InvalidArgument,
                              "approved profile platform does not match the requested platform");
      return outcome;
    }
    if (request.profile.chain.empty()) {
      outcome.status = status(Status::InvalidArgument, "approved profile carries an empty chain");
      return outcome;
    }
    chain = request.profile.chain;
    const RenderPlatform others[] = {RenderPlatform::Mac, RenderPlatform::IOS,
                                     RenderPlatform::Android, RenderPlatform::Windows};
    for (RenderPlatform other : others) {
      if (default_chain(other) == chain) {
        outcome.status = status(Status::InvalidArgument,
                                "approved profile reuses the chain of another platform; "
                                "an explicit platform-specific chain is required");
        return outcome;
      }
    }
  }

  // Candidate order: an explicitly requested backend is tried first even when
  // it is not a member of the platform chain, then the chain members follow in
  // strict chain order. With `after`, the chain continues behind the given
  // backend.
  std::vector<BackendId> candidates;
  if (request.request.preferred.has_value()) {
    const BackendId preferred = *request.request.preferred;
    if (request.platform == RenderPlatform::Mac && !chain_contains(chain, preferred)) {
      const std::string reason = "the candidate is not part of the Mac chain";
      outcome.attempts.push_back({preferred, BackendProbeState::CompiledOut, reason});
      outcome.fallback_reasons.push_back(std::string(to_string(preferred)) + ": " + reason);
    } else {
      candidates.push_back(preferred);
    }
  }
  std::size_t start = 0;
  if (request.after.has_value()) {
    const auto found = std::find(chain.begin(), chain.end(), *request.after);
    if (found == chain.end()) {
      outcome.status = status(Status::InvalidArgument,
                              "continuation backend is not a member of the platform chain");
      return outcome;
    }
    start = static_cast<std::size_t>(std::distance(chain.begin(), found)) + 1;
  }
  for (std::size_t i = start; i < chain.size(); ++i) {
    if (chain[i] == request.request.preferred || chain[i] == request.skip) continue;
    candidates.push_back(chain[i]);
  }
  if (candidates.empty()) {
    outcome.status = status(Status::NoRenderableBackend, "no candidate remains in the chain");
    return outcome;
  }

  for (const BackendId id : candidates) {
    const BackendProbeReport report = provider.probe(id, metrics);
    std::string reason;
    const BackendProbeState state = classify_probe(report, request.required, reason);
    outcome.attempts.push_back(BackendCandidateAttempt{id, state, reason});
    if (state == BackendProbeState::Ready) {
      outcome.effective = id;
      outcome.status = Status{};
      return outcome;
    }
    std::ostringstream line;
    line << to_string(id) << ": " << to_string(state) << " (" << reason << ")";
    outcome.fallback_reasons.push_back(line.str());
  }

  outcome.status = status(Status::NoRenderableBackend,
                          "every candidate in the chain failed to probe Ready");
  return outcome;
}

BackendSelection to_common_selection(const SelectionOutcome& outcome) {
  BackendSelection selection;
  selection.requested = outcome.requested;
  selection.effective = outcome.effective.value_or(BackendId::Direct);
  selection.fallback_reasons = outcome.fallback_reasons;
  return selection;
}

Result<BackendId> backend_from_name(const std::string& name) {
  struct Entry { const char* text; BackendId id; };
  static const Entry entries[] = {
    {"metal", BackendId::Metal},
    {"coregraphicsquartz", BackendId::CoreGraphicsQuartz},
    {"gles31", BackendId::GLES31},
    {"gles20", BackendId::GLES20},
    {"vulkan", BackendId::Vulkan},
    {"directx", BackendId::DirectX},
    {"opengl", BackendId::OpenGL},
    {"direct", BackendId::Direct},
  };
  std::string lowered;
  lowered.reserve(name.size());
  for (const char c : name) {
    lowered += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  for (const auto& entry : entries) {
    if (lowered == entry.text) {
      return Result<BackendId>{Status{}, std::optional<BackendId>(entry.id)};
    }
  }
  if (lowered == "gles30") {
    // Q-GLES-01 stays open. GLES30 is not mapped onto GLES31 or vice versa.
    return Result<BackendId>{status(Status::InvalidArgument,
                                    "GLES30 is unresolved (Q-GLES-01); it is not substituted by GLES31"),
                             std::nullopt};
  }
  return Result<BackendId>{status(Status::InvalidArgument, "unknown backend name"), std::nullopt};
}

} // namespace neo::backend
