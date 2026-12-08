// The checks of the per-machine menus of the Mac version (TEM-0248,
// TEM-0299).
//
// The test reads the tables of the product (the generated translation units
// of the menu data) and checks the contract of the tickets:
//
//   * the machine pc8801ma shows the menu of its own registered data:
//     Device>Sound carries the OPNA/OPN family and carries neither PSG nor
//     CZ-8BS1 (the items of the X1);
//   * the machine mz700 shows the menu of its own registered data: its own
//     items (QD, the CMT transport) and no item of the X1;
//   * every machine of the target set (the x1turbo included) has its own
//     registered menu (TEM-0299: the wiring covers every target);
//   * a machine that has no registered menu keeps the shared dataset;
//   * the platform layer (the {platform} popup) is shown once, and it is
//     the same layer in the three menus;
//   * the provisional markers of the registered data travel with the table
//     of the machine (TEM-0299: the wiring never hides them).

#include "mac_menu_data.hpp"
#include "mac_menu_data_per_machine.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
  if (condition) {
    std::printf("ok   : %s\n", what.c_str());
    return;
  }
  std::printf("FAIL : %s\n", what.c_str());
  ++failures;
}

struct Node {
  std::string label;
  std::string command;
  int parent = -1;
  bool popup = false;
};

std::vector<Node> rows_of(const std::vector<neo::mac::MacMenuNodeData>& nodes) {
  std::vector<Node> rows;
  for (const auto& node : nodes) {
    Node row;
    row.label = node.label;
    row.command = node.command;
    row.parent = node.parent;
    row.popup = node.kind == neo::mac::MacMenuNodeKind::Popup;
    rows.push_back(row);
  }
  return rows;
}

// The labels of the children of the node with the given label.
std::vector<std::string> children_of(const std::vector<Node>& rows, const std::string& label) {
  std::vector<std::string> out;
  for (std::size_t index = 0; index < rows.size(); ++index) {
    if (rows[index].label != label) continue;
    for (const auto& row : rows) {
      if (row.parent != static_cast<int>(index)) continue;
      out.push_back(row.label);
    }
    break;
  }
  return out;
}

// The labels of the children of the child with the given label of the node
// with the given label (the Device>Sound of the pc8801ma, for instance).
std::vector<std::string> grandchildren_of(const std::vector<Node>& rows,
                                          const std::string& parent_label,
                                          const std::string& child_label) {
  std::vector<std::string> out;
  for (std::size_t index = 0; index < rows.size(); ++index) {
    if (rows[index].label != parent_label) continue;
    for (std::size_t child = 0; child < rows.size(); ++child) {
      if (rows[child].parent != static_cast<int>(index)) continue;
      if (rows[child].label != child_label) continue;
      for (const auto& row : rows) {
        if (row.parent != static_cast<int>(child)) continue;
        out.push_back(row.label);
      }
    }
    break;
  }
  return out;
}

bool has_label(const std::vector<Node>& rows, const std::string& label) {
  for (const auto& row : rows) {
    if (row.label == label) return true;
  }
  return false;
}

bool has_command(const std::vector<Node>& rows, const std::string& command) {
  for (const auto& row : rows) {
    if (row.command == command) return true;
  }
  return false;
}

int count_label(const std::vector<Node>& rows, const std::string& label) {
  int count = 0;
  for (const auto& row : rows) {
    if (row.label == label) ++count;
  }
  return count;
}

// The rows of the platform layer (the popup of the platform and its
// descendants), as a comparable text.
std::vector<std::string> platform_layer(const std::vector<Node>& rows) {
  std::vector<std::string> out;
  for (std::size_t index = 0; index < rows.size(); ++index) {
    if (rows[index].label != "Mac") continue;
    for (const auto& row : rows) {
      if (row.parent != static_cast<int>(index)) continue;
      out.push_back(row.label + "|" + row.command);
    }
    break;
  }
  return out;
}

} // namespace

int main() {
  using neo::mac::mac_menu_has_per_machine_dataset;
  using neo::mac::mac_menu_machine_provisional_per_machine;
  using neo::mac::mac_menu_nodes;
  using neo::mac::mac_menu_nodes_per_machine;
  using neo::mac::mac_menu_provisional_items_per_machine;
  using neo::mac::mac_menu_provisional_of_row_per_machine;
  using neo::mac::mac_menu_root_indices_per_machine;

  // --- the machines that have their own registered menu ---
  check(mac_menu_has_per_machine_dataset("pc8801ma"),
        "the machine pc8801ma has its own registered menu");
  check(mac_menu_has_per_machine_dataset("mz700"),
        "the machine mz700 has its own registered menu");
  check(mac_menu_has_per_machine_dataset("x1turbo"),
        "the machine x1turbo has its own registered menu (TEM-0299)");
  check(!mac_menu_has_per_machine_dataset("a_machine_without_registered_menu"),
        "a machine without registered data has no registered menu");

  // --- (1) the menu of the pc8801ma ---
  const std::vector<Node> pc88 = rows_of(mac_menu_nodes_per_machine("pc8801ma"));
  // The Device>Sound of the pc8801ma: the Sound popup under the Device
  // popup (the Host has a Sound popup of its own).
  const std::vector<std::string> device_sound = grandchildren_of(pc88, "Device", "Sound");
  check(!device_sound.empty(), "the pc8801ma has a Device>Sound popup");
  bool has_opna = false;
  bool has_opn = false;
  bool has_psg = false;
  bool has_cz8bs1 = false;
  for (const auto& label : device_sound) {
    if (label == "OPNA" || label == "OPN+OPNA" || label == "OPNA+OPNA" || label == "OPNA+OPN") {
      has_opna = true;
    }
    if (label == "OPN" || label == "OPN+OPN") has_opn = true;
    if (label == "PSG") has_psg = true;
    if (label == "CZ-8BS1") has_cz8bs1 = true;
  }
  check(has_opna, "the Device>Sound of the pc8801ma carries the OPNA family");
  check(has_opn, "the Device>Sound of the pc8801ma carries the OPN family");
  check(!has_psg, "the Device>Sound of the pc8801ma carries no PSG");
  check(!has_cz8bs1, "the Device>Sound of the pc8801ma carries no CZ-8BS1");
  check(has_label(pc88, "5inch-FD1"), "the pc8801ma has its 5inch floppy");
  check(has_label(pc88, "8inch-FD1"), "the pc8801ma has its 8inch floppy");
  check(has_label(pc88, "CD-ROM"), "the pc8801ma has its CD-ROM");
  check(has_command(pc88, "ID_VM_SOUND_TYPE0"),
        "the pc8801ma carries the canonical ID of the OPNA sound type");
  check(has_command(pc88, "ID_VM_OPTION_SWITCH6"),
        "the pc8801ma carries the canonical ID of the 5inch drive option");

  // --- (2) the menu of the mz700 ---
  const std::vector<Node> mz = rows_of(mac_menu_nodes_per_machine("mz700"));
  check(has_label(mz, "QD"), "the mz700 has its QD");
  check(has_label(mz, "CMT"), "the mz700 has its CMT transport");
  check(has_command(mz, "ID_OPEN_QD1"), "the mz700 carries the canonical ID of the QD");
  check(has_command(mz, "ID_PLAY_TAPE1"), "the mz700 carries the canonical ID of the CMT");
  check(has_command(mz, "ID_PLAY_BUTTON1"),
        "the mz700 carries the canonical ID of the play button of the CMT");
  check(has_label(mz, "FD1") && has_label(mz, "FD2"), "the mz700 has its two floppies");
  check(!has_label(mz, "8inch-FD1"), "the mz700 has no 8inch floppy");
  check(!has_label(mz, "CD-ROM"), "the mz700 has no CD-ROM");
  check(!has_label(mz, "OPNA"), "the mz700 has no OPNA (an item of the X1)");
  check(!has_label(mz, "PSG"), "the mz700 has no PSG (an item of the X1)");
  check(!has_label(mz, "CZ-8BS1"), "the mz700 has no CZ-8BS1 (an item of the X1)");
  check(!has_label(mz, "Debug Keyboard CPU"), "the mz700 has no debug item of the X1");
  check(!has_label(mz, "NMI"), "the mz700 has no NMI (an item of the X1)");
  check(has_label(mz, "CMU-800"), "the mz700 has its own sound device");

  // --- (3) the x1turbo shows the menu of its own registered data ---
  // The x1turbo has its own registered menu (TEM-0299), and its menu is
  // the one of the registered data: it carries the PSG and the CZ-8BS1 x1
  // (the items of the X1), and the shared dataset is not its menu any more.
  const std::vector<neo::mac::MacMenuNodeData>& shared = mac_menu_nodes();
  const std::vector<neo::mac::MacMenuNodeData>& x1 =
      mac_menu_nodes_per_machine("x1turbo");
  bool same = shared.size() == x1.size();
  if (same) {
    for (std::size_t index = 0; index < shared.size(); ++index) {
      if (shared[index].id != x1[index].id || shared[index].label != x1[index].label ||
          shared[index].command != x1[index].command || shared[index].parent != x1[index].parent) {
        same = false;
        break;
      }
    }
  }
  check(!same, "the menu of the x1turbo is not the shared dataset");
  const std::vector<Node> shared_rows = rows_of(shared);
  const std::vector<Node> x1_rows = rows_of(x1);
  check(has_label(shared_rows, "PSG"), "the shared dataset still carries the PSG");
  check(has_label(shared_rows, "CZ-8BS1 x1"), "the shared dataset still carries the CZ-8BS1");
  check(has_label(x1_rows, "PSG"), "the menu of the x1turbo carries its own PSG");
  check(has_label(x1_rows, "CZ-8BS1 x1"),
        "the menu of the x1turbo carries its own CZ-8BS1 x1");

  // --- (4) a machine without registered data keeps the shared dataset ---
  const std::vector<neo::mac::MacMenuNodeData>& unknown =
      mac_menu_nodes_per_machine("a_machine_without_registered_menu");
  bool unknown_same = shared.size() == unknown.size();
  if (unknown_same) {
    for (std::size_t index = 0; index < shared.size(); ++index) {
      if (shared[index].id != unknown[index].id ||
          shared[index].label != unknown[index].label ||
          shared[index].command != unknown[index].command) {
        unknown_same = false;
        break;
      }
    }
  }
  check(unknown_same, "the menu of a machine without registered data is the shared dataset");

  // --- the provisional markers travel with the table (TEM-0299) ---
  const std::vector<std::string>& pc88_markers =
      mac_menu_provisional_items_per_machine("pc8801");
  check(!pc88_markers.empty(),
        "the provisional markers of the pc8801 travel with its table");
  const std::vector<int>& pc88_of_row =
      mac_menu_provisional_of_row_per_machine("pc8801");
  bool row_marked = false;
  for (const int index : pc88_of_row) {
    if (index >= 0) row_marked = true;
  }
  check(row_marked, "a row of the pc8801 carries its provisional marker");
  const std::vector<std::string>& mz_markers =
      mac_menu_machine_provisional_per_machine("mz700");
  check(mz_markers.empty(),
        "the mz700 carries no machine-level provisional marker");

  // --- the platform layer is shown once, and it is the same layer ---
  const std::vector<std::string> shared_platform = platform_layer(shared_rows);
  const std::vector<std::string> pc88_platform = platform_layer(pc88);
  const std::vector<std::string> mz_platform = platform_layer(mz);
  check(count_label(shared_rows, "Mac") == 1, "the shared menu has one platform popup");
  check(count_label(pc88, "Mac") == 1, "the menu of the pc8801ma has one platform popup");
  check(count_label(mz, "Mac") == 1, "the menu of the mz700 has one platform popup");
  check(pc88_platform == shared_platform,
        "the platform layer of the pc8801ma is the platform layer of the product");
  check(mz_platform == shared_platform,
        "the platform layer of the mz700 is the platform layer of the product");

  // --- the roots of the menus are the top levels of the tables ---
  const std::vector<int>& pc88_roots = mac_menu_root_indices_per_machine("pc8801ma");
  const std::vector<int>& mz_roots = mac_menu_root_indices_per_machine("mz700");
  check(!pc88_roots.empty(), "the menu of the pc8801ma has roots");
  check(!mz_roots.empty(), "the menu of the mz700 has roots");
  for (const int root : pc88_roots) {
    if (root < 0 || static_cast<std::size_t>(root) >= pc88.size()) {
      check(false, "the roots of the menu of the pc8801ma are inside the table");
      break;
    }
  }
  for (const int root : mz_roots) {
    if (root < 0 || static_cast<std::size_t>(root) >= mz.size()) {
      check(false, "the roots of the menu of the mz700 are inside the table");
      break;
    }
  }

  std::printf("%s: %d check(s) failed\n", failures == 0 ? "PASS" : "FAIL", failures);
  return failures == 0 ? 0 : 1;
}
