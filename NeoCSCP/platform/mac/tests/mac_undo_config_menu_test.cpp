// The test of the item of the menu that undoes the configuration (TEM-0231).
//
// The item is declared in the persistent menu dataset, so the table of the
// menu of the product carries it: the test reads the generated table and
// checks that the item is there, that it is enabled and that it is a root
// of the menu (the item is on the menu bar of the menu).

#include "mac_menu_data.hpp"

#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& name) {
  if (!ok) {
    ++g_failures;
    std::cout << "FAIL: " << name << "\n";
    return;
  }
  std::cout << "PASS: " << name << "\n";
}

}  // namespace

int main() {
  const std::vector<neo::mac::MacMenuNodeData>& nodes = neo::mac::mac_menu_nodes();
  const std::vector<int>& roots = neo::mac::mac_menu_root_indices();

  const neo::mac::MacMenuNodeData* found = nullptr;
  int index = -1;
  for (std::size_t position = 0; position < nodes.size(); ++position) {
    if (nodes[position].command == "undo_config") {
      found = &nodes[position];
      index = static_cast<int>(position);
      break;
    }
  }
  check(found != nullptr, "the menu carries the item of the undo of the configuration");
  if (found == nullptr) {
    std::cout << "FAIL: the checks of the item could not run\n";
    return 1;
  }
  check(found->label == "Undo Config", "the item is named Undo Config");
  check(found->kind == neo::mac::MacMenuNodeKind::Command, "the item is a command");
  check(found->enabled, "the item is enabled");

  bool is_root = false;
  for (const int root : roots) {
    if (root == index) is_root = true;
  }
  check(is_root, "the item is on the menu bar of the menu");

  if (g_failures != 0) {
    std::cout << "FAIL: " << g_failures << " checks failed\n";
    return 1;
  }
  std::cout << "PASS: the item of the menu that undoes the configuration\n";
  return 0;
}
