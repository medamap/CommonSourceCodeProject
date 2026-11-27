#include "mac_menu_actions.hpp"

#include "mac_menu_actions_data.hpp"

namespace neo::mac {

MacMenuActions::MacMenuActions(neo::MenuActionEngine engine, std::string config_path)
    : engine_(std::move(engine)), config_path_(std::move(config_path)) {}

std::unique_ptr<MacMenuActions> MacMenuActions::create(const std::string& config_path) {
  auto actions = std::unique_ptr<MacMenuActions>(new MacMenuActions(
      neo::MenuActionEngine(mac_menu_action_specs(), mac_menu_action_groups()), config_path));
  if (!config_path.empty()) {
    const Status status = read_mac_menu_config(config_path, &actions->config_);
    if (!status.ok()) return nullptr;
  }
  return actions;
}

bool MacMenuActions::checked(const std::string& command) const {
  MacMenuConfigPort port(const_cast<MacMenuConfig*>(&config_));
  return engine_.checked(command, port);
}

neo::Status MacMenuActions::click(const std::string& command, MacMenuActionTarget* target) {
  MacMenuConfigPort port(&config_);
  const neo::MenuClickResult result = engine_.click(command, &port);
  if (!result.status.ok()) return result.status;
  if (result.config_changed && !config_path_.empty()) {
    const Status status = write_mac_menu_config(config_path_, config_);
    if (!status.ok()) return status;
  }
  for (const neo::MenuEffect effect : result.effects) {
    if (target == nullptr) break;
    Status status;
    switch (effect) {
      case neo::MenuEffect::kNone:
        continue;
      case neo::MenuEffect::kUpdateConfig:
        status = target->apply_config();
        break;
      case neo::MenuEffect::kClearScreen:
        status = target->clear_screen();
        break;
      case neo::MenuEffect::kRelayoutWindow:
        status = target->relayout_window();
        break;
      case neo::MenuEffect::kSetAutoKeyChar:
        status = target->set_auto_key_char(config_.romaji_to_kana);
        break;
    }
    if (!status.ok()) return status;
  }
  const neo::MenuActionSpec* spec = engine_.find(command);
  if (spec == nullptr || spec->kind != neo::MenuActionKind::kCommand) return result.status;
  if (spec->action == neo::MenuCommandAction::kExit && !config_path_.empty()) {
    const Status status = write_mac_menu_config(config_path_, config_);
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
