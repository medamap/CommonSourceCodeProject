#pragma once

// The semantics of the click of an item of a menu.
//
// The menu of the product is the tree of the persistent menu data, and the
// table of the actions of the items is the product form of the facts of the
// two reference handlers (the Windows origin and its Android
// implementation).  This header is the contract of the common layer of the
// semantics: the rules of the reference handlers are implemented once, and
// the ports bind their configuration and their machine to it.
//
// The rules of the semantics are the rules of the reference handlers:
//
//   * a radio group is a contiguous range of the numeric identifiers of its
//     members.  Every member of the group has the value of the
//     configuration it selects, and the checked member of the group is the
//     member whose value is the value of the configuration;
//   * a check item is a command that flips or cycles the value of its
//     field, and the state of the item is the state the reference handler
//     queries for the item;
//   * a command action is a command that writes no configuration field: the
//     action is the call the reference handler makes, and the port performs
//     it through the sink of the engine.
//
// The configuration is reached through a port, so the engine does not know
// the layout of the configuration of a port.

#include <cstdint>
#include <string>
#include <vector>

#include "types.hpp"

namespace neo {

// The kind of the action of a command.
enum class MenuActionKind {
  // The command is a member of a radio group.
  kRadio,
  // The command is a check item.
  kCheck,
  // The command is an action: it writes no configuration field.
  kCommand,
  // The command has no meaning on the host: its handler in the reference is
  // a handler of another platform.
  kUnsupported,
};

// The state of a check item.
enum class MenuCheckPredicate {
  // The field is not zero.
  kNonZero,
  // The field is one.
  kEqualsOne,
  // The field is positive.
  kGreaterZero,
  // The field is greater than one.
  kGreaterOne,
};

// The change of the value of a check item.
enum class MenuCheckRule {
  // The value does not change.
  kNone,
  // The value is flipped between zero and one.
  kToggle,
  // The value becomes one minus the value.
  kFlip,
  // The value is advanced by one, wrapping at the modulus.
  kCycle,
};

// The action of a command that writes no configuration field.
enum class MenuCommandAction {
  kNone,
  kReset,
  kSaveState,
  kLoadState,
  kOpenDebugger,
  kCloseDebugger,
  kCaptureScreen,
  kRecordMovie,
  kRecordSound,
  kRecordStop,
  kAutoKeyStart,
  kAutoKeyStop,
  kSetAutoKeyChar,
  kExit,
};

// The effect of a command on the host.
enum class MenuEffect {
  // The command has no effect on the host.
  kNone,
  // The host applies the configuration to the machine.
  kUpdateConfig,
  // The host clears the screen of the machine.
  kClearScreen,
  // The host lays the window of the machine out again.
  kRelayoutWindow,
  // The host starts or stops the conversion of the romaji to the kana.
  kSetAutoKeyChar,
};

// The action of one command of a menu.
struct MenuActionSpec {
  // The command key of the command.
  std::string command;
  // The numeric identifier of the command.
  std::int32_t id = 0;
  // The kind of the action.
  MenuActionKind kind = MenuActionKind::kUnsupported;
  // The name of the radio group of the command, empty when the command is
  // not a member of a group.
  std::string group;
  // The value of the configuration the command selects.  For a radio member
  // the value is the value of the group; for the other kinds the value is
  // zero.
  std::int32_t value = 0;
  // The configuration field the command writes, empty when the command
  // writes no field.
  std::string field;
  // The state of the check item.
  MenuCheckPredicate predicate = MenuCheckPredicate::kNonZero;
  // The change of the value of the check item.
  MenuCheckRule rule = MenuCheckRule::kNone;
  // The modulus of the cycle of the check item.
  std::int32_t modulus = 0;
  // The action of the command.
  MenuCommandAction action = MenuCommandAction::kNone;
  // The argument of the action: the slot of the state, the processor of the
  // debugger or the index of the recording.
  std::int32_t argument = 0;
  // The effects of the command on the host.
  std::vector<MenuEffect> effects;
};

// A radio group of a menu.
//
// The members of a group are the commands of the contiguous range of the
// numeric identifiers of the group.
struct MenuActionGroup {
  // The index of the group.
  std::int32_t index = 0;
  // The name of the group.
  std::string name;
  // The configuration field of the group.
  std::string field;
  // The first numeric identifier of the range of the group.
  std::int32_t first_id = 0;
  // The last numeric identifier of the range of the group.
  std::int32_t last_id = 0;
  // The members of the group.
  std::vector<std::string> members;
};

// The configuration the engine reads and writes.
//
// The fields are named as the fields of the configuration of the core, so
// that the table of the actions names them as the reference handlers name
// them.
class MenuConfigPort {
 public:
  virtual ~MenuConfigPort() = default;

  // Reads the value of a field.  False when the port has no such field.
  virtual bool read(const std::string& field, std::int32_t* value) const = 0;

  // Writes the value of a field.  False when the port has no such field.
  virtual bool write(const std::string& field, std::int32_t value) = 0;
};

// The result of the click of a command.
struct MenuClickResult {
  // The status of the click.
  Status status;
  // True when the click changed the configuration.
  bool config_changed = false;
  // The effects of the command on the host.
  std::vector<MenuEffect> effects;
  // The action of the command, when the command is a command action.
  MenuCommandAction action = MenuCommandAction::kNone;
  // The argument of the action: the slot of the state, the processor of the
  // debugger or the index of the recording.
  std::int32_t argument = 0;
};

// The semantics of the click of the items of a menu.
class MenuActionEngine {
 public:
  MenuActionEngine(std::vector<MenuActionSpec> specs, std::vector<MenuActionGroup> groups);

  // The action of a command, or null when the menu has no such command.
  const MenuActionSpec* find(const std::string& command) const;

  // The action of a command by numeric identifier, or null when not found.
  const MenuActionSpec* find_by_id(std::int32_t id) const;

  // The radio groups of the menu.
  const std::vector<MenuActionGroup>& groups() const { return groups_; }

  // The contiguous-ID radio group of a command, or null when not a radio item.
  const MenuActionGroup* group_of(const std::string& command) const;

  // The contiguous-ID radio group containing a numeric identifier, or null.
  const MenuActionGroup* group_of_id(std::int32_t id) const;

  // True when the command is a member of a radio group.
  bool is_radio(const std::string& command) const;

  // The state of the item of a command: the item of a radio group is
  // checked when the value of the configuration is the value of the member,
  // and the item of a check item is checked when the value of its field
  // satisfies the predicate of the item.
  bool checked(const std::string& command, const MenuConfigPort& config) const;

  // Applies the click of a command: the configuration of the port is
  // updated and the action of the command is reported in the result.
  MenuClickResult click(const std::string& command, MenuConfigPort* config);

  // Applies the click of a command identified by its numeric resource ID.
  MenuClickResult click_id(std::int32_t id, MenuConfigPort* config);

 private:
  std::vector<MenuActionSpec> specs_;
  std::vector<MenuActionGroup> groups_;
};

} // namespace neo
