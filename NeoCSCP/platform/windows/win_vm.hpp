#pragma once

// VM owner of the Windows port (TEM-0420 slice 2).
//
// Creates the neutral core (`EMU`) the way the mac port does
// (`MacX1Vm::create`): the machine home is published through `cpp_homedir`,
// the config is initialized or loaded, then `new EMU()` boots the machine.
// One `run_frame()` drives the core by one frame (`EMU::run()` plus
// `EMU::draw_screen()`), the same two calls the mac step makes.
//
// The live device catalog (`catalog_json()`) walks
// `VM_TEMPLATE::first_device -> next_device` and declares every live device
// with identity only (type/instance key, meaning); the per-chip semantic
// details (regions, registers) of `mac_vm_device_catalog.cpp` are NOT
// ported in slice 2, so regions and registers are empty.  The JSON shape is
// the shared serializer (`serialize_semantic_catalog_json`), identical to
// the mac `device.catalog` payload minus the mac debugger appendix.
//
// This header includes no core header; the definitions are a neutral
// translation unit (through `win_core_bridge.hpp`).

#include <cstdint>
#include <memory>
#include <string>

class EMU;
class OSD;

namespace neo::win {

struct WinVmOptions {
  std::string home;
  std::string config_path;
};

class WinVm {
 public:
  ~WinVm();
  WinVm(const WinVm&) = delete;
  WinVm& operator=(const WinVm&) = delete;

  static std::unique_ptr<WinVm> create(const WinVmOptions& options,
                                       std::string* error);

  // Drives the core by one frame.  Returns false only when the core is gone.
  bool run_frame();

  // Live device catalog as one JSON object (never empty on success).
  std::string catalog_json();

  EMU* emu() const { return emu_.get(); }
  OSD* osd() const { return osd_; }

  std::uint64_t frame_count() const { return frame_count_; }
  std::uint64_t virtual_us() const { return virtual_us_; }

  std::uint32_t screen_width() const { return screen_width_; }
  std::uint32_t screen_height() const { return screen_height_; }
  const std::uint32_t* screen_pixels() const { return screen_pixels_; }
  std::uint32_t window_width() const;
  std::uint32_t window_height() const;

 private:
  WinVm() = default;

  std::unique_ptr<EMU> emu_;
  OSD* osd_ = nullptr;
  std::uint64_t frame_count_ = 0;
  std::uint64_t virtual_us_ = 0;
  std::uint64_t virtual_remainder_ = 0;
  std::uint32_t screen_width_ = 0;
  std::uint32_t screen_height_ = 0;
  const std::uint32_t* screen_pixels_ = nullptr;
};

}  // namespace neo::win
