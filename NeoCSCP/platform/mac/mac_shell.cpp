#include "mac_shell.hpp"

#include "mac_switch.hpp"
#include "osd_screen.hpp"

#include <cstdlib>
#include <cstring>
#include <functional>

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

// The provider of the draw list of the GUI.
//
// The provider is called by the screen layer after the backend is open.  It
// uploads the texture of the font atlas of the menu when the backend was
// reopened, and it builds the draw list of the menu for the generation of
// the surface.
class MacMenuProvider {
 public:
  MacMenuProvider(MacMenuController* menu, MacScreen* screen)
      : menu_(menu), screen_(screen) {}

  Result<std::shared_ptr<const DrawList>> operator()(Generation generation) {
    if (menu_ == nullptr || screen_ == nullptr) {
      return Result<std::shared_ptr<const DrawList>>{Status{}, std::nullopt};
    }
    const auto metrics = screen_->metrics();
    if (!metrics.status.ok() || !metrics.value.has_value()) {
      return Result<std::shared_ptr<const DrawList>>{metrics.status, std::nullopt};
    }
    // The texture of the atlas belongs to the generation of the backend: it
    // is uploaded again when the backend was reopened.
    if (atlas_generation_ != generation) {
      const MacFontAtlas& atlas = menu_->atlas();
      ImageView image{PixelFormat::Rgba8888, atlas.width(), atlas.height(),
                      atlas.width() * 4,
                      Bytes{atlas.pixels().data(), atlas.pixels().size()}};
      const auto uploaded = screen_->upload_texture(image);
      if (!uploaded.status.ok() || !uploaded.value.has_value()) {
        return Result<std::shared_ptr<const DrawList>>{
            uploaded.status.ok() ? Status{Status::Unavailable, "the atlas of the menu is empty"}
                                 : uploaded.status,
            std::nullopt};
      }
      atlas_ = *uploaded.value;
      atlas_generation_ = generation;
    }
    const Rect viewport{0, 0, static_cast<std::int32_t>(metrics.value->width_px),
                        static_cast<std::int32_t>(metrics.value->height_px)};
    const auto list = menu_->draw(generation, atlas_, viewport);
    if (!list.status.ok() || !list.value.has_value()) {
      return Result<std::shared_ptr<const DrawList>>{
          list.status.ok() ? Status{Status::Unavailable, "the menu has no draw list"} : list.status,
          std::nullopt};
    }
    return list;
  }

 private:
  MacMenuController* menu_ = nullptr;
  MacScreen* screen_ = nullptr;
  TextureKey atlas_{};
  Generation atlas_generation_ = 0;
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
  layout_policy_ = make_default_layout_policy();
  surface_policy_ = MacSurfacePolicy{};
  surface_policy_.retina_scale = options_.backing_scale > 0 ? options_.backing_scale : 1u;
  filter_settings_ = FilterSettings{};
  filter_settings_.color_vision = to_string(MacColorVisionMode::C);
  filter_settings_.sampling = Sampling::Nearest;
  screen_config.apply_layout = true;
  screen_config.layout_policy = layout_policy_;
  screen_config.surface_policy = surface_policy_;
  screen_config.filter_settings = filter_settings_;
  screen_config.file_icon_count = options_.file_icon_count;
  screen_config.system_icon_count = options_.system_icon_count;
  // The menu of the emulator.  The menu is optional: when the font of the
  // menu cannot be read, the shell keeps running without it and the reason
  // is kept for the report of the host.
  menu_error_.clear();
  menu_.reset();
  menu_actions_.reset();
  std::string machine_ini_path;
  if (!config_.machine.empty()) {
    std::string dir;
    const std::size_t slash = options_.config_path.find_last_of('/');
    if (slash != std::string::npos) {
      dir = options_.config_path.substr(0, slash);
    }
    machine_ini_path = mac_menu_config_path(dir, config_.machine);
  }
  menu_actions_ = MacMenuActions::create(machine_ini_path);
  if (config_.menu_enabled) {
    auto menu = MacMenuController::create(config_.menu_font_path, config_.menu_locale,
                                          static_cast<std::int32_t>(config_.menu_pixel_size));
    if (menu.status.ok() && menu.value.has_value()) {
      menu_ = std::move(*menu.value);
    } else {
      menu_error_ = menu.status.detail;
    }
  }
  if (menu_ != nullptr && menu_actions_ != nullptr) {
    MacMenuActions* actions = menu_actions_.get();
    menu_->set_state_hook([actions](const std::string& command, bool* radio) {
      if (radio != nullptr) *radio = actions->engine().is_radio(command);
      return actions->checked(command);
    });
    menu_->set_click_hook([this](const std::string& command) {
      if (menu_actions_ != nullptr) {
        (void)menu_actions_->click(command, menu_action_target_);
      }
    });
  }
  if (menu_ != nullptr) {
    auto provider = std::make_shared<MacMenuProvider>(menu_.get(), &screen_);
    screen_config.gui_provider = [provider](Generation generation) { return (*provider)(generation); };
  }

  const Status configured = chain_->configure_screen(&screen_config);
  if (!configured.ok()) return configured;
  const Status screen_status = screen_.initialize(screen_config);
  if (!screen_status.ok()) return screen_status;
  (void)screen_.update_layout();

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
    screen_.set_frame_composer({});
    const Status released = screen_.release();
    if (!released.ok()) result = released;
  }
  icons_wallpaper_.reset();
  chain_.reset();
  menu_.reset();
  menu_actions_.reset();
  vm_.reset();
  initialized_ = false;
  return result;
}

Status MacShell::resize_pixels(std::uint32_t width_px, std::uint32_t height_px,
                               std::uint32_t retina_scale) {
  if (!initialized_ || chain_ == nullptr || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  MacSurfacePolicy candidate_surface_policy = surface_policy_;
  if (retina_scale > 0) candidate_surface_policy.retina_scale = retina_scale;

  // Validate against TEM-0033 §5.9 BEFORE modifying the live surface so a
  // rejected resize retains the previous valid snapshot and surface intact.
  const auto geom = vm_->query_geometry();
  if (!geom.status.ok() || !geom.value.has_value()) return geom.status;
  const auto check = calculate_mac_layout_px(
      width_px, height_px, geom.value->screen_width, geom.value->screen_height,
      layout_policy_, candidate_surface_policy,
      options_.file_icon_count, options_.system_icon_count,
      screen_.layout_generation() + 1u);
  if (!check.status.ok()) {
    return check.status;
  }

  const Status resized = chain_->resize(width_px, height_px);
  if (!resized.ok()) return resized;
  surface_policy_ = candidate_surface_policy;
  const Status policy_status = screen_.set_surface_policy(surface_policy_);
  if (!policy_status.ok()) return policy_status;
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_surface_policy(surface_policy_);
    (void)icons_wallpaper_->cancel_captures();
    (void)icons_wallpaper_->update_layout(width_px, height_px,
                                          geom.value->screen_width, geom.value->screen_height);
  }
  const auto updated = screen_.update_layout();
  return updated.status;
}

Status MacShell::resize_window_points(std::uint32_t width_pt, std::uint32_t height_pt,
                                      std::uint32_t retina_scale) {
  if (width_pt == 0 || height_pt == 0 || retina_scale == 0) {
    return invalid("window points and retina scale must be positive");
  }
  const std::uint64_t width_px = static_cast<std::uint64_t>(width_pt) * retina_scale;
  const std::uint64_t height_px = static_cast<std::uint64_t>(height_pt) * retina_scale;
  if (width_px > 0x7FFFFFFFull || height_px > 0x7FFFFFFFull) {
    return invalid("surface dimensions overflow int32");
  }
  return resize_pixels(static_cast<std::uint32_t>(width_px),
                       static_cast<std::uint32_t>(height_px), retina_scale);
}

Status MacShell::set_layout_policy(const LayoutPolicy& policy) {
  if (!initialized_) return invalid("the shell is not initialized");
  const Status valid = validate_layout_policy(policy);
  if (!valid.ok()) return valid;
  layout_policy_ = policy;
  if (layout_policy_.digest.empty()) {
    layout_policy_.digest = layout_policy_digest(layout_policy_);
  }
  const Status applied = screen_.set_layout_policy(layout_policy_);
  if (!applied.ok()) return applied;
  if (icons_wallpaper_ != nullptr) {
    (void)icons_wallpaper_->set_layout_policy(layout_policy_);
  }
  return screen_.update_layout().status;
}

Status MacShell::apply_menu_layout_config() {
  if (!initialized_ || menu_actions_ == nullptr) {
    return invalid("menu actions are not initialized");
  }
  const auto policy = make_layout_policy_from_menu_config(menu_actions_->config());
  if (!policy.status.ok() || !policy.value.has_value()) return policy.status;
  return set_layout_policy(*policy.value);
}

Status MacShell::set_surface_policy(const MacSurfacePolicy& policy) {
  if (!initialized_) return invalid("the shell is not initialized");
  if (policy.retina_scale == 0) return invalid("retina scale must be positive");
  const auto geom = vm_->query_geometry();
  if (!geom.status.ok() || !geom.value.has_value()) return geom.status;
  std::uint32_t w = 0, h = 0;
  const Status sized = screen_.draw_size(&w, &h);
  if (!sized.ok()) return sized;
  const auto check = calculate_mac_layout_px(
      w, h, geom.value->screen_width, geom.value->screen_height,
      layout_policy_, policy, options_.file_icon_count, options_.system_icon_count,
      screen_.layout_generation() + 1u);
  if (!check.status.ok()) return check.status;
  surface_policy_ = policy;
  const Status applied = screen_.set_surface_policy(surface_policy_);
  if (!applied.ok()) return applied;
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_surface_policy(surface_policy_);
    (void)icons_wallpaper_->cancel_captures();
    (void)icons_wallpaper_->update_layout(w, h, geom.value->screen_width, geom.value->screen_height);
  }
  return screen_.update_layout().status;
}

Status MacShell::set_filter_settings(const FilterSettings& settings) {
  if (!initialized_) return invalid("the shell is not initialized");
  const Status applied = screen_.set_filter_settings(settings);
  if (!applied.ok()) return applied;
  filter_settings_ = settings;
  return Status{};
}

Status MacShell::set_color_vision_mode(MacColorVisionMode mode, bool apply_to_ui) {
  if (!initialized_) return invalid("the shell is not initialized");
  FilterSettings next = filter_settings_;
  next.color_vision = to_string(mode);
  next.ui_color_vision = apply_to_ui;
  return set_filter_settings(next);
}

void MacShell::set_progress(bool visible, std::uint32_t percent) {
  screen_.set_progress(visible, percent);
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_progress(visible, percent);
  }
}

Status MacShell::enable_icons_wallpaper(const gui::MachineIconCapabilities& capabilities) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  if (!icons_wallpaper_) {
    icons_wallpaper_.reset(new MacIconsWallpaperLayer());
  }
  const Status cfg_ok = icons_wallpaper_->configure_machine(capabilities);
  if (!cfg_ok.ok()) return cfg_ok;
  const Status pol_ok = icons_wallpaper_->set_layout_policy(layout_policy_);
  if (!pol_ok.ok()) return pol_ok;
  icons_wallpaper_->set_surface_policy(surface_policy_);
  attach_icons_wallpaper_to_screen(screen_, icons_wallpaper_.get());

  const auto geom = vm_->query_geometry();
  if (geom.status.ok() && geom.value.has_value()) {
    std::uint32_t w = 0, h = 0;
    if (screen_.draw_size(&w, &h).ok()) {
      (void)icons_wallpaper_->update_layout(w, h, geom.value->screen_width,
                                            geom.value->screen_height);
    }
  }
  return Status{};
}

} // namespace neo::mac
