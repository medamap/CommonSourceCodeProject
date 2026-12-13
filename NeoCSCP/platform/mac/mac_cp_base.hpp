#pragma once

// Mac control-plane inbox and outbox foundation (TEM-0095).
//
// Implements the core transport, contract, dispatch, dump, and debugger
// execution foundation for the Mac control plane:
//   1. Swappable transport interface (`IMacControlTransport`) with concrete
//      implementations (`MacInMemoryControlTransport`,
//      `MacFileSpoolControlTransport`):
//      - Transports are non-blocking and delay-tolerant (boss policy).
//      - Synchronization discipline (request_id correlation, monotonic
//        sequence numbers, frame-boundary execution, generation checks,
//        structured error replies) lives in the contract (`MacControlPlane`),
//        never in the transport.
//   2. Main-loop step hook integration (`IMacStepHooks`):
//      - Drains commands from the attached `IMacControlTransport` and
//        `MacStepper::inbox()` at `on_frame_begin(frame, inbox)` (preserving
//        unhandled topics in FIFO order for downstream controllers).
//      - Executes commands on the control-plane execution core.
//      - Emits correlated JSON replies to `MacStepper::outbox()` and the
//        attached `IMacControlTransport` at `on_frame_end(frame, outbox)`.
//   3. ForMerge apple_old control_plane 9 dump commands with `.bin` plus
//      JSON sidecar and SHA-256:
//      `dump.main`, `dump.vram`, `dump.cgrom`, `dump.ipl`, `dump.pcg`,
//      `dump.psg`, `dump.opm`, `dump.crtc`, `dump.regs`.
//   4. Debugger execution core on the control-plane side (`MacDebuggerCore`):
//      - Owns run, pause, and step state plus breakpoints (`debug.status`,
//        `debug.pause`, `debug.resume`, `debug.step`, `debug.break.add`,
//        `debug.break.remove`, `debug.break.list`).
//      - Console is simply one client (`MacConsoleDebugClient`) communicating
//        through `IMacControlTransport`.
//
// Zero protected core headers included; zero protected core edits.

#include "mac_cp_observe.hpp"
#include "mac_step.hpp"
#include "mac_vm.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// ---------------------------------------------------------------------------
// Control-plane envelope and contract
// ---------------------------------------------------------------------------

// Canonical control-plane envelope exchanged across any IMacControlTransport.
// Synchronization discipline (request_id, sequence, frame_index, generation)
// is enforced by MacControlPlane, independent of transport timing or delay.
struct MacControlEnvelope {
  std::string request_id;
  std::string command;
  std::string payload;
  std::uint64_t sequence = 0;
  std::uint64_t frame_index = 0;
  // Emulated time since launch, supplied by the Mac shell (not wall time).
  std::uint64_t virtual_time_us = 0;
  Generation generation = 0;
  bool is_reply = false;
  // TEM-0229: a deferred reply is not delivered with the reply queue of the
  // frame it was produced in. The producer of the deferred reply delivers it
  // later through `MacControlPlane::deliver_deferred_reply`.
  bool is_deferred = false;
  Status::Code status_code = Status::Ok;
  std::string status_detail;
};

// Serializes or parses a MacControlEnvelope with a single-line JSON object
// (JSONL compatible for file, pipe, or socket transports).
std::string serialize_control_envelope_json(const MacControlEnvelope& env);
bool parse_control_envelope_json(const std::string& json_line, MacControlEnvelope* out);

// ---------------------------------------------------------------------------
// Swappable transport interface (delay-tolerant, non-blocking)
// ---------------------------------------------------------------------------

class IMacControlTransport {
 public:
  virtual ~IMacControlTransport() = default;

  // Human-readable transport identifier (e.g. "in_memory", "file_spool").
  virtual const char* transport_name() const = 0;

  // Non-blocking poll of pending inbound commands. Returning 0 messages is
  // normal when a transport is idle or delayed.
  virtual Status poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                            std::size_t max_messages) = 0;

  // Non-blocking delivery of a correlated reply envelope to the client side.
  virtual Status send_outbox(const MacControlEnvelope& reply) = 0;

  // Optional flush hook called at frame end.
  virtual Status flush() { return Status{}; }
};

// In-memory FIFO transport with optional simulated delivery delay (in polls)
// to verify contract-level synchronization independent of transport latency.
class MacInMemoryControlTransport final : public IMacControlTransport {
 public:
  const char* transport_name() const override { return "in_memory"; }

  Status poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                    std::size_t max_messages) override;
  Status send_outbox(const MacControlEnvelope& reply) override;

  // Host and client-side API.
  Status submit_command(MacControlEnvelope command, std::uint32_t delay_polls = 0);
  bool pop_reply(MacControlEnvelope* out_reply);
  std::size_t pending_inbox_count() const { return inbox_.size(); }
  std::size_t pending_outbox_count() const { return outbox_.size(); }
  void clear();

 private:
  struct DelayedEntry {
    MacControlEnvelope envelope;
    std::uint32_t remaining_polls = 0;
  };
  std::deque<DelayedEntry> inbox_;
  std::deque<MacControlEnvelope> outbox_;
};

// Checkout-local JSONL file-spool transport (`inbox_path` -> `outbox_path`).
// Tracks read byte offset incrementally so commands appended across frames
// are consumed once without truncating the audit trail.
class MacFileSpoolControlTransport final : public IMacControlTransport {
 public:
  MacFileSpoolControlTransport(std::string inbox_path, std::string outbox_path);

  const char* transport_name() const override { return "file_spool"; }

  Status poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                    std::size_t max_messages) override;
  Status send_outbox(const MacControlEnvelope& reply) override;

  // Client-side helper to append a command line to `inbox_path`.
  Status append_client_command(const MacControlEnvelope& command);
  // Client-side helper to read all replies written so far to `outbox_path`.
  Result<std::vector<MacControlEnvelope>> read_client_replies() const;

  const std::string& inbox_path() const { return inbox_path_; }
  const std::string& outbox_path() const { return outbox_path_; }

 private:
  std::string inbox_path_;
  std::string outbox_path_;
  std::uint64_t inbox_read_offset_ = 0;
};

// Mac-host-only mailbox gate.  It deliberately wraps the existing JSONL
// file-spool transport rather than changing that transport's contract: while
// an `alert_*.yaml` file exists in alert_path, no inbox bytes are polled.
// Gate transitions are appended to the same outbox as structured envelopes.
class MacAlertGatedFileSpoolControlTransport final : public IMacControlTransport {
 public:
  using AlertChoices = std::vector<std::pair<std::string, std::string>>;
  using AlertCondition = std::function<bool(const std::string& kind,
                                            const std::string& target)>;
  using AlertResolved = std::function<void(const std::string& kind,
                                           const std::string& target,
                                           const std::string& outcome,
                                           const std::string& answer)>;
  MacAlertGatedFileSpoolControlTransport(std::string inbox_path,
                                         std::string outbox_path,
                                         std::string alert_path);
  void set_virtual_time_provider(std::function<std::uint64_t()> provider) {
    virtual_time_provider_ = std::move(provider);
  }

  const char* transport_name() const override { return "alert_gated_file_spool"; }

  Status poll_inbox(std::vector<MacControlEnvelope>* out_messages,
                    std::size_t max_messages) override;
  Status send_outbox(const MacControlEnvelope& reply) override;
  Status flush() override;

  // Raises a durable, operator-facing question.  The identity is (kind,
  // target): an unresolved question with that identity is a state, not a
  // repeated notification, so this is deliberately idempotent.
  Status raise_alert(const std::string& kind, const std::string& target,
                     const std::string& question, const AlertChoices& choices);
  void set_alert_condition(AlertCondition condition) { alert_condition_ = std::move(condition); }
  void set_alert_resolved(AlertResolved resolved) { alert_resolved_ = std::move(resolved); }

  const std::string& inbox_path() const { return spool_.inbox_path(); }
  const std::string& outbox_path() const { return spool_.outbox_path(); }
  const std::string& alert_path() const { return alert_path_; }

 private:
  bool alert_present() const;
  Status record_gate_state(bool blocked);
  Status service_alert_lifecycle();

  MacFileSpoolControlTransport spool_;
  std::string alert_path_;
  bool gate_known_ = false;
  bool gate_blocked_ = false;
  std::function<std::uint64_t()> virtual_time_provider_;
  AlertCondition alert_condition_;
  AlertResolved alert_resolved_;
  bool startup_revalidated_ = false;
};

// ---------------------------------------------------------------------------
// Debugger execution core (lives on the control-plane side)
// ---------------------------------------------------------------------------

enum class MacDebugRunState : std::uint8_t {
  Running = 0,
  Paused = 1,
  Stepping = 2,
};

const char* to_string(MacDebugRunState state);

struct MacDebugBreakpoint {
  std::uint32_t id = 0;
  std::uint64_t address = 0;
  bool enabled = true;
  std::uint64_t hit_count = 0;
};

class MacDebuggerCore {
 public:
  MacDebugRunState state() const { return state_; }
  std::uint32_t step_budget() const { return step_budget_; }
  std::uint64_t last_frame_index() const { return last_frame_index_; }

  void pause();
  void resume();
  void request_step(std::uint32_t frames = 1);

  MacDebugBreakpoint add_breakpoint(std::uint64_t address);
  bool remove_breakpoint(std::uint32_t id);
  const std::vector<MacDebugBreakpoint>& breakpoints() const { return breakpoints_; }

  // Called by MacControlPlane at frame boundaries to track step budget.
  void on_frame_boundary(std::uint64_t frame_index);

  std::string status_json() const;
  std::string breakpoints_json() const;

 private:
  MacDebugRunState state_ = MacDebugRunState::Running;
  std::uint32_t step_budget_ = 0;
  std::uint64_t last_frame_index_ = 0;
  std::uint32_t next_bp_id_ = 1;
  std::vector<MacDebugBreakpoint> breakpoints_;
};

// ---------------------------------------------------------------------------
// Dump artifact result (ForMerge apple_old control_plane 9 dump commands)
// ---------------------------------------------------------------------------

struct MacDumpArtifactResult {
  Status status;
  std::string command;
  std::string target;
  std::string request_id;
  std::uint64_t sequence = 0;
  std::uint64_t frame_index = 0;
  std::uint64_t offset_bytes = 0;
  std::uint64_t byte_count = 0;
  std::string sha256;
  std::string bin_path;
  std::string sidecar_path;
  std::string json_payload;
};

// Returns the canonical list of 9 ForMerge dump command names.
const std::vector<std::string>& mac_control_plane_dump_commands();

// ---------------------------------------------------------------------------
// MacControlPlane: contract + dispatcher + execution core + IMacStepHooks
// ---------------------------------------------------------------------------

struct MacControlPlaneOptions {
  // Optional checkout-local directory for `.bin` plus `.json` sidecar dump files.
  std::string artifact_dir;
  // Optional initial swappable transport (non-owning; may be swapped at runtime
  // via set_transport()).
  IMacControlTransport* transport = nullptr;
  // Maximum commands drained from transport per frame boundary.
  std::size_t max_commands_per_frame = 64;
  // Default byte length for dump commands when payload omits `length`.
  std::uint64_t default_dump_length = 256;
  // Maximum byte length allowed per dump command.
  std::uint64_t max_dump_length = 64u * 1024u;
};

struct MacControlContext {
  const MacStepFrame& frame;
  const MacControlEnvelope& request;
  MacControlPlaneOptions options;
};

using MacControlCommandHandler =
    std::function<MacControlEnvelope(const MacControlContext& ctx)>;

class MacControlPlane final : public IMacStepHooks {
 public:
  static Result<std::unique_ptr<MacControlPlane>> create(
      IMacVmMemory* vm_memory,
      const MacControlPlaneOptions& options = {});

  ~MacControlPlane() override;
  MacControlPlane(const MacControlPlane&) = delete;
  MacControlPlane& operator=(const MacControlPlane&) = delete;

  // Swaps the active transport at runtime without altering contract state.
  void set_transport(IMacControlTransport* transport) { transport_ = transport; }
  IMacControlTransport* transport() const { return transport_; }

  void set_artifact_dir(const std::string& dir) { options_.artifact_dir = dir; }
  const std::string& artifact_dir() const { return options_.artifact_dir; }

  // Registers or replaces a command handler in the dispatch table.
  Status register_handler(const std::string& command, MacControlCommandHandler handler);
  bool has_handler(const std::string& command) const;
  std::vector<std::string> registered_commands() const;

  // Direct synchronous dispatch (also used internally at frame boundaries).
  MacControlEnvelope dispatch(const MacControlEnvelope& request,
                              const MacStepFrame& frame);

  // TEM-0229: delivers a reply that was produced outside the frame boundary
  // dispatch (a deferred VBlank acquisition) through the same reply path:
  // the outbox of the step and the active transport. The reply is queued and
  // flushed at the next frame end, so the ordering with the ordinary replies
  // of the frame is kept.
  void deliver_deferred_reply(MacControlEnvelope reply);

  // Access to the control-plane debugger execution core.
  MacDebuggerCore& debugger() { return debugger_; }
  const MacDebuggerCore& debugger() const { return debugger_; }

  // Contract counters.
  std::uint64_t next_sequence() const { return next_sequence_; }
  std::uint64_t processed_count() const { return processed_count_; }
  std::uint64_t reply_count() const { return reply_count_; }

  // IMacStepHooks:
  //   on_frame_begin: drains transport + handled topics from MacStepper inbox,
  //                   executes them on the control-plane core, queues replies.
  //   on_frame_end:   stamps frame.index on replies, emits to MacStepper outbox
  //                   and active transport.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

 private:
  MacControlPlane(IMacVmMemory* vm_memory, const MacControlPlaneOptions& options);
  void register_builtin_handlers();
  void process_debugger_wait();
  MacDumpArtifactResult execute_dump_command(const std::string& command,
                                             const std::string& target_key,
                                             const MacControlEnvelope& request,
                                             const MacStepFrame& frame);

  IMacVmMemory* vm_memory_ = nullptr;
  IMacVmDebugger* vm_debugger_ = nullptr;
  MacControlPlaneOptions options_;
  IMacControlTransport* transport_ = nullptr;
  MacStepFrame active_frame_{};
  MacDebuggerCore debugger_;
  std::map<std::string, MacControlCommandHandler> handlers_;
  std::deque<MacControlEnvelope> pending_replies_;
  std::uint64_t next_sequence_ = 1;
  std::uint64_t processed_count_ = 0;
  std::uint64_t reply_count_ = 0;
};

// ---------------------------------------------------------------------------
// Console client (demonstrates console as one client of the control plane)
// ---------------------------------------------------------------------------

class MacConsoleDebugClient {
 public:
  explicit MacConsoleDebugClient(MacInMemoryControlTransport* transport);

  Status send_line(const std::string& request_id,
                   const std::string& command,
                   const std::string& payload = "",
                   std::uint32_t delay_polls = 0);
  bool poll_reply(MacControlEnvelope* out_reply);

 private:
  MacInMemoryControlTransport* transport_ = nullptr;
};

} // namespace neo::mac
