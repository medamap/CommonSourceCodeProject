#include "mac_cp_common_ops.hpp"

#include "mac_cp_media.hpp"
#include "mac_menu_actions.hpp"
#include "mac_menu_config.hpp"
#include "mac_shell.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {
namespace {

using neo::mailbox::IMediaOpsPort;
using neo::mailbox::IMenuCommandPort;
using neo::mailbox::IParameterPort;
using neo::mailbox::MailboxMessage;
using neo::mailbox::MailboxOpsDispatcher;
using neo::mailbox::MediaListResult;
using neo::mailbox::MediaSlotStatus;
using neo::mailbox::MenuInvokeResult;
using neo::mailbox::ParamDescriptor;
using neo::mailbox::ParamReadResult;
using neo::mailbox::ParamValueType;
using neo::mailbox::ParamWriteResult;

std::string json_escape_text(const std::string& input);

struct ParamSpec {
  const char* key;
  const char* scope;
  ParamValueType type;
  bool writable;
  bool persisted;
  bool has_range;
  std::int32_t min_val;
  std::int32_t max_val;
  const char* description;
};

const ParamSpec kParamSpecs[] = {
    // VM core config parameters (persisted via M4-generated save_config / {machine}.ini)
    {"drive_type", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Drive 0 device type (0=2D, 1=2DD, 2=2HD, 6=8in1S, 7=SASI)"},
    {"monitor_type", "vm_config", ParamValueType::Int, true, true, true, 0, 1,
     "Monitor type (0=High Resolution, 1=Standard)"},
    {"scan_line", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Draw CRT scan lines"},
    {"scan_line_auto", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Automatic scan line mode"},
    {"drive_vm_in_opecode", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Drive VM in M1 opcode cycle"},
    {"cpu_power", "vm_config", ParamValueType::Int, true, false, true, 0, 4,
     "CPU speed multiplier index (0..4, session memory)"},
    {"full_speed", "vm_config", ParamValueType::Bool, true, false, true, 0, 1,
     "Run VM at full speed (session memory)"},
    {"romaji_to_kana", "vm_config", ParamValueType::Bool, true, false, true, 0, 1,
     "Auto-key romaji-to-kana conversion (session memory)"},
    {"sound_frequency", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Sound sample rate index (0..7)"},
    {"sound_latency", "vm_config", ParamValueType::Int, true, true, true, 0, 4,
     "Sound latency index (0..4)"},
    {"sound_strict_rendering", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Strict sound rendering"},
    {"sound_noise_fdd", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Floppy drive seek noise"},
    {"sound_noise_cmt", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Tape motor noise"},
    {"compress_state", "vm_config", ParamValueType::Bool, true, true, true, 0, 1,
     "Compress state files"},
    {"keyboard_type", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Keyboard hardware type"},
    {"sound_type", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Sound board hardware type"},
    {"printer_type", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Printer device type"},
    {"serial_type", "vm_config", ParamValueType::Int, true, true, true, 0, 7,
     "Serial device type"},
    // TEM-0255: the dipswitch of the core carries the bit the PCG system
    // icon toggles (src/Android/android_main.cpp, switchPCG).
    {"dipswitch", "vm_config", ParamValueType::Int, true, true, true, 0, 2147483647,
     "Core dipswitch of the machine (the PCG icon toggles one bit of it)"},

    // Common shell / frontend menu parameters (persisted in {machine}.ini or runtime)
    {"mouse_sensitivity", "shell", ParamValueType::Int, true, true, true, 0, 10,
     "Mouse sensitivity index (0..10)"},
    {"wheel_sensitivity", "shell", ParamValueType::Int, true, true, true, 0, 10,
     "Wheel sensitivity index (0..10)"},
    {"shader_type", "shell", ParamValueType::Int, true, true, true, 0, 3,
     "Screen filter shader type (0..3)"},
    {"shader_dot", "shell", ParamValueType::Int, true, true, true, 0, 1,
     "Screen filter dot mask (0..1)"},
    {"shader_superimpose", "shell", ParamValueType::Int, true, true, true, 0, 1,
     "Screen filter superimpose mode (0..1)"},
    {"screen_top_margin", "shell", ParamValueType::Int, true, true, true, 0, 270,
     "Screen top margin in pixels (0..270)"},
    {"screen_bottom_margin", "shell", ParamValueType::Int, true, true, true, 0, 270,
     "Screen bottom margin in pixels (0..270)"},
    {"screen_left_margin", "shell", ParamValueType::Int, true, true, true, 0, 270,
     "Screen left margin in pixels (0..270)"},
    {"screen_right_margin", "shell", ParamValueType::Int, true, true, true, 0, 270,
     "Screen right margin in pixels (0..270)"},
    {"screen_vertical_system_iconsize", "shell", ParamValueType::Int, true, true, true, 0, 7,
     "Vertical system icon size index (0..7)"},
    {"screen_horizontal_system_iconsize", "shell", ParamValueType::Int, true, true, true, 0, 7,
     "Horizontal system icon size index (0..7)"},
    {"screen_vertical_file_iconsize", "shell", ParamValueType::Int, true, true, true, 0, 7,
     "Vertical file icon size index (0..7)"},
    {"screen_horizontal_file_iconsize", "shell", ParamValueType::Int, true, true, true, 0, 7,
     "Horizontal file icon size index (0..7)"},
    {"sound_on", "shell", ParamValueType::Bool, true, true, true, 0, 1,
     "Host audio output enable"},
    {"speed_mode", "shell", ParamValueType::String, true, false, false, 0, 0,
     "Stepper speed mode (real_time | full_speed)"},
    {"display_filter", "shell", ParamValueType::String, true, true, false, 0, 0,
     "Display filter sampling of the platform menu (bilinear | nearest)"},
    {"stretch_mode", "shell", ParamValueType::String, true, true, false, 0, 0,
     "Rendering stretch mode of the platform menu (dot_by_dot | stretch | stretch_aspect | fill)"},
    {"vm_screen_rect", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Last drawn VM screen rectangle in surface pixels (x,y,width,height, read-only)"},

    // Read-only identity / runtime metadata (explicitly denied on param.set)
    {"machine_id", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Active machine identifier (read-only)"},
    {"config_path", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Active {machine}.ini persistence path (read-only)"},
    {"uses_generated_config", "vm_config", ParamValueType::Bool, false, false, false, 0, 1,
     "Whether M4-generated core config is active (read-only)"},
    {"frame_count", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Total stepped VM frames (read-only)"},
    {"render_backend", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Active render presentation backend (Metal | CoreGraphics | Direct, read-only)"},
    {"display_filter_effective", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Effective display filter sampling after backend negotiation (read-only)"},
    {"draw_method", "shell", ParamValueType::String, true, true, false, 0, 0,
     "Draw method request of the platform menu (auto | metal | coregraphics | direct)"},
    {"draw_method_effective", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Active presentation backend in draw method terms (read-only)"},
    {"ui_locale", "shell", ParamValueType::String, true, true, false, 0, 0,
     "UI locale setting of the platform menu (system | ja | en | zh | ko | fr | es)"},
    {"ui_locale_effective", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Effective UI locale after system resolution (read-only)"},
    {"render_backend_requested", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Requested render backend (auto | metal | coregraphics | direct, read-only)"},
    {"render_backend_source", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Source of render backend selection (cli | config | auto, read-only)"},
    {"presented_frames", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Total frames presented to the active surface (read-only)"},
    {"idle_skipped_presents", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Idle frames where draw/present was omitted (read-only)"},
    {"paced_skipped_ticks", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Display-sync ticks skipped by VM frame pacing (read-only)"},
    // TEM-0255: the state of the joystick system icon.
    // TEM-0233: the mode is writable, so the control plane can reach the
    // mode in which the pad input reaches the emulator.
    {"joystick_mode", "shell", ParamValueType::Int, true, false, true, 0, 2,
     "Joystick icon mode (0=not permitted, 1=permitted, 2=JoyKey)"},
    {"host_pad_ports", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Number of guest controller ports inferred from core consumers"},
    {"host_pad_devices", "shell", ParamValueType::String, false, false, false, 0, 0,
     "JSON list of connected physical controller IDs and display names"},
    {"host_pad_assignments", "shell", ParamValueType::String, true, true, false, 0, 0,
     "Per-port comma-separated auto/off/device identifiers, saved to machine INI"},
    {"host_pad_resolved", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Connected device actually assigned to each port, or off"},
    {"host_pad_words", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Effective guest OSD words in port order"},
    {"host_pad_core_words", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Guest EMU joy buffer in port order after core mapping"},
    {"host_pad_color", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Effective TEM-0255 joystick icon color as #RRGGBB"},
    {"host_pad_toast", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Last host controller connection toast"},
    {"host_pad_dialog", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Assignment dialog state: closed/open/error"},
    {"host_pad_draft", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Uncommitted physical controller assignment"},
    {"host_pad_fixture", "shell", ParamValueType::String, true, false, false, 0, 0,
     "Test only: comma-separated id:x:y:buttons snapshots; off clears"},
    {"joystick_connected", "shell", ParamValueType::Bool, false, false, false, 0, 1,
     "Connection state of the host joypad (read-only)"},
    {"joystick_status", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Joypad status word delivered to the core (read-only)"},
    // TEM-0233: the mouse state of the core (the state the guest reads
    // through the mouse interface of the machine).
    {"mouse_x", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Relative X motion the core holds for the guest (read-only)"},
    {"mouse_y", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Relative Y motion the core holds for the guest (read-only)"},
    {"mouse_buttons", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Button state of the mouse of the core (bit0 left, bit1 right, bit2 middle, read-only)"},
    {"mouse_packets", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Number of mouse packets the core handed to the guest (read-only)"},
    // TEM-0233: the state of the two I/O ports of the PSG.
    {"psg_port_a_direction", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Direction of the I/O port A of the PSG (input | output, read-only)"},
    {"psg_port_a_value", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Effective value of the I/O port A of the PSG (the value the guest reads, read-only)"},
    {"psg_port_b_direction", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Direction of the I/O port B of the PSG (input | output, read-only)"},
    {"psg_port_b_value", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Effective value of the I/O port B of the PSG (the value the guest reads, read-only)"},
    {"system_icons", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Ids of the system icons of the machine, comma separated (read-only)"},
    // TEM-0256: the state of the maximized rendering (the five taps of the
    // canvas and the Host > Screen item toggle the same state).
    {"screen_margin_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Screen margin dialog (open | closed)"},
    {"screen_margin_dialog_values", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Staged Top,Bottom,Left,Right margins, comma separated"},
    {"screen_margin_dialog_focus", "shell", ParamValueType::Int, false, false, false, 0, 5,
     "Screen margin focus (0..3 sliders, 4 OK, 5 Cancel)"},
    {"mouse_settings_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Mouse settings dialog (open | closed)"},
    {"mouse_settings_dialog_values", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Staged mouse,wheel sensitivity, comma separated"},
    {"mouse_settings_dialog_focus", "shell", ParamValueType::Int, false, false, false, 0, 3,
     "Mouse settings focus (0..1 sliders, 2 OK, 3 Cancel)"},
    {"mouse_settings_dialog_error", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Mouse settings apply/save error"},
    {"volume_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Volume dialog (open | closed)"},
    {"volume_dialog_devices", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Open dialog sound-device names, as a JSON array in core order"},
    {"volume_dialog_values", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Staged L0,R0,L1,R1,... dB, comma separated; empty when closed"},
    {"volume_dialog_focus", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "Focus: -1 closed, 0..2N-1 L/R sliders, 2N OK, 2N+1 Cancel, 2N+2 Reset"},
    {"volume_dialog_vm_values", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Current VM sound-adapter L0,R0,L1,R1,... dB, comma separated"},
    {"volume_dialog_error", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Open volume dialog apply/save error"},
    {"screen_maximized", "shell", ParamValueType::Bool, false, false, false, 0, 1,
     "Maximized rendering inside the window (read-only)"},
    // TEM-0290: blank-disk creation dialog and overwrite warning state.
    {"media_create_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Blank-media create dialog state (closed | editing | warning, read-only)"},
    {"media_create_dialog_choice", "shell", ParamValueType::String, false, false, false, 0, 0,
     "Selected choice in the overwrite warning dialog (cancel | overwrite | empty, read-only)"},
    // TEM-0291: the in-app dialogs of the Host > Input items and the state
    // of the conversion of the joypad into key input.
    {"joy_to_key_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "State of the joypad to key dialog (closed | open, read-only)"},
    {"joy_to_key_dialog_enabled", "shell", ParamValueType::Int, false, false, false, 0, 1,
     "Value of the enable check box of the joypad to key dialog (read-only)"},
    {"joy_to_key_dialog_type", "shell", ParamValueType::Int, false, false, false, 0, 2,
     "Value of the direction type of the joypad to key dialog (0=cursor, 1=numpad 4, "
     "2=numpad 8, read-only)"},
    {"joy_to_key_dialog_numpad5", "shell", ParamValueType::Int, false, false, false, 0, 1,
     "Value of the numpad 5 check box of the joypad to key dialog (read-only)"},
    {"joy_to_key_dialog_buttons", "shell", ParamValueType::String, false, false, false, 0, 0,
     "The sixteen values of the key assignment of the joypad to key dialog, "
     "comma separated (read-only)"},
    {"joy_to_key_dialog_selection", "shell", ParamValueType::String, false, false, false, 0, 0,
     "The selected item of the joypad to key dialog (read-only)"},
    {"joy_to_key_key_events", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "The number of the keys the conversion of the joypad delivered (read-only)"},
    {"joy_to_key_last_key", "shell", ParamValueType::Int, false, false, false, 0, 0,
     "The legacy code of the last key the conversion of the joypad delivered "
     "(-1: none, read-only)"},
    {"joystick_dialog_state", "shell", ParamValueType::String, false, false, false, 0, 0,
     "State of the joystick dialog (closed | open, read-only)"},
    {"joystick_dialog_pad", "shell", ParamValueType::Int, false, false, false, 0, 7,
     "The pad the joystick dialog edits (0: Joystick #1, 1: Joystick #2, read-only)"},
    {"joystick_dialog_buttons", "shell", ParamValueType::String, false, false, false, 0, 0,
     "The sixteen values of the assignment of the buttons of the pad of the "
     "joystick dialog, comma separated (read-only)"},
    {"vm_key_held", "shell", ParamValueType::String, false, false, false, 0, 0,
     "The legacy key codes the core holds pressed, comma separated (read-only)"},
};

const ParamSpec* find_param_spec(const std::string& key) {
  for (const ParamSpec& spec : kParamSpecs) {
    if (key == spec.key) return &spec;
  }
  return nullptr;
}

ParamDescriptor to_descriptor(const ParamSpec& spec) {
  ParamDescriptor d;
  d.key = spec.key;
  d.scope = spec.scope;
  d.type = spec.type;
  d.writable = spec.writable;
  d.persisted = spec.persisted;
  d.description = spec.description;
  return d;
}

bool parse_int32_strict(const std::string& raw, std::int32_t* out) {
  if (raw.empty() || out == nullptr) return false;
  char* end = nullptr;
  const long v = std::strtol(raw.c_str(), &end, 10);
  if (end == nullptr || *end != '\0') return false;
  if (v < INT32_MIN || v > INT32_MAX) return false;
  *out = static_cast<std::int32_t>(v);
  return true;
}

bool parse_bool_strict(const std::string& raw, std::int32_t* out) {
  if (out == nullptr) return false;
  std::string lower = raw;
  for (char& ch : lower) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (lower == "1" || lower == "true" || lower == "on" || lower == "yes") {
    *out = 1;
    return true;
  }
  if (lower == "0" || lower == "false" || lower == "off" || lower == "no") {
    *out = 0;
    return true;
  }
  return false;
}

bool is_layout_param(const std::string& key) {
  return key == "screen_top_margin" || key == "screen_bottom_margin" ||
         key == "screen_left_margin" || key == "screen_right_margin" ||
         key == "screen_vertical_system_iconsize" ||
         key == "screen_horizontal_system_iconsize" ||
         key == "screen_vertical_file_iconsize" ||
         key == "screen_horizontal_file_iconsize";
}

// ---------------------------------------------------------------------------
// 1. Thin Mac menu command adapter -> MacShell unified menu path
// ---------------------------------------------------------------------------

class MacMenuCommandPortAdapter final : public IMenuCommandPort {
 public:
  explicit MacMenuCommandPortAdapter(MacShell* shell) : shell_(shell) {}

  MenuInvokeResult invoke_by_name(const std::string& command) override {
    MenuInvokeResult res;
    res.command = command;
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }
    bool config_changed = false;
    res.status = shell_->invoke_menu_command(command, &config_changed);
    res.config_changed = config_changed;
    std::int32_t id = 0;
    bool checked = false;
    res.exists = shell_->query_menu_command(command, &id, &checked);
    res.command_id = id;
    res.checked = checked;
    return res;
  }

  MenuInvokeResult invoke_by_id(std::int32_t command_id) override {
    MenuInvokeResult res;
    res.command_id = command_id;
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }
    bool config_changed = false;
    res.status = shell_->invoke_menu_command_id(command_id, &config_changed);
    res.config_changed = config_changed;
    std::string name;
    bool checked = false;
    res.exists = shell_->query_menu_command_id(command_id, &name, &checked);
    res.command = name;
    res.checked = checked;
    return res;
  }

  MenuInvokeResult query_by_name(const std::string& command) const override {
    MenuInvokeResult res;
    res.command = command;
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }
    std::int32_t id = 0;
    bool checked = false;
    res.exists = shell_->query_menu_command(command, &id, &checked);
    res.command_id = id;
    res.checked = checked;
    if (!res.exists) {
      res.status = Status{Status::InvalidArgument, "unknown menu command: " + command};
    }
    return res;
  }

  MenuInvokeResult query_by_id(std::int32_t command_id) const override {
    MenuInvokeResult res;
    res.command_id = command_id;
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }
    std::string name;
    bool checked = false;
    res.exists = shell_->query_menu_command_id(command_id, &name, &checked);
    res.command = name;
    res.checked = checked;
    if (!res.exists) {
      res.status = Status{Status::InvalidArgument,
                          "unknown menu command id: " + std::to_string(command_id)};
    }
    return res;
  }

 private:
  MacShell* shell_ = nullptr;
};

// ---------------------------------------------------------------------------
// 2. Thin Mac parameter adapter -> IMacVmConfig + MacMenuActions + MacShell
// ---------------------------------------------------------------------------

class MacParameterPortAdapter final : public IParameterPort {
 public:
  explicit MacParameterPortAdapter(MacShell* shell) : shell_(shell) {}

  std::vector<ParamDescriptor> list_parameters() const override {
    std::vector<ParamDescriptor> out;
    out.reserve(sizeof(kParamSpecs) / sizeof(kParamSpecs[0]));
    for (const ParamSpec& spec : kParamSpecs) {
      out.push_back(to_descriptor(spec));
    }
    return out;
  }

  ParamReadResult get_parameter(const std::string& key) const override {
    ParamReadResult res;
    const ParamSpec* spec = find_param_spec(key);
    if (spec == nullptr) {
      res.descriptor.key = key;
      res.status = Status{Status::InvalidArgument, "unknown parameter: " + key};
      return res;
    }
    res.descriptor = to_descriptor(*spec);
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }

    if (key == "screen_margin_dialog_state" || key == "screen_margin_dialog_values" ||
        key == "screen_margin_dialog_focus") {
      const auto& dialog = shell_->screen_margin_dialog();
      if (key == "screen_margin_dialog_state") res.value = dialog.is_open() ? "open" : "closed";
      else if (key == "screen_margin_dialog_focus") res.value = std::to_string(dialog.selected());
      else {
        res.value = "";
        for (const auto value : dialog.values()) {
          if (!res.value.empty()) res.value += ",";
          res.value += std::to_string(value);
        }
      }
      res.found = true; return res;
    }
    if (key == "mouse_settings_dialog_state" || key == "mouse_settings_dialog_values" ||
        key == "mouse_settings_dialog_focus" || key == "mouse_settings_dialog_error") {
      const auto& dialog = shell_->mouse_settings_dialog();
      if (key == "mouse_settings_dialog_state") res.value = dialog.is_open() ? "open" : "closed";
      else if (key == "mouse_settings_dialog_error") res.value = dialog.error();
      else if (key == "mouse_settings_dialog_focus") res.value = std::to_string(dialog.selected());
      else {
        res.value = "";
        for (const auto value : dialog.values()) {
          if (!res.value.empty()) res.value += ",";
          res.value += std::to_string(value);
        }
      }
      res.found = true; return res;
    }
    if (key == "volume_dialog_state" || key == "volume_dialog_devices" ||
        key == "volume_dialog_values" || key == "volume_dialog_focus" ||
        key == "volume_dialog_vm_values" || key == "volume_dialog_error") {
      const auto& dialog = shell_->volume_dialog();
      const bool open = dialog.is_open();
      res.value = "";
      if (key == "volume_dialog_state") res.value = open ? "open" : "closed";
      else if (key == "volume_dialog_error") res.value = open ? dialog.error() : "";
      else if (key == "volume_dialog_focus") res.value = std::to_string(open ? dialog.selected() : -1);
      else if (key == "volume_dialog_devices") {
        std::ostringstream out;
        out << '[';
        if (open) {
          for (std::size_t i = 0; i < dialog.names().size(); ++i) {
            if (i != 0) out << ',';
            out << '"' << json_escape_text(dialog.names()[i]) << '"';
          }
        }
        out << ']';
        res.value = out.str();
      } else {
        std::ostringstream out;
        const auto append = [&out](const MacSoundDeviceVolume& value) {
          if (out.tellp() > 0) out << ',';
          out << value.left_db << ',' << value.right_db;
        };
        if (key == "volume_dialog_vm_values") {
          if (const auto* sound = shell_->volume_dialog_sound()) {
            const auto names = sound->sound_device_names();
            for (std::size_t i = 0; i < names.size(); ++i) {
              const auto current = sound->sound_device_volume(i);
              if (!current.status.ok()) { res.status = current.status; return res; }
              if (!current.value) {
                res.status = {Status::Unavailable, "Device volume unavailable"};
                return res;
              }
              append(*current.value);
            }
          }
        } else if (open) {
          for (const auto& value : dialog.values()) append(value);
        }
        res.value = out.str();
      }
      res.found = true; return res;
    }
    if (key == "screen_maximized") {
      // TEM-0256: the state of the maximized rendering (the five taps of the
      // canvas and the Host > Screen item toggle the same state).
      res.value = shell_->screen_maximized() ? "1" : "0";
      res.found = true;
      return res;
    }
    if (key == "media_create_dialog_state") {
      if (shell_->media() == nullptr || !shell_->media()->create_dialog_open()) {
        res.value = "closed";
      } else if (shell_->media()->create_dialog().overwrite_warning_open()) {
        res.value = "warning";
      } else {
        res.value = "editing";
      }
      res.found = true;
      return res;
    }
    if (key == "media_create_dialog_choice") {
      if (shell_->media() != nullptr && shell_->media()->create_dialog_open() &&
          shell_->media()->create_dialog().overwrite_warning_open()) {
        res.value = shell_->media()->create_dialog().overwrite_warning_choice() ==
                            MacOverwriteWarning::Choice::Overwrite
                        ? "overwrite"
                        : "cancel";
      } else {
        res.value = "";
      }
      res.found = true;
      return res;
    }
    // TEM-0291: the state of the two in-app dialogs of the Host > Input
    // items and the state of the conversion of the joypad.
    if (key == "joy_to_key_dialog_state") {
      res.value = shell_->joy_to_key_dialog_open() ? "open" : "closed";
      res.found = true;
      return res;
    }
    if (key == "joy_to_key_dialog_enabled" || key == "joy_to_key_dialog_type" ||
        key == "joy_to_key_dialog_numpad5" || key == "joy_to_key_dialog_buttons" ||
        key == "joy_to_key_dialog_selection") {
      const MacJoyToKeyDialog& dialog = shell_->joy_to_key_dialog();
      if (key == "joy_to_key_dialog_enabled") {
        res.value = dialog.enabled() ? "1" : "0";
      } else if (key == "joy_to_key_dialog_type") {
        res.value = std::to_string(dialog.type());
      } else if (key == "joy_to_key_dialog_numpad5") {
        res.value = dialog.numpad5() ? "1" : "0";
      } else if (key == "joy_to_key_dialog_buttons") {
        std::string values;
        for (std::size_t index = 0; index < dialog.buttons().size(); ++index) {
          if (!values.empty()) values += ",";
          values += std::to_string(dialog.buttons()[index]);
        }
        res.value = values;
      } else {
        res.value = std::to_string(static_cast<std::int32_t>(dialog.selected()));
      }
      res.found = true;
      return res;
    }
    if (key == "joy_to_key_key_events") {
      res.value = std::to_string(
          static_cast<std::int64_t>(shell_->joy_to_key_key_events()));
      res.found = true;
      return res;
    }
    if (key == "joy_to_key_last_key") {
      res.value = std::to_string(shell_->joy_to_key_last_key());
      res.found = true;
      return res;
    }
    if (key == "joystick_dialog_state") {
      res.value = shell_->joystick_dialog_open() ? "open" : "closed";
      res.found = true;
      return res;
    }
    if (key == "joystick_dialog_pad" || key == "joystick_dialog_buttons") {
      const MacJoystickDialog& dialog = shell_->joystick_dialog();
      if (key == "joystick_dialog_pad") {
        res.value = std::to_string(dialog.pad());
      } else {
        std::string values;
        for (std::size_t index = 0; index < dialog.buttons().size(); ++index) {
          if (!values.empty()) values += ",";
          values += std::to_string(dialog.buttons()[index]);
        }
        res.value = values;
      }
      res.found = true;
      return res;
    }
    if (key == "vm_key_held") {
      std::string values;
      for (const int code : shell_->vm_held_keys()) {
        if (!values.empty()) values += ",";
        values += std::to_string(code);
      }
      res.value = values;
      res.found = true;
      return res;
    }
    if (key == "machine_id") {
      res.value = shell_->vm_config() != nullptr ? shell_->vm_config()->config_name()
                                                 : shell_->config().machine;
      res.found = true;
      return res;
    }
    if (key == "config_path") {
      res.value = shell_->machine_config_path();
      res.found = true;
      return res;
    }
    if (key == "uses_generated_config") {
      const bool gen = shell_->vm_config() != nullptr &&
                       shell_->vm_config()->uses_generated_config();
      res.value = gen ? "1" : "0";
      res.found = true;
      return res;
    }
    if (key == "frame_count") {
      res.value = std::to_string(shell_->frame_count());
      res.found = true;
      return res;
    }
    if (key == "display_filter") {
      res.value = shell_->display_filter_name();
      res.found = true;
      return res;
    }
    if (key == "stretch_mode") {
      res.value = shell_->stretch_mode_name();
      res.found = true;
      return res;
    }
    if (key == "vm_screen_rect") {
      const Rect r = shell_->last_vm_screen_rect();
      res.value = std::to_string(r.x) + "," + std::to_string(r.y) + "," +
                  std::to_string(r.width) + "," + std::to_string(r.height);
      res.found = true;
      return res;
    }
    if (key == "display_filter_effective") {
      res.value = shell_->display_filter_effective_name();
      res.found = true;
      return res;
    }
    if (key == "draw_method") {
      res.value = shell_->draw_method_request();
      res.found = true;
      return res;
    }
    if (key == "draw_method_effective") {
      res.value = shell_->draw_method_active();
      res.found = true;
      return res;
    }
    if (key == "ui_locale") {
      res.value = shell_->ui_locale_setting();
      res.found = true;
      return res;
    }
    if (key == "ui_locale_effective") {
      res.value = shell_->ui_locale();
      res.found = true;
      return res;
    }
    if (key == "render_backend") {
      res.value = to_string(shell_->active_path());
      res.found = true;
      return res;
    }
    if (key == "render_backend_requested") {
      res.value = shell_->render_backend_requested();
      res.found = true;
      return res;
    }
    if (key == "render_backend_source") {
      res.value = shell_->render_backend_source();
      res.found = true;
      return res;
    }
    if (key == "presented_frames") {
      res.value = std::to_string(shell_->presented_frames());
      res.found = true;
      return res;
    }
    if (key == "idle_skipped_presents") {
      res.value = std::to_string(shell_->idle_skipped_presents());
      res.found = true;
      return res;
    }
    if (key == "paced_skipped_ticks") {
      res.value = std::to_string(shell_->paced_skipped_ticks());
      res.found = true;
      return res;
    }
    if (key == "speed_mode") {
      res.value = (shell_->speed_mode() == MacSpeedMode::FullSpeed)
                      ? "full_speed"
                      : "real_time";
      res.found = true;
      return res;
    }
    // TEM-0255: the state of the joystick system icon.
    if (key == "joystick_mode") {
      res.value = std::to_string(static_cast<std::int32_t>(shell_->joystick_mode()));
      res.found = true;
      return res;
    }
    if (key.rfind("host_pad_",0)==0) {
      res.found=true;
      const auto& dialog=shell_->pad_assignment_dialog();
      if (key=="host_pad_ports") res.value=std::to_string(shell_->host_pad_ports());
      else if (key=="host_pad_assignments") res.value=shell_->host_pad_assignments();
      else if (key=="host_pad_resolved") res.value=shell_->host_pad_resolved();
      else if (key=="host_pad_words") res.value=shell_->host_pad_words();
      else if (key=="host_pad_core_words") res.value=shell_->host_pad_words(true);
      else if (key=="host_pad_toast") res.value=shell_->host_pad_toast();
      else if (key=="host_pad_dialog")
        res.value=dialog.is_open() ? (dialog.failed() ? "error" : "open") : "closed";
      else if (key=="host_pad_draft" && dialog.is_open())
        res.value=mac_pad_assignments_text(dialog.draft());
      else if (key=="host_pad_color") {
        const auto c=mac_joystick_icon_color(shell_->joystick_mode(),shell_->joystick_connected());
        char buf[16];
        std::snprintf(buf,sizeof(buf),"#%02X%02X%02X",c.red(),c.green(),c.blue());
        res.value=buf;
      } else if (key=="host_pad_devices") {
        std::ostringstream val;
        val << '[';
        bool first=true;
        for (const auto& pad : shell_->host_pads()) {
          if (!first) val << ',';
          first=false;
          val << "{\"id\":\"" << json_escape_text(pad.id) << "\",\"name\":\""
              << json_escape_text(pad.name) << "\"}";
        }
        val << ']';
        res.value=val.str();
      }
      return res;
    }
    if (key == "joystick_connected") {
      res.value = shell_->joystick_connected() ? "1" : "0";
      res.found = true;
      return res;
    }
    if (key == "joystick_status") {
      res.value = std::to_string(shell_->joystick_status());
      res.found = true;
      return res;
    }
    // TEM-0233: the mouse state of the core and the state of the I/O ports
    // of the PSG.
    if (key == "mouse_x" || key == "mouse_y" || key == "mouse_buttons" ||
        key == "mouse_packets") {
      const MacVmMouseState state = shell_->mouse_state();
      if (key == "mouse_x") {
        res.value = std::to_string(state.x);
      } else if (key == "mouse_y") {
        res.value = std::to_string(state.y);
      } else if (key == "mouse_buttons") {
        res.value = std::to_string(state.buttons);
      } else {
        res.value = std::to_string(state.packets);
      }
      res.found = true;
      return res;
    }
    if (key == "psg_port_a_direction" || key == "psg_port_a_value" ||
        key == "psg_port_b_direction" || key == "psg_port_b_value") {
      const std::vector<MacVmPsgPortState> ports = shell_->psg_port_state();
      for (const MacVmPsgPortState& port : ports) {
        const bool is_a = port.name == "a";
        if (key == "psg_port_a_direction" && is_a) {
          res.value = port.direction;
          res.found = true;
          return res;
        }
        if (key == "psg_port_a_value" && is_a) {
          res.value = std::to_string(port.value);
          res.found = true;
          return res;
        }
        if (key == "psg_port_b_direction" && !is_a) {
          res.value = port.direction;
          res.found = true;
          return res;
        }
        if (key == "psg_port_b_value" && !is_a) {
          res.value = std::to_string(port.value);
          res.found = true;
          return res;
        }
      }
      res.status = Status{Status::Unavailable,
                          "the machine has no PSG ports: " + key};
      return res;
    }
    if (key == "system_icons") {
      std::string joined;
      for (const std::string& id : shell_->system_icon_ids()) {
        if (!joined.empty()) joined += ",";
        joined += id;
      }
      res.value = joined;
      res.found = true;
      return res;
    }

    std::int32_t int_val = 0;
    if (shell_->menu_actions() != nullptr) {
      MacMenuConfigPort port(const_cast<MacMenuConfig*>(&shell_->menu_actions()->config()),
                             shell_->vm_config());
      if (port.read(key, &int_val)) {
        res.value = std::to_string(int_val);
        res.found = true;
        return res;
      }
    }
    if (shell_->vm_config() != nullptr &&
        shell_->vm_config()->read_core_config_int(key, &int_val)) {
      res.value = std::to_string(int_val);
      res.found = true;
      return res;
    }
    res.status = Status{Status::Unavailable,
                        "parameter not supported by active VM backend: " + key};
    return res;
  }

  ParamWriteResult set_parameter(const std::string& key,
                                 const std::string& raw_value,
                                 bool persist,
                                 bool apply) override {
    ParamWriteResult res;
    const ParamSpec* spec = find_param_spec(key);
    if (spec == nullptr) {
      res.descriptor.key = key;
      res.status = Status{Status::InvalidArgument, "unknown parameter: " + key};
      return res;
    }
    res.descriptor = to_descriptor(*spec);
    if (!spec->writable) {
      res.status = Status{Status::Unsupported,
                          "parameter is read-only and cannot be modified: " + key};
      return res;
    }
    if (shell_ == nullptr) {
      res.status = Status{Status::Unavailable, "shell is not attached"};
      return res;
    }

    if (key == "display_filter") {
      std::string canonical;
      if (!normalize_mac_display_filter(raw_value, &canonical)) {
        res.status = Status{Status::InvalidArgument,
                            "invalid display_filter (expected bilinear or nearest): " + raw_value};
        return res;
      }
      const Status applied = shell_->set_display_filter(
          canonical == "bilinear" ? Sampling::Bilinear : Sampling::Nearest);
      if (!applied.ok()) {
        res.status = applied;
        return res;
      }
      res.applied = true;
      res.persisted = true;
      res.value = get_parameter(key).value;
      return res;
    }

    if (key == "stretch_mode") {
      std::string canonical;
      if (!normalize_mac_stretch_mode(raw_value, &canonical)) {
        res.status = Status{Status::InvalidArgument,
                            "invalid stretch_mode (expected dot_by_dot, stretch, stretch_aspect, or fill): " + raw_value};
        return res;
      }
      const Status applied = shell_->set_stretch_mode_by_name(canonical);
      if (!applied.ok()) {
        res.status = applied;
        return res;
      }
      res.applied = true;
      res.persisted = true;
      res.value = get_parameter(key).value;
      return res;
    }

    if (key == "ui_locale") {
      std::string lower = raw_value;
      for (char& ch : lower) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      }
      const Status applied = shell_->set_ui_locale_setting(lower);
      if (!applied.ok()) {
        res.status = applied;
        return res;
      }
      res.applied = true;
      res.persisted = true;
      res.value = get_parameter(key).value;
      return res;
    }

    if (key == "draw_method") {
      std::string lower = raw_value;
      for (char& ch : lower) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      }
      const Status applied = shell_->set_draw_method(lower);
      if (!applied.ok()) {
        res.status = applied;
        return res;
      }
      res.applied = true;
      res.persisted = true;
      res.value = get_parameter(key).value;
      return res;
    }

    if (key=="host_pad_assignments" || key=="host_pad_fixture") {
      const bool fixture=key=="host_pad_fixture";
      if (!fixture && shell_->pad_assignment_dialog().is_open()) {
        res.status={Status::Unavailable,"Close the assignment dialog before setting directly"};
        return res;
      }
      res.status=fixture ? shell_->set_host_pad_fixture(raw_value) :
                           shell_->set_host_pad_assignments(raw_value);
      if (res.status.ok()) {
        res.applied=true;
        res.persisted=!fixture;
        res.value=fixture ? get_parameter("host_pad_devices").value : shell_->host_pad_assignments();
      }
      return res;
    }

    if (key == "speed_mode") {
      std::string lower = raw_value;
      for (char& ch : lower) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      }
      if (lower == "full_speed" || lower == "full" || lower == "1") {
        shell_->set_speed_mode(MacSpeedMode::FullSpeed);
      } else if (lower == "real_time" || lower == "realtime" || lower == "0") {
        shell_->set_speed_mode(MacSpeedMode::RealTime);
      } else {
        res.status = Status{Status::InvalidArgument,
                            "invalid speed_mode (expected real_time or full_speed): " + raw_value};
        return res;
      }
      res.applied = true;
      res.persisted = false;
      res.value = get_parameter(key).value;
      return res;
    }

    std::int32_t parsed = 0;
    if (spec->type == ParamValueType::Bool) {
      if (!parse_bool_strict(raw_value, &parsed)) {
        res.status = Status{Status::InvalidArgument,
                            "invalid boolean value for " + key + ": " + raw_value};
        return res;
      }
    } else if (spec->type == ParamValueType::Int) {
      if (!parse_int32_strict(raw_value, &parsed)) {
        res.status = Status{Status::InvalidArgument,
                            "invalid integer value for " + key + ": " + raw_value};
        return res;
      }
    }
    if (spec->has_range && (parsed < spec->min_val || parsed > spec->max_val)) {
      res.status = Status{Status::InvalidArgument,
                          "value out of range for " + key + ": " + raw_value};
      return res;
    }

    // TEM-0233: the mode of the joystick icon.
    //
    // The mode is applied to the VM, so the control plane can reach the mode
    // in which the pad input reaches the emulator (the permitted mode).
    if (key == "joystick_mode") {
      const Status applied = shell_->set_joystick_mode(
          static_cast<MacJoystickMode>(parsed));
      if (!applied.ok()) {
        res.status = applied;
        return res;
      }
      res.applied = true;
      res.persisted = false;
      res.value = get_parameter(key).value;
      return res;
    }

    bool written = false;
    if (shell_->menu_actions() != nullptr) {
      MacMenuConfigPort port(&shell_->menu_actions()->config(), shell_->vm_config());
      written = port.write(key, parsed);
    } else if (shell_->vm_config() != nullptr) {
      written = shell_->vm_config()->write_core_config_int(key, parsed);
    }
    if (!written) {
      res.status = Status{Status::Unavailable,
                          "parameter cannot be written on active VM backend: " + key};
      return res;
    }

    if (key == "full_speed" && apply) {
      shell_->set_speed_mode(parsed != 0 ? MacSpeedMode::FullSpeed
                                         : MacSpeedMode::RealTime);
    }

    if (persist && spec->persisted && !shell_->machine_config_path().empty()) {
      const Status save_st = shell_->save_machine_config();
      if (!save_st.ok()) {
        res.status = save_st;
        return res;
      }
      res.persisted = true;
    }

    if (apply) {
      if (shell_->vm_config() != nullptr && std::string(spec->scope) == "vm_config") {
        const Status apply_st = shell_->vm_config()->apply_core_config();
        if (!apply_st.ok()) {
          res.status = apply_st;
          return res;
        }
      }
      if (is_layout_param(key)) {
        (void)shell_->apply_menu_layout_config();
      }
      res.applied = true;
    }

    // Read back through the canonical read path to prove consistency.
    const ParamReadResult readback = get_parameter(key);
    res.value = readback.value;
    return res;
  }

 private:
  MacShell* shell_ = nullptr;
};

// ---------------------------------------------------------------------------
// 3. Thin Mac media adapter -> MacMediaController (MediaManager + IMediaPort)
// ---------------------------------------------------------------------------

class MacMediaOpsPortAdapter final : public IMediaOpsPort {
 public:
  explicit MacMediaOpsPortAdapter(MacShell* shell) : shell_(shell) {}

  MediaSlotStatus mount_media(media::MediaKind kind,
                              std::uint32_t slot,
                              const std::string& path,
                              std::uint32_t bank) override {
    MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    out.bank = bank;
    MacMediaController* media = shell_ != nullptr ? shell_->media() : nullptr;
    if (media == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    out.status = media->open_media(kind, slot, path, bank);
    populate_slot_state(media, kind, slot, &out);
    return out;
  }

  MediaSlotStatus eject_media(media::MediaKind kind, std::uint32_t slot) override {
    MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    MacMediaController* media = shell_ != nullptr ? shell_->media() : nullptr;
    if (media == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    out.status = media->close_media(kind, slot);
    populate_slot_state(media, kind, slot, &out);
    return out;
  }

  MediaSlotStatus query_media(media::MediaKind kind, std::uint32_t slot) const override {
    MediaSlotStatus out;
    out.kind = kind;
    out.slot = slot;
    const MacMediaController* media = shell_ != nullptr ? shell_->media() : nullptr;
    if (media == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    const auto st = media->manager().state(kind, slot);
    if (!st.status.ok() || !st.value.has_value()) {
      out.status = st.status.ok() ? Status{Status::InvalidArgument, "slot not found"} : st.status;
      return out;
    }
    populate_slot_state(media, kind, slot, &out);
    out.recent = media->manager().recent_items(kind, slot);
    return out;
  }

  MediaListResult list_media(std::optional<media::MediaKind> kind_filter) const override {
    MediaListResult out;
    const MacMediaController* media = shell_ != nullptr ? shell_->media() : nullptr;
    if (media == nullptr) {
      out.status = Status{Status::Unavailable, "media controller is not enabled"};
      return out;
    }
    const media::MediaMachineProfile& profile = media->manager().profile();
    out.machine_id = profile.machine_id;
    for (const media::MediaSlotCount& entry : profile.slots) {
      if (kind_filter.has_value() && entry.kind != *kind_filter) continue;
      for (std::uint32_t slot = 0; slot < entry.count; ++slot) {
        MediaSlotStatus s;
        s.kind = entry.kind;
        s.slot = slot;
        populate_slot_state(media, entry.kind, slot, &s);
        s.recent = media->manager().recent_items(entry.kind, slot);
        out.slots.push_back(std::move(s));
      }
    }
    return out;
  }

 private:
  static void populate_slot_state(const MacMediaController* media,
                                  media::MediaKind kind,
                                  std::uint32_t slot,
                                  MediaSlotStatus* out) {
    if (media == nullptr || out == nullptr) return;
    const auto st = media->manager().state(kind, slot);
    if (st.status.ok() && st.value.has_value()) {
      out->occupied = st.value->occupied;
      out->path = st.value->path;
      out->label = st.value->label;
      out->bank = st.value->bank;
    }
    if (const media::IMediaPort* port = media->port(); port != nullptr) {
      const auto vm_st = port->query(kind, slot);
      if (vm_st.status.ok() && vm_st.value.has_value()) {
        out->vm_inserted = vm_st.value->occupied;
      }
    }
  }

  MacShell* shell_ = nullptr;
};

// ---------------------------------------------------------------------------
// TEM-0254: the icon tap of the mailbox (the menu of a media)
// ---------------------------------------------------------------------------

// The topics of the icon tap of the mailbox.  The tap of a media icon
// opens the menu of that media, exactly as the tap on the screen opens it,
// and the items of the menu are invoked with "menu.invoke" afterwards.
bool is_media_menu_topic(const std::string& topic) {
  return topic == "media.menu" || topic == "media.open_menu" || topic == "icon.tap";
}

std::string trim_ascii_text(const std::string& text) {
  std::size_t begin = 0;
  while (begin < text.size() &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  std::size_t end = text.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return text.substr(begin, end - begin);
}

std::string json_escape_text(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char c : input) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

// The value of a key of the payload.  The payload is a flat JSON object
// ({"kind":"floppy","slot":0}) or a list of "key=value" pairs; both are
// accepted, as the other mailbox commands accept both.
bool payload_value(const std::string& payload, const std::string& key,
                   std::string* out) {
  if (out == nullptr) return false;
  out->clear();
  const std::string trimmed = trim_ascii_text(payload);
  if (trimmed.empty()) return false;
  if (trimmed.front() == '{') {
    const std::string needle = "\"" + key + "\"";
    std::size_t pos = trimmed.find(needle);
    if (pos == std::string::npos) return false;
    pos = trimmed.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < trimmed.size() &&
           std::isspace(static_cast<unsigned char>(trimmed[pos])) != 0) {
      ++pos;
    }
    if (pos >= trimmed.size()) return false;
    if (trimmed[pos] == '"') {
      ++pos;
      const std::size_t end = trimmed.find('"', pos);
      if (end == std::string::npos) return false;
      *out = trimmed.substr(pos, end - pos);
      return true;
    }
    const std::size_t end = trimmed.find_first_of(",}", pos);
    *out = trim_ascii_text(trimmed.substr(pos, end - pos));
    return true;
  }
  const std::string needle = key + "=";
  std::size_t pos = trimmed.find(needle);
  while (pos != std::string::npos) {
    const bool boundary = pos == 0 || std::isspace(static_cast<unsigned char>(trimmed[pos - 1])) != 0;
    if (boundary) {
      const std::size_t value_begin = pos + needle.size();
      const std::size_t end = trimmed.find_first_of(" \t", value_begin);
      std::string value = trimmed.substr(value_begin, end - value_begin);
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
      }
      *out = value;
      return true;
    }
    pos = trimmed.find(needle, pos + 1);
  }
  return false;
}

bool parse_slot_text(const std::string& text, std::uint32_t* out) {
  if (out == nullptr) return false;
  const std::string trimmed = trim_ascii_text(text);
  if (trimmed.empty()) return false;
  char* end = nullptr;
  const unsigned long value = std::strtoul(trimmed.c_str(), &end, 10);
  if (end == trimmed.c_str() || *end != '\0' || value > 64ul) return false;
  *out = static_cast<std::uint32_t>(value);
  return true;
}

// TEM-0255: the id of a system icon ("icon.system.JOYYSTICK") names the
// system icon the tap of the mailbox activates.
bool parse_system_icon_kind(const std::string& id, gui::SystemIconKind* out) {
  if (out == nullptr) return false;
  const std::string trimmed = trim_ascii_text(id);
  const std::string prefix = "icon.system.";
  if (trimmed.rfind(prefix, 0) != 0) return false;
  const std::string name = trimmed.substr(prefix.size());
  for (std::uint8_t index = 0; index <= static_cast<std::uint8_t>(gui::SystemIconKind::Config);
       ++index) {
    const auto kind = static_cast<gui::SystemIconKind>(index);
    if (name == gui::system_icon_name(kind)) {
      *out = kind;
      return true;
    }
  }
  return false;
}

std::string system_icon_tap_reply(const std::string& topic,
                                  const std::string& request_id,
                                  const std::string& id_text,
                                  bool activated,
                                  const std::string& detail,
                                  MacShell* shell) {
  std::ostringstream oss;
  oss << "{"
      << "\"status\":\"" << (activated ? "ok" : "error") << "\""
      << ",\"command\":\"" << json_escape_text(topic) << "\""
      << ",\"request_id\":\"" << json_escape_text(request_id) << "\""
      << ",\"id\":\"" << json_escape_text(id_text) << "\""
      << ",\"activated\":" << (activated ? "true" : "false")
      << ",\"error_code\":\"" << (activated ? "" : "unsupported") << "\""
      << ",\"error\":\"" << json_escape_text(detail) << "\"";
  if (shell != nullptr) {
    oss << ",\"joystick_mode\":"
        << static_cast<std::int32_t>(shell->joystick_mode())
        << ",\"joystick_connected\":" << (shell->joystick_connected() ? "1" : "0")
        << ",\"joystick_status\":" << shell->joystick_status();
    const PackedRgba8 color =
        mac_joystick_icon_color(shell->joystick_mode(), shell->joystick_connected());
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X", color.red(), color.green(),
                  color.blue());
    oss << ",\"joystick_color\":\"" << buffer << "\"";
  }
  oss << "}";
  return oss.str();
}

std::string media_menu_reply(const std::string& topic, const std::string& request_id,
                             const std::string& kind_text, std::uint32_t slot,
                             bool opened, const std::string& detail,
                             const std::string& path,
                             const std::vector<std::pair<std::string, std::string>>& items) {
  std::ostringstream oss;
  oss << "{"
      << "\"status\":\"" << (opened ? "ok" : "error") << "\""
      << ",\"command\":\"" << json_escape_text(topic) << "\""
      << ",\"request_id\":\"" << json_escape_text(request_id) << "\""
      << ",\"kind\":\"" << json_escape_text(kind_text) << "\""
      << ",\"slot\":" << slot
      << ",\"menu_opened\":" << (opened ? "true" : "false")
      << ",\"menu_path\":\"" << json_escape_text(path) << "\""
      << ",\"error_code\":\"" << (opened ? "" : "unsupported") << "\""
      << ",\"error\":\"" << json_escape_text(detail) << "\""
      << ",\"items\":[";
  for (std::size_t index = 0; index < items.size(); ++index) {
    if (index > 0) oss << ",";
    oss << "{\"label\":\"" << json_escape_text(items[index].first)
        << "\",\"command\":\"" << json_escape_text(items[index].second) << "\"}";
  }
  oss << "]}";
  return oss.str();
}

// The icon tap of the mailbox: the menu of the media opens, and the reply
// carries the path of the menu and its items, so that the flow is
// observable and the items can be invoked with "menu.invoke".
MacControlMessage dispatch_media_menu(MacShell* shell, const MacControlMessage& message) {
  std::string kind_text;
  std::string slot_text;
  payload_value(message.payload, "kind", &kind_text);
  if (kind_text.empty()) payload_value(message.payload, "media_kind", &kind_text);
  if (kind_text.empty()) payload_value(message.payload, "media", &kind_text);
  payload_value(message.payload, "slot", &slot_text);
  if (slot_text.empty()) payload_value(message.payload, "drive_index", &slot_text);
  std::uint32_t slot = 0;
  if (!parse_slot_text(slot_text, &slot)) {
    slot = 0;
  }
  const std::string reply_topic = message.topic + ".reply";
  if (shell == nullptr) {
    return MacControlMessage{reply_topic,
                             media_menu_reply(message.topic, message.request_id, kind_text,
                                              slot, false, "the shell is not available",
                                              std::string(), {})};
  }
  const auto kind = parse_media_kind_token(kind_text);
  if (!kind.has_value()) {
    return MacControlMessage{reply_topic,
                             media_menu_reply(message.topic, message.request_id, kind_text,
                                              slot, false, "unknown media kind",
                                              std::string(), {})};
  }
  const bool opened = shell->open_media_menu(*kind, slot);
  MacMenuController* menu = shell->menu();
  const std::string path = menu != nullptr ? menu->breadcrumb() : std::string();
  const std::vector<std::pair<std::string, std::string>> items =
      menu != nullptr ? menu->current_level_items()
                      : std::vector<std::pair<std::string, std::string>>();
  const std::string detail =
      opened ? std::string()
             : std::string("the menu of the machine has no entry for this media");
  return MacControlMessage{reply_topic,
                           media_menu_reply(message.topic, message.request_id, kind_text,
                                            slot, opened, detail, path, items)};
}

// The tap of a system icon: the icon is activated exactly as a click on the
// screen activates it (TEM-0255).
MacControlMessage dispatch_system_icon_tap(MacShell* shell,
                                           const MacControlMessage& message) {
  std::string id_text;
  payload_value(message.payload, "id", &id_text);
  if (id_text.empty()) payload_value(message.payload, "icon", &id_text);
  if (id_text.empty()) payload_value(message.payload, "icon_id", &id_text);
  const std::string reply_topic = message.topic + ".reply";
  if (shell == nullptr) {
    return MacControlMessage{reply_topic,
                             system_icon_tap_reply(message.topic, message.request_id,
                                                   id_text, false,
                                                   "the shell is not available", nullptr)};
  }
  gui::SystemIconKind kind = gui::SystemIconKind::Exit;
  if (!parse_system_icon_kind(id_text, &kind)) {
    return MacControlMessage{reply_topic,
                             system_icon_tap_reply(message.topic, message.request_id,
                                                   id_text, false,
                                                   "unknown system icon", shell)};
  }
  const Status activated = shell->activate_system_icon(kind);
  return MacControlMessage{reply_topic,
                           system_icon_tap_reply(message.topic, message.request_id,
                                                 id_text, activated.ok(),
                                                 activated.detail, shell)};
}

}  // namespace

struct MacCommonOpsController::Impl {
  explicit Impl(MacShell* shell)
      : shell(shell),
        menu_adapter(shell),
        param_adapter(shell),
        media_adapter(shell),
        dispatcher(&menu_adapter, &param_adapter, &media_adapter) {}

  MacShell* shell = nullptr;
  MacMenuCommandPortAdapter menu_adapter;
  MacParameterPortAdapter param_adapter;
  MacMediaOpsPortAdapter media_adapter;
  MailboxOpsDispatcher dispatcher;
};

Result<std::unique_ptr<MacCommonOpsController>> MacCommonOpsController::create(
    MacShell* shell) {
  if (shell == nullptr) {
    return Result<std::unique_ptr<MacCommonOpsController>>{
        Status{Status::InvalidArgument, "MacCommonOpsController requires a non-null MacShell"},
        std::nullopt};
  }
  return Result<std::unique_ptr<MacCommonOpsController>>{
      Status{}, std::unique_ptr<MacCommonOpsController>(new MacCommonOpsController(shell))};
}

MacCommonOpsController::MacCommonOpsController(MacShell* shell)
    : impl_(std::make_unique<Impl>(shell)) {}

MacCommonOpsController::~MacCommonOpsController() = default;

const neo::mailbox::MailboxOpsDispatcher& MacCommonOpsController::dispatcher() const {
  return impl_->dispatcher;
}

MacControlMessage MacCommonOpsController::dispatch_message(
    const MacControlMessage& message,
    std::uint64_t frame_index) {
  // TEM-0254: the icon tap of the mailbox (the topic of the media menu).
  // It is a Mac only topic: the portable dispatcher of the mailbox does
  // not know it, so it is answered here.
  if (is_media_menu_topic(message.topic)) {
    // TEM-0255: the tap of a system icon is the same topic: the payload
    // names the icon, so the tap of the mailbox and the click on the screen
    // share one path.
    if (message.topic == "icon.tap") {
      std::string id_text;
      payload_value(message.payload, "id", &id_text);
      if (id_text.empty()) payload_value(message.payload, "icon", &id_text);
      if (id_text.empty()) payload_value(message.payload, "icon_id", &id_text);
      gui::SystemIconKind kind = gui::SystemIconKind::Exit;
      if (parse_system_icon_kind(id_text, &kind)) {
        return dispatch_system_icon_tap(impl_->shell, message);
      }
    }
    return dispatch_media_menu(impl_->shell, message);
  }
  const MailboxMessage req{message.topic, message.payload};
  const MailboxMessage rep = impl_->dispatcher.dispatch(req, frame_index);
  return MacControlMessage{rep.topic, rep.payload};
}

void MacCommonOpsController::on_frame_begin(const MacStepFrame& frame,
                                            MacMessageQueue* inbox) {
  if (inbox == nullptr || inbox->empty()) return;

  std::vector<MacControlMessage> passthrough;
  MacControlMessage msg;
  while (inbox->pop(&msg)) {
    if (MailboxOpsDispatcher::is_supported_topic(msg.topic)) {
      pending_replies_.push_back(dispatch_message(msg, frame.index));
    } else {
      passthrough.push_back(std::move(msg));
    }
  }
  for (const MacControlMessage& kept : passthrough) {
    inbox->push(kept);
  }
}

void MacCommonOpsController::on_frame_end(const MacStepFrame& frame,
                                          MacMessageQueue* outbox) {
  (void)frame;
  if (outbox == nullptr) return;
  while (!pending_replies_.empty()) {
    outbox->push(pending_replies_.front());
    pending_replies_.pop_front();
  }
}

}  // namespace neo::mac
