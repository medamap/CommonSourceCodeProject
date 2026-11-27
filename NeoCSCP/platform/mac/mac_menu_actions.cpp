#include "mac_menu_actions.hpp"

#include "mac_menu_actions_data.hpp"
#include "mac_vm.hpp"

namespace neo::mac {

MacMenuActions::MacMenuActions(neo::MenuActionEngine engine,
                               std::string config_path,
                               IMacVmConfig* core_config)
    : engine_(std::move(engine)),
      config_path_(std::move(config_path)),
      core_config_(core_config) {}

std::unique_ptr<MacMenuActions> MacMenuActions::create(
    const std::string& config_path,
    IMacVmConfig* core_config) {
  auto actions = std::unique_ptr<MacMenuActions>(new MacMenuActions(
      neo::MenuActionEngine(mac_menu_action_specs(), mac_menu_action_groups()),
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
    const Status core_status = core_config_->save_core_config(config_path_);
    if (!core_status.ok()) return core_status;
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
