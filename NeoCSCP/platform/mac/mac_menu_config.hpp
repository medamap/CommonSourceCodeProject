#pragma once

// The configuration of the menu of the Mac version.
//
// The menu of the emulator writes a part of the configuration of the core:
// the fields of the radio groups and of the check items of the menu.  The
// projection of this module holds exactly those fields, and it reads and
// writes the file of the configuration of the machine (`{machine}.ini`) with
// the section and key names of the configuration of the core, so that the
// file of the machine is the file the core reads and writes.
//
// The fields the core does not persist (the power of the processor, the
// full speed flag and the romaji to kana flag) stay in memory here, as
// they do in the core.

#include <cstdint>
#include <string>

#include "neo/menu.hpp"

namespace neo::mac {

class IMacVmConfig;

// The configuration the menu of the Mac version writes.
struct MacMenuConfig {
  // The power of the processor: the index of the member of the group of the
  // radio group of the control menu.
  std::int32_t cpu_power = 0;
  // True when the machine runs at the full speed.
  bool full_speed = false;
  // True when the virtual machine runs in the M1 read and write cycle.
  bool drive_vm_in_opecode = true;
  // True when the romaji to kana conversion is on.
  bool romaji_to_kana = false;
  // True when the scan lines of the machine are drawn.
  bool scan_line = false;
  // True when the mouse emulation is enabled (TEM-0232; persisted under
  // [Mouse] MouseEnabled in {machine}.ini because core has no mouse_enabled key).
  bool mouse_enabled = false;
  // The sensitivity of the mouse: the index of the member of the radio
  // group of the mouse.
  std::int32_t mouse_sensitivity = 5;
  // Mac wheel-only multiplier: index / 5.
  std::int32_t wheel_sensitivity = 5;
  // The filter of the screen: the value of the OSD of the Android build.
  std::int32_t shader_type = 0;
  // The dot of the filter of the screen: one when the dot is drawn.
  std::int32_t shader_dot = 0;
  // The superimposition of the filter of the screen.
  std::int32_t shader_superimpose = 0;
  // The margin of the top of the screen, in pixels (Android initial value: 90,
  // matching kDefaultTopMarginPx in mac_layout.hpp and android_main.cpp:1557).
  std::int32_t screen_top_margin = 90;
  // The margin of the bottom of the screen, in pixels (Android initial value: 60).
  std::int32_t screen_bottom_margin = 60;
  // The margins of the left and right of the screen, in pixels (TEM-0256,
  // same 0..270 in 30-px steps as top/bottom; default 0).
  std::int32_t screen_left_margin = 0;
  std::int32_t screen_right_margin = 0;
  // True when the top margin of the screen was explicitly specified by the
  // user (via the menu / mailbox path), or the file of the machine carried
  // the value key (or the marker key of the earlier Mac-only schema, read
  // once as the authority of the files those builds wrote).
  bool screen_top_margin_set = false;
  // True when the bottom margin of the screen was explicitly specified by the
  // user (via the menu / mailbox path), or the file of the machine carried
  // the value key (or the marker key of the earlier Mac-only schema, read
  // once as the authority of the files those builds wrote).
  bool screen_bottom_margin_set = false;
  // The size of the icons of the system of the screen: the index of the
  // member of the radio group.
  std::int32_t screen_vertical_system_iconsize = 6;
  // The size of the icons of the files of the screen.
  std::int32_t screen_horizontal_system_iconsize = 6;
  // The size of the icons of the files of the screen.
  std::int32_t screen_vertical_file_iconsize = 6;
  // The size of the icons of the files of the screen.
  std::int32_t screen_horizontal_file_iconsize = 6;
  // True when the sound of the machine is on.
  bool sound_on = true;
  // The frequency of the sound: the index of the member of the radio group.
  std::int32_t sound_frequency = 6;
  // The latency of the sound: the index of the member of the radio group.
  std::int32_t sound_latency = 1;
  // True when the sound of the machine is rendered strictly.
  bool sound_strict_rendering = true;
};

// The configuration of the menu as the port of the common layer.
//
// The port reads and writes the fields by the names of the fields of the
// configuration of the core, as the table of the actions names them.
class MacMenuConfigPort final : public neo::MenuConfigPort {
 public:
  explicit MacMenuConfigPort(MacMenuConfig* config,
                             IMacVmConfig* core_config = nullptr)
      : config_(config), core_config_(core_config) {}

  bool read(const std::string& field, std::int32_t* value) const override;
  bool write(const std::string& field, std::int32_t value) override;
  void set_loading(bool loading) { loading_ = loading; }

 private:
  MacMenuConfig* config_ = nullptr;
  IMacVmConfig* core_config_ = nullptr;
  bool loading_ = false;
};

// Synchronizes the core-owned fields (`scan_line`, `drive_vm_in_opecode`,
// `sound_frequency`, `sound_latency`, `sound_strict_rendering`, `cpu_power`,
// `full_speed`, `romaji_to_kana`) between `MacMenuConfig` and the VM's
// M4-generated core config (`IMacVmConfig`).
void sync_mac_menu_config_from_core(const IMacVmConfig& core_config,
                                    MacMenuConfig* config);
void sync_mac_menu_config_to_core(const MacMenuConfig& config,
                                  IMacVmConfig* core_config);

// Reads/writes ONLY the frontend-only GUI fields (`mouse_sensitivity`, `wheel_sensitivity`,
// `shader_*`, `screen_*`, `sound_on`) in `{machine}.ini`, leaving every core
// key owned by the M4-generated `load_config()`/`save_config()` untouched.
neo::Status read_mac_menu_frontend_config(const std::string& path,
                                          MacMenuConfig* config);
neo::Status write_mac_menu_frontend_config(const std::string& path,
                                           const MacMenuConfig& config);

// The path of the file of the configuration of the machine.
//
// The name of the file is the name of the machine and the suffix of the
// core: `x1turbo.ini` for the machine `x1turbo`.
std::string mac_menu_config_path(const std::string& directory,
                                 const std::string& machine);

// Reads the configuration of the machine from the file of the machine.
//
// A file that does not exist leaves the configuration as it is.  A file
// that cannot be parsed is an error.
neo::Status read_mac_menu_config(const std::string& path, MacMenuConfig* config);

// Writes the configuration of the machine to the file of the machine.
neo::Status write_mac_menu_config(const std::string& path, const MacMenuConfig& config);

} // namespace neo::mac
