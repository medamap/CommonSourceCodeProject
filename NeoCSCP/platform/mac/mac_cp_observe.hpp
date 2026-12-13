#pragma once

// Mac control-plane observation commands (TEM-0096).
//
// Implements:
//   1. Memory observation (`observe.memory` / `memory.read`):
//      Loosely coupled to optional DEVICE semantic declarations (M4 TEM-0026 §6
//      `neo::ISemanticProvider` / `neo::SemanticCatalog`, collected by TEM-0098).
//      Declared regions/registers are validated (generation, readability,
//      side-effect policy, bounds, packed valid_ranges) and read through the
//      semantic provider; undeclared devices/regions (or when no provider is
//      attached) fall back cleanly to raw VM reads via `IMacVmMemory`.
//   2. Staged screenshot capture (`observe.screenshot` / `screenshot`):
//      Defaults to 0.25x downscale, with selectable 0.5x and 1.0x stages,
//      producing deterministic standard PNG bytes, SHA-256 digests, and JSON
//      sidecar metadata from the live VM framebuffer (`IMacFrameProvider`).
//   3. Target inventory (`observe.targets` / `observe.list`):
//      Reports raw VM memory spaces and any attached semantic catalog devices.
//
// Zero modifications to protected core (src/*.cpp|h, src/vm/**, .rc).

#include "mac_step.hpp"
#include "mac_switch.hpp"
#include "mac_vm.hpp"
#include "neo/semantic.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

class MacVBlankController;

// Staged screenshot scale factors (TEM-0096).
// 0.25x is the default; 0.5x and 1.0x are selectable on demand.
enum class MacScreenshotScale : std::uint8_t {
  Quarter = 0,  // 0.25x (default)
  Half = 1,     // 0.5x
  Full = 2,     // 1.0x
};

const char* to_string(MacScreenshotScale scale);
std::optional<MacScreenshotScale> parse_screenshot_scale(const std::string& text);

// Resolution path taken for a memory observation command.
enum class MacMemoryReadSource : std::uint8_t {
  SemanticDeclaration = 0,
  RawFallback = 1,
  ExplicitRaw = 2,
};

const char* to_string(MacMemoryReadSource source);

// Pure C++ deterministic cryptographic/encoding helpers used by observation
// artifacts and JSON sidecars (no external library dependencies).
std::string sha256_hex(Bytes data);
std::string base64_encode(Bytes data);

// Deterministic RGBA8888 downscaler (exact 1:1 copy for Full, area-box average
// for Half / Quarter). Always produces dimensions >= 1x1 for valid input.
Result<ByteBuffer> downscale_rgba8888(std::uint32_t src_width,
                                      std::uint32_t src_height,
                                      Bytes src_rgba8888,
                                      MacScreenshotScale scale,
                                      std::uint32_t* out_width,
                                      std::uint32_t* out_height);

// Deterministic standard PNG encoder (8-bit RGBA, RFC-1950/1951 stored deflate
// blocks with IEEE CRC-32 and Adler-32; zero external dependencies).
Result<ByteBuffer> encode_png_rgba8888(std::uint32_t width,
                                       std::uint32_t height,
                                       Bytes rgba8888);

// ---------------------------------------------------------------------------
// Memory read request & reply
// ---------------------------------------------------------------------------

struct MacMemoryReadRequest {
  std::string request_id;
  // Target device key (e.g. "pcg0" for semantic, "main"/"vram"/"psg"/"opm1" for raw).
  // Empty defaults to "main" on the raw fallback path.
  std::string device_key;
  // Semantic region or register key (optional; empty or undeclared triggers raw fallback).
  std::string target_key;
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  bool named_state_value = false;
  std::uint64_t offset_bytes = 0;
  std::uint64_t length_bytes = 0;
  // 0 means accept current generation; non-zero enforces StaleGeneration check.
  Generation expected_generation = 0;
  bool permit_side_effects = false;
  bool force_raw = false;
  bool write_artifact = true;
  bool include_inline_base64 = true;
  std::string artifact_stem;
};

struct MacMemoryReadReply {
  Status status;
  bool partial = false;
  std::string request_id;
  MacMemoryReadSource source = MacMemoryReadSource::RawFallback;
  bool semantic_declared = false;
  bool fallback_used = false;
  std::string fallback_reason;
  std::string device_key;
  std::string target_key;
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  bool named_state_value = false;
  std::string state_value;
  std::string resolved_target;
  std::string resolved_device_name;
  Generation generation = 0;
  std::string catalog_digest;
  std::uint64_t offset_bytes = 0;
  std::uint64_t logical_length_bytes = 0;
  std::uint64_t byte_count = 0;
  std::vector<ValidRange> valid_ranges;
  ByteBuffer data;
  std::string sha256;
  std::string bin_path;
  std::string sidecar_path;
  // Populated when source == SemanticDeclaration.
  std::string declared_device_type;
  std::string declared_meaning;
  std::string declared_endian;
  std::string declared_read_effect;
  std::size_t declared_axes_count = 0;
  std::size_t declared_fields_count = 0;
  // Canonical JSON representation emitted onto outbox and sidecar.
  std::string json_payload;
};

// ---------------------------------------------------------------------------
// Screenshot request & reply
// ---------------------------------------------------------------------------

struct MacScreenshotRequest {
  std::string request_id;
  MacScreenshotScale scale = MacScreenshotScale::Quarter;  // 0.25x default
  bool write_artifact = true;
  bool include_inline_base64 = false;
  // The shell-view command reads the final presented render target even when
  // no transient shell overlay currently requests it. Legacy screenshots keep
  // this false and retain their guest-frame behavior.
  bool force_presented_frame = false;
  std::string artifact_stem;
};

struct MacScreenshotReply {
  Status status;
  std::string request_id;
  MacScreenshotScale scale = MacScreenshotScale::Quarter;
  std::uint32_t source_width = 0;
  std::uint32_t source_height = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t frame_sequence = 0;
  std::uint64_t frame_index = 0;
  std::string png_sha256;
  std::uint64_t png_bytes = 0;
  std::string png_path;
  std::string sidecar_path;
  ByteBuffer png_data;
  ByteBuffer rgba8888;
  std::string json_payload;
};

// ---------------------------------------------------------------------------
// Controller options & class
// ---------------------------------------------------------------------------

struct MacObserveOptions {
  // Optional checkout-local directory for writing .bin/.png + .json sidecars.
  // Empty disables on-disk artifact writing (in-memory + JSON replies still work).
  std::string artifact_dir;
  // Optional loosely coupled DEVICE semantic provider (TEM-0098 seam).
  // When null, all memory reads cleanly fall back to raw IMacVmMemory reads.
  const ISemanticProvider* semantic_provider = nullptr;
  MachineKey machine_key{"mac", "x1turbo", "default"};
  Generation semantic_generation = 1;
  // Maximum bytes permitted in a single memory read request.
  std::uint64_t max_read_bytes = 4u * 1024u * 1024u;
};

// Control-plane observation controller for Mac (TEM-0096).
//
// Usable both synchronously (by a control-plane dispatcher such as TEM-0095)
// and asynchronously at the MacStepper frame boundary via IMacStepHooks.
class MacObserveController final : public IMacStepHooks {
 public:
  static Result<std::unique_ptr<MacObserveController>> create(
      const IMacVmMemory* vm_memory,
      const IMacFrameProvider* frame_provider,
      const MacObserveOptions& options = {});

  ~MacObserveController() override = default;
  MacObserveController(const MacObserveController&) = delete;
  MacObserveController& operator=(const MacObserveController&) = delete;

  // Attaches, replaces, or detaches (nullptr) the optional DEVICE semantic
  // declaration provider at runtime. When the provider belongs to the live
  // VM, its catalog is rebuilt whenever the VM semantic generation advances.
  Status set_semantic_provider(const ISemanticProvider* provider,
                               const MachineKey& machine = {"mac", "x1turbo", "default"},
                               Generation generation = 1);

  void set_artifact_dir(const std::string& dir);
  const std::string& artifact_dir() const { return artifact_dir_; }
  using PresentedFrameReader =
      std::function<Result<ByteBuffer>(std::uint32_t*, std::uint32_t*)>;
  void set_presented_frame_reader(std::function<bool()> enabled,
                                  PresentedFrameReader reader) {
    presented_frame_enabled_ = std::move(enabled);
    presented_frame_reader_ = std::move(reader);
  }

  // TEM-0229: the VBlank acquisition service. When it is attached and the
  // screenshot command carries `at_vblank=true`, the screenshot is taken at
  // the next VBlank edge, so the picture is the picture of the frame of that
  // edge. Without the option the behaviour of the command is unchanged.
  void set_vblank_controller(MacVBlankController* controller) {
    vblank_ = controller;
  }

  // Immutable snapshot of the currently collected semantic catalog (null when
  // no semantic provider is attached). The live generation is reconciled
  // before the snapshot is returned.
  std::shared_ptr<const SemanticCatalog> semantic_catalog() const;

  // Lists raw-readable VM targets from IMacVmMemory.
  std::vector<MacVmMemoryTarget> list_raw_targets() const;

  // Direct observation command execution (safe-point / dispatcher API).
  MacMemoryReadReply read_memory(const MacMemoryReadRequest& request);
  MacScreenshotReply capture_screenshot(const MacScreenshotRequest& request,
                                        std::uint64_t frame_index = 0);

  // Returns true if `topic` belongs to the observation command family:
  //   "observe.memory", "memory.read",
  //   "observe.screenshot", "screenshot", "observe.shell.screenshot",
  //   "observe.targets", "observe.list"
  static bool is_observe_topic(const std::string& topic);

  // Dispatches a single control-plane message synchronously and returns the
  // outbox reply message.
  MacControlMessage dispatch_message(const MacControlMessage& message,
                                     std::uint64_t frame_index = 0);

  // IMacStepHooks implementation: drains observe messages from `inbox` at
  // frame begin (preserving non-observe messages in FIFO order) and executes
  // them at frame end (post-frame safe point), pushing replies to `outbox`.
  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override;
  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override;

  std::uint64_t handled_memory_reads() const { return handled_memory_reads_; }
  std::uint64_t handled_screenshots() const { return handled_screenshots_; }
  std::uint64_t handled_target_lists() const { return handled_target_lists_; }

 private:
  MacObserveController(const IMacVmMemory* vm_memory,
                       const IMacFrameProvider* frame_provider,
                       std::string artifact_dir,
                       std::uint64_t max_read_bytes);

  MacMemoryReadReply execute_semantic_read(const MacMemoryReadRequest& request,
                                           const DeviceDescriptor& device,
                                           const RegionDescriptor* region,
                                           const RegisterDescriptor* reg);
  MacMemoryReadReply execute_raw_read(const MacMemoryReadRequest& request,
                                      MacMemoryReadSource source,
                                      const std::string& fallback_reason);
  Status rebuild_semantic_catalog(Generation generation);
  Status refresh_semantic_catalog_if_needed();
  Generation effective_semantic_generation() const;
  MachineKey effective_semantic_machine() const;
  std::string build_targets_json();

  const IMacVmMemory* vm_memory_ = nullptr;
  const IMacFrameProvider* frame_provider_ = nullptr;
  std::function<bool()> presented_frame_enabled_;
  PresentedFrameReader presented_frame_reader_;
  const ISemanticProvider* semantic_provider_ = nullptr;
  const IMacVmSemantic* semantic_vm_ = nullptr;
  MachineKey semantic_machine_{"mac", "x1turbo", "default"};
  Generation semantic_generation_ = 1;
  std::shared_ptr<const SemanticCatalog> catalog_;
  std::string artifact_dir_;
  std::uint64_t max_read_bytes_ = 4u * 1024u * 1024u;
  std::uint64_t artifact_counter_ = 0;
  std::uint64_t handled_memory_reads_ = 0;
  std::uint64_t handled_screenshots_ = 0;
  std::uint64_t handled_target_lists_ = 0;
  MacVBlankController* vblank_ = nullptr;
  std::deque<MacControlMessage> pending_messages_;
};

} // namespace neo::mac
