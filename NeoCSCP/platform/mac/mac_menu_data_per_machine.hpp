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

// The machines that have their own registered menu, in the order of the
// generated tables.
const std::vector<std::string>& mac_menu_per_machine_machines();

// The nodes of the menu of the machine, in the display order of its
// registered data.  A machine without a registered menu gets the nodes of
// the shared dataset.
const std::vector<MacMenuNodeData>& mac_menu_nodes_per_machine(const std::string& machine);

// The indices of the roots of the menu of the machine: the display starts at
// them.  A machine without a registered menu gets the roots of the shared
// dataset.
const std::vector<int>& mac_menu_root_indices_per_machine(const std::string& machine);

// The origin of every row of the menu of the machine, in the order of the
// rows: "rc" (the row comes from src/res/{machine}.rc), "android" (the row
// comes from src/Android/menu/{machine}.cpp) or "mac" (the row is part of
// the Mac platform layer).  The vector is empty for a machine without a
// registered menu (the shared dataset carries no per-row origin).
const std::vector<std::string>& mac_menu_origins_per_machine(const std::string& machine);

// The provisional markers of the registered data of the machine: the
// data-side judgments the auditor has not ruled on yet (the rule and the
// item and the reason of every marker).  The markers travel with the table
// of the machine; the wiring never hides them.  The vector is empty for a
// machine without a registered menu and for a machine whose data carries no
// provisional marker.
const std::vector<std::string>& mac_menu_provisional_items_per_machine(
    const std::string& machine);

// The provisional markers of the registered data of the machine that belong
// to the machine as a whole and not to one row of its table (the rule
// `no-android-source`: the Android side has no menu for the target, so
// the NeoCSCP additions of the target cannot be derived from the sources).
const std::vector<std::string>& mac_menu_machine_provisional_per_machine(
    const std::string& machine);

// The index of the provisional marker of every row of the menu of the
// machine (-1 when the row carries no marker).  The vector is parallel to
// the rows of mac_menu_nodes_per_machine; it is empty for a machine without
// a registered menu.
const std::vector<int>& mac_menu_provisional_of_row_per_machine(
    const std::string& machine);

} // namespace neo::mac
