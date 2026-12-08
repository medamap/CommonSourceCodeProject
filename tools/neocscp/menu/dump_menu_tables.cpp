// The dump of the per-machine menu tables of the product (TEM-0299).
//
// The tool reads the product form of the menu data (the generated
// translation unit of the Mac version) and writes, for every machine, the
// rows of its table: the label, the kind, the command, the parent, the
// ordinal, the origin of the row and the provisional marker of the row.
//
// The dump is the app-side view of the menu: the checker of TEM-0299
// compares it with the registered data of the machine
// (`persistent/menu-data/{machine}.json`).
//
// Usage:
//   dump_menu_tables <machine> [<machine> ...]
//   dump_menu_tables --all
//
// The output is one line per row, TAB separated:
//
//   <machine>\t<index>\t<label>\t<kind>\t<command>\t<parent>\t<ordinal>\t<origin>\t<provisional>

#include "mac_menu_data_per_machine.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string kind_name(neo::mac::MacMenuNodeKind kind) {
  switch (kind) {
    case neo::mac::MacMenuNodeKind::Popup:
      return "popup";
    case neo::mac::MacMenuNodeKind::Separator:
      return "separator";
    case neo::mac::MacMenuNodeKind::Command:
      break;
  }
  return "command";
}

void dump(const std::string& machine) {
  const auto& nodes = neo::mac::mac_menu_nodes_per_machine(machine);
  const auto& origins = neo::mac::mac_menu_origins_per_machine(machine);
  const auto& markers = neo::mac::mac_menu_provisional_items_per_machine(machine);
  const auto& of_row = neo::mac::mac_menu_provisional_of_row_per_machine(machine);
  const auto& machine_markers =
      neo::mac::mac_menu_machine_provisional_per_machine(machine);
  for (std::size_t index = 0; index < nodes.size(); ++index) {
    const auto& node = nodes[index];
    const std::string origin = index < origins.size() ? origins[index] : "";
    std::string provisional = "";
    if (index < of_row.size() && of_row[index] >= 0 &&
        static_cast<std::size_t>(of_row[index]) < markers.size()) {
      provisional = markers[static_cast<std::size_t>(of_row[index])];
    }
    std::printf("%s\t%zu\t%s\t%s\t%s\t%d\t%d\t%s\t%s\n", machine.c_str(), index,
                node.label.c_str(), kind_name(node.kind).c_str(),
                node.command.c_str(), node.parent, node.ordinal, origin.c_str(),
                provisional.c_str());
  }
  for (const auto& marker : machine_markers) {
    std::printf("%s\t-1\t%s\tmarker\t\t-1\t-1\t\t%s\n", machine.c_str(),
                marker.c_str(), marker.c_str());
  }
}

} // namespace

int main(int argc, char** argv) {
  std::vector<std::string> machines;
  bool all = false;
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--all") {
      all = true;
      continue;
    }
    machines.push_back(argument);
  }
  if (all) {
    // Every machine of the product: the ones that have their own
    // registered menu.  The list is the one of the generated file, so the
    // dump covers the whole table.
    for (const auto& machine : neo::mac::mac_menu_per_machine_machines()) {
      dump(machine);
    }
    return 0;
  }
  for (const auto& machine : machines) {
    dump(machine);
  }
  return 0;
}
