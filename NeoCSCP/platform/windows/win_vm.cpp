// VM owner of the Windows port (TEM-0420 slice 2).  See win_vm.hpp.
//
// Neutral translation unit (through `win_core_bridge.hpp`).

#include "win_vm.hpp"

#include "neo/semantic.hpp"
#include "neo/semantic_decoder.hpp"
#include "win_core_bridge.hpp"

#include <cctype>

namespace neo::win {
namespace {

std::string sanitize_key(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (std::isalnum(c) != 0) {
      out.push_back(static_cast<char>(std::tolower(c)));
    } else {
      out.push_back('_');
    }
  }
  if (out.empty()) out = "device";
  return out;
}

}  // namespace

WinVm::~WinVm() = default;

std::unique_ptr<WinVm> WinVm::create(const WinVmOptions& options,
                                     std::string* error) {
  std::string home = options.home;
  if (home.empty()) home = ".";
  while (home.size() > 1 &&
         (home.back() == '/' || home.back() == '\\')) {
    home.pop_back();
  }
  cpp_homedir = home;
  my_procname.clear();

  if (!options.config_path.empty()) {
    load_config(options.config_path.c_str());
  } else {
    initialize_config();
  }

  std::unique_ptr<WinVm> vm(new WinVm());
  vm->emu_.reset(new EMU());
  vm->osd_ = vm->emu_->get_osd();
  if (vm->osd_ == nullptr) {
    if (error != nullptr) *error = "the core VM has no OSD to draw into";
    return nullptr;
  }
  return vm;
}

bool WinVm::run_frame() {
  if (emu_ == nullptr || osd_ == nullptr) return false;
  emu_->run();
  emu_->draw_screen();
  ++frame_count_;
  // Virtual time advances with the duration of the frame (the fixed-point
  // rule of the mac stepper: the interval is in 1/1024 ms).
  std::uint32_t interval = static_cast<std::uint32_t>(emu_->get_frame_interval());
  if (interval == 0) interval = 17066u;
  virtual_remainder_ += static_cast<std::uint64_t>(interval) * 1000u;
  const std::uint64_t elapsed_us = virtual_remainder_ >> 10;
  virtual_remainder_ -= elapsed_us << 10;
  virtual_us_ += elapsed_us;
  screen_width_ = static_cast<std::uint32_t>(osd_->screen_width());
  screen_height_ = static_cast<std::uint32_t>(osd_->screen_height());
  screen_pixels_ =
      reinterpret_cast<const std::uint32_t*>(osd_->screen_buffer());
  return true;
}

std::string WinVm::catalog_json() {
  const MachineKey machine{"windows", CONFIG_NAME, "default"};
  SemanticCatalogBuilder builder(machine, /*generation=*/1);
  if (emu_ != nullptr && emu_->get_vm() != nullptr) {
    for (DEVICE* dev = emu_->get_vm()->first_device; dev != nullptr;
         dev = dev->next_device) {
      const char* raw = dev->get_device_name();
      const std::string name =
          (raw != nullptr && raw[0] != '\0') ? raw : "Device";
      const std::string stem = sanitize_key(name);
      DeviceDescriptor desc;
      desc.type_key = "core." + stem;
      desc.instance_key = stem + "_" + std::to_string(dev->this_device_id);
      desc.meaning = name;
      // Slice 2 declares identity only: regions and registers stay empty
      // until the per-chip declarators are ported.
      (void)builder.declare_device(desc);
    }
  }
  std::shared_ptr<const SemanticCatalog> catalog = builder.build();
  if (catalog == nullptr) return "{}";
  return serialize_semantic_catalog_json(*catalog);
}

std::uint32_t WinVm::window_width() const {
  if (emu_ == nullptr) return 0;
  const int width = emu_->get_vm_window_width();
  return width > 0 ? static_cast<std::uint32_t>(width) : 0;
}

std::uint32_t WinVm::window_height() const {
  if (emu_ == nullptr) return 0;
  const int height = emu_->get_vm_window_height();
  return height > 0 ? static_cast<std::uint32_t>(height) : 0;
}

}  // namespace neo::win
