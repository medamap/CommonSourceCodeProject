#include "mac_menu_actions.hpp"

#include "mac_config_rotation.hpp"
#include "mac_menu_actions_data.hpp"
#include "mac_vm.hpp"

namespace neo::mac {
namespace {

bool has_spec(const std::vector<neo::MenuActionSpec>& specs, const std::string& command) {
  for (const auto& s : specs) {
    if (s.command == command) return true;
  }
  return false;
}

// The spec of the special reset (the NMI) of the machine.
//
// The command is the ID_SPECIAL_RESET of the reference handler, whose
// handler calls the special reset of the machine (EMU::special_reset).
// The persistent data guards the command by the machine capability
// USE_SPECIAL_RESET, so the generated table of the menu holds no spec
// for it; the Mac host runs the X1 turbo, whose core VM provides the
// capability, so the port appends the spec here.
//
// The action of the spec is the reset action and the argument of the
// action tells the two resets of the machine apart: the ordinary reset
// is the reset action with the argument zero.
void append_special_reset_spec(std::vector<neo::MenuActionSpec>* specs) {
  if (specs == nullptr) return;
  if (has_spec(*specs, "ID_SPECIAL_RESET")) return;
  neo::MenuActionSpec spec;
  spec.command = "ID_SPECIAL_RESET";
  spec.id = 40002;
  spec.kind = neo::MenuActionKind::kCommand;
  spec.predicate = neo::MenuCheckPredicate::kNonZero;
  spec.rule = neo::MenuCheckRule::kNone;
  spec.modulus = 0;
  spec.action = neo::MenuCommandAction::kReset;
  spec.argument = kSpecialResetArgument;
  spec.effects = {neo::MenuEffect::kNone};
  specs->push_back(std::move(spec));
}

// Win32 FD_MENU_ITEMS uses independent toggles. Write protection belongs
// to the mounted disk; its field is a VM state projection, never an INI key.
void append_floppy_specs(std::vector<neo::MenuActionSpec>* specs,
                         const std::vector<MacMenuNodeData>* rows) {
  const auto& menu_rows = rows != nullptr ? *rows : mac_menu_nodes();
  for (int drive = 0; drive < 8; ++drive) {
    const char* commands[] = {"ID_WRITE_PROTECT_FD", "ID_CORRECT_TIMING_FD", "ID_IGNORE_CRC_FD"};
    const char* fields[] = {"floppy_write_protected_", "correct_disk_timing_", "ignore_disk_crc_"};
    for (int option = 0; option < 3; ++option) {
      const std::string command = commands[option] + std::to_string(drive + 1);
      bool present = false;
      for (const auto& row : menu_rows) {
        if (row.kind == MacMenuNodeKind::Command && row.command == command && row.enabled)
          present = true;
      }
      if (!present || has_spec(*specs, command)) continue;
      specs->push_back({command, 42006 + drive * 100 + option,
                        neo::MenuActionKind::kCheck, "", 0,
                        fields[option] + std::to_string(drive),
                        neo::MenuCheckPredicate::kNonZero, neo::MenuCheckRule::kToggle,
                        0, neo::MenuCommandAction::kNone, 0, {neo::MenuEffect::kNone}});
    }
  }
}

}  // namespace

bool mac_is_floppy_option(const std::string& command) {
  for (const char* prefix : {"ID_WRITE_PROTECT_FD", "ID_CORRECT_TIMING_FD", "ID_IGNORE_CRC_FD"}) {
    const std::string start(prefix);
    if (command.size() == start.size() + 1 && command.compare(0, start.size(), start) == 0 &&
        command.back() >= '1' && command.back() <= '8') return true;
  }
  return false;
}

MacMenuActions::MacMenuActions(neo::MenuActionEngine engine,
                               std::string config_path,
                               IMacVmConfig* core_config)
    : engine_(std::move(engine)),
      config_path_(std::move(config_path)),
      core_config_(core_config) {}

std::unique_ptr<MacMenuActions> MacMenuActions::create(
    const std::string& config_path,
    IMacVmConfig* core_config,
    const std::vector<MacMenuNodeData>* machine_rows) {
  std::vector<neo::MenuActionSpec> specs = mac_menu_action_specs();
  std::vector<neo::MenuActionGroup> groups = mac_menu_action_groups();
  append_special_reset_spec(&specs);
  append_floppy_specs(&specs, machine_rows);
  auto actions = std::unique_ptr<MacMenuActions>(new MacMenuActions(
      neo::MenuActionEngine(std::move(specs), std::move(groups)),
      config_path, core_config));
  if (machine_rows != nullptr) {
    actions->has_machine_rows_ = true;
    for (const auto& row : *machine_rows) {
      if (row.kind == MacMenuNodeKind::Command && mac_is_device_menu_action(row.command)) {
        auto& enabled = actions->device_rows_[row.command];
        enabled = enabled || row.enabled;
      }
    }
  }
  if (core_config != nullptr) {
    if (!config_path.empty()) {
      const Status status = read_mac_menu_frontend_config(config_path, &actions->config_);
      if (!status.ok()) return nullptr;
    }
    sync_mac_menu_config_from_core(*core_config, &actions->config_);
  } else if (!config_path.empty()) {
    const Status status = read_mac_menu_config(config_path, &actions->config_);
    if (!status.ok()) return nullptr;
  }
  return actions;
}

neo::Status MacMenuActions::save() const {
  if (config_path_.empty()) return neo::Status{};
  if (core_config_ != nullptr) {
    // The writer of the core is the generated one: the content of the file
    // is read before the write and the backups are rotated afterwards when
    // the content really changed (TEM-0231).
    std::string before;
    const bool had_content = read_config_file(config_path_, &before);
    const Status core_status = core_config_->save_core_config(config_path_);
    if (!core_status.ok()) return core_status;
    std::string after;
    if (read_config_file(config_path_, &after) && (!had_content || after != before)) {
      const Status rotated =
          rotate_config_backups(config_path_, had_content ? before : std::string());
      if (!rotated.ok()) return rotated;
    }
    return write_mac_menu_frontend_config(config_path_, config_);
  }
  return write_mac_menu_config(config_path_, config_);
}

neo::Status MacMenuActions::reload() {
  if (config_path_.empty()) return neo::Status{};
  if (core_config_ != nullptr) {
    const Status core_status = core_config_->load_core_config(config_path_);
    if (!core_status.ok()) return core_status;
    const Status fe_status = read_mac_menu_frontend_config(config_path_, &config_);
    if (!fe_status.ok()) return fe_status;
    sync_mac_menu_config_from_core(*core_config_, &config_);
    return neo::Status{};
  }
  return read_mac_menu_config(config_path_, &config_);
}

bool MacMenuActions::device_command_present(const std::string& command) const {
  return !has_machine_rows_ || device_rows_.count(command) != 0;
}

bool MacMenuActions::device_command_enabled(const std::string& command) const {
  if (has_machine_rows_) {
    const auto row = device_rows_.find(command);
    if (row == device_rows_.end() || !row->second) return false;
  }
  const auto* spec = engine_.find(command);
  if (spec == nullptr || spec->field.empty()) return false;
  if (core_config_ == nullptr) return spec->field == "cpu_power";
  if (spec->kind == neo::MenuActionKind::kRadio &&
      spec->value >= core_config_->device_menu_radio_limit(spec->field)) return false;
  std::int32_t current = 0;
  return core_config_->read_core_config_int(spec->field, &current);
}

bool MacMenuActions::checked(const std::string& command) const {
  MacMenuConfigPort port(const_cast<MacMenuConfig*>(&config_), core_config_);
  return engine_.checked(command, port);
}

bool MacMenuActions::floppy_option_enabled(const std::string& command) const {
  const auto* spec = engine_.find(command);
  std::int32_t value = 0;
  return mac_is_floppy_option(command) && spec != nullptr && core_config_ != nullptr &&
         core_config_->read_core_config_int(spec->field, &value);
}

neo::Status MacMenuActions::click(const std::string& command, MacMenuActionTarget* target) {
  if (mac_is_floppy_option(command) && !floppy_option_enabled(command)) {
    return {Status::Unsupported, "Floppy option is unavailable: " + command};
  }
  const bool device = mac_is_device_menu_action(command);
  if (device && !device_command_enabled(command)) {
    return {Status::Unsupported, "Device command is unavailable in this machine: " + command};
  }
  MacMenuConfigPort port(&config_, core_config_);
  const neo::MenuClickResult result = engine_.click(command, &port);
  if (!result.status.ok()) return result.status;
  const bool disk_state = command.rfind("ID_WRITE_PROTECT_FD", 0) == 0;
  if (!device && !disk_state && result.config_changed && !config_path_.empty()) {
    const Status status = save();
    if (!status.ok()) return status;
  }
  for (const neo::MenuEffect effect : result.effects) {
    Status status;
    switch (effect) {
      case neo::MenuEffect::kNone:
        continue;
      case neo::MenuEffect::kUpdateConfig:
        if (core_config_ != nullptr) {
          status = core_config_->apply_core_config();
          if (!status.ok()) return status;
        }
        if (target != nullptr) {
          status = target->apply_config();
        }
        break;
      case neo::MenuEffect::kClearScreen:
        if (target != nullptr) status = target->clear_screen();
        break;
      case neo::MenuEffect::kRelayoutWindow:
        if (target != nullptr) status = target->relayout_window();
        break;
      case neo::MenuEffect::kSetAutoKeyChar:
        if (target != nullptr) status = target->set_auto_key_char(config_.romaji_to_kana);
        break;
    }
    if (!status.ok()) return status;
  }
  // Device updates can normalize related core bits. Persist the resulting state,
  // rather than saving the pre-update mask; reset-only selections have no effect.
  if (device && result.config_changed && !config_path_.empty()) {
    const auto saved = save();
    if (!saved.ok()) return saved;
  }
  const neo::MenuActionSpec* spec = engine_.find(command);
  if (spec == nullptr || spec->kind != neo::MenuActionKind::kCommand) return result.status;
  if (spec->action == neo::MenuCommandAction::kExit && !config_path_.empty()) {
    const Status status = save();
    if (!status.ok()) return status;
  }
  if (target == nullptr) {
    return neo::Status{neo::Status::Unsupported, "the host has no machine for the menu"};
  }
  return target->perform(spec->action, spec->argument);
}

neo::Status MacMenuActions::click_id(std::int32_t id, MacMenuActionTarget* target) {
  const neo::MenuActionSpec* spec = engine_.find_by_id(id);
  if (spec == nullptr) {
    return neo::Status{neo::Status::InvalidArgument,
                       "the menu has no command with id: " + std::to_string(id)};
  }
  return click(spec->command, target);
}

} // namespace neo::mac
