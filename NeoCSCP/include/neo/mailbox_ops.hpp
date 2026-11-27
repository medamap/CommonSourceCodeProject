#pragma once

// Platform-independent NeoCSCP mailbox common operation layer (TEM-0127).
//
// Defines the shared mailbox command contract and core dispatcher for:
//   1. Menu command invocation (`menu.invoke`, `menu.query`) routed through
//      the exact same menu operation layer as the GUI menu.
//   2. Parameter get/set/list (`param.get`, `param.set`, `param.list`) for
//      VM config and common shell parameters, routed through the existing
//      config persistence path (`{machine}.ini`, etc.).
//   3. Media mount/eject/status/list (`media.mount`, `media.eject`,
//      `media.status`, `media.list`) with externally supplied file paths,
//      routed through the shared `neo::media` / `IMediaPort` operation layer.
//
// Platform-specific layers (Mac, Android, WASM, etc.) MUST only provide thin
// port adapters implementing `IMenuCommandPort`, `IParameterPort`, and
// `IMediaOpsPort` and forward their mailbox queue to `MailboxOpsDispatcher`.
// Zero platform-specific headers or assumptions belong in this layer.

#include "neo/media.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace neo::mailbox {

// Generic platform-independent mailbox message.
struct MailboxMessage {
  std::string topic;
  std::string payload;
};

// ---------------------------------------------------------------------------
// 1. Menu command port (same operation layer as GUI menu)
// ---------------------------------------------------------------------------

struct MenuInvokeResult {
  Status status;
  std::string command;
  std::int32_t command_id = 0;
  bool exists = false;
  bool checked = false;
  bool config_changed = false;
};

class IMenuCommandPort {
 public:
  virtual ~IMenuCommandPort() = default;

  // Invokes a menu command by string identifier (e.g. "ID_VM_DRIVE_TYPE2").
  virtual MenuInvokeResult invoke_by_name(const std::string& command) = 0;

  // Invokes a menu command by numeric resource identifier (e.g. 41073).
  virtual MenuInvokeResult invoke_by_id(std::int32_t command_id) = 0;

  // Queries whether a menu command exists and its current checked state.
  virtual MenuInvokeResult query_by_name(const std::string& command) const = 0;
  virtual MenuInvokeResult query_by_id(std::int32_t command_id) const = 0;
};

// ---------------------------------------------------------------------------
// 2. Parameter get/set port (VM config + common shell parameters)
// ---------------------------------------------------------------------------

enum class ParamValueType : std::uint8_t {
  Int = 0,
  Bool = 1,
  String = 2,
};

const char* to_string(ParamValueType type);

struct ParamDescriptor {
  std::string key;
  std::string scope;  // "vm_config" or "shell"
  ParamValueType type = ParamValueType::Int;
  bool writable = true;
  bool persisted = true;
  std::string description;
};

struct ParamReadResult {
  Status status;
  ParamDescriptor descriptor;
  std::string value;
  bool found = false;
};

struct ParamWriteResult {
  Status status;
  ParamDescriptor descriptor;
  std::string value;
  bool persisted = false;
  bool applied = false;
};

class IParameterPort {
 public:
  virtual ~IParameterPort() = default;

  // Lists all known parameters (both writable and read-only).
  virtual std::vector<ParamDescriptor> list_parameters() const = 0;

  // Reads a parameter value by canonical key.
  virtual ParamReadResult get_parameter(const std::string& key) const = 0;

  // Writes a parameter value by canonical key, optionally persisting to
  // `{machine}.ini` and applying to the live VM/shell.
  virtual ParamWriteResult set_parameter(const std::string& key,
                                         const std::string& raw_value,
                                         bool persist,
                                         bool apply) = 0;
};

// ---------------------------------------------------------------------------
// 3. Media operations port (wraps MediaManager + IMediaPort)
// ---------------------------------------------------------------------------

struct MediaSlotStatus {
  Status status;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::uint32_t bank = 0;
  bool occupied = false;
  bool vm_inserted = false;
  std::string path;
  std::string label;
  std::vector<std::string> recent;
};

struct MediaListResult {
  Status status;
  std::string machine_id;
  std::vector<MediaSlotStatus> slots;
};

class IMediaOpsPort {
 public:
  virtual ~IMediaOpsPort() = default;

  virtual MediaSlotStatus mount_media(media::MediaKind kind,
                                      std::uint32_t slot,
                                      const std::string& path,
                                      std::uint32_t bank) = 0;
  virtual MediaSlotStatus eject_media(media::MediaKind kind,
                                      std::uint32_t slot) = 0;
  virtual MediaSlotStatus query_media(media::MediaKind kind,
                                      std::uint32_t slot) const = 0;
  virtual MediaListResult list_media(
      std::optional<media::MediaKind> kind_filter) const = 0;
};

// ---------------------------------------------------------------------------
// Utility parsers & formatters (platform-independent)
// ---------------------------------------------------------------------------

std::optional<media::MediaKind> parse_media_kind_token(const std::string& raw);
const char* media_kind_canonical_id(media::MediaKind kind);

// ---------------------------------------------------------------------------
// MailboxOpsDispatcher: platform-independent core dispatcher
// ---------------------------------------------------------------------------

class MailboxOpsDispatcher {
 public:
  MailboxOpsDispatcher(IMenuCommandPort* menu_port,
                       IParameterPort* param_port,
                       IMediaOpsPort* media_port);

  void set_menu_port(IMenuCommandPort* menu_port) { menu_port_ = menu_port; }
  void set_parameter_port(IParameterPort* param_port) { param_port_ = param_port; }
  void set_media_port(IMediaOpsPort* media_port) { media_port_ = media_port; }

  // Returns true if `topic` belongs to menu.*, param.*, or media.* families.
  static bool is_supported_topic(const std::string& topic);
  static bool is_menu_topic(const std::string& topic);
  static bool is_param_topic(const std::string& topic);
  static bool is_media_topic(const std::string& topic);

  // Dispatches a single mailbox message and returns a structured JSON reply.
  MailboxMessage dispatch(const MailboxMessage& message,
                          std::uint64_t frame_index = 0);

  std::uint64_t handled_menu_commands() const { return handled_menu_; }
  std::uint64_t handled_param_commands() const { return handled_param_; }
  std::uint64_t handled_media_commands() const { return handled_media_; }

 private:
  MailboxMessage dispatch_menu(const std::string& topic,
                               const std::string& payload,
                               std::uint64_t frame_index);
  MailboxMessage dispatch_param(const std::string& topic,
                                const std::string& payload,
                                std::uint64_t frame_index);
  MailboxMessage dispatch_media(const std::string& topic,
                                const std::string& payload,
                                std::uint64_t frame_index);

  IMenuCommandPort* menu_port_ = nullptr;
  IParameterPort* param_port_ = nullptr;
  IMediaOpsPort* media_port_ = nullptr;
  std::uint64_t handled_menu_ = 0;
  std::uint64_t handled_param_ = 0;
  std::uint64_t handled_media_ = 0;
};

}  // namespace neo::mailbox
