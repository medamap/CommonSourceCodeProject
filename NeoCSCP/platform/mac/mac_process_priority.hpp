#pragma once

#include "neo/types.hpp"

#include <cerrno>
#include <cstring>
#include <string>
#include <sys/time.h>
#include <sys/resource.h>

namespace neo::mac {

// errno must be cleared: -1 is also a valid nice value.
inline Status read_process_nice(int* value) {
  if (value == nullptr) return {Status::InvalidArgument, "missing nice output"};
  errno = 0;
  const int actual = ::getpriority(PRIO_PROCESS, 0);
  if (actual == -1 && errno != 0) {
    return {Status::Unavailable, std::string("getpriority: ") + std::strerror(errno)};
  }
  *value = actual;
  return Status{};
}

inline Status apply_process_nice(int requested) {
  if (requested < -20 || requested > 19) {
    return {Status::InvalidArgument, "process nice must be -20..19"};
  }
  if (::setpriority(PRIO_PROCESS, 0, requested) != 0) {
    return {Status::Unavailable, std::string("setpriority: ") + std::strerror(errno)};
  }
  int actual = 0;
  const Status read = read_process_nice(&actual);
  if (!read.ok()) return read;
  if (actual != requested) {
    return {Status::Unavailable, "requested nice " + std::to_string(requested) +
                                  ", actual nice " + std::to_string(actual)};
  }
  return Status{};
}

inline bool process_nice_for_command(const std::string& command, int* value) {
  int v = 0;
  if (command == "process_nice_minus5") v = -5;
  else if (command == "process_nice_0") v = 0;
  else if (command == "process_nice_5") v = 5;
  else if (command == "process_nice_10") v = 10;
  else if (command == "process_nice_19") v = 19;
  else return false;
  if (value != nullptr) *value = v;
  return true;
}

} // namespace neo::mac
