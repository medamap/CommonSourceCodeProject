#pragma once
#include "mac_menu_data.hpp"

namespace neo::mac {

inline constexpr char kMacVolumeDialogCommand[] = "volume_dialog";

inline void mac_project_volume_menu(std::vector<MacMenuNodeData>& nodes) {
  // Project the generated Host > Sound command in place, keeping node IDs,
  // parents, sibling order, and any unrelated VM sound menus unchanged.
  for (auto& node : nodes) {
    if (node.command != "ID_SOUND_VOLUME" || node.parent < 0 ||
        static_cast<std::size_t>(node.parent) >= nodes.size()) continue;
    const auto& sound = nodes[node.parent];
    if (sound.label != "Sound" || sound.parent < 0 ||
        static_cast<std::size_t>(sound.parent) >= nodes.size()) continue;
    const auto& host = nodes[sound.parent];
    if (host.label == "Host" && host.parent < 0)
      node.command = kMacVolumeDialogCommand;
  }
}
} // namespace neo::mac
