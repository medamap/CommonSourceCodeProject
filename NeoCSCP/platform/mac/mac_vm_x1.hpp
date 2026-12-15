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
  // The core builds the path of the ROM files from the home directory of
  // the port: the application path of the port is the home directory
  // itself, so the ROM/FONT files are read from <home>/<file>, on the
  // same level as the media folders (DISK/, CART/, TAPE/, CD/, STATE/).
  // The CommonSourceCodeProject folder is neither needed nor created.
  // Empty means the environment variable NEO_CSCP_X1_ROM_HOME is used, and
  // the current directory of the process when the variable is missing.
  std::string rom_home;

  // Optional path to `{machine}.ini` (e.g. `.../x1turbo.ini`).
  // When non-empty, `MacX1Vm::create()` invokes the M4-generated `load_config()`
  // before constructing `EMU` so the core boots with persisted settings.
  // When empty, falls back to `mac_vm_startup_config_path()`, then the
  // environment variable `NEO_CSCP_X1_CONFIG_PATH`, and finally `initialize_config()`.
  std::string config_path;
};

// The VM of the Mac shell, backed by the core X1turbo VM.
//
// The VM is the frame provider of the draw chain and the frame source of the
// screen layer: the frames the shell presents are the frames the core VM
// drew. The step of the VM drives the core by one frame and takes the
// snapshot of the framebuffer of the core afterwards.
class MacX1Vm final : public IMacVm,
                      public IMacFrameTiming,
                      public IMacVmState,
                      public IMacVmConfig,
                      public IMacVmMemory,
                      public IMacVmControl,
                      public IMacVmDebugger,
                      public IMacVmSemantic,
		      public IMacVmRawCatalog,
                      public IMacVmMedia,
                      public IMacVmSound,
                      public IMacVmVBlank {
 public:
  // Creates the VM. The core VM is built and the OSD of the mac port is
  // attached to it.
  static Result<std::unique_ptr<IMacVm>> create(const MacX1VmOptions& options);

  ~MacX1Vm() override;

  // Advances the core VM by one frame and takes the snapshot of the frame.
  Status step() override;

  // The build-time features of the machine that decide the system icon set
  // (TEM-0255).  The features are the definitions the core was compiled
  // with, so no machine name is involved.
  MacSystemIconFeatures system_icon_features() const override;

  // TEM-0308: one-board microcomputer detection and active VM draw ranges.
  bool is_one_board_computer() const override;
  std::string board_variant_name() const override;
  int board_active_draw_ranges() const override;
  Status press_board_button(int index) override;

  // State save/load through the core EMU::save_state / EMU::load_state
  // (FILEIO explicit serialization) without modifying core code.
  std::string state_config_name() const override;
  std::string default_state_file_path(int slot) const override;
  Status save_state_to_file(const std::string& file_path) override;
  Status load_state_from_file(const std::string& file_path) override;

  // Core config read/write and `{machine}.ini` persistence backed by the
  // M4 persistent-pipeline generated config.cpp/config.h (TEM-0094).
  std::string config_name() const override;
  bool uses_generated_config() const override;
  std::string config_file_path() const override;
  Status load_core_config(const std::string& path) override;
  Status save_core_config(const std::string& path) const override;
  int device_menu_radio_limit(const std::string& field) const override;
  bool read_core_config_int(const std::string& field,
                            std::int32_t* value) const override;
  bool write_core_config_int(const std::string& field,
                             std::int32_t value) override;
  bool read_core_config_string(const std::string& field,
                               std::string* value) const override;
  bool write_core_config_string(const std::string& field,
                                const std::string& value) override;
  Status apply_core_config() override;

  // Raw memory observation through core's USE_DEBUGGER read_debug_data8
  // without modifying protected core code (TEM-0096).
  Generation memory_generation() const override;
  std::vector<MacVmMemoryTarget> list_memory_targets() const override;
  std::vector<MacVmRawDevice> list_raw_devices() const override;
  MacVmRawReadResult read_raw_memory(const std::string& target_key,
                                     std::uint64_t offset_bytes,
                                     std::uint64_t length_bytes) const override;
  MacVmRawReadResult read_raw_memory_with_options(
      const std::string& target_key, std::uint64_t offset_bytes,
      std::uint64_t length_bytes, bool permit_side_effects) const override;
  MacVmNamedStateReadResult read_named_state_value(
      const std::string& device_key,
      const std::string& variable_name) const override;

  // Operation commands (key delivery and resets) through the core EMU
  // without modifying protected core code (TEM-0097).
  Status vm_key_down(int legacy_code, bool repeat) override;
  Status vm_key_up(int legacy_code) override;
  Status vm_auto_key_send(const std::string& text) override;
  Status vm_auto_key_stop() override;
  Status vm_auto_key_status(bool* running,
                            std::uint32_t* pending_events) const override;
  Status vm_reset() override;
  Status vm_special_reset() override;
  bool vm_key_pressed(int legacy_code) const override;
  std::uint64_t vm_reset_count() const override;

  // The mode of the joystick system icon (TEM-0255).  The JoyKey mode
  // converts the keyboard input into joypad input and delivers it to the
  // core the way a host joypad would.
  Status vm_set_joystick_mode(MacJoystickMode mode) override;
  std::uint32_t vm_joystick_status(int device) const override;
  Status vm_set_mouse_enabled(bool enabled) override;

  // TEM-0233: the joypad and the mouse input of the control plane, and the
  // state of the I/O ports of the PSG.
  Status vm_set_joystick_input(int device, std::uint32_t status) override;
  void vm_set_physical_pads(const std::array<std::uint32_t,4>&) override;
  std::uint32_t vm_effective_pad(int device) const override;
  std::uint32_t vm_guest_core_pad(int device) const override;
  Status vm_set_mouse_input(std::int32_t dx, std::int32_t dy,
                            std::uint32_t buttons) override;
  Status vm_mouse_state(MacVmMouseState* out) const override;
  Status vm_psg_port_state(std::vector<MacVmPsgPortState>* out) const override;

  void set_debugger_wait_service(std::function<void()> service) override;
  std::vector<MacVmDebuggerTarget> debugger_targets() const override;
  Status debugger_set_target(const std::string& key) override;
  Status debugger_status(MacVmDebuggerStatus* out) const override;
  Status debugger_break_set(MacDebuggerBreakKind kind, std::uint32_t address,
      bool has_mask, std::uint32_t mask, bool check_point,
      std::uint32_t* out_id) override;
  Status debugger_break_clear(MacDebuggerBreakKind kind, std::uint32_t id,
      bool all) override;
  Status debugger_break_enable(MacDebuggerBreakKind kind, std::uint32_t id,
      bool all, bool enabled) override;
  Status debugger_break_list(MacDebuggerBreakKind kind,
      std::vector<MacVmDebuggerBreakpoint>* out) const override;
  Status debugger_halt() override;
  Status debugger_resume() override;
  Status debugger_step(std::uint32_t count) override;
  Status debugger_step_over() override;
  Status debugger_registers(std::string* out) const override;
  Status debugger_register_read(const std::string& name,
                                 std::string* out) const override;
  Status debugger_register_write(const std::string& name,
                                  std::uint32_t value) override;
  Status debugger_disassemble(std::uint32_t start, std::uint32_t end,
      std::vector<MacVmDebuggerInstruction>* out) const override;
  Status debugger_trace(std::uint32_t count,
      std::vector<MacVmDebuggerInstruction>* out) const override;
  Status debugger_symbols_load(const std::string& contents,
      std::size_t* out_count) override;
  Status debugger_symbols_list(std::vector<MacVmDebuggerSymbol>* out) const override;
  Status debugger_symbols_clear() override;
  bool debugger_take_break_hit(MacVmDebuggerHit* out) override;

  // DEVICE semantic declaration catalog aggregated via VM_TEMPLATE
  // without modifying protected core code (TEM-0098).
  const ISemanticProvider* semantic_provider() const override;
  ISemanticProvider* mutable_semantic_provider() override;
  Generation semantic_generation() const override;
  MachineKey semantic_machine_key() const override;
  std::vector<std::string> unsupported_semantic_devices() const override;

  Generation raw_catalog_generation() const override;
  Status raw_catalog_metadata(Generation generation,
                              std::vector<MacRawCatalogMetadata>* out) const override;
  MacRawCatalogTransfer raw_catalog_copy_out(Generation generation, const std::string& slot_id,
      std::uint64_t offset, std::uint64_t requested_bytes, ByteBuffer* out) const override;
  MacRawCatalogTransfer raw_catalog_copy_in(Generation generation, const std::string& slot_id,
      std::uint64_t offset, const ByteBuffer& input,
      const std::string& expected_sha256_hex) override;

  // TEM-0224 direct access mode (unsupported / no guarantee, opt-in only).
  bool raw_catalog_set_direct_access(bool enabled) override;
  bool raw_catalog_direct_access_enabled() const override;
  MacRawCatalogTransfer raw_catalog_direct_read(Generation generation, const std::string& slot_id,
      std::uint64_t offset, std::uint64_t requested_bytes, ByteBuffer* out) const override;
  MacRawCatalogTransfer raw_catalog_direct_write(Generation generation, const std::string& slot_id,
      std::uint64_t offset, const ByteBuffer& input) override;

  // TEM-0229: the VBlank edge of the guest display.
  bool vblank_available() const override;
  std::uint64_t vblank_sequence() const override;
  std::uint32_t vblank_clock() const override;
  std::uint64_t arm_vblank_edge(
      std::function<void(const MacVBlankEdge&)> callback) override;
  void cancel_vblank_edge(std::uint64_t token) override;
  void refresh_frame_snapshot() override;

  // Real media port (IMediaPort) wired to core EMU media functions according
  // to neo::media::MediaCatalog bindings (TEM-0126).
  media::MediaMachineProfile media_profile() const override;
  media::IMediaPort* media_port() override;
  const media::IMediaPort* media_port() const override;
  MacVmMediaActivity query_media_activity(media::MediaKind kind,
                                          std::uint32_t slot) const override;

  // Sound source wired to core VM_TEMPLATE::create_sound and OSD::update_sound
  // without modifying protected core code (TEM-0134).
  ISoundSource* sound_source() override;
  std::vector<std::string> sound_device_names() const override;
  Result<MacSoundDeviceVolume> sound_device_volume(std::size_t device) const override;
  Status set_sound_device_volume(std::size_t device,
                                 MacSoundDeviceVolume volume) override;
  std::uint32_t sound_sample_rate() const override;
  std::uint32_t sound_chunk_frames() const override;
  void attach_sound_sink(IMacSound* sound) override;

  // Read-only core media probes for verification and diagnostics.
  bool is_floppy_disk_inserted(int drv) const;
  int floppy_d88_bank_count(int drv) const;
  int floppy_d88_current_bank(int drv) const;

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
  std::string vm_device_name() const override { return device_name(); }

  // Read-only core execution probes (main CPU PC / next PC, event manager
  // clock, and active EMU sound sample rate) for diagnostics and verification.
  std::uint32_t main_cpu_pc() const;
  std::uint32_t main_cpu_next_pc() const;
  std::uint32_t event_clock() const;
  int emu_sound_rate() const;

 private:
  MacX1Vm();
  void refresh_core_device_bindings();
  Status refresh_snapshot();
  // TEM-0255: recomputes the joypad status word of the JoyKey mode and
  // hands it to the core.
  void refresh_joystick_status();
  // TEM-0233: the value the joystick interface of the machine drives into a
  // port of the PSG.
  std::uint32_t psg_port_input_value(int port) const;
  // TEM-0233: the pad input of a device, as the core OSD holds it, and the
  // word the core maps it onto.
  std::uint32_t psg_port_joy_word(int port) const;
  std::uint32_t psg_port_core_joy_word(int port) const;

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
