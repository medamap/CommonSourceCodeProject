#pragma once

// The menu data of the Mac version.
//
// The table is the product form of the persistent menu data of the M4 menu
// pipeline (TEM-0027).  The writer of the table is
// tools/neocscp/menu/generate_macos_menu.py; the runtime reads no JSON.

#include <cstdint>
#include <string>
#include <vector>

namespace neo::mac {

// The kind of a node of the menu.
enum class MacMenuNodeKind { Popup, Command, Separator };

// One node of the menu of the persistent data.
//
// The parent is the index of the parent node in the table, or -1 for a root.
// The ordinal is the order of the node among its siblings, as the proposal
// of the persistent data gives it.
struct MacMenuNodeData {
  std::string id;
  std::string label;
  MacMenuNodeKind kind = MacMenuNodeKind::Command;
  std::string command;
  std::int32_t parent = -1;
  std::int32_t ordinal = 0;
  // False when the command is not available on this host.  The rules are in
  // the generator: a command guarded by a machine capability and a command
  // whose exclusion is not approved are not available.
  bool enabled = true;
};

// The nodes of the menu, in the display order of the persistent data.
const std::vector<MacMenuNodeData>& mac_menu_nodes();

// The indices of the roots of the menu: the display starts at them.
const std::vector<int>& mac_menu_root_indices();

// The display name of the platform top level of the menu.  The menu data
// holds the placeholder "{platform}" for the root; the name is resolved
// here, by the platform build: "Mac" for this build, "OldMac" for the
// separate OldMac build (M15), so the data itself never embeds a name.
const char* mac_platform_menu_name();

} // namespace neo::mac
