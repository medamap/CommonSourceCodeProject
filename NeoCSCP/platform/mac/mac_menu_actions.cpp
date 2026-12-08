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

void append_vm_hardware_switch_specs(std::vector<neo::MenuActionSpec>* specs,
                                     std::vector<neo::MenuActionGroup>* groups) {
  if (specs == nullptr || groups == nullptr) return;
  const auto next_group_index = static_cast<std::int32_t>(groups->size());

  // Drive 0 device type radio group: ID_VM_DRIVE_TYPE0..7 (41071..41078)
  // Matches src/res/resource.h and X1turbo VM::update_dipswitch().
  if (!has_spec(*specs, "ID_VM_DRIVE_TYPE0")) {
    neo::MenuActionGroup drive_group;
    drive_group.index = next_group_index;
    drive_group.name = "drive_type:ID_VM_DRIVE_TYPE0";
    drive_group.field = "drive_type";
    drive_group.first_id = 41071;
    drive_group.last_id = 41078;
    for (std::int32_t i = 0; i < 8; ++i) {
      const std::string cmd = "ID_VM_DRIVE_TYPE" + std::to_string(i);
      drive_group.members.push_back(cmd);
      neo::MenuActionSpec spec;
      spec.command = cmd;
      spec.id = 41071 + i;
      spec.kind = neo::MenuActionKind::kRadio;
      spec.group = drive_group.name;
      spec.value = i;
      spec.field = "drive_type";
      spec.predicate = neo::MenuCheckPredicate::kNonZero;
      spec.rule = neo::MenuCheckRule::kNone;
      spec.modulus = 0;
      spec.action = neo::MenuCommandAction::kNone;
      spec.argument = 0;
      spec.effects = {neo::MenuEffect::kUpdateConfig};
      specs->push_back(std::move(spec));
    }
    groups->push_back(std::move(drive_group));
  }

  // Monitor type radio group: ID_VM_MONITOR_TYPE0..1 (41131..41132)
  // 0 = High Resolution, 1 = Standard (X1turbo VM::update_dipswitch()).
  if (!has_spec(*specs, "ID_VM_MONITOR_TYPE0")) {
    neo::MenuActionGroup mon_group;
    mon_group.index = static_cast<std::int32_t>(groups->size());
    mon_group.name = "monitor_type:ID_VM_MONITOR_TYPE0";
    mon_group.field = "monitor_type";
    mon_group.first_id = 41131;
    mon_group.last_id = 41132;
    for (std::int32_t i = 0; i < 2; ++i) {
      const std::string cmd = "ID_VM_MONITOR_TYPE" + std::to_string(i);
      mon_group.members.push_back(cmd);
      neo::MenuActionSpec spec;
      spec.command = cmd;
      spec.id = 41131 + i;
      spec.kind = neo::MenuActionKind::kRadio;
      spec.group = mon_group.name;
      spec.value = i;
      spec.field = "monitor_type";
      spec.predicate = neo::MenuCheckPredicate::kNonZero;
      spec.rule = neo::MenuCheckRule::kNone;
      spec.modulus = 0;
      spec.action = neo::MenuCommandAction::kNone;
      spec.argument = 0;
      spec.effects = {neo::MenuEffect::kUpdateConfig};
      specs->push_back(std::move(spec));
    }
    groups->push_back(std::move(mon_group));
  }
}

}  // namespace

MacMenuActions::MacMenuActions(neo::MenuActionEngine engine,
                               std::string config_path,
                               IMacVmConfig* core_config)
    : engine_(std::move(engine)),
      config_path_(std::move(config_path)),
      core_config_(core_config) {}

std::unique_ptr<MacMenuActions> MacMenuActions::create(
    const std::string& config_path,
    IMacVmConfig* core_config) {
  std::vector<neo::MenuActionSpec> specs = mac_menu_action_specs();
  std::vector<neo::MenuActionGroup> groups = mac_menu_action_groups();
  append_special_reset_spec(&specs);
  append_vm_hardware_switch_specs(&specs, &groups);
  auto actions = std::unique_ptr<MacMenuActions>(new MacMenuActions(
      neo::MenuActionEngine(std::move(specs), std::move(groups)),
      config_path, core_config));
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

bool MacMenuActions::checked(const std::string& command) const {
  MacMenuConfigPort port(const_cast<MacMenuConfig*>(&config_), core_config_);
  return engine_.checked(command, port);
}

neo::Status MacMenuActions::click(const std::string& command, MacMenuActionTarget* target) {
  MacMenuConfigPort port(&config_, core_config_);
  const neo::MenuClickResult result = engine_.click(command, &port);
  if (!result.status.ok()) return result.status;
  if (result.config_changed && !config_path_.empty()) {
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
