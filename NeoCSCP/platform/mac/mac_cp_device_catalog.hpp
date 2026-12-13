#pragma once

// Mac control-plane DEVICE declaration catalog controller (TEM-0098).
//
// Implements:
//   1. Aggregation of DEVICE semantic declarations (M4 TEM-0026 §6) surfaced
//      from VM_TEMPLATE (`IMacVmSemantic` / `neo::ISemanticProvider`) into an
//      immutable, digest-stamped `neo::SemanticCatalog`.
//   2. Main-loop (`MacStepper` / `IMacStepHooks`) publication to `outbox`:
//      - Auto-publishes `catalog.devices` on the first frame boundary and
//        whenever the VM generation or catalog digest changes.
//      - Serves inbox commands (`catalog.devices`, `catalog.describe`,
//        `catalog.dump` / `catalog.decode`, `catalog.refresh`) and emits
//        structured JSON replies onto `outbox`, preserving all non-catalog
//        messages in FIFO order.
//   3. Zero-hardcode declaration-driven dump decoding:
//      Reads declared regions/registers through `ISemanticProvider::read()`
//      (enforcing generation, readability, side-effect policy, bounds, and
//      packed `ValidRange` integrity) and decodes them strictly via
//      `neo::decode_semantic_region` / `neo::decode_semantic_register`.
//   4. Control-plane debugger foundation:
//      Implements `neo::ISemanticBridge` (`catalog`, `enqueue_read`,
//      `enqueue_write`, `poll_reply`) so future M6 debugger clients attach
//      directly to the control plane.
//
// Zero protected core headers included; zero protected core edits.

#include "mac_step.hpp"
#include "mac_vm.hpp"
#include "neo/semantic.hpp"
#include "neo/semantic_decoder.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

struct MacCatalogDumpRequest {
  std::string request_id;
  std::string device_key;
  std::string target_key;
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  bool named_state_value = false;
  std::uint64_t offset_bytes = 0;
  // 0 means full declared target length (bounded by max_read_bytes).
  std::uint64_t length_bytes = 0;
  // 0 accepts current catalog generation; non-zero enforces StaleGeneration.
  Generation expected_generation = 0;
  bool permit_side_effects = false;
  bool write_artifact = true;
  std::string artifact_stem;
  std::uint64_t max_entries = 4096;
};

struct MacCatalogDumpReply {
  Status status;
  std::string request_id;
  Generation generation = 0;
  std::string catalog_digest;
  DecodedDump decoded;
  ByteBuffer raw_data;
  std::string bin_path;
  std::string sidecar_path;
  std::string json_payload;
};

struct MacDeviceCatalogOptions {
  // Optional checkout-local directory for writing `.bin` + `.decoded.json`
  // sidecar artifacts during `catalog.dump` / `catalog.decode`.
  std::string artifact_dir;
  // Optional explicit semantic provider overriding IMacVmSemantic::semantic_provider().
  // May also be mutable for write-through ISemanticBridge::enqueue_write().
  ISemanticProvider* mutable_provider = nullptr;
  const ISemanticProvider* provider = nullptr;
  MachineKey machine_key{"mac", "x1turbo", "default"};
  Generation generation = 1;
  // Automatically emit `catalog.devices` onto outbox on first frame and on
  // generation/digest change.
  bool auto_publish_on_change = true;
  std::uint64_t max_read_bytes = 256u * 1024u;
  std::uint64_t max_decoded_entries = 4096u;
};

class MacDeviceCatalogController final : public IMacStepHooks,
                                         public ISemanticBridge {
 public:
  static Result<std::unique_ptr<MacDeviceCatalogController>> create(
      IMacVmSemantic* vm_semantic,
      const MacDeviceCatalogOptions& options = {});

  ~MacDeviceCatalogController() override = default;
  MacDeviceCatalogController(const MacDeviceCatalogController&) = delete;
  MacDeviceCatalogController& operator=(const MacDeviceCatalogController&) = delete;

  // Re-collects declarations from the active provider / VM_TEMPLATE and
  // updates the immutable SemanticCatalog snapshot.
  Status refresh_catalog();

  // Attaches or replaces an explicit semantic provider (pass nullptr to
  // revert to IMacVmSemantic::semantic_provider()).
  Status set_provider(const ISemanticProvider* provider,
                      ISemanticProvider* mutable_provider = nullptr,
                      const MachineKey& machine = {"mac", "x1turbo", "default"},
                      Generation generation = 1);

  void set_artifact_dir(const std::string& dir);
  const std::string& artifact_dir() const { return artifact_dir_; }

  // Direct synchronous declaration-driven dump + decode API.
  MacCatalogDumpReply dump_and_decode(const MacCatalogDumpRequest& request);

  // ISemanticBridge implementation (debugger control-plane foundation).
  Result<std::shared_ptr<const SemanticCatalog>> catalog() const override;
  Status enqueue_read(const ReadRequest& request) override;
  Status enqueue_write(const WriteRequest& request) override;
  Result<std::optional<Snapshot>> poll_reply() override;

  // Returns true for topics handled by this controller:
  //   "catalog.devices", "catalog.list", "device.catalog",
  //   "catalog.describe", "device.describe",
  //   "catalog.dump", "device.dump", "catalog.decode",
  //   "catalog.refresh", "device.catalog.refresh"
  static bool is_catalog_topic(const std::string& topic);

  // Synchronous command dispatcher returning the outbox reply message.
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);

  // IMacStepHooks implementation:
  //   - `on_frame_begin`: drains catalog topics from `inbox` (preserving all
  //     non-catalog messages in FIFO order).
  //   - `on_frame_end`: refreshes catalog if VM generation changed, publishes
  //     `catalog.devices` onto `outbox` when changed (if auto_publish enabled),
  //     executes pending inbox commands, and drains pending ISemanticBridge
  //     requests at the post-frame safe point.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

  std::uint64_t published_catalog_count() const { return published_catalog_count_; }
  std::uint64_t handled_list_commands() const { return handled_list_commands_; }
  std::uint64_t handled_describe_commands() const { return handled_describe_commands_; }
  std::uint64_t handled_dump_commands() const { return handled_dump_commands_; }
  std::uint64_t handled_refresh_commands() const { return handled_refresh_commands_; }

 private:
  MacDeviceCatalogController(IMacVmSemantic* vm_semantic,
                             const MacDeviceCatalogOptions& options);

  const ISemanticProvider* active_provider() const;
  ISemanticProvider* active_mutable_provider() const;
  Generation effective_generation() const;
  MachineKey effective_machine_key() const;
  void process_bridge_queues();

  IMacVmSemantic* vm_semantic_ = nullptr;
  const IMacVmMemory* vm_memory_ = nullptr;
  const ISemanticProvider* explicit_provider_ = nullptr;
  ISemanticProvider* explicit_mutable_provider_ = nullptr;
  MachineKey fallback_machine_{"mac", "x1turbo", "default"};
  Generation fallback_generation_ = 1;
  bool auto_publish_on_change_ = true;
  std::string artifact_dir_;
  std::uint64_t max_read_bytes_ = 256u * 1024u;
  std::uint64_t max_decoded_entries_ = 4096u;
  std::uint64_t artifact_counter_ = 0;

  std::shared_ptr<const SemanticCatalog> catalog_;
  std::string last_published_digest_;
  Generation last_published_generation_ = 0;

  std::deque<MacControlMessage> pending_messages_;
  std::deque<ReadRequest> bridge_reads_;
  std::deque<WriteRequest> bridge_writes_;
  std::deque<Snapshot> bridge_replies_;

  std::uint64_t published_catalog_count_ = 0;
  std::uint64_t handled_list_commands_ = 0;
  std::uint64_t handled_describe_commands_ = 0;
  std::uint64_t handled_dump_commands_ = 0;
  std::uint64_t handled_refresh_commands_ = 0;
};

} // namespace neo::mac
