#pragma once

#include "mac_step.hpp"
#include "mac_vm.hpp"
#include "neo/render.hpp"
#include "osd_screen.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace neo::mac {

// The options of the X1 VM backend of the Mac shell.
//
// The backend owns the core VM of the Sharp X1turbo (src/vm/x1) and builds it
// on top of the OSD of the mac port. The core is not modified: the mac port
// links it and provides the OSD the core expects.
struct MacX1VmOptions {
  // The directory the core looks for the ROM files of the machine in.
  //
  // The core builds the path of the ROM files from the home directory of the
  // port: <home>/CommonSourceCodeProject/<program>/<file>. The home
  // directory of the mac port is the directory that holds the link named
  // "CommonSourceCodeProject" to the ROM directory of the machine.
  // Empty means the environment variable NEO_CSCP_X1_ROM_HOME is used, and
  // the current directory of the process when the variable is missing.
  std::string rom_home;
};

// The VM of the Mac shell, backed by the core X1turbo VM.
//
// The VM is the frame provider of the draw chain and the frame source of the
// screen layer: the frames the shell presents are the frames the core VM
// drew. The step of the VM drives the core by one frame and takes the
// snapshot of the framebuffer of the core afterwards.
class MacX1Vm final : public IMacVm, public IMacFrameTiming, public IMacVmState {
 public:
  // Creates the VM. The core VM is built and the OSD of the mac port is
  // attached to it.
  static Result<std::unique_ptr<IMacVm>> create(const MacX1VmOptions& options);

  ~MacX1Vm() override;

  // Advances the core VM by one frame and takes the snapshot of the frame.
  Status step() override;

  // State save/load through the core EMU::save_state / EMU::load_state
  // (FILEIO explicit serialization) without modifying core code.
  std::string state_config_name() const override;
  std::string default_state_file_path(int slot) const override;
  Status save_state_to_file(const std::string& file_path) override;
  Status load_state_from_file(const std::string& file_path) override;

  // The framebuffer of the core.
  Result<ScreenGeometry> query_geometry() const override;
  Status copy_rows(int first_row, int row_count, ByteBuffer* out) const override;
  PixelFormat native_format() const override;

  // The canonical frame of the draw chain.
  Result<FramePacket> frame() const override;
  std::uint64_t layout_generation() const override;
  std::uint64_t frame_sequence() const override;

  // The timing of the core.
  std::uint32_t frame_interval() const override;
  std::uint32_t frame_rate() const override;

  // The number of frames the core ran.
  std::uint64_t step_count() const;

  // The name of the machine of the core.
  const std::string& device_name() const;

  // Read-only core execution probes (main CPU PC and event manager clock)
  // for diagnostics and round-trip state restoration verification.
  std::uint32_t main_cpu_pc() const;
  std::uint32_t event_clock() const;

 private:
  MacX1Vm();
  Status refresh_snapshot();

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Registers the X1 VM backend into the registry of the Mac shell.
//
// The registration is the seam of the core VM: the shell asks the registry
// for a VM and the registry asks the backend for one. The call is idempotent.
void register_mac_vm_x1_backend(const MacX1VmOptions& options = MacX1VmOptions());

// Removes the X1 VM backend from the registry of the Mac shell.
void clear_mac_vm_x1_backend();

} // namespace neo::mac
