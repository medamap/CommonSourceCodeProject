#pragma once

// Portable host-side DEVICE semantic declaration catalog builder and
// declaration-driven generic dump decoder (M4 TEM-0026 §6 / TEM-0098).
//
// Invariants:
//   - Zero protected core dependencies (never includes src/*.h or src/vm/**).
//   - Zero device-type hardcoding: decoding is driven strictly by the declared
//     RegionDescriptor / RegisterDescriptor metadata (axes, stride_bits,
//     base_bit, endian, bit_offset, bit_width, value_kind, scale_num/scale_den,
//     bias, enumeration, and ValidRange availability).
//   - Never zero-fills unreadable holes when decoding partial ValidRanges.

#include "neo/semantic.hpp"
#include "neo/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace neo {

// Optional self-declaration interface that native Neo DEVICE subclasses may
// implement directly (without touching protected src/vm/device.h).
class INeoSemanticDevice {
 public:
  virtual ~INeoSemanticDevice() = default;
  virtual Status declare_semantic_device(const std::string& instance_key,
                                         DeviceDescriptor* out_descriptor) const = 0;
  virtual ReadOutcome read_semantic_target(const ReadRequest& request,
                                           MutableBytes packed_output) const = 0;
  virtual Status write_semantic_target(const WriteRequest& request) {
    (void)request;
    return Status{Status::Unsupported, "semantic device target is read-only"};
  }
};

// Validates a DeviceDescriptor / RegionDescriptor / RegisterDescriptor /
// SemanticField against TEM-0026 §6 structural invariants.
Status validate_device_descriptor(const DeviceDescriptor& descriptor);

// Computes canonical deterministic FIPS 180-4 SHA-256 hex digest over raw bytes
// or over a SemanticCatalog (machine, generation, all devices, regions, axes,
// registers, fields, scales, enumerations, and unsupported_devices).
std::string semantic_sha256_hex(Bytes data);
std::string compute_semantic_catalog_digest(const SemanticCatalog& catalog);

// Reusable ISemanticSink implementation that validates, aggregates, and
// finalizes an immutable SemanticCatalog snapshot with canonical digest.
class SemanticCatalogBuilder final : public ISemanticSink {
 public:
  SemanticCatalogBuilder(const MachineKey& machine, Generation generation);

  Status declare_device(const DeviceDescriptor& descriptor) override;
  void record_unsupported_device(const std::string& label);

  std::shared_ptr<const SemanticCatalog> build();

 private:
  std::shared_ptr<SemanticCatalog> catalog_;
  std::unordered_set<std::string> device_keys_;
};

// ---------------------------------------------------------------------------
// Declaration-driven generic dump decoder (zero device-type hardcoding)
// ---------------------------------------------------------------------------

struct DecodedField {
  std::string key;
  std::string meaning;
  std::string value_kind;
  std::string unit;
  std::uint64_t bit_offset = 0;
  std::uint32_t bit_width = 0;
  bool valid = false;
  std::uint64_t raw_unsigned = 0;
  std::int64_t raw_signed = 0;
  bool has_scaled_value = false;
  double scaled_value = 0.0;
  std::optional<std::string> enum_meaning;
  std::string formatted_value;
};

struct DecodedEntry {
  std::vector<std::uint64_t> coords;
  std::uint64_t bit_origin = 0;
  bool valid = false;
  std::vector<DecodedField> fields;
};

struct DecodedDump {
  Status status;
  SemanticTargetKind target_kind = SemanticTargetKind::Region;
  std::string device_key;
  std::string device_type;
  std::string device_meaning;
  std::string target_key;
  std::string target_meaning;
  Endian endian = Endian::Little;
  ReadEffect read_effect = ReadEffect::Unknown;
  std::uint64_t offset_bytes = 0;
  std::uint64_t logical_length_bytes = 0;
  std::uint64_t valid_byte_count = 0;
  bool partial = false;
  bool truncated = false;
  std::uint64_t total_matching_entries = 0;
  std::vector<Axis> axes;
  std::vector<ValidRange> valid_ranges;
  std::string raw_sha256;
  std::vector<DecodedEntry> entries;
};

struct SemanticDecodeOptions {
  // Maximum number of decoded axis entries to materialize in one dump call.
  std::uint64_t max_entries = 4096;
};

// Decodes a region dump strictly from `region` metadata (axes, stride_bits,
// base_bit, endian, fields, scales, bias, enumerations) and `valid_ranges`.
// Never inspects device type names and never zero-fills missing bytes.
DecodedDump decode_semantic_region(const RegionDescriptor& region,
                                   Bytes packed_data,
                                   std::uint64_t offset_bytes,
                                   std::uint64_t logical_length_bytes,
                                   const std::vector<ValidRange>& valid_ranges,
                                   const SemanticDecodeOptions& options = {});

// Decodes a register dump strictly from `reg` metadata (width_bits, endian,
// fields, scales, bias, enumerations) and `valid_ranges`.
DecodedDump decode_semantic_register(const RegisterDescriptor& reg,
                                     Bytes packed_data,
                                     const std::vector<ValidRange>& valid_ranges,
                                     const SemanticDecodeOptions& options = {});

// Canonical JSON serializers for outbox publication and AI-readable sidecars.
std::string serialize_device_descriptor_json(const DeviceDescriptor& device);
std::string serialize_semantic_catalog_json(const SemanticCatalog& catalog);
std::string serialize_decoded_dump_json(const DecodedDump& dump,
                                        const std::string& request_id = "",
                                        Generation generation = 0,
                                        const std::string& catalog_digest = "",
                                        const std::string& rel_bin_path = "",
                                        const std::string& sidecar_path = "");

} // namespace neo
