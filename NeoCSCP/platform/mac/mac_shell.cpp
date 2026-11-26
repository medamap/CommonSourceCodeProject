#include "mac_shell.hpp"

#include "mac_switch.hpp"
#include "osd_screen.hpp"

#include <cstdlib>
#include <cstring>

namespace neo::mac {
namespace {

Status invalid(const std::string& detail) { return Status{Status::InvalidArgument, detail}; }

// The VM of the shell seen by the step boundary.
//
// The adapter drives the VM of the shell by one frame and reports the timing
// of the machine when the VM implements IMacFrameTiming.
class MacStepVmAdapter final : public IMacStepVm {
 public:
  explicit MacStepVmAdapter(IMacVm* vm) : vm_(vm) {}

  Status run_frame() override {
    if (vm_ == nullptr) return {Status::InvalidArgument, "the step has no VM"};
    return vm_->step();
  }

  std::uint32_t frame_interval() const override {
    if (vm_ == nullptr) return 0;
    const auto* timing = dynamic_cast<const IMacFrameTiming*>(vm_);
    return timing != nullptr ? timing->frame_interval() : 0;
  }

  std::uint32_t frame_rate() const override {
    if (vm_ == nullptr) return 0;
    const auto* timing = dynamic_cast<const IMacFrameTiming*>(vm_);
    return timing != nullptr ? timing->frame_rate() : 0;
  }

 private:
  IMacVm* vm_ = nullptr;
};

// The screen layer of the shell seen by the step boundary.
//
// The presenter of the step boundary shows the frame of the VM through the
// screen layer of the shell.
class MacStepPresenterAdapter final : public IMacStepPresenter {
 public:
  explicit MacStepPresenterAdapter(MacScreen* screen) : screen_(screen) {}

  Status present_frame() override {
    if (screen_ == nullptr) return {Status::InvalidArgument, "the step has no presenter"};
    return screen_->draw_screen();
  }

  std::uint64_t presented_frames() const override {
    return screen_ != nullptr ? screen_->presented_frames() : 0;
  }

 private:
  MacScreen* screen_ = nullptr;
};

} // namespace

const char* to_string(MacInitStep step) {
  switch (step) {
    case MacInitStep::Config: return "config";
    case MacInitStep::Vm: return "vm";
    case MacInitStep::Render: return "render";
  }
  return "unknown";
}

Status parse_mac_shell_options(int argc, const char* const* argv,
                               MacShellOptions* options, std::string* error) {
  if (options == nullptr) return invalid("the shell options are missing");
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index] != nullptr ? argv[index] : "";
    const bool has_value = index + 1 < argc;
    if (argument == "--config") {
      if (!has_value) {
        if (error != nullptr) *error = "--config needs a path";
        return invalid("--config needs a path");
      }
      options->config_path = argv[++index];
    } else if (argument == "--machine") {
      if (!has_value) {
        if (error != nullptr) *error = "--machine needs a name";
        return invalid("--machine needs a name");
      }
      options->machine = argv[++index];
    } else if (argument == "--width" || argument == "--height") {
      if (!has_value) {
        if (error != nullptr) *error = argument + " needs a number";
        return invalid(argument + " needs a number");
      }
      const std::string value = argv[++index];
      const long parsed = std::strtol(value.c_str(), nullptr, 10);
      if (parsed <= 0) {
        if (error != nullptr) *error = argument + " needs a positive number";
        return invalid(argument + " needs a positive number");
      }
      if (argument == "--width") {
        options->default_width = static_cast<std::uint32_t>(parsed);
      } else {
        options->default_height = static_cast<std::uint32_t>(parsed);
      }
    } else if (argument == "--windowed") {
      options->fullscreen = false;
    } else {
      if (error != nullptr) *error = "unknown option: " + argument;
      return invalid("unknown option: " + argument);
    }
  }
  return Status{};
}

MacShell::MacShell() = default;

MacShell::~MacShell() { shutdown(); }

Result<std::unique_ptr<MacShell>> MacShell::create(const MacShellOptions& options) {
  auto shell = std::unique_ptr<MacShell>(new MacShell());
  shell->options_ = options;
  return {Status{}, std::move(shell)};
}

std::uint32_t MacShell::window_width() const {
  if (config_.window_width != 0) return config_.window_width;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  if (options_.geometry != nullptr &&
      options_.geometry->host_pixel_size(config_.fullscreen, &width, &height).ok() &&
      width != 0) {
    return width;
  }
  return options_.default_width;
}

std::uint32_t MacShell::window_height() const {
  if (config_.window_height != 0) return config_.window_height;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  if (options_.geometry != nullptr &&
      options_.geometry->host_pixel_size(config_.fullscreen, &width, &height).ok() &&
      height != 0) {
    return height;
  }
  return options_.default_height;
}

ISurfacePort* MacShell::active_surface() const {
  return chain_ != nullptr ? chain_->active_surface() : nullptr;
}

PresentationPath MacShell::active_path() const {
  return chain_ != nullptr ? chain_->active_path() : PresentationPath::Direct;
}

Status MacShell::initialize() {
  init_trace_.clear();
  step_count_ = 0;
  last_error_.clear();
  initialized_ = false;
  stepper_.reset();

  // 1. The configuration of the shell.
  std::string error;
  const Status config_status =
      load_mac_shell_config(options_.config_path, &config_, &error);
  if (!config_status.ok()) return config_status;
  if (!options_.machine.empty()) config_.machine = options_.machine;
  init_trace_.push_back(MacInitStep::Config);

  // 2. The VM.
  auto vm = create_mac_vm();
  if (!vm.status.ok()) return vm.status;
  if (!vm.value.has_value()) {
    return {Status::Unsupported, "the VM module returned no VM"};
  }
  vm_ = std::move(*vm.value);
  init_trace_.push_back(MacInitStep::Vm);

  // 3. The render chain.
  const std::uint32_t width = window_width();
  const std::uint32_t height = window_height();
  MacSwitchDeps deps;
  deps.frames = vm_.get();
  deps.continuity = &continuity_;
  deps.screen = &screen_;
  auto chain = MacRenderSwitch::create(width, height, deps, &error);
  if (!chain.status.ok()) {
    if (!error.empty()) return {chain.status.code, error};
    return chain.status;
  }
  if (!chain.value.has_value()) {
    return {Status::NoRenderableBackend,
            "the render chain of the Mac version could not be opened"};
  }
  chain_ = std::move(*chain.value);

  ScreenConfig screen_config;
  screen_config.source = vm_.get();
  screen_config.mode = config_.fullscreen ? WindowMode::Fullscreen : WindowMode::Window;
  // The frame is presented on the whole host surface, so the presented size
  // is the size of the surface the chain was opened on.
  screen_config.fullscreen_stretch = FullscreenStretch::Fill;
  screen_config.host_window_width = width;
  screen_config.host_window_height = height;
  const Status configured = chain_->configure_screen(&screen_config);
  if (!configured.ok()) return configured;
  const Status screen_status = screen_.initialize(screen_config);
  if (!screen_status.ok()) return screen_status;

  // 4. The stepper: the step based main loop of the Mac version.
  //
  // The stepper is the whole main loop of one frame. It owns no loop: the
  // display synchronization of the host calls its step once per tick.
  step_vm_ = std::unique_ptr<IMacStepVm>(new MacStepVmAdapter(vm_.get()));
  step_presenter_ = std::unique_ptr<IMacStepPresenter>(new MacStepPresenterAdapter(&screen_));
  MacStepper::Deps stepper_deps;
  stepper_deps.vm = step_vm_.get();
  stepper_deps.presenter = step_presenter_.get();
  stepper_deps.clock = options_.clock;
  stepper_deps.hooks = options_.hooks;
  stepper_ = std::unique_ptr<MacStepper>(new MacStepper(stepper_deps));

  init_trace_.push_back(MacInitStep::Render);
  initialized_ = true;
  return Status{};
}

Status MacShell::step() {
  if (!initialized_) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  if (stepper_ == nullptr) {
    return {Status::InvalidArgument, "the shell has no stepper"};
  }
  // The step of the stepper is the whole main loop of one frame: the VM is
  // driven, the frame boundary is crossed, the speed control decides whether
  // the frame is presented, and the control plane is served.
  const Status status = stepper_->step();
  if (!status.ok()) {
    last_error_ = status.detail;
    return status;
  }
  last_error_.clear();
  ++step_count_;
  return Status{};
}

MacMessageQueue* MacShell::inbox() {
  return stepper_ != nullptr ? &stepper_->inbox() : nullptr;
}

MacMessageQueue* MacShell::outbox() {
  return stepper_ != nullptr ? &stepper_->outbox() : nullptr;
}

MacSpeedMode MacShell::speed_mode() const {
  return stepper_ != nullptr ? stepper_->speed_mode() : MacSpeedMode::RealTime;
}

void MacShell::set_speed_mode(MacSpeedMode mode) {
  if (stepper_ != nullptr) stepper_->set_speed_mode(mode);
}

std::uint64_t MacShell::frame_count() const {
  return stepper_ != nullptr ? stepper_->frame_count() : 0;
}

std::uint64_t MacShell::skipped_frames() const {
  return stepper_ != nullptr ? stepper_->skipped_frames() : 0;
}

std::uint64_t MacShell::virtual_ms() const {
  return stepper_ != nullptr ? stepper_->virtual_ms() : 0;
}

Status MacShell::shutdown() {
  Status result;
  stepper_.reset();
  step_vm_.reset();
  step_presenter_.reset();
  if (screen_.initialized()) {
    const Status released = screen_.release();
    if (!released.ok()) result = released;
  }
  chain_.reset();
  vm_.reset();
  initialized_ = false;
  return result;
}

} // namespace neo::mac
