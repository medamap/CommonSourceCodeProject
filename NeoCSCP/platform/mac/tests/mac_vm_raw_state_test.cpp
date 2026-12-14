#include "mac_vm_raw_state.hpp"

#include <cassert>
#include <string>
#include <vector>

int main() {
  const std::string debugger_text =
      "F = [--------]  A = 2A  BC = 1234\n"
      "Clocks = 9 (4) Since Scanline = 1/0 (2/0)\n"
      "I = 01  R = 02 (BC)= 1234 (DE)= 5678 (HL)= 9ABC (SP)= DEF0  EI:IFF2=1\n"
      "PC = 00AF";
  const std::vector<neo::mac::MacVmNamedStateValue> values =
      neo::mac::parse_mac_debug_state_values(debugger_text);

  assert(values.size() == 13u);
  assert(values[0].name == "F");
  assert(values[0].value == "[--------]");
  assert(values[1].name == "A");
  assert(values[1].value == "2A");
  assert(values[2].name == "BC");
  assert(values[2].value == "1234");
  assert(values[3].name == "Clocks");
  assert(values[3].value == "9 (4)");
  assert(values[4].name == "Since Scanline");
  assert(values[4].value == "1/0 (2/0)");
  assert(values[5].name == "I");
  assert(values[5].value == "01");
  assert(values[6].name == "R");
  assert(values[6].value == "02");
  assert(values[7].name == "(BC)");
  assert(values[7].value == "1234");
  assert(values[8].name == "(DE)");
  assert(values[8].value == "5678");
  assert(values[9].name == "(HL)");
  assert(values[9].value == "9ABC");
  assert(values[10].name == "(SP)");
  assert(values[10].value == "DEF0");
  assert(values[11].name == "EI:IFF2");
  assert(values[11].value == "1");
  assert(values[12].name == "PC");
  assert(values[12].value == "00AF");

  const std::vector<neo::mac::MacVmNamedStateValue> empty =
      neo::mac::parse_mac_debug_state_values("no named values");
  assert(empty.empty());
  return 0;
}
