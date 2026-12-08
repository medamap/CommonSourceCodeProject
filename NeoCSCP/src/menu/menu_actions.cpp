#include "neo/menu.hpp"

namespace neo {
namespace {

// The value of the field of a check item after the rule of the item.
std::int32_t apply_rule(MenuCheckRule rule, std::int32_t value, std::int32_t modulus) {
  switch (rule) {
    case MenuCheckRule::kNone:
      return value;
    case MenuCheckRule::kToggle:
      return value == 0 ? 1 : 0;
    case MenuCheckRule::kFlip:
      return 1 - value;
    case MenuCheckRule::kCycle:
      return modulus > 0 ? (value + 1) % modulus : value;
  }
  return value;
}

// The state of a check item from the value of its field.
bool satisfies(MenuCheckPredicate predicate, std::int32_t value) {
  switch (predicate) {
    case MenuCheckPredicate::kNonZero:
      return value != 0;
    case MenuCheckPredicate::kEqualsOne:
      return value == 1;
    case MenuCheckPredicate::kGreaterZero:
      return value > 0;
    case MenuCheckPredicate::kGreaterOne:
      return value > 1;
  }
  return false;
}

} // namespace

MenuActionEngine::MenuActionEngine(std::vector<MenuActionSpec> specs,
                                   std::vector<MenuActionGroup> groups)
    : specs_(std::move(specs)), groups_(std::move(groups)) {}

const MenuActionSpec* MenuActionEngine::find(const std::string& command) const {
  for (const MenuActionSpec& spec : specs_) {
    if (spec.command == command) return &spec;
  }
  return nullptr;
}

const MenuActionSpec* MenuActionEngine::find_by_id(std::int32_t id) const {
  for (const MenuActionSpec& spec : specs_) {
    if (spec.id == id) return &spec;
  }
  return nullptr;
}

const MenuActionGroup* MenuActionEngine::group_of(const std::string& command) const {
  const MenuActionSpec* spec = find(command);
  if (spec == nullptr || spec->kind != MenuActionKind::kRadio) return nullptr;
  for (const MenuActionGroup& group : groups_) {
    if (group.name == spec->group &&
        spec->id >= group.first_id && spec->id <= group.last_id) {
      return &group;
    }
  }
  return nullptr;
}

const MenuActionGroup* MenuActionEngine::group_of_id(std::int32_t id) const {
  for (const MenuActionGroup& group : groups_) {
    if (id >= group.first_id && id <= group.last_id) return &group;
  }
  return nullptr;
}

bool MenuActionEngine::is_radio(const std::string& command) const {
  return group_of(command) != nullptr;
}

bool MenuActionEngine::checked(const std::string& command,
                               const MenuConfigPort& config) const {
  const MenuActionSpec* spec = find(command);
  if (spec == nullptr) return false;
  if (spec->kind == MenuActionKind::kRadio) {
    // The checked member of a radio group is the member within the group's
    // contiguous ID range whose value matches the configuration field.
    const MenuActionGroup* group = group_of(command);
    if (group == nullptr) return false;
    std::int32_t value = 0;
    if (!config.read(group->field, &value)) return false;
    return value == spec->value;
  }
  if (spec->kind == MenuActionKind::kCheck) {
    std::int32_t value = 0;
    if (!config.read(spec->field, &value)) return false;
    return satisfies(spec->predicate, value);
  }
  return false;
}

MenuClickResult MenuActionEngine::click_id(std::int32_t id, MenuConfigPort* config) {
  const MenuActionSpec* spec = find_by_id(id);
  if (spec == nullptr) {
    MenuClickResult result;
    result.status = Status{Status::InvalidArgument,
                           "the menu has no command with id: " + std::to_string(id)};
    return result;
  }
  return click(spec->command, config);
}

MenuClickResult MenuActionEngine::click(const std::string& command,
                                       MenuConfigPort* config) {
  MenuClickResult result;
  if (config == nullptr) {
    result.status = Status{Status::InvalidArgument, "the configuration of the menu is missing"};
    return result;
  }
  const MenuActionSpec* spec = find(command);
  if (spec == nullptr) {
    result.status = Status{Status::InvalidArgument, "the menu has no such command: " + command};
    return result;
  }
  result.effects = spec->effects;
  result.action = spec->action;
  result.argument = spec->argument;
  switch (spec->kind) {
    case MenuActionKind::kUnsupported:
      result.status = Status{Status::Unsupported,
                             "the command has no meaning on this host: " + spec->command};
      return result;
    case MenuActionKind::kRadio: {
      const MenuActionGroup* group = group_of(command);
      if (group == nullptr) {
        result.status = Status{Status::InvalidArgument,
                               "the radio command is outside its contiguous group: " + spec->command};
        return result;
      }
      if (!config->write(group->field, spec->value)) {
        result.status = Status{Status::InvalidArgument,
                               "the configuration has no such field: " + group->field};
        return result;
      }
      result.config_changed = true;
      break;
    }
    case MenuActionKind::kCheck: {
      std::int32_t value = 0;
      if (!config->read(spec->field, &value)) {
        result.status = Status{Status::InvalidArgument,
                               "the configuration has no such field: " + spec->field};
        return result;
      }
      const std::int32_t updated = apply_rule(spec->rule, value, spec->modulus);
      if (!config->write(spec->field, updated)) {
        result.status = Status{Status::InvalidArgument,
                               "the configuration has no such field: " + spec->field};
        return result;
      }
      result.config_changed = true;
      break;
    }
    case MenuActionKind::kCommand:
      break;
  }
  result.status = Status{};
  return result;
}

} // namespace neo
