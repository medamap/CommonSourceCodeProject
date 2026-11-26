#include "mac_vm.hpp"

namespace neo::mac {
namespace {

// The registered VM backend of the shell.
MacVmFactory& registry() {
  static MacVmFactory factory;
  return factory;
}

} // namespace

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
