#pragma once

#include <array>

#include "mac_switch.hpp"
#include "mac_vm_raw_state.hpp"
#include "osd_screen.hpp"
#include "osd_sound.hpp"
#include "neo/media.hpp"
#include "neo/render.hpp"
#include "neo/semantic.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// The build-time features of the machine that decide the system icon set
// (TEM-0255).
//
// The features are the definitions the core compiles the machine with
// (USE_JOYSTICK, USE_MOUSE and the conditions of the PCG), so the set of
// the system icons follows the original per machine without naming a
// machine anywhere.
struct MacSystemIconFeatures {
  // The machine has a joystick (the original shows the JOYSTICK icon under
  // `#ifdef USE_JOYSTICK`).
  bool has_joystick = false;
  // The machine has a mouse (the original shows the MOUSE icon under
  // `#ifdef USE_MOUSE`).
  bool has_mouse = false;
  // The machine has a PCG (the original shows the PCG icon for the MZ-80K /
  // MZ-1200 / MZ-700 and for the PC-8801 with the PCG-8100).
  bool has_pcg = false;
  // The bit of the core dipswitch the PCG toggle flips (-1: no PCG).
  //
  // The original uses bit 0 for the MZ-80K / MZ-1200 / MZ-700 and bit 3 for
  // the PCG-8100 of the PC-8801 (src/Android/android_main.cpp, switchPCG).
  int pcg_dipswitch_bit = -1;
  std::size_t joystick_ports = 0;
};

// The mode of the joystick system icon (TEM-0255).
//
// The joystick icon of the original is the enable/disable of the joypad, and
// this port keeps that meaning:
//
//   NotPermitted: the joypad input does not reach the emulator.
//   Permitted:    the joypad input reaches the emulator.
//   JoyKey:       the keyboard input is converted into joypad input.
enum class MacJoystickMode : std::uint8_t {
  NotPermitted = 0,
  Permitted,
  JoyKey,
};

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

  // The human-readable device name of the running machine (from DEVICE_NAME,
  // e.g. "SHARP X1turbo", "NEC PC-8801MA", "SHARP MZ-700 (NTSC)").
  virtual std::string vm_device_name() const { return {}; }

  // The build-time features of the machine that decide the system icon set
  // (TEM-0255).
  //
  // The backend reports the definitions the core was compiled with, so the
  // shell derives the icon set from the machine itself and not from a name.
  virtual MacSystemIconFeatures system_icon_features() const { return {}; }

  // TEM-0308: build-time one-board microcomputer capabilities derived from
  // ONE_BOARD_MICRO_COMPUTER / CONFIG_NAME / MAX_DRAW_RANGES in the core.
  virtual bool is_one_board_computer() const { return false; }
  virtual std::string board_variant_name() const { return {}; }
  // Active number of vm_ranges[] drawn by the core (< 0 means all enabled
  // vm-screen-buffer layers in the BoardDocument are active).
  virtual int board_active_draw_ranges() const { return -1; }
  // Completed board click, matching Windows BN_CLICKED -> EMU::press_button.
  // The index is the resource/table index; no virtual key profile is invented.
  virtual Status press_board_button(int index) {
    (void)index;
    return {Status::Unsupported, "VM has no board buttons"};
  }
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

// Optional core config capability of a Mac VM backend (TEM-0094).
//
// Backends that wrap the core EMU and link the M4 persistent-pipeline
// generated config.cpp/config.h implement this interface alongside IMacVm so
// the Mac shell and menu actions read/write the generated `config_t config`
// and persist `{machine}.ini` through generated `load_config()`/`save_config()`
// without coupling shell/menu translation units to core headers.
class IMacVmConfig {
 public:
  virtual ~IMacVmConfig() = default;

  // Core machine configuration identifier (e.g. "x1turbo") used for `{machine}.ini`.
  virtual std::string config_name() const = 0;

  // True when the VM backend was built with the M4 generated config.cpp/config.h.
  virtual bool uses_generated_config() const = 0;

  // Currently bound `{machine}.ini` path (empty when running in memory only).
  virtual std::string config_file_path() const = 0;

  // Loads `{machine}.ini` through generated `load_config()` and applies it to
  // the running core EMU (`update_config()`).
  virtual Status load_core_config(const std::string& path) = 0;

  // Saves core `config` to `{machine}.ini` through generated `save_config()`.
  virtual Status save_core_config(const std::string& path) const = 0;

  // Number of choices the compiled core exposes for a Device radio field.
  virtual int device_menu_radio_limit(const std::string&) const { return 0; }

  // Reads or writes an integer/boolean field of core `config_t` by canonical name.
  virtual bool read_core_config_int(const std::string& field,
                                    std::int32_t* value) const = 0;
  virtual bool write_core_config_int(const std::string& field,
                                     std::int32_t value) = 0;

  // Reads or writes a string field of core `config_t` by canonical name.
  virtual bool read_core_config_string(const std::string& field,
                                       std::string* value) const = 0;
  virtual bool write_core_config_string(const std::string& field,
                                        const std::string& value) = 0;

  // Propagates in-memory core `config` changes into the running core EMU.
  virtual Status apply_core_config() = 0;
};

// Descriptor for one raw-readable address space exposed by a Mac VM backend
// (TEM-0096). Used as the raw-read fallback when a device/region is not
// declared in an attached DEVICE semantic catalog.
struct MacVmMemoryTarget {
  std::string key;
  std::string device_name;
  std::int32_t device_id = -1;
  std::uint64_t size_bytes = 0;
  bool is_cpu = false;
  std::string address_space = "data";
  bool read_requires_side_effects = false;
};

// One mechanically enumerated VM_TEMPLATE device registration.
struct MacVmRawDevice {
  std::string instance_key;
  std::string device_name;
  std::int32_t device_id = -1;
  bool is_cpu = false;
  std::vector<MacVmMemoryTarget> memory_spaces;
  std::vector<MacVmNamedStateValue> state_values;
  std::string no_readable_state_reason;
};

// Outcome of a raw memory read from a Mac VM backend.
// When 0 < byte_count < logical_length_bytes, `data` contains only the valid
// prefix bytes (never zero-filled past the end of the target space) and
// `status` records the reason for the partial read.
struct MacVmRawReadResult {
  Status status;
  std::uint64_t logical_length_bytes = 0;
  std::uint64_t byte_count = 0;
  ByteBuffer data;
  std::string resolved_target_key;
  std::string resolved_device_name;
  std::uint64_t target_size_bytes = 0;
  Generation generation = 0;
};

// Outcome of reading a named value exposed by a DEVICE debugger.
struct MacVmNamedStateReadResult {
  Status status;
  std::string device_key;
  std::string device_name;
  std::string variable_name;
  std::string value;
  Generation generation = 0;
};

// Optional raw memory observation capability of a Mac VM backend (TEM-0096).
//
// Backends that wrap the core EMU (such as MacX1Vm) implement this interface
// alongside IMacVm using core's existing read_debug_data8 / device list without
// modifying protected core code. Shell and control-plane translation units stay
// completely decoupled from core headers.
class IMacVmMemory {
 public:
  virtual ~IMacVmMemory() = default;

  // Monotonic generation of the live VM memory state (starts at 1; advances on
  // state loads or resets that invalidate cached offsets/snapshots).
  virtual Generation memory_generation() const = 0;

  // Enumerates all raw-readable address spaces exposed by the VM (e.g. main
  // CPU memory bus, VRAM, sound chip register files).
  virtual std::vector<MacVmMemoryTarget> list_memory_targets() const = 0;

  // Enumerates every VM_TEMPLATE registration, including devices with no
  // debugger-readable state. The no-state reason is explicit when no readable
  // surface is exposed by the core APIs.
  virtual std::vector<MacVmRawDevice> list_raw_devices() const { return {}; }

  // Reads raw bytes from `target_key` (empty selects the primary CPU memory
  // space "main") starting at `offset_bytes` for `length_bytes`.
  virtual MacVmRawReadResult read_raw_memory(const std::string& target_key,
                                             std::uint64_t offset_bytes,
                                             std::uint64_t length_bytes) const = 0;

  // Allows a backend to gate register reads that may update handshake state.
  // Existing backends remain compatible by delegating to the original read.
  virtual MacVmRawReadResult read_raw_memory_with_options(
      const std::string& target_key, std::uint64_t offset_bytes,
      std::uint64_t length_bytes, bool permit_side_effects) const {
    (void)permit_side_effects;
    return read_raw_memory(target_key, offset_bytes, length_bytes);
  }

  // Reads one state value by the exact name returned by list_raw_devices().
  virtual MacVmNamedStateReadResult read_named_state_value(
      const std::string& device_key, const std::string& variable_name) const {
    MacVmNamedStateReadResult result;
    result.device_key = device_key;
    result.variable_name = variable_name;
    result.status = Status{Status::Unavailable,
                           "named debugger state is unavailable for this VM backend"};
    return result;
  }
};

// The mouse state of the core OSD (TEM-0233).
//
// The core reads the mouse through the OSD buffer of the machine
// (`EMU::get_mouse_buffer()` -> `OSD::get_mouse_buffer()`), and the mouse
// device of the machine turns that buffer into the serial protocol of the
// mouse (src/vm/x1/mouse.cpp).  The state below is therefore the state the
// guest sees: the relative motion that is still to be delivered and the
// button state.
struct MacVmMouseState {
  // The relative motion the core holds for the guest (the values of the
  // first two entries of the mouse buffer of the OSD).
  std::int32_t x = 0;
  std::int32_t y = 0;
  // The button state (bit0 left, bit1 right, bit2 middle).
  std::uint32_t buttons = 0;
  // True when the mouse of the core OSD is enabled.
  bool enabled = false;
  // True when the host mouse is actively captured (TEM-0232).
  bool captured = false;
  // The number of mouse packets the core handed to the guest.
  std::uint64_t packets = 0;
  // The three bytes of the last packet the core handed to the guest (the
  // status byte and the two motion bytes).
  std::uint8_t packet[3] = {0, 0, 0};
};

// The state of one I/O port of the PSG (TEM-0233).
//
// The PSG of the X1 is an AY-3-891X whose two 8 bit parallel ports carry the
// joystick of the machine.  The register 7 (the mixer / I/O control register)
// decides per port whether the port is an input or an output, and the
// registers 14 and 15 carry the data of the ports.
struct MacVmPsgPortState {
  // The name of the port ("a" for R14, "b" for R15).
  std::string name;
  // The register the guest reads the port through (14 or 15).
  std::uint32_t reg = 0;
  // The direction of the port ("input" or "output").
  std::string direction;
  // The raw value of the register 7 (the direction bits are D6 and D7).
  std::uint32_t mode = 0;
  // The effective value of the port: the value the guest reads through the
  // register of the port.
  std::uint32_t value = 0;
  // The value the peripherals drive into the port (the joystick interface of
  // the machine drives it every frame).
  std::uint32_t input_value = 0;
  // The value the guest wrote into the register of the port last.
  std::uint32_t output_value = 0;
  // The pad input of the device of the port (the word the host delivered to
  // the joy buffer of the core).
  std::uint32_t joy_word = 0;
  // The word the core maps the pad input onto (the word the joystick
  // interface of the machine drives the port from).
  std::uint32_t core_joy_word = 0;
};

// Optional operation (control) capability of a Mac VM backend (TEM-0097).
//
// Backends that wrap the core EMU (such as MacX1Vm) implement this interface
// alongside IMacVm so control-plane operation commands can deliver legacy key
// codes (the output of the shared osd_input / input_router chain) and trigger
// resets without coupling control-plane translation units to core headers.
class IMacVmControl {
 public:
  virtual ~IMacVmControl() = default;

  // Delivers a legacy (Win32-compatible) key code to the core matching Win32
  // semantics: updates the core OSD key buffer and notifies the VM key handler.
  virtual Status vm_key_down(int legacy_code, bool repeat) = 0;
  virtual Status vm_key_up(int legacy_code) = 0;

  // Hard reset (EMU::reset) and machine-specific special reset
  // (EMU::special_reset; Unsupported when the machine has none).
  virtual Status vm_reset() = 0;
  virtual Status vm_special_reset() = 0;

  // True when the core key buffer currently holds `legacy_code` pressed.
  virtual bool vm_key_pressed(int legacy_code) const = 0;

  // Monotonic count of resets performed through this interface.
  virtual std::uint64_t vm_reset_count() const = 0;

  // Queues text through the VM's existing AUTOKEY FIFO and starts its native
  // frame-paced delivery. This is not a second key/text input mechanism.
  virtual Status vm_auto_key_send(const std::string& text) {
    (void)text;
    return Status{Status::Unsupported, "the VM backend has no AutoKey text input"};
  }
  // Stops core AUTOKEY delivery using the VM's existing stop operation.
  virtual Status vm_auto_key_stop() {
    return Status{Status::Unsupported, "the VM backend has no AutoKey stop operation"};
  }
  // Reports whether native AUTOKEY delivery is active and the FIFO event count.
  virtual Status vm_auto_key_status(bool* running, std::uint32_t* pending_events) const {
    (void)running;
    (void)pending_events;
    return Status{Status::Unsupported, "the VM backend has no AutoKey status"};
  }

  // The mode of the joystick system icon (TEM-0255).
  //
  // The backend applies the mode to the joypad path of the core: the
  // JoyKey mode converts the keyboard input into joypad input and delivers
  // it to the core the way a host joypad would.
  virtual Status vm_set_joystick_mode(MacJoystickMode mode) {
    (void)mode;
    return Status{Status::Unsupported, "the VM backend has no joystick mode"};
  }

  // The status word of the joypad of a device, in the shape the core reads
  // it (bit 0 up, bit 1 down, bit 2 left, bit 3 right, bit 4 and up the
  // buttons).  Zero when no joypad input is delivered.
  virtual std::uint32_t vm_joystick_status(int device) const {
    (void)device;
    return 0;
  }

  // The mouse state of the core OSD (TEM-0255).
  //
  // The original reads the mouse state of its OSD for the initial value of
  // the MOUSE icon (src/Android/android_main.cpp: emu->get_osd()-
  // >is_mouse_enabled()).  The port keeps the state in its input layer, so
  // the core OSD is kept in step with it.
  virtual Status vm_set_mouse_enabled(bool enabled) {
    (void)enabled;
    return Status{Status::Unsupported, "the VM backend has no mouse state"};
  }

  // TEM-0233: the joypad input of a device, in the shape the core reads it
  // (bit 0 up, bit 1 down, bit 2 left, bit 3 right, bit 4 and up the
  // buttons).  The backend hands the word to the core the way a host pad
  // does, so the guest sees it through the PSG ports of the machine.
  //
  // The backend refuses the input when the mode of the joystick system icon
  // does not permit the pad input to reach the emulator.
  // Physical input is independent of the TEM-0233 logical mailbox source.
  virtual void vm_set_physical_pads(const std::array<std::uint32_t,4>&) {}
  virtual std::uint32_t vm_effective_pad(int) const { return 0; }
  virtual std::uint32_t vm_guest_core_pad(int) const { return 0; }
  virtual Status vm_set_joystick_input(int device, std::uint32_t status) {
    (void)device;
    (void)status;
    return Status{Status::Unsupported, "the VM backend has no joypad input"};
  }

  // TEM-0233: the mouse motion and the button state for the guest.
  //
  // The motion is relative (the same convention the host mouse path of the
  // port uses) and the buttons are absolute (bit0 left, bit1 right, bit2
  // middle).  The backend accumulates the motion until the guest reads it.
  virtual Status vm_set_mouse_input(std::int32_t dx, std::int32_t dy,
                                    std::uint32_t buttons) {
    (void)dx;
    (void)dy;
    (void)buttons;
    return Status{Status::Unsupported, "the VM backend has no mouse input"};
  }

  // TEM-0233: the mouse state of the core OSD (the state the guest reads).
  virtual Status vm_mouse_state(MacVmMouseState* out) const {
    (void)out;
    return Status{Status::Unsupported, "the VM backend has no mouse state"};
  }

  // TEM-0233: the state of the two I/O ports of the PSG (the direction, the
  // input value and the output value of every port).
  virtual Status vm_psg_port_state(std::vector<MacVmPsgPortState>* out) const {
    (void)out;
    return Status{Status::Unsupported, "the VM backend has no PSG ports"};
  }
};

// Optional DEVICE semantic declaration catalog capability of a Mac VM backend
// (TEM-0098).
//
// Backends that wrap the core EMU / VM_TEMPLATE (such as MacX1Vm) implement
// this interface alongside IMacVm so the control plane aggregates DEVICE
// semantic declarations via VM_TEMPLATE without coupling shell or control-plane
// translation units to protected core headers.
class IMacVmSemantic {
 public:
  virtual ~IMacVmSemantic() = default;

  // Aggregated ISemanticProvider backed by VM_TEMPLATE::first_device traversal.
  virtual const ISemanticProvider* semantic_provider() const = 0;

  // Mutable access to the semantic provider for debugger write-through paths.
  virtual ISemanticProvider* mutable_semantic_provider() { return nullptr; }

  // Monotonic generation synced with VM resets and state loads.
  virtual Generation semantic_generation() const = 0;

  // Machine identity for the collected SemanticCatalog.
  virtual MachineKey semantic_machine_key() const = 0;

  // Unsupported core devices encountered during VM_TEMPLATE traversal.
  virtual std::vector<std::string> unsupported_semantic_devices() const = 0;
};

// Copy-only bridge for the VM_TEMPLATE raw registration catalog (TEM-0222).
// Deliberately separate from IMacVmSemantic: semantic observe keeps its own
// declaration catalog and does not become a fallback for this protocol.
struct MacRawCatalogMetadata {
  std::uint32_t schema_version = 0, slot_index = 0;
  std::string slot_id, machine_name, config_name, device_name, region_name;
  std::string display_name, region_kind, memory_type, canonical_form, present_condition;
  std::uint64_t size_bytes = 0;
  std::uint32_t element_size_bytes = 0, element_count = 0;
  std::uint16_t alignment_bytes = 1;
  std::uint8_t byte_order = 0, read_end_behavior = 0, write_end_behavior = 0;
  bool readable = false, writable = false;
  std::uint8_t atomicity = 0, write_semantics = 0;
  // TEM-0224: the slot published an in-process direct view of its backing
  // store. The direct mode itself is unsupported / no guarantee and it stays
  // disabled until an explicit opt-in.
  bool direct_accessible = false;
};
struct MacRawCatalogTransfer {
  std::uint32_t status = 0;
  std::uint64_t bytes_transferred = 0, changed_units = 0, catalog_generation = 0;
};

// Mirrors of the core raw-transfer status codes. The Mac control plane does
// not include the protected core headers, so the shared numeric contract is
// restated here.
enum : std::uint32_t {
  kMacRawTransferOk = 0,
  kMacRawTransferInvalidRequest = 1,
  kMacRawTransferStaleGeneration = 2,
  kMacRawTransferNotFound = 3,
  kMacRawTransferNotWritable = 4,
  kMacRawTransferOutOfRange = 5,
  kMacRawTransferDirectDisabled = 10,
  kMacRawTransferDirectUnavailable = 11
};
class IMacVmRawCatalog {
 public:
  virtual ~IMacVmRawCatalog() = default;
  virtual Generation raw_catalog_generation() const = 0;
  virtual Status raw_catalog_metadata(Generation generation,
                                      std::vector<MacRawCatalogMetadata>* out) const = 0;
  virtual MacRawCatalogTransfer raw_catalog_copy_out(Generation generation,
      const std::string& slot_id, std::uint64_t offset, std::uint64_t requested_bytes,
      ByteBuffer* out) const = 0;
  virtual MacRawCatalogTransfer raw_catalog_copy_in(Generation generation,
      const std::string& slot_id, std::uint64_t offset, const ByteBuffer& input,
      const std::string& expected_sha256_hex) = 0;

  // TEM-0224 direct access mode (UNSUPPORTED / NO GUARANTEE).
  //
  // The mode is disabled by default. It becomes reachable only through an
  // explicit opt-in and it never replaces the copy path.
  // Known risks: pointer staleness after a generation replacement, thread
  // safety is the caller's responsibility, and the internal layout may change
  // without notice. The handle records the catalog generation observed at
  // acquisition time and becomes invalid when that generation is replaced.
  virtual bool raw_catalog_set_direct_access(bool enabled) { (void)enabled; return false; }
  virtual bool raw_catalog_direct_access_enabled() const { return false; }
  virtual MacRawCatalogTransfer raw_catalog_direct_read(Generation generation,
      const std::string& slot_id, std::uint64_t offset, std::uint64_t requested_bytes,
      ByteBuffer* out) const {
    (void)generation; (void)slot_id; (void)offset; (void)requested_bytes; (void)out;
    MacRawCatalogTransfer reply; reply.status = kMacRawTransferDirectDisabled; return reply;
  }
  virtual MacRawCatalogTransfer raw_catalog_direct_write(Generation generation,
      const std::string& slot_id, std::uint64_t offset, const ByteBuffer& input) {
    (void)generation; (void)slot_id; (void)offset; (void)input;
    MacRawCatalogTransfer reply; reply.status = kMacRawTransferDirectDisabled; return reply;
  }
};

enum class MacDebuggerBreakKind : std::uint8_t {
  Execute = 0, MemoryRead, MemoryWrite, IoRead, IoWrite,
};

const char* to_string(MacDebuggerBreakKind kind);
bool parse_mac_debugger_break_kind(const std::string& text,
                                   MacDebuggerBreakKind* out);

struct MacVmDebuggerTarget {
  std::string key;
  std::string name;
  std::int32_t device_id = -1;
  bool is_cpu = false;
};

struct MacVmDebuggerBreakpoint {
  std::uint32_t id = 0;
  std::uint32_t address = 0;
  std::uint32_t mask = 0;
  bool enabled = false;
  bool check_point = false;
};

struct MacVmDebuggerHit {
  std::string device_key;
  MacDebuggerBreakKind kind = MacDebuggerBreakKind::Execute;
  std::uint32_t address = 0;
  std::uint32_t pc = 0;
};

struct MacVmDebuggerInstruction {
  std::uint32_t address = 0;
  std::uint32_t eip = 0;
  bool mode = false;
  std::string bytes;
  std::string instruction;
  std::string symbol;
};

struct MacVmDebuggerSymbol {
  std::uint32_t address = 0;
  std::string name;
};

struct MacVmDebuggerStatus {
  bool paused = false;
  bool waiting = false;
  bool going = false;
  std::uint32_t pc = 0;
  std::string target_key;
};

// Optional live debugger access backed by the core's existing DEBUGGER API.
class IMacVmDebugger {
 public:
  virtual ~IMacVmDebugger() = default;
  virtual void set_debugger_wait_service(std::function<void()> service) = 0;
  virtual std::vector<MacVmDebuggerTarget> debugger_targets() const = 0;
  virtual Status debugger_set_target(const std::string& key) = 0;
  virtual Status debugger_status(MacVmDebuggerStatus* out) const = 0;
  virtual Status debugger_break_set(MacDebuggerBreakKind kind,
      std::uint32_t address, bool has_mask, std::uint32_t mask,
      bool check_point, std::uint32_t* out_id) = 0;
  virtual Status debugger_break_clear(MacDebuggerBreakKind kind,
      std::uint32_t id, bool all) = 0;
  virtual Status debugger_break_enable(MacDebuggerBreakKind kind,
      std::uint32_t id, bool all, bool enabled) = 0;
  virtual Status debugger_break_list(MacDebuggerBreakKind kind,
      std::vector<MacVmDebuggerBreakpoint>* out) const = 0;
  virtual Status debugger_halt() = 0;
  virtual Status debugger_resume() = 0;
  virtual Status debugger_step(std::uint32_t count) = 0;
  virtual Status debugger_step_over() = 0;
  virtual Status debugger_registers(std::string* out) const = 0;
  virtual Status debugger_register_read(const std::string& name,
                                         std::string* out) const = 0;
  virtual Status debugger_register_write(const std::string& name,
                                          std::uint32_t value) = 0;
  virtual Status debugger_disassemble(std::uint32_t start, std::uint32_t end,
      std::vector<MacVmDebuggerInstruction>* out) const = 0;
  virtual Status debugger_trace(std::uint32_t count,
      std::vector<MacVmDebuggerInstruction>* out) const = 0;
  virtual Status debugger_symbols_load(const std::string& contents,
      std::size_t* out_count) = 0;
  virtual Status debugger_symbols_list(std::vector<MacVmDebuggerSymbol>* out) const = 0;
  virtual Status debugger_symbols_clear() = 0;
  virtual bool debugger_take_break_hit(MacVmDebuggerHit* out) = 0;
};

// ---------------------------------------------------------------------------
// VBlank acquisition seam (TEM-0229)
// ---------------------------------------------------------------------------

// The identification of one guest vertical-blank edge.
//
// The sequence number is the host-side running count of the VBlank edges the
// backend observed; it is monotonic and never reused. The clock is the guest
// clock value at the edge (the same clock domain the display device uses for
// its own `vblank_clock`), so the edge can be traced back to the guest time
// it happened at.
struct MacVBlankEdge {
  std::uint64_t sequence = 0;
  std::uint32_t clock = 0;
  // The host frame index the edge was observed in (0 when unknown).
  std::uint64_t frame_index = 0;
};

// The access-style distinction of an acquired region (TEM-0229, addendum).
//
//  * FrameSampled: the region belongs to the display state. It is quantized
//    by the frame: one acquisition at a VBlank edge is the state of that
//    frame, and no re-acquisition is needed until the next VBlank edge.
//  * InstantSampled: the region is CPU state (registers, main memory). It is
//    sampled at the moment of the request and can change at any time; a
//    VBlank edge gives no additional stability guarantee for it.
enum class MacAcquisitionKind : std::uint8_t {
  FrameSampled = 0,
  InstantSampled = 1,
};

const char* to_string(MacAcquisitionKind kind);

// Optional backend capability: the guest VBlank edge of the machine.
//
// The backend observes the edge of the guest display device without changing
// the behaviour of the device itself. A callback armed through
// `arm_vblank_edge()` runs *inside* the emulated frame, at the exact instant
// of the edge, so an acquisition performed there is the state of that frame.
class IMacVmVBlank {
 public:
  virtual ~IMacVmVBlank() = default;

  // True when the backend can observe VBlank edges of the guest display.
  virtual bool vblank_available() const = 0;

  // The number of VBlank edges observed so far (the sequence number of the
  // most recent edge).
  virtual std::uint64_t vblank_sequence() const = 0;

  // The guest clock of the most recent VBlank edge.
  virtual std::uint32_t vblank_clock() const = 0;

  // Arms a one-shot callback for the next VBlank edge. The callback runs
  // inside the emulated frame, at the edge. It returns a token (> 0) that
  // can be used to cancel the arming, or 0 when no VBlank source exists.
  virtual std::uint64_t arm_vblank_edge(
      std::function<void(const MacVBlankEdge&)> callback) = 0;

  // Cancels a pending arming. Cancelling an already fired arming is a no-op.
  virtual void cancel_vblank_edge(std::uint64_t token) = 0;

  // Recomposes the host frame snapshot from the core framebuffer. A
  // screenshot taken at a VBlank edge calls this first so the captured
  // pixels are the picture of the frame of that edge.
  virtual void refresh_frame_snapshot() = 0;
};

// Live media access / LED indicator state reported by a Mac VM backend
// (TEM-0126). `indicator_green == false` represents X1turbo dual-color 2HD red.
struct MacVmMediaActivity {
  bool loading = false;
  bool indicator_green = true;
  // The class of the mounted floppy medium (TEM-0144), from the core FDC's
  // own classification of the inserted image.  Unknown for the other kinds
  // and when the backend cannot classify the medium.
  media::FloppyMediumClass medium_class = media::FloppyMediumClass::Unknown;
  // True only while the floppy is actually accessed (the FDC access pulse
  // of the current frame).  Unlike `loading` of the X1 core query, this is
  // not derived from the motor state, so the lamp returns to its idle color
  // when the access ends.
  bool accessed = false;
};

// Optional real media port capability of a Mac VM backend (TEM-0126).
//
// Backends that wrap the core EMU (such as MacX1Vm) implement this interface
// alongside IMacVm so MacMainHost / MacShell can bind MediaManager +
// MacMediaController + media mailbox topics directly to the live core EMU
// media entry points without coupling shell or GUI translation units to core
// headers.
class IMacVmMedia {
 public:
  virtual ~IMacVmMedia() = default;

  // Machine media slot profile derived from the compiled core machine
  // capabilities (e.g. X1turbo: 4 floppy, 4 hard disk, 1 tape).
  virtual media::MediaMachineProfile media_profile() const = 0;

  // Concrete IMediaPort connected to the core EMU media functions according
  // to neo::media::MediaCatalog bindings.
  virtual media::IMediaPort* media_port() = 0;
  virtual const media::IMediaPort* media_port() const = 0;

  // Queries live access / dual-color LED state for a media slot.
  virtual MacVmMediaActivity query_media_activity(media::MediaKind kind,
                                                  std::uint32_t slot) const {
    (void)kind;
    (void)slot;
    return MacVmMediaActivity{};
  }
};

// Optional sound source capability of a Mac VM backend (TEM-0134).
//
// Backends that wrap the core EMU (such as MacX1Vm) implement this interface
// alongside IMacVm so MacShell can wire MacSound + CoreAudioDevice to the live
// core VM audio path without coupling shell translation units to core headers.
struct MacSoundDeviceVolume {
  int left_db = 0;
  int right_db = 0;
};

class IMacVmSound {
 public:
  virtual ~IMacVmSound() = default;

  // Producer that pulls S16LE stereo PCM from the core VM (vm->create_sound).
  virtual ISoundSource* sound_source() = 0;

  // Core audio sample rate in Hz (e.g. 48000) and chunk size in stereo frames.
  virtual std::uint32_t sound_sample_rate() const = 0;
  virtual std::uint32_t sound_chunk_frames() const = 0;

  // Mixer channels in core/INI order. Call these on the VM owner thread.
  virtual std::vector<std::string> sound_device_names() const = 0;
  virtual Result<MacSoundDeviceVolume> sound_device_volume(std::size_t device) const = 0;
  // Updates in-memory core config and applies the pair to the emulated device.
  // Persist through IMacVmConfig::save_core_config, like other core settings.
  virtual Status set_sound_device_volume(std::size_t device,
                                         MacSoundDeviceVolume volume) = 0;

  // Connects or detaches the shell's MacSound sink from the core OSD sound
  // callbacks (OSD::update_sound). Pass nullptr before destroying the sink.
  virtual void attach_sound_sink(IMacSound* sound) = 0;
};

// Sets or reads the `{machine}.ini` path used by the VM backend when the shell
// constructs a VM through `create_mac_vm()`, allowing `load_config()` to run
// before `new EMU()` without altering the `MacVmFactory` signature.
void set_mac_vm_startup_config_path(const std::string& path);
const std::string& mac_vm_startup_config_path();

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
