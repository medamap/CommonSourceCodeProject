#pragma once

// Host-side C++17 semantic device declaration contract (M4 TEM-0026 §6).
//
// Provides the loosely coupled types used by the Mac control plane observation
// layer (TEM-0096) and future DEVICE declaration collector (TEM-0098) /
// semantic decoder (M6) without modifying protected core headers.

#include "neo/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo {

struct MutableBytes {
  std::uint8_t* data = nullptr;
  std::size_t size = 0;
};

struct SemanticEvidence {
  std::string path_bytes_base64;
  std::string raw_bytes_base64;
  std::string blob_oid;
  std::uint64_t byte_offset = 0;
  std::uint64_t byte_length = 0;
};

struct Axis {
  std::string name;
  std::uint64_t count = 0;
  std::uint64_t stride_bits = 0;
};

enum class Endian : std::uint8_t {
  Little = 0,
  Big,
  PackedLsb0,
};

inline const char* to_string(Endian endian) {
  switch (endian) {
    case Endian::Little: return "little";
    case Endian::Big: return "big";
    case Endian::PackedLsb0: return "packed-lsb0";
  }
  return "little";
}

enum class ReadEffect : std::uint8_t {
  None = 0,
  Destructive,
  Unknown,
};

inline const char* to_string(ReadEffect effect) {
  switch (effect) {
    case ReadEffect::None: return "none";
    case ReadEffect::Destructive: return "destructive";
    case ReadEffect::Unknown: return "unknown";
  }
  return "unknown";
}

struct EnumValue {
  std::string numeric_literal;
  std::string meaning;
};

struct SemanticField {
  std::string key;
  std::string meaning;
  std::string value_kind;
  std::string unit;
  std::uint64_t bit_offset = 0;
  std::uint32_t bit_width = 0;
  std::int64_t scale_num = 1;
  std::int64_t bias = 0;
  std::uint64_t scale_den = 1;
  std::vector<EnumValue> enumeration;
};

struct RegionDescriptor {
  std::string key;
  std::string meaning;
  std::uint64_t byte_length = 0;
  std::uint64_t base_bit = 0;
  Endian endian = Endian::Little;
  ReadEffect read_effect = ReadEffect::Unknown;
  bool readable = false;
  bool writable = false;
  std::vector<Axis> axes;
  std::vector<SemanticField> fields;
  std::optional<std::string> alias_of;
  std::vector<SemanticEvidence> evidence;
};

struct RegisterDescriptor {
  std::string key;
  std::string meaning;
  std::uint32_t width_bits = 0;
  Endian endian = Endian::Little;
  ReadEffect read_effect = ReadEffect::Unknown;
  bool readable = false;
  bool writable = false;
  std::uint64_t allowed_write_mask = 0;
  std::vector<SemanticField> fields;
  std::vector<SemanticEvidence> evidence;
};

struct DeviceDescriptor {
  std::string type_key;
  std::string instance_key;
  std::string meaning;
  std::string schema_version = "1";
  std::vector<RegionDescriptor> regions;
  std::vector<RegisterDescriptor> registers;
};

struct SemanticCatalog {
  MachineKey machine;
  Generation generation = 0;
  std::string digest;
  std::vector<DeviceDescriptor> devices;
  std::vector<std::string> unsupported_devices;
};

enum class SemanticTargetKind : std::uint8_t {
  Region = 0,
  Register,
};

inline const char* to_string(SemanticTargetKind kind) {
  switch (kind) {
    case SemanticTargetKind::Region: return "region";
    case SemanticTargetKind::Register: return "register";
  }
  return "region";
}

struct SemanticTarget {
  SemanticTargetKind kind = SemanticTargetKind::Region;
  std::string device_key;
  std::string target_key;
  std::uint64_t offset_bytes = 0;
  std::uint64_t length_bytes = 0;
};

struct ReadRequest {
  std::string request_id;
  SemanticTarget target;
  Generation generation = 0;
  bool permit_side_effects = false;
};

struct WriteRequest {
  std::string request_id;
  SemanticTarget target;
  Generation generation = 0;
  ByteBuffer data;
};

struct ValidRange {
  std::uint64_t offset = 0;
  std::uint64_t length = 0;
};

// Offsets are logical request-relative offsets. Packed data follows range order.
// Never zero-fill unreadable holes as valid bytes.
struct ReadOutcome {
  Status status;
  std::uint64_t byte_count = 0;
  std::vector<ValidRange> valid_ranges;
};

struct Snapshot {
  std::string request_id;
  std::string catalog_digest;
  Generation generation = 0;
  ByteBuffer data;
  std::uint64_t logical_length_bytes = 0;
  std::uint64_t byte_count = 0;
  std::vector<ValidRange> valid_ranges;
  Status status;
};

class ISemanticSink {
 public:
  virtual ~ISemanticSink() = default;
  virtual Status declare_device(const DeviceDescriptor& descriptor) = 0;
};

class ISemanticProvider {
 public:
  virtual ~ISemanticProvider() = default;
  virtual Status describe(ISemanticSink& sink) const = 0;
  virtual ReadOutcome read(const ReadRequest& request,
                           MutableBytes packed_output) const = 0;
  virtual Status write(const WriteRequest& request) = 0;
};

class ISemanticBridge {
 public:
  virtual ~ISemanticBridge() = default;
  virtual Result<std::shared_ptr<const SemanticCatalog>> catalog() const = 0;
  virtual Status enqueue_read(const ReadRequest& request) = 0;
  virtual Status enqueue_write(const WriteRequest& request) = 0;
  virtual Result<std::optional<Snapshot>> poll_reply() = 0;
};

} // namespace neo
