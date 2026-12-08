#pragma once

#include "neo/render.hpp"

#include "osd_screen.hpp"
#include "present_chain.hpp"
#include "render/backend.hpp"
#include "render/switch.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// The source of the canonical frame of the Mac chain.
//
// The chain presents the frame of the VM. The provider owns the content of
// the frame; the switch owns the surface metrics the frame is presented with.
// The provider must return the same snapshot while the snapshot is current:
// the switch presents the very same frame on the candidate before it commits.
// Snapshots may carry CPU layers or untextured draw commands. Backend-local
// texture handles cannot be reused across candidates.
class IMacFrameProvider {
 public:
  virtual ~IMacFrameProvider() = default;

  // The frame that is presented. The metrics of the packet are replaced by
  // the switch with the metrics of the surface the candidate was opened on.
  virtual Result<FramePacket> frame() const = 0;

  // The identity of the layout snapshot. It changes when the layout changes.
  virtual std::uint64_t layout_generation() const = 0;

  // The sequence of the current frame snapshot. It changes when the frame
  // itself changes, not when the frame is asked for again.
  virtual std::uint64_t frame_sequence() const = 0;
};

// The frame source of the switch base (neo::backend::IFrameSource).
//
// The switch base asks the frame source for the current snapshot; the source
// of the Mac chain is the provider of the host.
class MacFrameSource final : public backend::IFrameSource {
 public:
  explicit MacFrameSource(IMacFrameProvider* provider) : provider_(provider) {}

  Result<FramePacket> current_packet() const override;
  std::uint64_t layout_generation() const override;
  std::uint64_t frame_sequence() const override;

 private:
  IMacFrameProvider* provider_ = nullptr;
};

// The continuity witness of the Mac chain.
//
// A switch must not restart the VM state, the master clock or the audio
// (the rule of the M4 switch base). The host updates the counters it owns;
// the audio epoch can be bound to the sound layer of the port.
class MacContinuity final : public backend::IRuntimeContinuity {
 public:
  void set_vm_state_generation(std::uint64_t value) { vm_state_generation_ = value; }
  void set_clock_epoch(std::uint64_t value) { clock_epoch_ = value; }
  void set_audio_epoch(std::uint64_t value) { audio_epoch_ = value; }

  std::uint64_t vm_state_generation() const override { return vm_state_generation_; }
  std::uint64_t clock_epoch() const override { return clock_epoch_; }
  std::uint64_t audio_epoch() const override { return audio_epoch_; }

 private:
  std::uint64_t vm_state_generation_ = 0;
  std::uint64_t clock_epoch_ = 0;
  std::uint64_t audio_epoch_ = 0;
};

// The surface host of the Mac chain: one surface per candidate.
//
// The Metal candidate presents on the CAMetalLayer of the machine, the
// CoreGraphics candidate on a CoreGraphics backing store and the Direct
// candidate on the software buffer of the port. The switch controller owns
// the active and candidate surface handles returned by this host.
class MacSurfaceHost final : public backend::ISurfaceHost {
 public:
  Result<std::shared_ptr<ISurfacePort>> create_surface_for(BackendId id,
                                                            const SurfaceMetrics& metrics) override;
  Status release_surface(BackendId id) override;
  // The Mac surfaces are independent of each other: the Metal layer and the
  // CoreGraphics backing store can exist at the same time. The window shows
  // one of them, the window host rebinds after the switch has committed.
  bool allows_concurrent_surfaces() const override { return true; }

};

// A pixel generator of the Mac chain that can take part in a switch.
//
// The switch base declares its own extension (neo::backend::ISwitchableBackend)
// because the common backend interface has no quiesce verbs. The adapter
// wraps the pixel generator of the Mac chain and answers the two verbs of the
// extension: the frames of the CPU generator are finished when they are
// presented, the frames of the GPU generator are finished when the device
// confirmed the last presented frame.
class MacSwitchableBackend final : public backend::ISwitchableBackend {
 public:
  explicit MacSwitchableBackend(std::unique_ptr<IRenderBackend> inner)
      : inner_(std::move(inner)) {}

  ProbeResult probe(const SurfaceMetrics& metrics) const override;
  Status open(ISurfacePort& surface, const SurfaceMetrics& metrics, Generation generation) override;
  Result<TextureKey> upload(ImageView image) override;
  Status release_texture(TextureKey key) override;
  Result<PresentToken> render(const FramePacket& packet) override;
  Status present(PresentToken token) override;
  bool completed(PresentToken token) const override;
  Status close() override;

  // The switch extension.
  Status stop_new_submits() override;
  void resume_submits() override;
  bool fence_complete() const override;

 private:
  std::unique_ptr<IRenderBackend> inner_;
  std::optional<PresentToken> last_token_;
  bool stopped_ = false;
};

// The backend factory of the Mac chain.
//
// The factory creates the pixel generator of a candidate of the chain. The
// generator is always wrapped for the switch base, so a candidate can take
// part in a switch transaction.
class MacBackendFactory final : public IBackendFactory {
 public:
  Result<std::unique_ptr<IRenderBackend>> create(BackendId id, ISurfacePort& surface) override;
};

// The dependencies of the runtime switch of the Mac chain.
struct MacSwitchDeps {
  // Required. The source of the canonical frame.
  IMacFrameProvider* frames = nullptr;
  // Optional. The witness that the switch does not restart the runtime.
  MacContinuity* continuity = nullptr;
  // Optional. The screen layer that follows the switch and outlives it.
  MacScreen* screen = nullptr;
  // Optional. Requested initial backend (defaults to automatic Metal -> CG -> Direct).
  BackendRequest initial_backend{true, std::nullopt};
};

// The runtime switch of the Mac draw chain.
//
// The chain is Metal -> CoreGraphics -> Direct (the Direct candidate is the
// pixel generator of the last resort). The switch drives the M4 switch base
// (neo::backend::SwitchController) with the real candidates of the Mac chain:
//
//   * the initial candidate is chosen by walking the chain with the runtime
//     probes of the machine,
//   * switch_to() asks for an explicit candidate at runtime,
//   * switch_auto() asks for the chain again,
//   * on_device_lost() continues the chain behind the candidate that was lost.
//
// The requested backend and the effective backend are kept apart: a failed
// switch or a fallback never overwrites the request.
class MacRenderSwitch {
 public:
  ~MacRenderSwitch();

  // Creates the switch for a presented size in pixels. The candidates are
  // tried in the order of the chain; the first candidate that probes Ready
  // and that really presents wins. `error` receives a human readable reason
  // when no candidate works.
  static Result<std::unique_ptr<MacRenderSwitch>> create(std::uint32_t width,
                                                          std::uint32_t height,
                                                          const MacSwitchDeps& deps,
                                                          std::string* error);

#if defined(NEO_CG_TEST_SEAM)
  // Test seam: creates the switch with an injected probe provider.
  //
  // The provider lets the verification harness walk the fallback order of the
  // chain on a machine that really has a Metal device. It does not fake a
  // device: the surface of the chosen candidate is still the real one of this
  // machine. The production build has no such entry point.
  static Result<std::unique_ptr<MacRenderSwitch>> create_with_provider(
      std::uint32_t width, std::uint32_t height, const MacSwitchDeps& deps,
      const backend::IBackendProbeProvider& provider, std::string* error);
#endif

  // Switches to an explicit candidate at runtime and drives the transaction
  // to the end. The request is kept even when the switch falls back or
  // fails.
  Status switch_to(BackendId preferred);

  // Switches with an automatic request: the chain is walked from the front.
  Status switch_auto();

  // Resizes the active presentation surface and reopens the active backend
  // candidate at the new physical pixel size, preserving the requested backend
  // and runtime continuity.
  Status resize(std::uint32_t width, std::uint32_t height);

  // The device of the candidate in charge was lost. The chain continues
  // behind the lost candidate.
  Status on_device_lost();

  // The candidate in charge, or the last effective ID after an exhausted loss.
  BackendId effective_backend() const;
  // The path the frames are presented on.
  PresentationPath active_path() const;
  // The surface the frames are presented on.
  ISurfacePort* active_surface() const;
  // The pixel generator that is in charge.
  IRenderBackend* active_backend() const;
  // The metrics the pixel generator in charge was opened with.
  SurfaceMetrics active_metrics() const;
  // Why the candidates in front of the one in charge were not used.
  const std::vector<std::string>& fallback_reasons() const;
  // The request that was asked for. A fallback never overwrites it.
  const BackendRequest& requested() const;
  // The switch base.
  const backend::SwitchController& controller() const;

  // Connects the candidate in charge to the Mac screen layer.
  Status configure_screen(ScreenConfig* config) const;

 private:
  MacRenderSwitch();

  Status build(std::uint32_t width, std::uint32_t height,
               const backend::IBackendProbeProvider& provider, const MacSwitchDeps& deps,
               std::string* error);
  // Points the screen layer at the candidate that is in charge.
  Status finish_switch();

  std::unique_ptr<MacSurfaceHost> host_;
  std::unique_ptr<MacBackendFactory> factory_;
  std::unique_ptr<MacFrameSource> frames_;
  // The probe provider of the machine. The switch base keeps a pointer to it,
  // so the switch owns it.
  std::unique_ptr<backend::IBackendProbeProvider> provider_owner_;
  std::unique_ptr<backend::SwitchController> controller_;
  SurfaceMetrics metrics_{};
  MacScreen* screen_ = nullptr;
};

} // namespace neo::mac
