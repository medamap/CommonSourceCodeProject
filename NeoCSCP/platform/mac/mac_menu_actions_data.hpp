#pragma once

// The generated table of the menu actions of the Mac version.
//
// The table is the product form of the persistent menu facts.  The writer of
// the table is tools/neocscp/menu/generate_macos_menu_actions.py.

#include <vector>

#include "neo/menu.hpp"

namespace neo::mac {

// The commands of the menu of the Mac version.
const std::vector<neo::MenuActionSpec>& mac_menu_action_specs();

// The radio groups of the menu of the Mac version.
const std::vector<neo::MenuActionGroup>& mac_menu_action_groups();

// True for commands derived from the original Windows Device/CPU rules.
bool mac_is_device_menu_action(const std::string& command);

} // namespace neo::mac
