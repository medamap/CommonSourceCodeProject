#pragma once

// The per-machine menu tables of the Mac version.
//
// The shared dataset of the persistent menu data builds one menu for every
// machine.  The machines that have their own registered menu
// (`persistent/menu-data/{machine}.json`) get their own table instead; every
// other machine keeps the shared table.
//
// The writer of the tables is
// tools/neocscp/menu/generate_macos_menu_per_machine.py; the runtime reads no
// JSON.

#include <string>
#include <vector>

#include "mac_menu_data.hpp"

namespace neo::mac {

// True when the machine has its own registered menu.
bool mac_menu_has_per_machine_dataset(const std::string& machine);

// The nodes of the menu of the machine, in the display order of its
// registered data.  A machine without a registered menu gets the nodes of
// the shared dataset.
const std::vector<MacMenuNodeData>& mac_menu_nodes_per_machine(const std::string& machine);

// The indices of the roots of the menu of the machine: the display starts at
// them.  A machine without a registered menu gets the roots of the shared
// dataset.
const std::vector<int>& mac_menu_root_indices_per_machine(const std::string& machine);

} // namespace neo::mac
