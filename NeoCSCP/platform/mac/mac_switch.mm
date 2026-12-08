#include "mac_switch.hpp"

#include <limits>
#include <utility>

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

} // namespace

// ---------------------------------------------------------------------------
// MacFrameSource
// ---------------------------------------------------------------------------

Result<FramePacket> MacFrameSource::current_packet() const {
  if (provider_ == nullptr) {
    return Result<FramePacket>{status(Status::InvalidArgument, "the frame provider is missing"),
                                std::nullopt};
  }
  return provider_->frame();
}

std::uint64_t MacFrameSource::layout_generation() const {
  if (provider_ == nullptr) return 0;
  return provider_->layout_generation();
}

std::uint64_t MacFrameSource::frame_sequence() const {
  if (provider_ == nullptr) return 0;
  return provider_->frame_sequence();
}

// ---------------------------------------------------------------------------
// MacSurfaceHost
// ---------------------------------------------------------------------------

Result<std::shared_ptr<ISurfacePort>> MacSurfaceHost::create_surface_for(
    BackendId id, const SurfaceMetrics& metrics) {
  if (!backend::chain_contains(mac_chain_backend_ids(), id)) {
    return {status(Status::Unsupported, "the candidate is not part of the Mac chain"), std::nullopt};
  }
  auto surface = create_mac_surface(mac_path_of(id), metrics.width_px, metrics.height_px, nullptr);
  if (!surface.status.ok()) return {surface.status, std::nullopt};
  return {Status{}, std::shared_ptr<ISurfacePort>(std::move(*surface.value))};
}

// The controller holds the only owning references to these independent surfaces.
Status MacSurfaceHost::release_surface(BackendId) { return Status{}; }

// ---------------------------------------------------------------------------
// MacSwitchableBackend
// ---------------------------------------------------------------------------

ProbeResult MacSwitchableBackend::probe(const SurfaceMetrics& metrics) const {
  return inner_->probe(metrics);
}

Status MacSwitchableBackend::open(ISurfacePort& surface, const SurfaceMetrics& metrics,
                                   Generation generation) {
  stopped_ = false;
  last_token_.reset();
  return inner_->open(surface, metrics, generation);
}

Result<TextureKey> MacSwitchableBackend::upload(ImageView image) {
  return inner_->upload(image);
}

Status MacSwitchableBackend::release_texture(TextureKey key) {
  return inner_->release_texture(key);
}

Result<PresentToken> MacSwitchableBackend::render(const FramePacket& packet) {
  if (stopped_) {
    return {status(Status::Backpressure, "the backend is quiescing"), std::nullopt};
  }
  return inner_->render(packet);
}

Status MacSwitchableBackend::present(PresentToken token) {
  const Status result = inner_->present(token);
  if (result.ok()) last_token_ = token;
  return result;
}

bool MacSwitchableBackend::completed(PresentToken token) const {
  return inner_->completed(token);
}

Status MacSwitchableBackend::close() { return inner_->close(); }

Status MacSwitchableBackend::stop_new_submits() {
  stopped_ = true;
  return Status{};
}

void MacSwitchableBackend::resume_submits() { stopped_ = false; }

bool MacSwitchableBackend::fence_complete() const {
  if (!last_token_.has_value()) return true;
  return inner_->completed(*last_token_);
}

// ---------------------------------------------------------------------------
// MacBackendFactory
// ---------------------------------------------------------------------------

Result<std::unique_ptr<IRenderBackend>> MacBackendFactory::create(BackendId id,
                                                                   ISurfacePort& surface) {
  (void)surface;
  std::unique_ptr<IRenderBackend> generator = create_mac_backend(id);
  if (!generator) {
    return Result<std::unique_ptr<IRenderBackend>>{
        status(Status::Unsupported, "the candidate has no pixel generator in the Mac chain"),
        std::nullopt};
  }
  return Result<std::unique_ptr<IRenderBackend>>{
      Status{}, std::unique_ptr<IRenderBackend>(new MacSwitchableBackend(std::move(generator)))};
}

// ---------------------------------------------------------------------------
// MacRenderSwitch
// ---------------------------------------------------------------------------

MacRenderSwitch::MacRenderSwitch() = default;
MacRenderSwitch::~MacRenderSwitch() {
  if (auto* backend = active_backend()) {
    if (screen_) screen_->detach_render_path(backend);
    backend->close();
  }
}

Result<std::unique_ptr<MacRenderSwitch>> MacRenderSwitch::create(
    std::uint32_t width, std::uint32_t height, const MacSwitchDeps& deps, std::string* error) {
  std::unique_ptr<MacRenderSwitch> self(new MacRenderSwitch());
  // The probe provider of the machine is owned by the switch: the switch base
  // keeps a pointer to it for the whole life of the switch.
  self->provider_owner_ = std::make_unique<MacProbeProvider>();
  const Status built = self->build(width, height, *self->provider_owner_, deps, error);
  if (!built.ok()) {
    return Result<std::unique_ptr<MacRenderSwitch>>{built, std::nullopt};
  }
  return Result<std::unique_ptr<MacRenderSwitch>>{Status{}, std::move(self)};
}

#if defined(NEO_CG_TEST_SEAM)
Result<std::unique_ptr<MacRenderSwitch>> MacRenderSwitch::create_with_provider(
    std::uint32_t width, std::uint32_t height, const MacSwitchDeps& deps,
    const backend::IBackendProbeProvider& provider, std::string* error) {
  std::unique_ptr<MacRenderSwitch> self(new MacRenderSwitch());
  const Status built = self->build(width, height, provider, deps, error);
  if (!built.ok()) {
    return Result<std::unique_ptr<MacRenderSwitch>>{built, std::nullopt};
  }
  return Result<std::unique_ptr<MacRenderSwitch>>{Status{}, std::move(self)};
}
#endif

Status MacRenderSwitch::build(std::uint32_t width, std::uint32_t height,
                              const backend::IBackendProbeProvider& provider,
                              const MacSwitchDeps& deps, std::string* error) {
  if (width == 0 || height == 0 || width > std::numeric_limits<std::uint32_t>::max() / 4 ||
      height > std::numeric_limits<std::int32_t>::max()) {
    if (error != nullptr) *error = "the presented size exceeds renderer limits";
    return status(Status::InvalidArgument, "the presented size exceeds renderer limits");
  }
  if (deps.frames == nullptr) {
    if (error != nullptr) *error = "the frame provider is missing";
    return status(Status::InvalidArgument, "the frame provider is missing");
  }

  metrics_.width_px = width;
  metrics_.height_px = height;
  metrics_.logical_scale = Rational{1, 1};
  metrics_.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(width),
                                static_cast<std::int32_t>(height)};

  host_ = std::make_unique<MacSurfaceHost>();
  factory_ = std::make_unique<MacBackendFactory>();
  frames_ = std::make_unique<MacFrameSource>(deps.frames);
  screen_ = deps.screen;

  backend::SwitchDeps switch_deps;
  switch_deps.provider = &provider;
  switch_deps.factory = factory_.get();
  switch_deps.host = host_.get();
  switch_deps.continuity = deps.continuity;
  switch_deps.frames = frames_.get();
  controller_ = std::make_unique<backend::SwitchController>(switch_deps, nullptr, BackendId::Direct);
  const Status started = (!deps.initial_backend.automatic && deps.initial_backend.preferred.has_value())
                             ? switch_to(*deps.initial_backend.preferred)
                             : switch_auto();
  if (!started.ok() && error != nullptr) *error = started.detail;
  return started;
}

Status MacRenderSwitch::switch_to(BackendId preferred) {
  if (!controller_) return status(Status::InvalidArgument, "the switch is not initialized");
  // The presented size of the chain and the size the screen layer presents
  // at have to be the same: a candidate presents on a surface of one size.
  if (screen_ && screen_->initialized()) {
    std::uint32_t width = 0, height = 0;
    const auto sized = screen_->draw_size(&width, &height);
    if (!sized.ok()) return sized;
    if (width != metrics_.width_px || height != metrics_.height_px) {
      return status(Status::InvalidArgument,
                    "the presented size of the chain and of the screen layer differ");
    }
  }

  backend::SwitchRequest request;
  request.backend = BackendRequest{false, preferred};
  request.platform = backend::RenderPlatform::Mac;
  request.required = backend::RequiredCapabilities{};
  request.metrics = metrics_;

  const Status begun = controller_->begin(request);
  if (!begun.ok()) return begun;
  return finish_switch();
}

Status MacRenderSwitch::switch_auto() {
  backend::SwitchRequest request;
  request.backend = BackendRequest{true, std::nullopt};
  request.platform = backend::RenderPlatform::Mac;
  request.metrics = metrics_;

  const Status begun = controller_->begin(request);
  return begun.ok() ? finish_switch() : begun;
}

Status MacRenderSwitch::resize(std::uint32_t width, std::uint32_t height) {
  if (!controller_) return status(Status::InvalidArgument, "the switch is not initialized");
  if (width == 0 || height == 0 || width > std::numeric_limits<std::uint32_t>::max() / 4 ||
      height > std::numeric_limits<std::int32_t>::max()) {
    return status(Status::InvalidArgument, "the presented size exceeds renderer limits");
  }
  if (metrics_.width_px == width && metrics_.height_px == height) {
    return Status{};
  }
  const SurfaceMetrics previous_metrics = metrics_;
  const BackendRequest saved_request = controller_->requested();
  metrics_.width_px = width;
  metrics_.height_px = height;
  metrics_.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(width),
                               static_cast<std::int32_t>(height)};

  backend::SwitchRequest request;
  request.backend = saved_request;
  request.platform = backend::RenderPlatform::Mac;
  request.required = backend::RequiredCapabilities{};
  request.metrics = metrics_;

  const Status begun = controller_->begin(request);
  if (!begun.ok()) {
    metrics_ = previous_metrics;
    return begun;
  }
  const Status finished = finish_switch();
  if (!finished.ok()) {
    metrics_ = previous_metrics;
    return finished;
  }
  return Status{};
}

Status MacRenderSwitch::on_device_lost() {
  auto* lost_backend = active_backend();
  const Status started = controller_->on_device_lost();
  const Status result = started.ok() ? finish_switch() : started;
  if (screen_ && !active_backend()) screen_->detach_render_path(lost_backend);
  return result;
}

Status MacRenderSwitch::finish_switch() {
  const Status finished = controller_->run();
  if (!finished.ok()) return finished;
  if (screen_ && screen_->initialized()) {
    return screen_->adopt_render_path(active_backend(), active_surface(), active_metrics());
  }
  return finished;
}

BackendId MacRenderSwitch::effective_backend() const {
  if (!controller_) return BackendId::Direct;
  return controller_->effective_backend();
}

PresentationPath MacRenderSwitch::active_path() const {
  return mac_path_of(effective_backend());
}

ISurfacePort* MacRenderSwitch::active_surface() const {
  return controller_ ? controller_->active_surface() : nullptr;
}

IRenderBackend* MacRenderSwitch::active_backend() const {
  if (!controller_) return nullptr;
  return controller_->active_backend();
}

SurfaceMetrics MacRenderSwitch::active_metrics() const {
  if (!controller_) return metrics_;
  return controller_->active_metrics();
}

const std::vector<std::string>& MacRenderSwitch::fallback_reasons() const {
  return controller_->fallback_reasons();
}

const BackendRequest& MacRenderSwitch::requested() const {
  static const BackendRequest empty{};
  if (!controller_) return empty;
  return controller_->requested();
}

const backend::SwitchController& MacRenderSwitch::controller() const { return *controller_; }

Status MacRenderSwitch::configure_screen(ScreenConfig* config) const {
  if (config == nullptr) return status(Status::InvalidArgument, "the screen configuration is missing");
  IRenderBackend* backend = active_backend();
  if (backend == nullptr || active_surface() == nullptr) {
    return status(Status::InvalidArgument, "the Mac presentation is incomplete");
  }
  config->backend = backend;
  config->surface = active_surface();
  config->borrowed_metrics = active_metrics();
  return Status{};
}

} // namespace neo::mac
