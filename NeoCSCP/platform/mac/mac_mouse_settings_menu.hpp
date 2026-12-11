#pragma once
#include "mac_menu_data.hpp"
namespace neo::mac {
// View projection: generated tables and root/node indices remain untouched.
inline void mac_project_mouse_settings_menu(std::vector<MacMenuNodeData>& nodes) {
  int mouse = -1;
  for (auto& node : nodes) {
    if (node.command.rfind("ID_MOUSE_SENSITIVE_", 0) == 0) {
      mouse = node.parent;
      node.parent = -1;
    }
  }
  if (mouse >= 0) nodes.push_back({"mac-menu-node:mouse-settings", "Mouse Settings",
      MacMenuNodeKind::Command, "mouse_settings_dialog", mouse, 0, true});
}
} // namespace neo::mac
