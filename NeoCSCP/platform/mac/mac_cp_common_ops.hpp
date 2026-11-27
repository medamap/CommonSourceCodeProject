#pragma once

// Thin Mac binding layer for the platform-independent NeoCSCP mailbox common
// operation layer (`neo/mailbox_ops.hpp`, TEM-0127).
//
// All topic definitions, payload parsing, validation rules, dispatch logic,
// and structured JSON reply formatting live in the platform-independent common
// layer (`NeoCSCP/include/neo/mailbox_ops.hpp` and
// `NeoCSCP/src/mailbox/mailbox_ops.cpp`).
//
// This Mac layer ONLY:
//   1. Binds `neo::mailbox::IMenuCommandPort` to `MacShell`'s unified menu
//      execution path (the exact same path used by GUI menu clicks).
//   2. Binds `neo::mailbox::IParameterPort` to `MacShell`'s VM config
//      (`IMacVmConfig` / `MacMenuActions` `{machine}.ini` persistence path)
//      and common shell parameters.
//   3. Binds `neo::mailbox::IMediaOpsPort` to `MacMediaController`
//      (`neo::media::MediaManager` + real `IMediaPort` from TEM-0126).
//   4. Bridges `MacStepper`'s `inbox` / `outbox` to
//      `neo::mailbox::MailboxOpsDispatcher` at frame boundaries via
//      `IMacStepHooks`.

#include "mac_step.hpp"
#include "neo/mailbox_ops.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>

namespace neo::mac {

class MacShell;

class MacCommonOpsController final : public IMacStepHooks {
 public:
  static Result<std::unique_ptr<MacCommonOpsController>> create(MacShell* shell);

  ~MacCommonOpsController() override;
  MacCommonOpsController(const MacCommonOpsController&) = delete;
  MacCommonOpsController& operator=(const MacCommonOpsController&) = delete;

  // Direct synchronous dispatch (delegates to neo::mailbox::MailboxOpsDispatcher).
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);

  // IMacStepHooks:
  //   - on_frame_begin: drains common-ops topics from `inbox` (preserving all
  //     other topics in FIFO order) and executes via MailboxOpsDispatcher.
  //   - on_frame_end: emits structured JSON replies to `outbox`.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

  const neo::mailbox::MailboxOpsDispatcher& dispatcher() const;

 private:
  explicit MacCommonOpsController(MacShell* shell);

  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::deque<MacControlMessage> pending_replies_;
};

}  // namespace neo::mac
