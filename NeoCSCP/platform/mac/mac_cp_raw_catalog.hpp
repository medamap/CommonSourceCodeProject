#pragma once

#include "mac_step.hpp"
#include "mac_vm.hpp"
#include <memory>

namespace neo::mac {

// TEM-0222 raw registration protocol mailbox.  This intentionally does not
// share the semantic DEVICE catalog controller.
class MacRawCatalogController final : public IMacStepHooks {
 public:
  static std::unique_ptr<MacRawCatalogController> create(IMacVmRawCatalog* vm);
  static bool is_raw_catalog_topic(const std::string& topic);
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame&, MacMessageQueue* outbox) override;
 private:
  explicit MacRawCatalogController(IMacVmRawCatalog* vm) : vm_(vm) {}
  IMacVmRawCatalog* vm_ = nullptr;
  std::deque<MacControlMessage> replies_;
};
} // namespace neo::mac
