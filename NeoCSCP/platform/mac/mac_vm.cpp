#include "mac_vm.hpp"

namespace neo::mac {
namespace {

// The registered VM backend of the shell.
MacVmFactory& registry() {
  static MacVmFactory factory;
  return factory;
}

std::string& startup_config_path_storage() {
  static std::string path;
  return path;
}

} // namespace

void set_mac_vm_startup_config_path(const std::string& path) {
  startup_config_path_storage() = path;
}

const std::string& mac_vm_startup_config_path() {
  return startup_config_path_storage();
}

void register_mac_vm_factory(MacVmFactory factory) { registry() = std::move(factory); }

void clear_mac_vm_factory() { registry() = nullptr; }

bool mac_vm_factory_registered() { return static_cast<bool>(registry()); }

Result<std::unique_ptr<IMacVm>> create_mac_vm() {
  if (!mac_vm_factory_registered()) {
    return {Status{Status::Unsupported,
                   "no VM backend is registered for the Mac shell"},
            std::nullopt};
  }
  return registry()();
}

} // namespace neo::mac
