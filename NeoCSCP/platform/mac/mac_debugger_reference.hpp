#pragma once

#include <cstddef>
#include <string>
#include <sstream>
#include <vector>

namespace neo::mac {

struct MacDebuggerArgumentReference {
  const char* name;
  const char* type;
  bool required;
};

struct MacDebuggerCommandReference {
  const char* name;
  const char* operation;
  std::vector<MacDebuggerArgumentReference> arguments;
};

inline const std::vector<MacDebuggerCommandReference>&
mac_debugger_command_reference() {
  static const std::vector<MacDebuggerCommandReference> commands = {
      {"debugger.status", "read_status", {}},
      {"debugger.break.set", "set_breakpoint",
       {{"kind", "enum", true}, {"address", "u32", true},
        {"mask", "u32", false}, {"check_point", "bool", false},
        {"device_key", "string", false}}},
      {"debugger.break.clear", "clear_breakpoint",
       {{"kind", "enum", true}, {"id", "u32", false},
        {"all", "bool", false}, {"device_key", "string", false}}},
      {"debugger.break.list", "list_breakpoints",
       {{"kind", "enum", true}, {"device_key", "string", false}}},
      {"debugger.break.enable", "enable_breakpoint",
       {{"kind", "enum", true}, {"id", "u32", false},
        {"all", "bool", false}, {"device_key", "string", false}}},
      {"debugger.break.disable", "disable_breakpoint",
       {{"kind", "enum", true}, {"id", "u32", false},
        {"all", "bool", false}, {"device_key", "string", false}}},
      {"debugger.halt", "halt_cpu", {}},
      {"debugger.resume", "resume_cpu", {}},
      {"debugger.step", "single_step",
       {{"count", "u32", false}}},
      {"debugger.step_over", "step_over", {}},
      {"debugger.registers", "read_registers",
       {{"device_key", "string", false}}},
      {"debugger.register.read", "read_register",
       {{"name", "string", true}, {"device_key", "string", false}}},
      {"debugger.register.write", "write_register",
       {{"name", "string", true}, {"value", "u32", true},
        {"device_key", "string", false}}},
      {"debugger.disasm", "disassemble_range",
       {{"start", "u32", true}, {"end", "u32", true},
        {"device_key", "string", false}}},
      {"debugger.trace", "read_cpu_trace",
       {{"count", "u32", false}, {"device_key", "string", false}}},
      {"debugger.symbols.load", "load_sym_contents",
       {{"contents", "string", true}, {"device_key", "string", false}}},
      {"debugger.symbols.list", "list_symbols",
       {{"device_key", "string", false}}},
      {"debugger.symbols.clear", "clear_symbols",
       {{"device_key", "string", false}}},
      {"debugger.target", "select_or_list_targets",
       {{"device_key", "string", false}}},
  };
  return commands;
}

inline std::string mac_debugger_reference_json() {
  std::ostringstream out;
  out << "{\"commands\":[";
  const auto& commands = mac_debugger_command_reference();
  for (std::size_t i = 0; i < commands.size(); ++i) {
    if (i != 0) out << ",";
    const auto& command = commands[i];
    out << "{\"name\":\"" << command.name << "\",\"operation\":\""
        << command.operation << "\",\"arguments\":[";
    for (std::size_t j = 0; j < command.arguments.size(); ++j) {
      if (j != 0) out << ",";
      const auto& argument = command.arguments[j];
      out << "{\"name\":\"" << argument.name << "\",\"type\":\""
          << argument.type << "\",\"required\":"
          << (argument.required ? "true" : "false") << "}";
    }
    out << "]}";
  }
  out << "],\"break_kinds\":["
      << "{\"kind\":\"bp\",\"meaning\":\"execute\"},"
      << "{\"kind\":\"rbp\",\"meaning\":\"memory_read\"},"
      << "{\"kind\":\"wbp\",\"meaning\":\"memory_write\"},"
      << "{\"kind\":\"ibp\",\"meaning\":\"io_read\"},"
      << "{\"kind\":\"obp\",\"meaning\":\"io_write\"}]}";
  return out.str();
}

}  // namespace neo::mac
