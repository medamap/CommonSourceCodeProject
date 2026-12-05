#pragma once

#include "neo/types.hpp"

#include <cstdint>
#include <string>

namespace neo::mac {

// Process-scoped display-sleep assertion.  The assertion ID is owned by this
// object and is released both by an explicit Off transition and by RAII on
// every host teardown path.
class MacSleepInhibitor {
 public:
  MacSleepInhibitor() = default;
  ~MacSleepInhibitor();
  MacSleepInhibitor(const MacSleepInhibitor&) = delete;
  MacSleepInhibitor& operator=(const MacSleepInhibitor&) = delete;

  void set_assertion_name(std::string name) { assertion_name_ = std::move(name); }
  Status set_enabled(bool enabled);
  bool enabled() const { return assertion_id_ != 0; }
  std::uint32_t assertion_id() const { return assertion_id_; }

 private:
  std::string assertion_name_;
  std::uint32_t assertion_id_ = 0;
  void* iokit_handle_ = nullptr;
  void* release_function_ = nullptr;
};

} // namespace neo::mac
