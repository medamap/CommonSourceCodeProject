#include "mac_debugger_reference.hpp"

#include <array>
#include <cassert>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

struct ExpectedArgument {
  const char* name;
  const char* type;
  bool required;
};

}  // namespace

int main() {
  using neo::mac::MacDebuggerCommandReference;
  using neo::mac::mac_debugger_command_reference;
  const auto& commands = mac_debugger_command_reference();
  const std::array<const char*, 19> expected_names = {
      "debugger.status",
      "debugger.break.set",
      "debugger.break.clear",
      "debugger.break.list",
      "debugger.break.enable",
      "debugger.break.disable",
      "debugger.halt",
      "debugger.resume",
      "debugger.step",
      "debugger.step_over",
      "debugger.registers",
      "debugger.register.read",
      "debugger.register.write",
      "debugger.disasm",
      "debugger.trace",
      "debugger.symbols.load",
      "debugger.symbols.list",
      "debugger.symbols.clear",
      "debugger.target",
  };
  const std::array<std::vector<ExpectedArgument>, 19> expected_arguments = {{
      {},
      {{"kind", "enum", true}, {"address", "u32", true},
       {"mask", "u32", false}, {"check_point", "bool", false},
       {"device_key", "string", false}},
      {{"kind", "enum", true}, {"id", "u32", false},
       {"all", "bool", false}, {"device_key", "string", false}},
      {{"kind", "enum", true}, {"device_key", "string", false}},
      {{"kind", "enum", true}, {"id", "u32", false},
       {"all", "bool", false}, {"device_key", "string", false}},
      {{"kind", "enum", true}, {"id", "u32", false},
       {"all", "bool", false}, {"device_key", "string", false}},
      {},
      {},
      {{"count", "u32", false}},
      {},
      {{"device_key", "string", false}},
      {{"name", "string", true}, {"device_key", "string", false}},
      {{"name", "string", true}, {"value", "u32", true},
       {"device_key", "string", false}},
      {{"start", "u32", true}, {"end", "u32", true},
       {"device_key", "string", false}},
      {{"count", "u32", false}, {"device_key", "string", false}},
      {{"contents", "string", true}, {"device_key", "string", false}},
      {{"device_key", "string", false}},
      {{"device_key", "string", false}},
      {{"device_key", "string", false}},
  }};

  assert(commands.size() == expected_names.size());
  for (std::size_t i = 0; i < expected_names.size(); ++i) {
    assert(std::string(commands[i].name) == expected_names[i]);
    assert(commands[i].operation != nullptr && commands[i].operation[0] != '\0');
    assert(commands[i].arguments.size() == expected_arguments[i].size());
    std::unordered_set<std::string> names;
    for (std::size_t j = 0; j < commands[i].arguments.size(); ++j) {
      const auto& actual = commands[i].arguments[j];
      const auto& expected = expected_arguments[i][j];
      assert(std::string(actual.name) == expected.name);
      assert(std::string(actual.type) == expected.type);
      assert(actual.required == expected.required);
      assert(names.insert(actual.name).second);
    }
  }

  const std::string json = neo::mac::mac_debugger_reference_json();
  assert(json.find("\"break_kinds\":[") != std::string::npos);
  for (const char* kind : {"bp", "rbp", "wbp", "ibp", "obp"}) {
    assert(json.find(std::string("\"kind\":\"") + kind + "\"") !=
           std::string::npos);
  }
  return 0;
}
