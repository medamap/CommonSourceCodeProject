#pragma once

// The click handling of the menu of the Mac version.
//
// The host owns the configuration the menu writes, the engine of the
// semantics and the path of the file of the configuration of the machine.
// A click of an item of the menu updates the configuration, writes the file
// of the machine and hands the action of the item to the machine.

#include <memory>
#include <string>
#include <vector>
#include <unordered_map>

#include "mac_menu_config.hpp"
#include "mac_menu_data.hpp"
#include "neo/menu.hpp"

namespace neo::mac {

bool mac_is_floppy_option(const std::string& command);

// The argument of the reset action that selects the special reset (the NMI)
// of the machine instead of the ordinary reset.
//
// The reset action of the common layer writes no configuration field and
// takes no argument of its own, so the Mac port uses the argument of the
// action to tell the two resets of the machine apart: the ordinary reset
// is the reset action with the argument zero.
inline constexpr std::int32_t kSpecialResetArgument = 1;

// The machine the host hands the actions of the menu to.
class MacMenuActionTarget {
 public:
  virtual ~MacMenuActionTarget() = default;

  // Performs the action of an item of the menu.
  //
  // The argument is the argument of the action: the slot of the state, the
  // processor of the debugger or the index of the recording.
  virtual Status perform(neo::MenuCommandAction action, std::int32_t argument) = 0;

  // Applies the configuration to the machine.
  virtual Status apply_config() { return Status{}; }

  // Clears the screen of the machine.
  virtual Status clear_screen() { return Status{}; }

  // Lays the window of the machine out again.
  virtual Status relayout_window() { return Status{}; }

  // Starts or stops the conversion of the romaji to the kana.
  virtual Status set_auto_key_char(bool enabled) {
    (void)enabled;
    return Status{};
  }
};

// The click handling of the menu of the Mac version.
class MacMenuActions {
 public:
  // Creates the host.
  //
  // The config_path is the path of the file of the configuration of the
  // machine.  An empty path keeps the configuration in memory only.
  // When `core_config` is non-null, core-owned fields read/write directly
  // through the M4-generated core config (`IMacVmConfig`) and persist via
  // generated `save_config()`, while frontend-only GUI keys are merged into
  // the same `{machine}.ini` file.
  static std::unique_ptr<MacMenuActions> create(
      const std::string& config_path,
      IMacVmConfig* core_config = nullptr,
      const std::vector<MacMenuNodeData>* machine_rows = nullptr);

  // The configuration the menu writes.
  MacMenuConfig& config() { return config_; }
  const MacMenuConfig& config() const { return config_; }

  // The bound `{machine}.ini` path and optional M4-generated core config seam.
  const std::string& config_path() const { return config_path_; }
  IMacVmConfig* core_config() const { return core_config_; }

  // Persists current core + frontend configuration to `config_path_`.
  neo::Status save() const;

  // Reloads core + frontend configuration from `config_path_`.
  neo::Status reload();

  // The engine of the semantics of the menu.
  const neo::MenuActionEngine& engine() const { return engine_; }

  // The state of an item of the menu: true when the item is checked.
  bool checked(const std::string& command) const;

  // Device actions are generated globally, but only that machine's rows are exposed.
  bool device_command_present(const std::string& command) const;
  bool device_command_enabled(const std::string& command) const;
  bool floppy_option_enabled(const std::string& command) const;

  // Applies the click of an item of the menu.
  //
  // The configuration is updated and the file of the configuration of the
  // machine is written when the click changed the configuration.  The action
  // of the item is handed to the target.
  neo::Status click(const std::string& command, MacMenuActionTarget* target);

  // Applies the click of an item of the menu identified by its numeric ID.
  neo::Status click_id(std::int32_t id, MacMenuActionTarget* target);

 private:
  MacMenuActions(neo::MenuActionEngine engine,
                 std::string config_path,
                 IMacVmConfig* core_config);

  MacMenuConfig config_;
  neo::MenuActionEngine engine_;
  std::string config_path_;
  IMacVmConfig* core_config_ = nullptr;
  bool has_machine_rows_ = false;
  std::unordered_map<std::string, bool> device_rows_;
};

} // namespace neo::mac
