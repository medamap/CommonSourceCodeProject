#pragma once
// The media base: the common foundation of every media kind (floppy, hard
// disk, CD, cartridge, memory card, tape, laser disc, quick disk, bubble).
//
// The differences between the kinds are data (the catalog and the machine
// profile); the common part (mount, unmount, the recent items, the drag and
// drop intake, the bookkeeping of the slots) is written once, here.
#include "types.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace neo::media {

// The kinds of the instruction.  The ordinals are runtime only; the stable
// identity of a kind is its id in the catalog.
enum class MediaKind : std::uint8_t {
  Floppy = 0,
  HardDisk,
  CompactDisc,
  Cartridge,
  MemoryCard,
  Tape,
  LaserDisc,
  QuickDisk,
  Bubble,
};

// The families of the media interface of the VM side (the core).  Two kinds
// may share one family: a memory card is mounted through the cartridge family
// of the core, because the core has no separate memory card entry point.
enum class VmMediaFamily : std::uint8_t {
  Cart = 0,
  FloppyDisk,
  QuickDisk,
  HardDisk,
  Tape,
  CompactDisc,
  LaserDisc,
  BubbleCasette,
};

struct MediaTypeDescriptor {
  MediaKind kind = MediaKind::Floppy;
  std::string id;                 // stable id, for example "floppy"
  std::string label;              // the label of the user interface
  VmMediaFamily vm_family = VmMediaFamily::FloppyDisk;
  bool removable = true;          // the medium can be taken out again
  bool banked = false;            // the medium carries banks (d88, b77)
  bool read_only = false;         // the medium itself cannot be written
  std::vector<std::string> extensions;  // lower case, with the leading dot
};

// The binding to the media interface of the VM side.  The names are the
// entry points of the core (src/emu.h).  They are data, so a change of the
// core interface is a change of the table and not of the common code.
struct VmMediaBinding {
  MediaKind kind = MediaKind::Floppy;
  VmMediaFamily family = VmMediaFamily::FloppyDisk;
  std::string open_call;          // the entry point that mounts the media
  std::string close_call;         // the entry point that unmounts it
  std::string inserted_call;      // the query that reports the insertion
};

class MediaCatalog {
 public:
  // The catalog is the data of the media base; it is created once and then
  // only read.
  static Result<std::shared_ptr<const MediaCatalog>> create();

  bool has_kind(MediaKind) const;
  // The descriptor of an unknown kind is the descriptor of the floppy with an
  // empty id: the catalog never fails a lookup with an exception.
  const MediaTypeDescriptor& descriptor(MediaKind) const;
  const VmMediaBinding& binding(MediaKind) const;
  std::vector<MediaKind> kinds() const;

  // The kinds whose file set accepts the extension of the path.  A path
  // without an extension accepts nothing.
  std::vector<MediaKind> kinds_for_path(const std::string& path) const;
  bool accepts_path(MediaKind, const std::string& path) const;

 private:
  MediaCatalog() = default;
  std::vector<MediaTypeDescriptor> descriptors_;
  std::vector<VmMediaBinding> bindings_;
};

// The machine profile: how many slots of every kind the machine has and, for
// the kinds whose file set depends on the machine (the tape), the accepted
// extensions.  The authoritative numbers come from the generated config of the
// machine (the config ticket); the base only consumes them.
struct MediaSlotCount {
  MediaKind kind = MediaKind::Floppy;
  std::uint32_t count = 0;
};
struct MediaKindExtensions {
  MediaKind kind = MediaKind::Floppy;
  std::vector<std::string> extensions;
};
struct MediaMachineProfile {
  std::string machine_id;
  std::vector<MediaSlotCount> slots;
  std::vector<MediaKindExtensions> extension_overrides;

  std::uint32_t slot_count(MediaKind) const;
  // The extensions of the kind: the override of the profile when it has one,
  // the set of the catalog otherwise.
  std::vector<std::string> extensions_for(MediaKind,
                                          const MediaTypeDescriptor& descriptor) const;
};

// The state of one slot of one kind.
struct MediaSlotState {
  MediaKind kind = MediaKind::Floppy;
  std::uint32_t slot = 0;
  bool occupied = false;
  std::string path;               // the path of the mounted medium
  std::string label;              // the name of the medium for the user interface
  std::uint32_t bank = 0;         // the bank of a banked medium
};

// The connection point to the media interface of the VM side.  The core is
// not touched by this port: the adapter that calls the core lives on the
// side of the core and implements this interface.
class IMediaPort {
 public:
  virtual ~IMediaPort() = default;
  // The bank is the bank of the medium (the d88 of the core has banks); it
  // is 0 for the kinds that have no bank.
  virtual Status insert(MediaKind, std::uint32_t slot, const std::string& path,
                        std::uint32_t bank) = 0;
  virtual Status eject(MediaKind, std::uint32_t slot) = 0;
  virtual Result<MediaSlotState> query(MediaKind, std::uint32_t slot) const = 0;
};

// The common part of the media handling.
class MediaManager {
 public:
  static constexpr std::size_t kMaxRecentItems = 8;

  MediaManager(std::shared_ptr<const MediaCatalog> catalog, MediaMachineProfile profile);

  // Mounts the medium of the path into the slot.  The slot is checked
  // against the profile, the path against the file set of the kind, and the
  // VM side is asked last: a refused medium leaves the slot untouched.
  // The bank is the bank of the medium; it is 0 for the kinds that have no
  // bank, and the VM side is told which bank it is.
  Status open(MediaKind, std::uint32_t slot, const std::string& path, IMediaPort&,
              std::uint32_t bank = 0);
  // Unmounts the medium of the slot.
  Status close(MediaKind, std::uint32_t slot, IMediaPort&);
  Result<MediaSlotState> state(MediaKind, std::uint32_t slot) const;

  // The first slot of the kind that holds no medium.
  std::optional<std::uint32_t> first_free_slot(MediaKind) const;

  // The recent items of the slot, the most recently used one first.
  std::vector<std::string> recent_items(MediaKind, std::uint32_t slot) const;
  // The recent items of the kind over all of its slots.
  std::vector<std::string> recent_items(MediaKind) const;

  // The intake of the drag and drop: every path is routed to the kind of its
  // extension and to the first free slot of that kind.
  struct DropOutcome {
    std::string path;
    std::optional<MediaKind> kind;
    std::optional<std::uint32_t> slot;
    Status status;
  };
  std::vector<DropOutcome> accept_drop(const std::vector<std::string>& paths, IMediaPort&);

  const MediaMachineProfile& profile() const { return profile_; }
  const std::shared_ptr<const MediaCatalog>& catalog() const { return catalog_; }

 private:
  using SlotKey = std::pair<MediaKind, std::uint32_t>;
  Status check_slot(MediaKind, std::uint32_t) const;
  void remember(MediaKind, std::uint32_t slot, const std::string& path);

  std::shared_ptr<const MediaCatalog> catalog_;
  MediaMachineProfile profile_;
  std::map<SlotKey, MediaSlotState> slots_;
  std::map<SlotKey, std::vector<std::string>> recent_;
  std::map<MediaKind, std::vector<std::string>> recent_kind_;
};

// The helpers of the paths, shared by the manager and by the user interface.
std::string media_extension_of(const std::string& path);
std::string media_file_name_of(const std::string& path);

} // namespace neo::media
