#pragma once

#include "mac_step.hpp"
#include "mac_vm.hpp"
#include <memory>

namespace neo::mac {

class MacVBlankController;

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

  // TEM-0229: the VBlank acquisition service. When it is attached and the
  // command carries `at_vblank=true`, the copy of the region is taken at the
  // next VBlank edge (under the catalog lock of the core) and the reply is
  // delivered when the edge arrives. Without the option the behaviour of the
  // command is exactly the one of the plain frame boundary read.
  void set_vblank_controller(MacVBlankController* controller) {
    vblank_ = controller;
  }

 private:
  explicit MacRawCatalogController(IMacVmRawCatalog* vm) : vm_(vm) {}
  IMacVmRawCatalog* vm_ = nullptr;
  MacVBlankController* vblank_ = nullptr;
  std::deque<MacControlMessage> replies_;
};
} // namespace neo::mac
