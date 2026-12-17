#pragma once

// VM_TEMPLATE -> DEVICE semantic declaration aggregator of the Windows port
// (TEM-0420 slice 3: a direct port of
// `NeoCSCP/platform/mac/mac_vm_device_catalog.hpp`, namespace `neo::mac` ->
// `neo::win`, default machine platform `mac` -> `windows`).
//
// Walks `VM_TEMPLATE::first_device -> next_device` without modifying any
// protected core headers (src/*.h, src/vm/**). Each concrete DEVICE either:
//   1. Implements `neo::INeoSemanticDevice` directly (native Neo devices), OR
//   2. Is matched by a self-contained per-chip `ICoreDeviceDeclarator` module
//      that declares the chip's own memory regions and registers with meaning,
//      axes/stride, bitfields, endianness, scaling, and enumerations, OR
//   3. Is recorded transparently in `SemanticCatalog::unsupported_devices`.
//
// Exposes `neo::ISemanticProvider` so the Windows mailbox (`device.catalog`,
// `device.dump`, `observe.memory`) consumes live VM declarations cleanly
// with zero protected core edits. The per-chip logic is identical to the mac
// original; only the namespace and the platform key differ.

#include "neo/semantic.hpp"
#include "neo/semantic_decoder.hpp"
#include "neo/types.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class DEVICE;
class VM_TEMPLATE;

namespace neo::win {

// Self-contained per-chip declarator interface. Each chip type owns its own
// memory/register declaration schema and read/write accessors.
class ICoreDeviceDeclarator {
 public:
  virtual ~ICoreDeviceDeclarator() = default;
  virtual bool matches(DEVICE* device) const = 0;
  virtual std::string default_instance_prefix() const = 0;
  virtual Status declare(DEVICE* device,
                         const std::string& instance_key,
                         DeviceDescriptor* out_descriptor) const = 0;
  virtual ReadOutcome read(DEVICE* device,
                           const ReadRequest& request,
                           MutableBytes packed_output) const = 0;
  virtual Status write(DEVICE* device, const WriteRequest& request) const {
    (void)device;
    (void)request;
    return Status{Status::Unsupported, "declared device target is read-only"};
  }
};

// Aggregates all DEVICE semantic declarations from a live `VM_TEMPLATE*`.
class VmTemplateDeviceCatalog final : public ISemanticProvider {
 public:
  VmTemplateDeviceCatalog();
  ~VmTemplateDeviceCatalog() override = default;

  // Registers an additional per-chip declarator (evaluated before built-in
  // declarators so custom or machine-specific chips can plug in cleanly).
  void register_declarator(std::shared_ptr<const ICoreDeviceDeclarator> declarator);

  // Walks `vm->first_device -> next_device`, collecting every DEVICE's
  // declaration into this catalog snapshot.
  Status collect_from_vm(VM_TEMPLATE* vm,
                         const MachineKey& machine,
                         Generation generation);

  // Updates the catalog generation in lockstep with VM reset / state-load.
  void set_generation(Generation generation);
  Generation generation() const { return generation_; }
  const MachineKey& machine_key() const { return machine_key_; }

  std::shared_ptr<const SemanticCatalog> snapshot() const { return snapshot_; }
  const std::vector<std::string>& unsupported_devices() const {
    return unsupported_devices_;
  }

  // ISemanticProvider implementation.
  Status describe(ISemanticSink& sink) const override;
  ReadOutcome read(const ReadRequest& request,
                   MutableBytes packed_output) const override;
  Status write(const WriteRequest& request) override;

 private:
  struct BoundDevice {
    std::string instance_key;
    DEVICE* device = nullptr;
    const INeoSemanticDevice* native_device = nullptr;
    std::shared_ptr<const ICoreDeviceDeclarator> declarator;
    DeviceDescriptor descriptor;
  };

  void register_builtin_declarators();

  VM_TEMPLATE* vm_ = nullptr;
  std::vector<std::shared_ptr<const ICoreDeviceDeclarator>> declarators_;
  std::vector<BoundDevice> bound_devices_;
  std::unordered_map<std::string, std::size_t> index_by_key_;
  std::vector<std::string> unsupported_devices_;
// The default machine key follows the build's machine through CONFIG_NAME:
// the same derivation win_plan.py already emits (the machine -D flag from
// vc++2017/{machine}.vcxproj selects the CONFIG_NAME branch of the vm
// header, force-included into every neutral TU via the generated config
// prelude), and the same form the live path already uses (win_vm.cpp
// passes MachineKey{"windows", CONFIG_NAME, "default"} to
// collect_from_vm, mirroring mac_vm_x1.cpp). No new define, header, or
// CMake plumbing is needed: only neutral TUs include this header, so
// CONFIG_NAME is always defined here. The fallback keeps the header
// parseable outside the plan flow; it never survives collect_from_vm.
#ifdef CONFIG_NAME
  MachineKey machine_key_{"windows", CONFIG_NAME, "default"};
#else
  MachineKey machine_key_{"windows", "x1turbo", "default"};
#endif
  Generation generation_ = 1;
  std::shared_ptr<const SemanticCatalog> snapshot_;
};

} // namespace neo::win
