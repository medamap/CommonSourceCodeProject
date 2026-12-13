#pragma once
#include "mac_menu_data.hpp"

namespace neo::mac {
// View projection only: keep generated node indices and root indices intact.
inline void mac_project_screen_margin_menu(std::vector<MacMenuNodeData>& nodes) {
  int screen = -1;
  for (auto& node : nodes) {
    if (node.label == "Screen Top Margin" || node.label == "Screen Bottom Margin") {
      screen = node.parent;
      node.parent = -1; // detach old popup and its entire subtree
    }
  }
  if (screen < 0) return;
  nodes.push_back({"mac-menu-node:screen-maximize", "Maximize Screen",
                   MacMenuNodeKind::Command, "screen_maximize_toggle", screen, 10, true});
  nodes.push_back({"mac-menu-node:screen-margin", "Screen Margin",
                   MacMenuNodeKind::Command, "screen_margin_dialog", screen, 11, true});
}
} // namespace neo::mac
