#include "../../include/neo/media.hpp"

#include <algorithm>
#include <cctype>

namespace neo::media {
namespace {

// The file sets are the ones of the reference user interface of the core
// (src/win32/winmain.cpp: the open dialogs and open_any_file).  They are
// data: the common code never asks for a kind by name.
constexpr const char* kFloppyExtensions[] = {
  ".d88", ".d8e", ".d77", ".1dd", ".td0", ".imd", ".dsk", ".nfd", ".fdi",
  ".hdm", ".hd5", ".hd4", ".hdb", ".dd9", ".dd6", ".tfd", ".xdf", ".2d",
  ".sf7", ".img", ".ima", ".vfd"};
// The cartridge of the core is opened by open_cart; the drop of the core
// routes the .bin and the .hex of the cartridge too, so they belong here.
constexpr const char* kCartridgeExtensions[] = {
  ".rom", ".bin", ".hex", ".sc", ".sg", ".gg", ".col", ".sms", ".60", ".pce"};
// The memory card of the core is the binary file (load_binary); it is
// mounted through the cartridge family of the core, but the .ram is its own.
constexpr const char* kMemoryCardExtensions[] = {".ram", ".bin", ".hex"};
constexpr const char* kQuickDiskExtensions[] = {".mzt", ".mzf", ".q20", ".qdf"};
// The .dat is the extension of the hard disk dialog of the core; the tape
// dialog of one machine family uses it too, and the profile of such a
// machine overrides the file set of the tape.
constexpr const char* kHardDiskExtensions[] = {".thd", ".nhd", ".hdi", ".hdd", ".dat"};
// The tape file set depends on the machine (the open dialog of the core has
// one list per machine family), so the profile of the machine may override
// it.  The list here is the union of the lists of the core: the drop of the
// core (open_any_file) and the dialogs of the core.  The .dat and the .bin
// are in the dialogs of some machine families (and the .bin and the .dat are
// in the dialogs of the hard disk and of the cartridge too), so the kinds of
// the base accept them as well.
constexpr const char* kTapeExtensions[] = {
  ".wav", ".cas", ".p6", ".p6t", ".cmt", ".n80", ".t88", ".mzt", ".mzf",
  ".m12", ".mti", ".mtw", ".tap", ".t77", ".gz", ".dat", ".bin"};
constexpr const char* kCompactDiscExtensions[] = {".ccd", ".cue"};
constexpr const char* kLaserDiscExtensions[] = {".avi", ".mpg", ".mpeg", ".mp4", ".wmv", ".ogv"};
constexpr const char* kBubbleExtensions[] = {".b77", ".bbl"};

template <std::size_t N>
std::vector<std::string> list_of(const char* const (&items)[N]) {
  std::vector<std::string> out;
  out.reserve(N);
  for (const char* item : items) out.emplace_back(item);
  return out;
}

std::string to_lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

} // namespace

std::string media_extension_of(const std::string& path) {
  const auto slash = path.find_last_of("/\\");
  const auto name = slash == std::string::npos ? path : path.substr(slash + 1);
  const auto dot = name.find_last_of('.');
  if (dot == std::string::npos || dot + 1 == name.size()) return std::string();
  return to_lower(name.substr(dot));
}

std::string media_file_name_of(const std::string& path) {
  const auto slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

MediaSeries media_series_for_machine(const std::string& machine_id) {
  // The X1 family of the core (src/vm/x1/x1.h): the CONFIG_NAME values of
  // the four X1 machines.  Every other machine id is the generic series.
  static constexpr const char* kX1FamilyIds[] = {"x1", "x1twin", "x1turbo",
                                                 "x1turboz"};
  const std::string id = to_lower(machine_id);
  for (const char* x1_id : kX1FamilyIds)
    if (id == x1_id) return MediaSeries::X1Family;
  return MediaSeries::Generic;
}

MediaLampTone media_lamp_tone(MediaSeries series, bool inserted,
                              FloppyMediumClass medium_class, bool accessed) {
  if (!inserted) return MediaLampTone::Unmounted;
  if (series == MediaSeries::X1Family &&
      medium_class == FloppyMediumClass::High) {
    return accessed ? MediaLampTone::AccessHigh : MediaLampTone::IdleHigh;
  }
  return accessed ? MediaLampTone::AccessLow : MediaLampTone::IdleLow;
}

Result<std::shared_ptr<const MediaCatalog>> MediaCatalog::create() {
  std::shared_ptr<MediaCatalog> catalog(new MediaCatalog());

  // The order of the table is the priority of the routing, and it is the
  // order of the branches of the drop handler of the core (open_any_file of
  // src/win32/winmain.cpp: the cartridge, the floppy disk, the hard disk,
  // the tape, the compact disc, the laser disc, the binary file, the bubble
  // casette).  A path that is accepted by two kinds (the .mzt and the .mzf
  // of the tape and of the quick disk) is routed to the kind that comes
  // first, unless the machine has no slot of that kind.  The quick disk is
  // last: the drop of the core does not route it at all, so it is only
  // reached when the machine has no tape slot.
  catalog->descriptors_ = {
    {MediaKind::Cartridge, "cartridge", "Cartridge", VmMediaFamily::Cart, true, false, false,
     list_of(kCartridgeExtensions)},
    {MediaKind::Floppy, "floppy", "Floppy Disk", VmMediaFamily::FloppyDisk, true, true, false,
     list_of(kFloppyExtensions)},
    {MediaKind::HardDisk, "hard_disk", "Hard Disk", VmMediaFamily::HardDisk, false, false, true,
     list_of(kHardDiskExtensions)},
    {MediaKind::Tape, "tape", "Tape", VmMediaFamily::Tape, true, false, false,
     list_of(kTapeExtensions)},
    {MediaKind::CompactDisc, "compact_disc", "Compact Disc", VmMediaFamily::CompactDisc, true, false,
     true, list_of(kCompactDiscExtensions)},
    {MediaKind::LaserDisc, "laser_disc", "Laser Disc", VmMediaFamily::LaserDisc, true, false, true,
     list_of(kLaserDiscExtensions)},
    {MediaKind::MemoryCard, "memory_card", "Memory Card", VmMediaFamily::Cart, true, false, false,
     list_of(kMemoryCardExtensions)},
    {MediaKind::Bubble, "bubble", "Bubble Casette", VmMediaFamily::BubbleCasette, true, true, false,
     list_of(kBubbleExtensions)},
    {MediaKind::QuickDisk, "quick_disk", "Quick Disk", VmMediaFamily::QuickDisk, true, false, false,
     list_of(kQuickDiskExtensions)},
  };

  // The binding to the media interface of the VM side.  The names are the
  // entry points of the core (src/emu.h); the tape of the core is mounted by
  // play_tape (the core has no open_tape).
  catalog->bindings_ = {
    {MediaKind::Cartridge, VmMediaFamily::Cart, "open_cart", "close_cart", "is_cart_inserted"},
    {MediaKind::Floppy, VmMediaFamily::FloppyDisk, "open_floppy_disk", "close_floppy_disk",
     "is_floppy_disk_inserted"},
    {MediaKind::HardDisk, VmMediaFamily::HardDisk, "open_hard_disk", "close_hard_disk",
     "is_hard_disk_inserted"},
    {MediaKind::Tape, VmMediaFamily::Tape, "play_tape", "close_tape", "is_tape_inserted"},
    {MediaKind::CompactDisc, VmMediaFamily::CompactDisc, "open_compact_disc",
     "close_compact_disc", "is_compact_disc_inserted"},
    {MediaKind::LaserDisc, VmMediaFamily::LaserDisc, "open_laser_disc", "close_laser_disc",
     "is_laser_disc_inserted"},
    {MediaKind::MemoryCard, VmMediaFamily::Cart, "open_cart", "close_cart", "is_cart_inserted"},
    {MediaKind::Bubble, VmMediaFamily::BubbleCasette, "open_bubble_casette",
     "close_bubble_casette", "is_bubble_casette_inserted"},
    {MediaKind::QuickDisk, VmMediaFamily::QuickDisk, "open_quick_disk", "close_quick_disk",
     "is_quick_disk_inserted"},
  };

  // The two tables are parallel: the binding of a kind is the binding of the
  // kind at the same place.
  for (std::size_t i = 0; i < catalog->descriptors_.size(); ++i)
    if (catalog->descriptors_[i].kind != catalog->bindings_[i].kind)
      return {Status{Status::InvalidArgument, "the media catalog is inconsistent"}, std::nullopt};

  if (catalog->descriptors_.size() != catalog->bindings_.size())
    return {Status{Status::InvalidArgument, "the media catalog is incomplete"}, std::nullopt};
  return {Status{}, std::shared_ptr<const MediaCatalog>(catalog)};
}

bool MediaCatalog::has_kind(MediaKind kind) const {
  for (const auto& descriptor : descriptors_)
    if (descriptor.kind == kind) return true;
  return false;
}

const MediaTypeDescriptor& MediaCatalog::descriptor(MediaKind kind) const {
  for (const auto& descriptor : descriptors_)
    if (descriptor.kind == kind) return descriptor;
  static const MediaTypeDescriptor unknown{MediaKind::Floppy, "", "", VmMediaFamily::Cart, false,
                                          false, false, {}};
  return unknown;
}

const VmMediaBinding& MediaCatalog::binding(MediaKind kind) const {
  for (const auto& binding : bindings_)
    if (binding.kind == kind) return binding;
  static const VmMediaBinding unknown{MediaKind::Floppy, VmMediaFamily::Cart, "", "", ""};
  return unknown;
}

std::vector<MediaKind> MediaCatalog::kinds() const {
  std::vector<MediaKind> out;
  out.reserve(descriptors_.size());
  for (const auto& descriptor : descriptors_) out.push_back(descriptor.kind);
  return out;
}

std::vector<MediaKind> MediaCatalog::kinds_for_path(const std::string& path) const {
  std::vector<MediaKind> out;
  const auto extension = media_extension_of(path);
  if (extension.empty()) return out;
  for (const auto& descriptor : descriptors_) {
    for (const auto& candidate : descriptor.extensions) {
      if (candidate == extension) {
        out.push_back(descriptor.kind);
        break;
      }
    }
  }
  return out;
}

bool MediaCatalog::accepts_path(MediaKind kind, const std::string& path) const {
  const auto extension = media_extension_of(path);
  if (extension.empty()) return false;
  const auto& descriptor = this->descriptor(kind);
  for (const auto& candidate : descriptor.extensions)
    if (candidate == extension) return true;
  return false;
}

} // namespace neo::media
