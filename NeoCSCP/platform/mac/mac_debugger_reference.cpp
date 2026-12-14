#include "mac_vm.hpp"

#include <cctype>
#include <string>

namespace neo::mac {
namespace {
std::string to_lower_ascii(const std::string& input) {
  std::string out = input;
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
}
}  // namespace

const char* to_string(MacDebuggerBreakKind kind) {
  switch (kind) {
    case MacDebuggerBreakKind::Execute: return "bp";
    case MacDebuggerBreakKind::MemoryRead: return "rbp";
    case MacDebuggerBreakKind::MemoryWrite: return "wbp";
    case MacDebuggerBreakKind::IoRead: return "ibp";
    case MacDebuggerBreakKind::IoWrite: return "obp";
  }
  return "unknown";
}

bool parse_mac_debugger_break_kind(const std::string& text,
                                   MacDebuggerBreakKind* out) {
  if (out == nullptr) return false;
  const std::string value = to_lower_ascii(text);
  if (value == "bp" || value == "execute") *out = MacDebuggerBreakKind::Execute;
  else if (value == "rbp" || value == "memory_read") *out = MacDebuggerBreakKind::MemoryRead;
  else if (value == "wbp" || value == "memory_write") *out = MacDebuggerBreakKind::MemoryWrite;
  else if (value == "ibp" || value == "io_read") *out = MacDebuggerBreakKind::IoRead;
  else if (value == "obp" || value == "io_write") *out = MacDebuggerBreakKind::IoWrite;
  else return false;
  return true;
}

}  // namespace neo::mac
