#pragma once

#include "mac_switch.hpp"
#include "osd_screen.hpp"
#include "neo/render.hpp"

#include <functional>
#include <memory>
#include <string>

namespace neo::mac {

// The VM behind the Mac shell.
//
// The VM is the source of the frames the Mac chain presents and the object
// the step hook advances. The Mac port never constructs a VM itself: the VM
// module owns the creation of it, and the core VM is registered there.
//
// The VM is both the frame provider of the switch and the frame source of
// the screen layer, so the frames the shell presents are the frames of the
// VM.
class IMacVm : public IMacFrameProvider, public IVmFrameSource {
 public:
  ~IMacVm() override = default;

  // Advances the VM by one frame. The step hook of the shell calls it once
  // per frame of the display synchronization.
  virtual Status step() = 0;
};

// Optional state save/load capability of a Mac VM backend (TEM-0093).
//
// Backends that wrap the core EMU (such as MacX1Vm) implement this interface
// alongside IMacVm so the Mac state controller can trigger core FILEIO-based
// save_state/load_state without requiring mock/stub VMs to implement state I/O.
class IMacVmState {
 public:
  virtual ~IMacVmState() = default;

  // Core machine configuration identifier (e.g. "x1", "x1turbo") used as the
  // filename prefix for <config>.sta<slot> and <config>.scr<slot>.
  virtual std::string state_config_name() const = 0;

  // Core default path for state slot 0..9 (matching EMU::state_file_path).
  virtual std::string default_state_file_path(int slot) const = 0;

  // Saves the full VM state to `file_path` via core FILEIO serialization.
  virtual Status save_state_to_file(const std::string& file_path) = 0;

  // Loads the full VM state from `file_path` via core FILEIO deserialization
  // and refreshes the VM framebuffer snapshot to match the restored state.
  virtual Status load_state_from_file(const std::string& file_path) = 0;
};

// The factory that creates the VM of the Mac shell.
//
// The factory returns the failure of the VM module when no VM backend is
// registered, so the shell can report why the initialization path stopped.
using MacVmFactory = std::function<Result<std::unique_ptr<IMacVm>>()>;

// Registers the VM backend of the Mac shell.
//
// The registration is the seam of the core VM: the module that owns the core
// VM registers the factory that creates it, and the shell only asks the VM
// module for a VM.
void register_mac_vm_factory(MacVmFactory factory);

// Removes the registered VM backend.
void clear_mac_vm_factory();

// True when a VM backend is registered.
bool mac_vm_factory_registered();

// Creates the VM of the Mac shell with the registered factory.
Result<std::unique_ptr<IMacVm>> create_mac_vm();

} // namespace neo::mac
