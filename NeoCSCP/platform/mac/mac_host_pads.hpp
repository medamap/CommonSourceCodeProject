#pragma once

#include "mac_joystick.hpp"
#include "osd_input.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

struct MacHostPad {
  std::string id, name;
  MacJoystickEvent event;
};

inline constexpr std::size_t kMacHostPadLimit = 4; // OSD queue, not guest count
inline constexpr char kMacHostPadCommand[] = "host_pad_assignment";

class MacHostPads final : public IMacJoystickConnection {
 public:
  MacHostPads();
  ~MacHostPads() override;
  bool connected() const override;
  void poll();
  const std::vector<MacHostPad>& pads() const;
  // Available only when explicitly opted in at process launch; never mixed
  // with the physical source. Mailbox uses the same routing path as HID.
  Status set_fixture(const std::string& records);
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

bool mac_host_pad_id_valid(const std::string& id);
bool mac_pad_assignments_parse(const std::string& text, std::size_t ports,
                               std::vector<std::string>* out);
std::string mac_pad_assignments_text(const std::vector<std::string>&);
std::vector<std::string> mac_pad_resolve(const std::vector<std::string>&,
                                         const std::vector<MacHostPad>&);

} // namespace neo::mac
