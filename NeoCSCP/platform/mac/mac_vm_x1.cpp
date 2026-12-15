#include "mac_vm_x1.hpp"

#include "mac_joystick.hpp"
#include "mac_key_aggregate.hpp"
#include "mac_media.hpp"

#include "mac_autokey_text.hpp"
#include "mac_core_bridge.hpp"
#include "mac_vm_device_catalog.hpp"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Woverloaded-virtual"
#include "vm/device.h"
#ifdef USE_DEBUGGER
#include "vm/debugger.h"
#endif
#include "vm/disk.h"
#include "vm/i8255.h"
#include "fileio.h"
#include "fifo.h"
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
#include "vm/ay_3_891x.h"
#endif
#if defined(NEO_MACHINE_DEVICE_HD46505)
#include "vm/hd46505.h"
#endif
#if defined(NEO_MACHINE_DEVICE_MB8877)
#include "vm/mb8877_compat.h"
#endif
#if defined(NEO_MACHINE_DEVICE_Z80SIO)
#include "vm/z80sio.h"
#endif
#pragma clang diagnostic pop

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <limits>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace neo::mac {
namespace {

// The name of the environment variable that holds the home directory of the
// core. The core builds the path of the ROM files of the machine from it.
constexpr const char* kRomHomeVariable = "NEO_CSCP_X1_ROM_HOME";
constexpr const char* kConfigPathVariable = "NEO_CSCP_X1_CONFIG_PATH";

[[maybe_unused]] bool parse_indexed_field(const std::string& field, const char* prefix,
                                           int count, int* out_index) {  const std::size_t prefix_len = std::strlen(prefix);
  if (field.size() <= prefix_len || field.compare(0, prefix_len, prefix) != 0) {
    return false;
  }
  int index = 0;
  for (std::size_t i = prefix_len; i < field.size(); ++i) {
    if (std::isdigit(static_cast<unsigned char>(field[i])) == 0) return false;
    index = index * 10 + (field[i] - '0');
    if (index >= count) return false;
  }
  if (index < 0 || index >= count) return false;
  *out_index = index;
  return true;
}

// TEM-0291: parses the field name of the assignment of the buttons of a pad
// of the machine: "joy_buttons_{pad}_{button}" (the pad is 0..7 and the
// button is 0..15, the shape of `config.joy_buttons`, src/config.h:236).
[[maybe_unused]] bool parse_joy_buttons_field(const std::string& field, int* out_pad,
                                               int* out_button) {
  static const char kPrefix[] = "joy_buttons_";
  const std::size_t prefix_len = sizeof(kPrefix) - 1;
  if (field.size() <= prefix_len || field.compare(0, prefix_len, kPrefix) != 0) {
    return false;
  }
  const std::size_t separator = field.find('_', prefix_len);
  if (separator == std::string::npos) return false;
  const std::string pad_text = field.substr(prefix_len, separator - prefix_len);
  const std::string button_text = field.substr(separator + 1);
  if (pad_text.empty() || button_text.empty()) return false;
  int pad = 0;
  int button = 0;
  for (const char digit : pad_text) {
    if (std::isdigit(static_cast<unsigned char>(digit)) == 0) return false;
    pad = pad * 10 + (digit - '0');
    if (pad >= 8) return false;
  }
  for (const char digit : button_text) {
    if (std::isdigit(static_cast<unsigned char>(digit)) == 0) return false;
    button = button * 10 + (digit - '0');
    if (button >= 16) return false;
  }
  if (out_pad != nullptr) *out_pad = pad;
  if (out_button != nullptr) *out_button = button;
  return true;
}

// Core EMU::save_state header version (src/emu.cpp:3078) and end sentinel.
#ifdef USE_STATE
constexpr std::uint32_t kCoreStateVersion = 3u;
constexpr std::int32_t kCoreStateEndSentinel = -1;
#endif

Status invalid(const char* detail) { return Status{Status::InvalidArgument, detail}; }

#ifdef USE_STATE
Status validate_core_state_envelope(const std::string& file_path) {
  FILEIO fio;
  if (!fio.Fopen(file_path.c_str(), FILEIO_READ_BINARY)) {
    return Status{Status::Unavailable, "failed to open state file for validation"};
  }
  const long length = fio.FileLength();
  if (length < 8) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "state file is shorter than 8 bytes"};
  }
  const std::uint32_t version = fio.FgetUint32();
  if (version != kCoreStateVersion) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "state file version mismatch"};
  }
  if (fio.Fseek(-4, FILEIO_SEEK_END) != 0) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "failed to seek state file trailer"};
  }
  const std::int32_t sentinel = fio.FgetInt32_LE();
  fio.Fclose();
  if (sentinel != kCoreStateEndSentinel) {
    return Status{Status::InvalidArgument, "state file end-of-state sentinel mismatch"};
  }
  return Status{};
}
#endif

// Validates that `path` exists as a non-empty regular file and fits in `_MAX_PATH`.
Status validate_media_file_path(const std::string& path, std::uint64_t* out_size) {
  if (path.empty()) {
    return invalid("media file path is empty");
  }
  if (path.size() >= static_cast<std::size_t>(_MAX_PATH)) {
    return invalid("media file path exceeds core _MAX_PATH limit");
  }
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) {
    return Status{Status::Unavailable, "media file does not exist: " + path};
  }
  if (!S_ISREG(st.st_mode)) {
    return Status{Status::InvalidArgument, "media path is not a regular file: " + path};
  }
  if (st.st_size <= 0) {
    return Status{Status::UnsupportedFormat, "media file is empty: " + path};
  }
  if (out_size != nullptr) {
    *out_size = static_cast<std::uint64_t>(st.st_size);
  }
  return Status{};
}

#ifdef USE_FLOPPY_DISK
bool is_d88_family_extension(const std::string& ext) {
  return ext == ".d88" || ext == ".d8e" || ext == ".d77" || ext == ".1dd";
}

// Validates D88-family container headers (including 2D, 2DD, 2HD, 144 and
// multi-bank D88 images) before handing the file to core EMU::open_floppy_disk,
// preventing out-of-range bank reads or oversized-bank overflows in DISK::open.
Status validate_d88_container(const std::string& path,
                              std::uint64_t file_size,
                              std::uint32_t bank) {
  constexpr std::uint64_t kD88HeaderMinBytes = 0x2b0u;
  constexpr std::uint64_t kD88MaxBankBytes = 0x380000u;  // DISK_BUFFER_SIZE (3.5 MB)
  if (file_size < kD88HeaderMinBytes) {
    return Status{Status::UnsupportedFormat, "D88 image is shorter than 0x2b0 header"};
  }
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return Status{Status::Unavailable, "failed to open D88 image for validation: " + path};
  }

  std::uint64_t offset = 0;
  std::uint32_t bank_count = 0;
  while (offset + kD88HeaderMinBytes <= file_size && bank_count < 64u) {
    if (std::fseek(fp, static_cast<long>(offset + 0x1cu), SEEK_SET) != 0) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat, "failed to seek D88 bank size header"};
    }
    unsigned char size_bytes[4] = {0, 0, 0, 0};
    if (std::fread(size_bytes, 1, 4, fp) != 4) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat, "truncated D88 bank size header"};
    }
    const std::uint32_t bank_size =
        static_cast<std::uint32_t>(size_bytes[0]) |
        (static_cast<std::uint32_t>(size_bytes[1]) << 8) |
        (static_cast<std::uint32_t>(size_bytes[2]) << 16) |
        (static_cast<std::uint32_t>(size_bytes[3]) << 24);
    if (bank_size < kD88HeaderMinBytes || bank_size > kD88MaxBankBytes ||
        offset + static_cast<std::uint64_t>(bank_size) > file_size) {
      std::fclose(fp);
      return Status{Status::UnsupportedFormat,
                    "invalid D88 bank size in container header"};
    }
    offset += static_cast<std::uint64_t>(bank_size);
    ++bank_count;
  }
  std::fclose(fp);

  if (bank_count == 0u) {
    return Status{Status::UnsupportedFormat, "D88 image contains no valid banks"};
  }
  if (bank >= bank_count) {
    return Status{Status::InvalidArgument,
                  "requested D88 bank index exceeds available banks"};
  }
  return Status{};
}
#endif

// Concrete IMediaPort wired directly to core EMU media entry points according
// to neo::media::MediaCatalog bindings (TEM-0126).
class MacX1MediaPort final : public media::IMediaPort,
                             public IMacBlankMediaPort,
                             public IMacTapeTransportPort {
 public:
  explicit MacX1MediaPort(EMU* emu) : emu_(emu) {}

  // TEM-0252: the transport of the tape deck reaches the core through the
  // same API the original uses (EMU::push_play and its siblings).
  Status push_tape_transport(MacTapeTransport transport,
                              std::uint32_t slot) override {
#ifdef USE_TAPE
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core X1 VM is not built"};
    }
    if (slot >= static_cast<std::uint32_t>(USE_TAPE)) {
      return invalid("tape slot out of range");
    }
    const int drv = static_cast<int>(slot);
    switch (transport) {
      case MacTapeTransport::Play: emu_->push_play(drv); break;
      case MacTapeTransport::Stop: emu_->push_stop(drv); break;
      case MacTapeTransport::FastForward: emu_->push_fast_forward(drv); break;
      case MacTapeTransport::FastRewind: emu_->push_fast_rewind(drv); break;
      case MacTapeTransport::ApssForward: emu_->push_apss_forward(drv); break;
      case MacTapeTransport::ApssRewind: emu_->push_apss_rewind(drv); break;
    }
    return Status{};
#else
    (void)transport;
    (void)slot;
    return Status{Status::Unsupported, "the core VM was built without USE_TAPE"};
#endif
  }

  bool tape_playing(std::uint32_t slot) const override {
#ifdef USE_TAPE
    if (emu_ == nullptr || slot >= static_cast<std::uint32_t>(USE_TAPE)) {
      return false;
    }
    return emu_->is_tape_playing(static_cast<int>(slot));
#else
    (void)slot;
    return false;
#endif
  }

  int tape_position(std::uint32_t slot) const override {
#ifdef USE_TAPE
    if (emu_ == nullptr || slot >= static_cast<std::uint32_t>(USE_TAPE)) {
      return 0;
    }
    return emu_->get_tape_position(static_cast<int>(slot));
#else
    (void)slot;
    return 0;
#endif
  }

  Status create_blank_floppy(const std::string& path,
                             std::uint8_t d88_type,
                             bool overwrite_confirmed) override {
#ifdef USE_FLOPPY_DISK
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core X1 VM is not built"};
    }
    if (d88_type != 0x00u && d88_type != 0x10u && d88_type != 0x20u) {
      return invalid("unknown D88 floppy type");
    }
    struct stat existing {};
    if (::stat(path.c_str(), &existing) == 0 && !overwrite_confirmed) {
      return Status{Status::InvalidArgument,
                    "blank disk target exists and overwrite was not confirmed"};
    }
    if (!emu_->create_blank_floppy_disk(path.c_str(), d88_type)) {
      return Status{Status::Unavailable, "core failed to create blank floppy image"};
    }
    std::uint64_t file_size = 0;
    const Status path_ok = validate_media_file_path(path, &file_size);
    if (!path_ok.ok()) return path_ok;
    return validate_d88_container(path, file_size, 0u);
#else
    (void)path;
    (void)d88_type;
    (void)overwrite_confirmed;
    return Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"};
#endif
  }

  Status create_blank_hard_disk(const std::string& path,
                                const MacBlankHardDiskGeometry& geometry,
                                bool overwrite_confirmed) override {
#ifdef USE_HARD_DISK
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core X1 VM is not built"};
    }
    // Bound the public seam to the three reference formats. The legacy
    // writer multiplies signed ints and cannot safely accept arbitrary CHS.
    if (geometry.cylinders != 615 ||
        !((geometry.sector_size == 256 && geometry.sectors == 33 &&
           (geometry.surfaces == 4 || geometry.surfaces == 8)) ||
          (geometry.sector_size == 1024 && geometry.sectors == 8 &&
           geometry.surfaces == 4))) {
      return invalid("invalid blank hard disk geometry");
    }
    const std::string ext = media::media_extension_of(path);
    if (ext != ".hdi") {
      return {Status::UnsupportedFormat, "blank hard disk requires .hdi"};
    }
    struct stat existing {};
    if (::lstat(path.c_str(), &existing) == 0) {
      if (!S_ISREG(existing.st_mode) || !overwrite_confirmed) {
        return Status{Status::InvalidArgument,
                      "blank disk target is not a regular file or overwrite was not confirmed"};
      }
      // Flush/close any mounted copy before the writer truncates the image.
      for (int drv = 0; drv < USE_HARD_DISK; ++drv) {
        if (emu_->is_hard_disk_inserted(drv) &&
            path == config.last_hard_disk_path[drv]) {
          emu_->close_hard_disk(drv);
        }
      }
    }
    if (!emu_->create_blank_hard_disk(path.c_str(), geometry.sector_size,
                                      geometry.sectors, geometry.surfaces,
                                      geometry.cylinders)) {
      return Status{Status::Unavailable, "core failed to create blank hard disk image"};
    }
    std::uint64_t file_size = 0;
    const Status valid = validate_media_file_path(path, &file_size);
    if (!valid.ok()) return valid;
    const std::uint64_t expected_size =
        static_cast<std::uint64_t>(geometry.sector_size) * geometry.sectors *
        geometry.surfaces * geometry.cylinders + 4096u;
    if (file_size != expected_size) {
      return {Status::Unavailable, "core produced an incomplete hard disk image"};
    }
    return {};
#else
    (void)path;
    (void)geometry;
    (void)overwrite_confirmed;
    return Status{Status::Unsupported, "the core VM was built without USE_HARD_DISK"};
#endif
  }

  Status insert(media::MediaKind kind, std::uint32_t slot,
                const std::string& path, std::uint32_t bank) override {
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core X1 VM is not built"};
    }
    std::uint64_t file_size = 0;
    const Status path_ok = validate_media_file_path(path, &file_size);
    if (!path_ok.ok()) return path_ok;

    const int drv = static_cast<int>(slot);
    switch (kind) {
      case media::MediaKind::Floppy: {
#ifdef USE_FLOPPY_DISK
        if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
          return invalid("floppy drive slot out of range");
        }
        const std::string ext = media::media_extension_of(path);
        if (is_d88_family_extension(ext)) {
          const Status d88_ok = validate_d88_container(path, file_size, bank);
          if (!d88_ok.ok()) return d88_ok;
        }
        const bool was_inserted = emu_->is_floppy_disk_inserted(drv);
        emu_->open_floppy_disk(drv, path.c_str(), static_cast<int>(bank));
        if (!was_inserted && !emu_->is_floppy_disk_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_floppy_disk refused the floppy image"};
        }
        record_mounted(kind, slot, path, bank);
        return Status{};
#else
        (void)drv;
        (void)bank;
        return Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"};
#endif
      }
      case media::MediaKind::HardDisk: {
#ifdef USE_HARD_DISK
        if (slot >= static_cast<std::uint32_t>(USE_HARD_DISK)) {
          return invalid("hard disk slot out of range");
        }
        const bool was_inserted = emu_->is_hard_disk_inserted(drv);
        // EMU::open_hard_disk defers replacement by half a second. Clear its
        // media status first so this synchronous port mounts the new image now.
        if (was_inserted) emu_->close_hard_disk(drv);
        emu_->open_hard_disk(drv, path.c_str());
        if (!emu_->is_hard_disk_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_hard_disk refused the hard disk image"};
        }
        // Match the reference HD dialog's directory and recent-file updates.
        const std::size_t slash = path.find_last_of("/\\");
        if (slash != std::string::npos) {
          const std::string parent = path.substr(0, slash == 0 ? 1 : slash);
          std::snprintf(config.initial_hard_disk_dir, _MAX_PATH, "%s", parent.c_str());
        }
        int recent = 0;
        while (recent + 1 < MAX_HISTORY && path != config.recent_hard_disk_path[drv][recent]) {
          ++recent;
        }
        for (int i = recent; i > 0; --i) {
          std::memmove(config.recent_hard_disk_path[drv][i],
                       config.recent_hard_disk_path[drv][i - 1], _MAX_PATH);
        }
        std::snprintf(config.recent_hard_disk_path[drv][0], _MAX_PATH, "%s", path.c_str());
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_HARD_DISK"};
#endif
      }
      case media::MediaKind::Tape: {
#ifdef USE_TAPE
        if (slot >= static_cast<std::uint32_t>(USE_TAPE)) {
          return invalid("tape slot out of range");
        }
        const bool was_inserted = emu_->is_tape_inserted(drv);
        emu_->play_tape(drv, path.c_str());
        if (!was_inserted && !emu_->is_tape_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::play_tape refused the tape image"};
        }
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_TAPE"};
#endif
      }
      case media::MediaKind::Cartridge:
      case media::MediaKind::MemoryCard: {
#ifdef USE_CART
        if (slot >= static_cast<std::uint32_t>(USE_CART)) {
          return invalid("cartridge slot out of range");
        }
        emu_->open_cart(drv, path.c_str());
        if (!emu_->is_cart_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_cart refused the cartridge image"};
        }
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_CART"};
#endif
      }
      case media::MediaKind::QuickDisk: {
#ifdef USE_QUICK_DISK
        if (slot >= static_cast<std::uint32_t>(USE_QUICK_DISK)) {
          return invalid("quick disk slot out of range");
        }
        const bool was_inserted = emu_->is_quick_disk_inserted(drv);
        emu_->open_quick_disk(drv, path.c_str());
        if (!was_inserted && !emu_->is_quick_disk_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_quick_disk refused the quick disk image"};
        }
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_QUICK_DISK"};
#endif
      }
      case media::MediaKind::CompactDisc: {
#ifdef USE_COMPACT_DISC
        if (slot >= static_cast<std::uint32_t>(USE_COMPACT_DISC)) {
          return invalid("compact disc slot out of range");
        }
        const bool was_inserted = emu_->is_compact_disc_inserted(drv);
        emu_->open_compact_disc(drv, path.c_str());
        if (!was_inserted && !emu_->is_compact_disc_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_compact_disc refused the compact disc image"};
        }
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_COMPACT_DISC"};
#endif
      }
      case media::MediaKind::LaserDisc: {
#ifdef USE_LASER_DISC
        if (slot >= static_cast<std::uint32_t>(USE_LASER_DISC)) {
          return invalid("laser disc slot out of range");
        }
        const bool was_inserted = emu_->is_laser_disc_inserted(drv);
        emu_->open_laser_disc(drv, path.c_str());
        if (!was_inserted && !emu_->is_laser_disc_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_laser_disc refused the laser disc image"};
        }
        record_mounted(kind, slot, path, 0u);
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_LASER_DISC"};
#endif
      }
      case media::MediaKind::Bubble: {
#ifdef USE_BUBBLE
        if (slot >= static_cast<std::uint32_t>(USE_BUBBLE)) {
          return invalid("bubble casette slot out of range");
        }
        const bool was_inserted = emu_->is_bubble_casette_inserted(drv);
        emu_->open_bubble_casette(drv, path.c_str(), static_cast<int>(bank));
        if (!was_inserted && !emu_->is_bubble_casette_inserted(drv)) {
          return Status{Status::UnsupportedFormat,
                        "core EMU::open_bubble_casette refused the bubble image"};
        }
        record_mounted(kind, slot, path, bank);
        return Status{};
#else
        (void)drv;
        (void)bank;
        return Status{Status::Unsupported, "the core VM was built without USE_BUBBLE"};
#endif
      }
    }
    return Status{Status::Unsupported, "unknown media kind"};
  }

  Status eject(media::MediaKind kind, std::uint32_t slot) override {
    if (emu_ == nullptr) {
      return Status{Status::Unavailable, "the core X1 VM is not built"};
    }
    const int drv = static_cast<int>(slot);
    switch (kind) {
      case media::MediaKind::Floppy: {
#ifdef USE_FLOPPY_DISK
        if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
          return invalid("floppy drive slot out of range");
        }
        emu_->close_floppy_disk(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"};
#endif
      }
      case media::MediaKind::HardDisk: {
#ifdef USE_HARD_DISK
        if (slot >= static_cast<std::uint32_t>(USE_HARD_DISK)) {
          return invalid("hard disk slot out of range");
        }
        emu_->close_hard_disk(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_HARD_DISK"};
#endif
      }
      case media::MediaKind::Tape: {
#ifdef USE_TAPE
        if (slot >= static_cast<std::uint32_t>(USE_TAPE)) {
          return invalid("tape slot out of range");
        }
        emu_->close_tape(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_TAPE"};
#endif
      }
      case media::MediaKind::Cartridge:
      case media::MediaKind::MemoryCard: {
#ifdef USE_CART
        if (slot >= static_cast<std::uint32_t>(USE_CART)) {
          return invalid("cartridge slot out of range");
        }
        emu_->close_cart(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_CART"};
#endif
      }
      case media::MediaKind::QuickDisk: {
#ifdef USE_QUICK_DISK
        if (slot >= static_cast<std::uint32_t>(USE_QUICK_DISK)) {
          return invalid("quick disk slot out of range");
        }
        emu_->close_quick_disk(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_QUICK_DISK"};
#endif
      }
      case media::MediaKind::CompactDisc: {
#ifdef USE_COMPACT_DISC
        if (slot >= static_cast<std::uint32_t>(USE_COMPACT_DISC)) {
          return invalid("compact disc slot out of range");
        }
        emu_->close_compact_disc(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_COMPACT_DISC"};
#endif
      }
      case media::MediaKind::LaserDisc: {
#ifdef USE_LASER_DISC
        if (slot >= static_cast<std::uint32_t>(USE_LASER_DISC)) {
          return invalid("laser disc slot out of range");
        }
        emu_->close_laser_disc(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_LASER_DISC"};
#endif
      }
      case media::MediaKind::Bubble: {
#ifdef USE_BUBBLE
        if (slot >= static_cast<std::uint32_t>(USE_BUBBLE)) {
          return invalid("bubble casette slot out of range");
        }
        emu_->close_bubble_casette(drv);
        tracked_.erase(SlotKey{kind, slot});
        return Status{};
#else
        (void)drv;
        return Status{Status::Unsupported, "the core VM was built without USE_BUBBLE"};
#endif
      }
    }
    return Status{Status::Unsupported, "unknown media kind"};
  }

  Result<media::MediaSlotState> query(media::MediaKind kind,
                                      std::uint32_t slot) const override {
    if (emu_ == nullptr) {
      return {Status{Status::Unavailable, "the core X1 VM is not built"}, std::nullopt};
    }
    media::MediaSlotState state;
    state.kind = kind;
    state.slot = slot;
    const int drv = static_cast<int>(slot);
    bool inserted = false;
    switch (kind) {
      case media::MediaKind::Floppy: {
#ifdef USE_FLOPPY_DISK
        if (slot >= static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
          return {invalid("floppy drive slot out of range"), std::nullopt};
        }
        inserted = emu_->is_floppy_disk_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_FLOPPY_DISK"},
                std::nullopt};
#endif
      }
      case media::MediaKind::HardDisk: {
#ifdef USE_HARD_DISK
        if (slot >= static_cast<std::uint32_t>(USE_HARD_DISK)) {
          return {invalid("hard disk slot out of range"), std::nullopt};
        }
        inserted = emu_->is_hard_disk_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_HARD_DISK"},
                std::nullopt};
#endif
      }
      case media::MediaKind::Tape: {
#ifdef USE_TAPE
        if (slot >= static_cast<std::uint32_t>(USE_TAPE)) {
          return {invalid("tape slot out of range"), std::nullopt};
        }
        inserted = emu_->is_tape_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_TAPE"},
                std::nullopt};
#endif
      }
      case media::MediaKind::Cartridge:
      case media::MediaKind::MemoryCard: {
#ifdef USE_CART
        if (slot >= static_cast<std::uint32_t>(USE_CART)) {
          return {invalid("cartridge slot out of range"), std::nullopt};
        }
        inserted = emu_->is_cart_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_CART"},
                std::nullopt};
#endif
      }
      case media::MediaKind::QuickDisk: {
#ifdef USE_QUICK_DISK
        if (slot >= static_cast<std::uint32_t>(USE_QUICK_DISK)) {
          return {invalid("quick disk slot out of range"), std::nullopt};
        }
        inserted = emu_->is_quick_disk_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_QUICK_DISK"},
                std::nullopt};
#endif
      }
      case media::MediaKind::CompactDisc: {
#ifdef USE_COMPACT_DISC
        if (slot >= static_cast<std::uint32_t>(USE_COMPACT_DISC)) {
          return {invalid("compact disc slot out of range"), std::nullopt};
        }
        inserted = emu_->is_compact_disc_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_COMPACT_DISC"},
                std::nullopt};
#endif
      }
      case media::MediaKind::LaserDisc: {
#ifdef USE_LASER_DISC
        if (slot >= static_cast<std::uint32_t>(USE_LASER_DISC)) {
          return {invalid("laser disc slot out of range"), std::nullopt};
        }
        inserted = emu_->is_laser_disc_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_LASER_DISC"},
                std::nullopt};
#endif
      }
      case media::MediaKind::Bubble: {
#ifdef USE_BUBBLE
        if (slot >= static_cast<std::uint32_t>(USE_BUBBLE)) {
          return {invalid("bubble casette slot out of range"), std::nullopt};
        }
        inserted = emu_->is_bubble_casette_inserted(drv);
        break;
#else
        (void)drv;
        return {Status{Status::Unsupported, "the core VM was built without USE_BUBBLE"},
                std::nullopt};
#endif
      }
    }

    state.occupied = inserted;
    if (inserted) {
      const auto it = tracked_.find(SlotKey{kind, slot});
      if (it != tracked_.end()) {
        state.path = it->second.path;
        state.label = it->second.label;
        state.bank = it->second.bank;
      }
    }
    return {Status{}, state};
  }

 private:
  using SlotKey = std::pair<media::MediaKind, std::uint32_t>;
  struct TrackedSlot {
    std::string path;
    std::string label;
    std::uint32_t bank = 0;
  };

  void record_mounted(media::MediaKind kind, std::uint32_t slot,
                      const std::string& path, std::uint32_t bank) {
    TrackedSlot info;
    info.path = path;
    info.label = media::media_file_name_of(path);
    info.bank = bank;
    tracked_[SlotKey{kind, slot}] = std::move(info);
  }

  EMU* emu_ = nullptr;
  std::map<SlotKey, TrackedSlot> tracked_;
};

// Bridges core VM_TEMPLATE::create_sound into MacSound's ISoundSource without
// exposing core headers to MacShell (TEM-0134).
class MacX1SoundSource final : public ISoundSource {
 public:
  MacX1SoundSource(EMU* emu, OSD* osd) : emu_(emu), osd_(osd) {}

  int fill_sound(std::int16_t* out, int frames, int* extra_frames) override {
    if (extra_frames != nullptr) *extra_frames = 0;
    if (emu_ == nullptr || emu_->get_vm() == nullptr || osd_ == nullptr ||
        out == nullptr || frames <= 0) {
      return 0;
    }
    int extra = 0;
    uint16_t* raw = emu_->get_vm()->create_sound(&extra);
    if (extra_frames != nullptr) *extra_frames = extra;
    if (raw == nullptr) return 0;

    const int osd_samples = osd_->get_sound_samples();
    const int produced = (osd_samples > 0 && osd_samples < frames) ? osd_samples : frames;
    if (produced <= 0) return 0;
    std::memcpy(out, raw, static_cast<std::size_t>(produced) * 2u * sizeof(std::int16_t));
    return produced;
  }

 private:
  EMU* emu_ = nullptr;
  OSD* osd_ = nullptr;
};

void on_core_osd_update_sound(void* user_data, int* extra_frames) {
  auto* sound = static_cast<IMacSound*>(user_data);
  if (sound != nullptr) {
    sound->update_sound(extra_frames);
  }
}

} // namespace

// ---------------------------------------------------------------------------
// TEM-0229: the VBlank edge observer of the guest display
// ---------------------------------------------------------------------------

// The observer is a host side DEVICE that the CRTC of the core notifies when
// the vertical blank of the guest display starts.
//
// The core is not modified: the observer is added as a second receiver of the
// existing vertical-blank output signal of the CRTC (HD46505::set_context_vblank
// registers one receiver per context, MAX_OUTPUT is 16). The observer is
// detached from the device chain of the VM right after its creation, so the
// device inventory, the semantic catalog and the registration catalog of the
// VM are exactly the same as before.
class VBlankWatcherDevice final : public DEVICE {
 public:
  // The signal id of the observer. It is private to the observer: the CRTC
  // writes it only to this receiver.
  static constexpr int kSignalId = 0x5642;  // 'VB'

  VBlankWatcherDevice(VM_TEMPLATE* parent_vm, EMU* parent_emu)
      : DEVICE(parent_vm, parent_emu) {
    set_device_name(_T("Neo VBlank Observer"));
  }

  // The callback of the vertical-blank edge. It runs inside the emulated
  // frame, at the exact instant of the edge.
  std::function<void()> on_vblank;

  void write_signal(int id, std::uint32_t data, std::uint32_t mask) override {
    if (id != kSignalId) return;
    // The vertical blank output of the CRTC is active low: the transition to
    // the blank is written as 0 (the same convention the display device uses
    // for SIG_DISPLAY_VBLANK).
    if ((data & mask) != 0) return;
    if (on_vblank) on_vblank();
  }
};

// Detaches a device from the device chain of the VM. The observer is created
// after the VM was built, so it is the last device of the chain; detaching it
// restores the chain exactly as it was.
void detach_device_from_vm(VM_TEMPLATE* vm, DEVICE* device) {
  if (vm == nullptr || device == nullptr) return;
  if (device->prev_device != nullptr) {
    device->prev_device->next_device = device->next_device;
  }
  if (vm->first_device == device) vm->first_device = device->next_device;
  if (vm->last_device == device) vm->last_device = device->prev_device;
  device->prev_device = nullptr;
  device->next_device = nullptr;
}

// The observer of the two I/O ports of the PSG (TEM-0233).
//
// The PSG of the X1 is an AY-3-891X, and its two 8 bit parallel ports carry
// the joystick of the machine (src/vm/x1/joystick.cpp drives the port A and
// the port B).  The PSG drives the value a guest writes into the register of
// a port onto the output signals of that port.  The observer is registered as
// the receiver of those signals, so the value the guest wrote is observable
// from the host.
//
// The core is not modified: the observer is added as a receiver of the
// existing output signals of the PSG (the same seam the VBlank observer uses
// for the CRTC), and it is detached from the device chain of the VM right
// after its creation, so the device inventory of the VM does not change.
class PsgPortWatcherDevice final : public DEVICE {
 public:
  // The signal ids of the observer. They are private to the observer: the
  // PSG writes them only to this receiver.
  static constexpr int kPortAId = 0x5041;  // 'PA'
  static constexpr int kPortBId = 0x5042;  // 'PB'

  PsgPortWatcherDevice(VM_TEMPLATE* parent_vm, EMU* parent_emu)
      : DEVICE(parent_vm, parent_emu) {
    set_device_name(_T("Neo PSG Port Observer"));
  }

  // The callback of a write of the guest into a port. The port is 0 for the
  // port A (the register 14) and 1 for the port B (the register 15).
  std::function<void(int port, std::uint32_t value)> on_port_write;

  void write_signal(int id, std::uint32_t data, std::uint32_t mask) override {
    if (id == kPortAId) {
      if (on_port_write) on_port_write(0, data & mask);
    } else if (id == kPortBId) {
      if (on_port_write) on_port_write(1, data & mask);
    }
  }
};

// The observer of the handshake of the mouse of the machine (TEM-0233).
//
// The mouse device of the core reads the mouse buffer of the OSD when the
// serial channel of the mouse is asked for a byte (the request line of the
// channel falls, src/vm/x1/mouse.cpp).  The observer is registered as a
// second receiver of that line, so the host sees the packet the core hands
// to the guest and the motion that was delivered can be cleared.
//
// The observer is detached from the device chain of the VM right after its
// creation, so the device inventory of the VM does not change.
class MouseRtsWatcherDevice final : public DEVICE {
 public:
  // The signal id of the observer. It is private to the observer: the serial
  // controller writes it only to this receiver.
  static constexpr int kSignalId = 0x4D53;  // 'MS'

  MouseRtsWatcherDevice(VM_TEMPLATE* parent_vm, EMU* parent_emu)
      : DEVICE(parent_vm, parent_emu) {
    set_device_name(_T("Neo Mouse Observer"));
  }

  // The callback of the read of the guest. It runs inside the emulated
  // frame, right after the mouse device of the core has read the buffer of
  // the OSD.
  std::function<void()> on_read;

  void write_signal(int id, std::uint32_t data, std::uint32_t mask) override {
    if (id != kSignalId) return;
    // The request line of the mouse is active low: the request is written as
    // 0 (the same convention the mouse device of the core uses).
    if ((data & mask) != 0) return;
    if (on_read) on_read();
  }
};

// The topology selectors whose changes let EMU::reset/load_state rebuild VM
// (src/emu.cpp). Snapshot them too: the allocator may reuse the VM address.
static std::array<std::uint32_t, 5> core_rebuild_config() {
  std::array<std::uint32_t, 5> values{};
#ifdef USE_CPU_TYPE
  values[0] = static_cast<std::uint32_t>(config.cpu_type);
#endif
#ifdef USE_OPTION_SWITCH
  values[1] = static_cast<std::uint32_t>(config.option_switch);
#endif
#ifdef USE_SOUND_TYPE
  values[2] = static_cast<std::uint32_t>(config.sound_type);
#endif
#ifdef USE_PRINTER_TYPE
  values[3] = static_cast<std::uint32_t>(config.printer_type);
#endif
#ifdef USE_SERIAL_TYPE
  values[4] = static_cast<std::uint32_t>(config.serial_type);
#endif
  return values;
}

struct MacX1Vm::Impl {
  std::unique_ptr<EMU> emu;
  OSD* osd = nullptr;
  std::uintptr_t bound_core_vm = 0;
  std::array<std::uint32_t, 5> bound_rebuild_config{};
  ByteBuffer snapshot{};
  std::vector<scrntype_t> prev_raw{};
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t sequence = 0;
  std::uint64_t steps = 0;
  Generation memory_generation = 1;
  std::string device{};
  std::string config_path{};
  std::string debugger_target_key = "main";
  std::function<void()> debugger_wait_service;
  std::uint32_t debugger_steps_remaining = 0;
  bool debugger_step_over_active = false;
  bool debugger_last_wait_had_hit = false;
  std::uint64_t reset_count = 0;
  VmTemplateDeviceCatalog device_catalog{};
  std::unique_ptr<MacX1MediaPort> media_port;
  // The aggregate modifier keys (VK_SHIFT and friends) of the core,
  // kept in step with the left/right keys at the VM entry (TEM-0152).
  MacKeyAggregator key_aggregator;
  std::unique_ptr<MacX1SoundSource> sound_source;
  // The core FDC, bound to the current VM (TEM-0144). The
  // lamp rule reads the medium class and the access pulse from it.
#if defined(NEO_MACHINE_DEVICE_MB8877)
  MB8877* fdc = nullptr;
#endif
  // Reading the FDC access signal clears it, so one read is shared by all
  // slot queries inside a short window (one frame of the shell).
  std::uint32_t fdc_access_mask = 0;
  std::chrono::steady_clock::time_point fdc_access_at{};
  bool fdc_access_valid = false;
  // TEM-0229: the observation of the VBlank edge of the guest display.
  // The CRTC and the observer are found in the device chain of the core at
  // creation; the observer is detached from the chain right after its
  // creation, so the device inventory of the VM does not change.
#if defined(NEO_MACHINE_DEVICE_HD46505)
  HD46505* crtc = nullptr;
#endif
  std::unique_ptr<VBlankWatcherDevice> vblank_watcher;
  std::uint64_t vblank_sequence = 0;
  std::uint32_t vblank_clock = 0;
  std::uint64_t vblank_token = 0;
  std::map<std::uint64_t, std::function<void(const MacVBlankEdge&)>> vblank_armed;
  // TEM-0255: the state of the joystick system icon.
  // The mode decides whether the joypad input reaches the core, and the
  // JoyKey mode converts the keyboard input into joypad input.  The keys
  // that are held are tracked here, because the conversion needs them.
  MacJoystickMode joystick_mode = MacJoystickMode::NotPermitted;
  std::array<std::uint8_t, 256> key_held{};
  std::uint32_t joystick_status = 0;
  // TEM-0233: the joypad input the control plane injected, one word per
  // device (the shape the core reads: bit 0 up, bit 1 down, bit 2 left,
  // bit 3 right, bit 4 and up the buttons).  The words are handed to the
  // core through the joy buffer of the OSD, the way a host pad does.
  std::array<std::uint32_t, 4> joystick_input{}, physical_pad_input{};
  // TEM-0233: the PSG of the machine, found in the device chain at creation.
  // The state of its two I/O ports is the state the guest reads.
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
  AY_3_891X* psg = nullptr;
#endif
  std::unique_ptr<PsgPortWatcherDevice> psg_port_watcher;
  // The value the guest wrote into the register of a port last (the observer
  // of the ports of the PSG reports it).
  std::array<std::uint32_t, 2> psg_port_output{{0, 0}};
  // TEM-0233: the mouse input of the control plane.  The motion is relative
  // and is held until the guest reads it; the buttons are absolute.
  std::int32_t mouse_dx = 0;
  std::int32_t mouse_dy = 0;
  std::uint32_t mouse_buttons = 0;
  // The packets the core handed to the guest, and the last of them.
  std::uint64_t mouse_packets = 0;
  std::array<std::uint8_t, 3> mouse_packet{{0, 0, 0}};
  // The observer of the request line of the mouse of the machine.
#if defined(NEO_MACHINE_DEVICE_Z80SIO)
  std::unique_ptr<MouseRtsWatcherDevice> mouse_watcher;
#endif
};

MacX1Vm::MacX1Vm() : impl_(new Impl()) {}

MacX1Vm::~MacX1Vm() {
  if (impl_ && impl_->osd != nullptr) {
    impl_->osd->set_sound_hooks(nullptr, nullptr, nullptr, nullptr);
    impl_->osd->set_debugger_wait_service({});
  }
  // Keep detached signal receivers alive through destruction of the core.
  if (impl_) impl_->emu.reset();
}

Result<std::unique_ptr<IMacVm>> MacX1Vm::create(const MacX1VmOptions& options) {
  std::string home = options.rom_home;
  if (home.empty()) {
    const char* environment = std::getenv(kRomHomeVariable);
    if (environment != nullptr && environment[0] != '\0') home = environment;
    else home = ".";
  }
  while (home.size() > 1 && home.back() == '/') home.pop_back();

  // TEM-0246: the core looks for the ROM files of the machine in the
  // application path of the port, and that path is the machine home
  // itself: the ROM/FONT files sit directly in the home, on the same
  // level as the media folders (DISK/, CART/, ...).  The CommonSourceCode
  // Project folder is neither needed nor created.
  cpp_homedir = home;
  my_procname.clear();

  std::string config_path = options.config_path;
  if (config_path.empty()) {
    config_path = mac_vm_startup_config_path();
  }
  if (config_path.empty()) {
    const char* env_cfg = std::getenv(kConfigPathVariable);
    if (env_cfg != nullptr && env_cfg[0] != '\0') config_path = env_cfg;
  }

  if (!config_path.empty()) {
    load_config(config_path.c_str());
  } else {
    initialize_config();
  }

  std::unique_ptr<MacX1Vm> vm(new MacX1Vm());
  vm->impl_->config_path = config_path;
  vm->impl_->emu.reset(new EMU());
  vm->impl_->media_port.reset(new MacX1MediaPort(vm->impl_->emu.get()));
  vm->impl_->osd = vm->impl_->emu->get_osd();
  if (vm->impl_->osd == nullptr) {
    return Result<std::unique_ptr<IMacVm>>{
        Status{Status::Unsupported, "the core VM has no OSD to draw into"},
        std::nullopt};
  }
  vm->impl_->sound_source.reset(
      new MacX1SoundSource(vm->impl_->emu.get(), vm->impl_->osd));
  vm->refresh_core_device_bindings();
  vm->impl_->width = static_cast<std::uint32_t>(vm->impl_->osd->screen_width());
  vm->impl_->height = static_cast<std::uint32_t>(vm->impl_->osd->screen_height());
  vm->impl_->snapshot.assign(
      static_cast<std::size_t>(vm->impl_->width) * vm->impl_->height * 4, 0);
  return Result<std::unique_ptr<IMacVm>>{Status{},
                                          std::unique_ptr<IMacVm>(vm.release())};
}

void MacX1Vm::refresh_core_device_bindings() {
  auto* core = impl_->emu->get_vm();
  if (core == nullptr) return;
  const auto id = reinterpret_cast<std::uintptr_t>(core);
  const auto topology = core_rebuild_config();
  if (id == impl_->bound_core_vm && topology == impl_->bound_rebuild_config) return;
  impl_->bound_core_vm = id;
  impl_->bound_rebuild_config = topology;
  impl_->fdc_access_valid = false;
#if defined(NEO_MACHINE_DEVICE_MB8877)
  impl_->fdc = nullptr;
#endif
#if defined(NEO_MACHINE_DEVICE_HD46505)
  impl_->crtc = nullptr;
#endif
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
  impl_->psg = nullptr;
#endif
  impl_->vblank_watcher.reset();
  impl_->psg_port_watcher.reset();
#if defined(NEO_MACHINE_DEVICE_Z80SIO)
  impl_->mouse_watcher.reset();
#endif
#if defined(NEO_MACHINE_DEVICE_MB8877)
  for (DEVICE* dev = impl_->emu->get_vm()->first_device; dev != nullptr;
       dev = dev->next_device) {
    if (auto* fdc = dynamic_cast<MB8877*>(dev)) {
      impl_->fdc = fdc;
      break;
    }
  }
#endif
  impl_->device = impl_->emu->get_vm()->device_name();
  // TEM-0229: the VBlank edge observer. The CRTC of the core is found in the
  // device chain; the observer is registered as a second receiver of the
  // vertical-blank output signal of the CRTC and is detached from the chain
  // immediately, so nothing else of the VM changes.
#if defined(NEO_MACHINE_DEVICE_HD46505)
  for (DEVICE* dev = impl_->emu->get_vm()->first_device; dev != nullptr;
       dev = dev->next_device) {
    if (auto* crtc = dynamic_cast<HD46505*>(dev)) {
      impl_->crtc = crtc;
      break;
    }
  }
  if (impl_->crtc != nullptr) {
    VM_TEMPLATE* core_vm = impl_->emu->get_vm();
    impl_->vblank_watcher = std::make_unique<VBlankWatcherDevice>(core_vm, impl_->emu.get());
    impl_->crtc->set_context_vblank(impl_->vblank_watcher.get(),
                                         VBlankWatcherDevice::kSignalId, 1);
    impl_->vblank_watcher->on_vblank = [this]() {
      Impl* impl = impl_.get();
      ++impl->vblank_sequence;
      impl->vblank_clock =
          impl->crtc != nullptr ? impl->crtc->get_current_clock() : 0u;
      MacVBlankEdge edge;
      edge.sequence = impl->vblank_sequence;
      edge.clock = impl->vblank_clock;
      // The callbacks are copied out first: a callback may arm or cancel
      // another arming while it runs.
      std::vector<std::function<void(const MacVBlankEdge&)>> callbacks;
      callbacks.reserve(impl->vblank_armed.size());
      for (const auto& entry : impl->vblank_armed) {
        callbacks.push_back(entry.second);
      }
      impl->vblank_armed.clear();
      for (const auto& callback : callbacks) {
        callback(edge);
      }
    };
    detach_device_from_vm(core_vm, impl_->vblank_watcher.get());
  }
#endif
  // TEM-0233: the state of the I/O ports of the PSG and the packet of the
  // mouse of the machine.
  //
  // The PSG is found in the device chain of the core; the observer of the
  // ports is registered as the receiver of the output signals of the PSG
  // (the value the guest writes into a port leaves the PSG on them), and it
  // is detached from the chain right after its creation.
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
  for (DEVICE* dev = impl_->emu->get_vm()->first_device; dev != nullptr;
       dev = dev->next_device) {
    if (auto* psg = dynamic_cast<AY_3_891X*>(dev)) {
      impl_->psg = psg;
      break;
    }
  }
  if (impl_->psg != nullptr) {
    VM_TEMPLATE* core_vm = impl_->emu->get_vm();
    impl_->psg_port_watcher = std::make_unique<PsgPortWatcherDevice>(core_vm, impl_->emu.get());
#ifdef SUPPORT_AY_3_891X_PORT_A
    impl_->psg->set_context_port_a(impl_->psg_port_watcher.get(),
                                       PsgPortWatcherDevice::kPortAId, 0xff, 0);
#endif
#ifdef SUPPORT_AY_3_891X_PORT_B
    impl_->psg->set_context_port_b(impl_->psg_port_watcher.get(),
                                       PsgPortWatcherDevice::kPortBId, 0xff, 0);
#endif
    impl_->psg_port_watcher->on_port_write =
        [this](int port, std::uint32_t value) {
          Impl* impl = impl_.get();
          if (port < 0 || port > 1) return;
          impl->psg_port_output[static_cast<std::size_t>(port)] = value & 0xff;
        };
    detach_device_from_vm(core_vm, impl_->psg_port_watcher.get());
  }
#endif
  // The serial controller of the mouse is found in the device chain; the
  // observer of the request line of the mouse is registered as the second
  // receiver of that line, so the host sees the packet the core hands to
  // the guest.
#if defined(NEO_MACHINE_DEVICE_Z80SIO)
  for (DEVICE* dev = impl_->emu->get_vm()->first_device; dev != nullptr;
       dev = dev->next_device) {
    if (auto* sio = dynamic_cast<Z80SIO*>(dev)) {
      VM_TEMPLATE* core_vm = impl_->emu->get_vm();
      impl_->mouse_watcher = std::make_unique<MouseRtsWatcherDevice>(core_vm, impl_->emu.get());
      // The channel 1 (the channel B) is the channel of the mouse of the
      // machine (src/vm/x1/x1.cpp).
      sio->set_context_rts(1, impl_->mouse_watcher.get(),
                            MouseRtsWatcherDevice::kSignalId, 1);
      impl_->mouse_watcher->on_read = [this]() {
        Impl* impl = impl_.get();
        int32_t* buffer = impl->osd != nullptr ? impl->osd->get_mouse_buffer()
                                                : nullptr;
        if (buffer == nullptr) return;
        // The three bytes the mouse device of the core hands to the guest
        // (src/vm/x1/mouse.cpp): the status byte and the two motion bytes.
        const std::int32_t x = buffer[0];
        const std::int32_t y = buffer[1];
        const std::uint32_t buttons = static_cast<std::uint32_t>(buffer[2]);
        impl->mouse_packet[0] = static_cast<std::uint8_t>(
            (x >= 128 ? 0x10 : x < -128 ? 0x20 : 0) |
            (y >= 128 ? 0x40 : y < -128 ? 0x80 : 0) |
            (buttons & 1) | (buttons & 2));
        impl->mouse_packet[1] = static_cast<std::uint8_t>(x);
        impl->mouse_packet[2] = static_cast<std::uint8_t>(y);
        ++impl->mouse_packets;
        // The motion was delivered, so the buffer holds no motion until the
        // next injection (the Win32 OSD recomputes the buffer every frame
        // from the cursor of the host).
        impl->mouse_dx = 0;
        impl->mouse_dy = 0;
        buffer[0] = 0;
        buffer[1] = 0;
      };
      detach_device_from_vm(core_vm, impl_->mouse_watcher.get());
      break;
    }
  }
#endif
  (void)impl_->device_catalog.collect_from_vm(
      impl_->emu->get_vm(),
      MachineKey{"mac", std::string(CONFIG_NAME), "default"},
      impl_->memory_generation);
}

Status MacX1Vm::refresh_snapshot() {
  if (impl_->osd == nullptr) {
    return invalid("the core X1 VM has no OSD");
  }
  const std::uint32_t width = static_cast<std::uint32_t>(impl_->osd->screen_width());
  const std::uint32_t height = static_cast<std::uint32_t>(impl_->osd->screen_height());
  const scrntype_t* source = impl_->osd->screen_buffer();
  if (width == 0 || height == 0 || source == nullptr) {
    return Status{Status::Unsupported, "the core VM has no framebuffer yet"};
  }

  const std::size_t pixel_count = static_cast<std::size_t>(width) * height;
  const std::size_t raw_bytes = pixel_count * sizeof(scrntype_t);
  const bool same_shape = (impl_->width == width && impl_->height == height &&
                           impl_->prev_raw.size() == pixel_count &&
                           impl_->snapshot.size() == pixel_count * 4 &&
                           impl_->sequence != 0);
  if (same_shape && std::memcmp(impl_->prev_raw.data(), source, raw_bytes) == 0) {
    // Framebuffer pixels are byte-for-byte identical to the previous frame:
    // skip the per-pixel RGBA conversion and keep `sequence` unchanged so
    // downstream presentation can skip redundant draw/present work while idle.
    return Status{};
  }

  impl_->prev_raw.resize(pixel_count);
  std::memcpy(impl_->prev_raw.data(), source, raw_bytes);

  // The snapshot is the frame of the core in the pixel format of the render
  // abstraction: the channels are packed as 0xRRGGBBAA.
  impl_->snapshot.resize(pixel_count * 4);
  std::uint8_t* dst = impl_->snapshot.data();
  for (std::size_t index = 0; index < pixel_count; ++index) {
    const std::uint32_t pixel = source[index];
    dst[0] = static_cast<std::uint8_t>((pixel >> 16) & 0xff);
    dst[1] = static_cast<std::uint8_t>((pixel >> 8) & 0xff);
    dst[2] = static_cast<std::uint8_t>(pixel & 0xff);
    dst[3] = 0xff;
    dst += 4;
  }
  impl_->width = width;
  impl_->height = height;
  ++impl_->sequence;
  return Status{};
}

Status MacX1Vm::step() {
  if (impl_->emu == nullptr || impl_->osd == nullptr) {
    return invalid("the core X1 VM is not built");
  }

  // The core is driven by one frame, then the frame is drawn into the
  // framebuffer of the OSD of the port.
  impl_->emu->run();
  impl_->emu->draw_screen();

  const Status snapped = refresh_snapshot();
  if (!snapped.ok()) return snapped;
  ++impl_->steps;
  return Status{};
}

std::string MacX1Vm::state_config_name() const { return std::string(CONFIG_NAME); }

// ---------------------------------------------------------------------------
// TEM-0255: the build-time features of the system icons
// ---------------------------------------------------------------------------

// The features are the definitions the core was compiled with, so the set of
// the system icons follows the original (src/Android/android_main.cpp,
// initializeGlIcons) without naming a machine anywhere:
//
//   - the JOYSTICK icon exists under `#ifdef USE_JOYSTICK`,
//   - the MOUSE icon exists under `#ifdef USE_MOUSE`,
//   - the PCG icon exists for the MZ-80K / MZ-1200 / MZ-700 (dipswitch bit 0)
//     and for the PC-8801 with the PCG-8100 (dipswitch bit 3).
MacSystemIconFeatures MacX1Vm::system_icon_features() const {
  MacSystemIconFeatures features;
#ifdef USE_JOYSTICK
  features.has_joystick = true;
#ifdef NEO_MAC_GUEST_JOYPAD_PORTS
  features.joystick_ports = NEO_MAC_GUEST_JOYPAD_PORTS;
#endif
#endif
#ifdef USE_MOUSE
  features.has_mouse = true;
#endif
#if defined(_MZ80K) || defined(_MZ1200) || defined(_MZ700)
  features.has_pcg = true;
  features.pcg_dipswitch_bit = 0;
#elif defined(SUPPORT_PC88_PCG8100)
  features.has_pcg = true;
  features.pcg_dipswitch_bit = 3;
#endif
  return features;
}

bool MacX1Vm::is_one_board_computer() const {
#ifdef ONE_BOARD_MICRO_COMPUTER
  return true;
#else
  return false;
#endif
}

std::string MacX1Vm::board_variant_name() const {
#ifdef ONE_BOARD_MICRO_COMPUTER
  return std::string(CONFIG_NAME);
#else
  return std::string();
#endif
}

Status MacX1Vm::press_board_button(int index) {
#ifdef ONE_BOARD_MICRO_COMPUTER
  if (index < 0 || index >= MAX_BUTTONS)
    return {Status::InvalidArgument, "board button index out of range"};
  if (impl_ == nullptr || impl_->emu == nullptr)
    return {Status::Unavailable, "VM is not initialized"};
  impl_->emu->press_button(index);
  return {};
#else
  (void)index;
  return {Status::Unsupported, "VM has no board buttons"};
#endif
}

int MacX1Vm::board_active_draw_ranges() const {
#ifdef ONE_BOARD_MICRO_COMPUTER
#ifdef MAX_DRAW_RANGES
  return MAX_DRAW_RANGES;
#else
  if (impl_ != nullptr && impl_->emu != nullptr && impl_->emu->get_vm() != nullptr) {
    return impl_->emu->get_vm()->max_draw_ranges();
  }
  return 0;
#endif
#else
  return -1;
#endif
}

// ---------------------------------------------------------------------------
// TEM-0229: the VBlank edge seam of the X1 backend
// ---------------------------------------------------------------------------

bool MacX1Vm::vblank_available() const {
#if defined(NEO_MACHINE_DEVICE_HD46505)
  return impl_ != nullptr && impl_->crtc != nullptr && impl_->vblank_watcher != nullptr;
#else
  return false;
#endif
}

std::uint64_t MacX1Vm::vblank_sequence() const {
  return impl_ != nullptr ? impl_->vblank_sequence : 0u;
}

std::uint32_t MacX1Vm::vblank_clock() const {
  return impl_ != nullptr ? impl_->vblank_clock : 0u;
}

std::uint64_t MacX1Vm::arm_vblank_edge(
    std::function<void(const MacVBlankEdge&)> callback) {
  if (!vblank_available() || !callback) return 0u;
  const std::uint64_t token = ++impl_->vblank_token;
  impl_->vblank_armed[token] = std::move(callback);
  return token;
}

void MacX1Vm::cancel_vblank_edge(std::uint64_t token) {
  if (impl_ == nullptr || token == 0u) return;
  impl_->vblank_armed.erase(token);
}

void MacX1Vm::refresh_frame_snapshot() {
  if (impl_ == nullptr || impl_->emu == nullptr) return;
  // Recompose the picture of the core into the framebuffer of the OSD and
  // take the host snapshot of it. At a VBlank edge the core has drawn every
  // visible line of the frame, so the recomposed picture is the picture of
  // that frame.
  impl_->emu->draw_screen();
  (void)refresh_snapshot();
}
std::string MacX1Vm::default_state_file_path(int slot) const {
  if (impl_->emu == nullptr || slot < 0) return std::string();
#ifdef USE_STATE
  const _TCHAR* path = impl_->emu->state_file_path(slot);
  return path != nullptr ? std::string(path) : std::string();
#else
  (void)slot;
  return std::string();
#endif
}

Status MacX1Vm::save_state_to_file(const std::string& file_path) {
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  if (file_path.empty()) return invalid("the state file path is empty");
#ifdef USE_STATE
  impl_->emu->save_state(file_path.c_str());
  struct stat st {};
  if (::stat(file_path.c_str(), &st) != 0 || st.st_size < 8) {
    return Status{Status::Unavailable, "core EMU::save_state did not produce a valid state file"};
  }
  return validate_core_state_envelope(file_path);
#else
  return Status{Status::Unsupported, "the core VM was built without USE_STATE"};
#endif
}

Status MacX1Vm::load_state_from_file(const std::string& file_path) {
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  if (file_path.empty()) return invalid("the state file path is empty");
#ifdef USE_STATE
  if (!FILEIO::IsFileExisting(file_path.c_str())) {
    return Status{Status::Unavailable, "the state file does not exist"};
  }
  const Status envelope = validate_core_state_envelope(file_path);
  if (!envelope.ok()) return envelope;

  // Ensure non-serialized transient display parameters in core devices (such as
  // DISPLAY::vt_ofs, which is initialized on the first event_frame() rather than
  // in DISPLAY::reset()) are populated before load_state + draw_screen on a
  // freshly constructed VM that has not stepped yet.
  if (impl_->steps == 0) {
    impl_->emu->run();
  }

  impl_->emu->load_state(file_path.c_str());
  impl_->osd = impl_->emu->get_osd();
  ++impl_->memory_generation;
  refresh_core_device_bindings();
  if (impl_->emu->get_vm() != nullptr) {
    impl_->device = impl_->emu->get_vm()->device_name();
  }

  // Re-rasterize all display scanlines from the restored VRAM/CRTC state
  // without advancing CPU clocks (using core's debugger-redraw path).
  const bool prev_waiting = impl_->emu->now_waiting_in_debugger;
  impl_->emu->now_waiting_in_debugger = true;
  impl_->emu->draw_screen();
  impl_->emu->now_waiting_in_debugger = prev_waiting;
  impl_->device_catalog.set_generation(impl_->memory_generation);
  return refresh_snapshot();
#else
  return Status{Status::Unsupported, "the core VM was built without USE_STATE"};
#endif
}

Status MacX1Vm::vm_key_down(int legacy_code, bool repeat) {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) {
    return invalid("the core X1 VM is not built");
  }
  if (legacy_code <= 0 || legacy_code >= 256) {
    return invalid("legacy key code out of range");
  }
  // TEM-0255: the held key is tracked for the JoyKey mode, which turns the
  // keyboard input into joypad input.
  impl_->key_held[static_cast<std::size_t>(legacy_code)] = 1;
  // Match Win32 OSD semantics: update core key buffer and notify VM key handler.
  // The aggregate modifier codes ride along with the left/right keys,
  // as in the Win32 OSD, because the core's key matrix reads them.
  MacKeyAggregator::Emission emissions[2];
  const int count = impl_->key_aggregator.feed(legacy_code, true, repeat, emissions);
  for (int i = 0; i < count; ++i) {
    impl_->emu->key_down(emissions[i].code, false, emissions[i].repeat);
    impl_->emu->get_vm()->key_down(emissions[i].code, emissions[i].repeat);
  }
  refresh_joystick_status();
  return Status{};
}

Status MacX1Vm::vm_key_up(int legacy_code) {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) {
    return invalid("the core X1 VM is not built");
  }
  if (legacy_code <= 0 || legacy_code >= 256) {
    return invalid("legacy key code out of range");
  }
  impl_->key_held[static_cast<std::size_t>(legacy_code)] = 0;
  MacKeyAggregator::Emission emissions[2];
  const int count = impl_->key_aggregator.feed(legacy_code, false, false, emissions);
  for (int i = 0; i < count; ++i) {
    impl_->emu->key_up(emissions[i].code, false);
    impl_->emu->get_vm()->key_up(emissions[i].code);
  }
  refresh_joystick_status();
  return Status{};
}

Status MacX1Vm::vm_auto_key_send(const std::string& text) {
#ifdef USE_AUTO_KEY
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  std::string normalized;
  std::string error;
  if (!normalize_auto_key_text(text, &normalized, &error)) {
    return invalid(error.c_str());
  }
  std::string mutable_text = normalized;
  impl_->emu->stop_auto_key();
  impl_->emu->set_auto_key_list(mutable_text.data(), static_cast<int>(mutable_text.size()));
  impl_->emu->start_auto_key();
  return Status{};
#else
  (void)text;
  return Status{Status::Unsupported, "the core X1 build has no AutoKey support"};
#endif
}

Status MacX1Vm::vm_auto_key_stop() {
#ifdef USE_AUTO_KEY
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  impl_->emu->stop_auto_key();
  return Status{};
#else
  return Status{Status::Unsupported, "the core X1 build has no AutoKey support"};
#endif
}

Status MacX1Vm::vm_auto_key_status(bool* running,
                                   std::uint32_t* pending_events) const {
  if (running == nullptr || pending_events == nullptr) {
    return invalid("AutoKey status needs running and pending-event outputs");
  }
#ifdef USE_AUTO_KEY
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  FIFO* buffer = impl_->emu->get_auto_key_buffer();
  if (buffer == nullptr) return invalid("the core X1 VM has no AutoKey FIFO");
  *running = impl_->emu->is_auto_key_running();
  *pending_events = static_cast<std::uint32_t>(std::max(0, buffer->count()));
  return Status{};
#else
  return Status{Status::Unsupported, "the core X1 build has no AutoKey support"};
#endif
}

// ---------------------------------------------------------------------------
// TEM-0255: the joystick mode of the system icon
// ---------------------------------------------------------------------------

Status MacX1Vm::vm_set_joystick_mode(MacJoystickMode mode) {
  impl_->joystick_mode = mode;
  refresh_joystick_status();
  return Status{};
}

std::uint32_t MacX1Vm::vm_joystick_status(int device) const {
  if (device != 0) return 0;
  return impl_->joystick_status;
}

// The mouse state of the core OSD follows the state of the input layer of
// the port (TEM-0255), so the state the original reads for the MOUSE icon is
// the state of the port.
Status MacX1Vm::vm_set_mouse_enabled(bool enabled) {
  if (impl_->osd == nullptr) return invalid("the core X1 VM has no OSD");
  if (enabled) {
    impl_->osd->enable_mouse();
  } else {
    impl_->osd->disable_mouse();
  }
  return Status{};
}

// Recomputes the joypad status word of the JoyKey mode and hands it to the
// core.
//
// The core reads the joypad of the OSD in EMU::update_joystick (src/emu.cpp)
// every frame and maps it onto the buttons of the machine through the
// configuration of the core.  Writing the word into the buffer of the OSD is
// therefore the same seam a host joypad uses.
//
// TEM-0233: the joy buffer of the OSD carries the pad input of the guest.
// The JoyKey mode drives the first pad from the keyboard (TEM-0255), the
// Permitted mode drives the pads from the input the control plane injected,
// and the NotPermitted mode keeps the pad input away from the core.
void MacX1Vm::refresh_joystick_status() {
  std::uint32_t status = 0;
  if (impl_->joystick_mode == MacJoystickMode::JoyKey) {
    MacJoyKeyAssignment assignment;
#ifdef USE_JOYSTICK
    assignment.type = config.joy_to_key_type;
    assignment.numpad5 = config.joy_to_key_numpad5;
    for (int i = 0; i < 16; ++i) {
      assignment.buttons[static_cast<std::size_t>(i)] =
          config.joy_to_key_buttons[i];
    }
#endif
    status = mac_joykey_status(assignment, impl_->key_held.data());
  }
  impl_->joystick_status = status;
  if (impl_->osd == nullptr) return;
  uint32_t* buffer = impl_->osd->get_joy_buffer();
  if (buffer == nullptr) return;
  for (int device = 0; device < 4; ++device) {
    const std::size_t index = static_cast<std::size_t>(device);
    std::uint32_t word = 0;
    switch (impl_->joystick_mode) {
      case MacJoystickMode::NotPermitted:
        // The pad input does not reach the emulator.
        word = 0;
        break;
      case MacJoystickMode::Permitted:
        word = impl_->joystick_input[index] | impl_->physical_pad_input[index];
        break;
      case MacJoystickMode::JoyKey:
        // The first pad is driven by the keyboard in this mode; the other
        // pads keep the input the control plane injected.
        word = device == 0 ? status : impl_->joystick_input[index];
        break;
    }
    buffer[device] = word;
  }
}

// TEM-0233: the joypad input of the control plane.
//
// The word is handed to the core through the joy buffer of the OSD, the same
// seam a host joypad uses, so the guest reads it through the PSG ports of
// the machine.
void MacX1Vm::vm_set_physical_pads(const std::array<std::uint32_t,4>& words) {
  if (impl_->physical_pad_input == words) return;
  impl_->physical_pad_input = words;
  refresh_joystick_status();
}

std::uint32_t MacX1Vm::vm_effective_pad(int device) const {
  return device < 0 || device >= 4 ? 0 : psg_port_joy_word(device);
}

std::uint32_t MacX1Vm::vm_guest_core_pad(int device) const {
  return device < 0 || device >= 4 ? 0 : psg_port_core_joy_word(device);
}

Status MacX1Vm::vm_set_joystick_input(int device, std::uint32_t status) {
  if (device < 0 || device > 3) {
    return invalid("the joypad device index is out of range (0..3)");
  }
  if (impl_->joystick_mode == MacJoystickMode::NotPermitted) {
    return Status{Status::Unsupported,
                  "the pad input does not reach the emulator in the "
                  "not permitted joystick mode"};
  }
  if (impl_->joystick_mode == MacJoystickMode::JoyKey && device == 0) {
    return Status{Status::Unsupported,
                  "the first pad is driven by the keyboard in the JoyKey mode"};
  }
  impl_->joystick_input[static_cast<std::size_t>(device)] = status;
  refresh_joystick_status();
  return Status{};
}

// TEM-0233: the mouse input of the control plane.
//
// The motion is relative and is held in the mouse buffer of the OSD until
// the guest reads it (the mouse device of the core reads the buffer when the
// serial channel of the mouse is asked for a byte).  The buttons are
// absolute.
Status MacX1Vm::vm_set_mouse_input(std::int32_t dx, std::int32_t dy,
                                    std::uint32_t buttons) {
  if (impl_->osd == nullptr) return invalid("the core X1 VM has no OSD");
  int32_t* buffer = impl_->osd->get_mouse_buffer();
  if (buffer == nullptr) return invalid("the core OSD has no mouse buffer");
  impl_->mouse_dx += dx;
  impl_->mouse_dy += dy;
  impl_->mouse_buttons = buttons;
  buffer[0] = impl_->mouse_dx;
  buffer[1] = impl_->mouse_dy;
  buffer[2] = static_cast<std::int32_t>(buttons);
  return Status{};
}

// TEM-0233: the mouse state of the core OSD (the state the guest reads).
Status MacX1Vm::vm_mouse_state(MacVmMouseState* out) const {
  if (out == nullptr) return invalid("the mouse state needs an output");
  if (impl_->osd == nullptr) return invalid("the core X1 VM has no OSD");
  const int32_t* buffer = impl_->osd->get_mouse_buffer();
  if (buffer == nullptr) return invalid("the core OSD has no mouse buffer");
  out->x = buffer[0];
  out->y = buffer[1];
  out->buttons = static_cast<std::uint32_t>(buffer[2]);
  out->enabled = impl_->osd->is_mouse_enabled();
  out->packets = impl_->mouse_packets;
  out->packet[0] = impl_->mouse_packet[0];
  out->packet[1] = impl_->mouse_packet[1];
  out->packet[2] = impl_->mouse_packet[2];
  return Status{};
}

// TEM-0233: the state of the two I/O ports of the PSG.
//
// The direction of a port is the D6 (the port A) and the D7 (the port B) of
// the register 7 of the PSG: the book of the machine ("試験に出るX1",
// L89-0054, chapter 10) describes them as the bits that decide whether a
// port is an input or an output.  The core keeps the same rule
// (src/vm/ay_3_891x.cpp: the register 7 is the mode of the ports, and the
// value of a port is the written value when the port is an output and the
// value the peripherals drive in when it is an input).
Status MacX1Vm::vm_psg_port_state(std::vector<MacVmPsgPortState>* out) const {
  if (out == nullptr) return invalid("the PSG port state needs an output");
  out->clear();
#if defined(NEO_MACHINE_DEVICE_AY_3_891X)
  if (impl_->psg == nullptr) {
    return Status{Status::Unsupported, "the machine has no PSG"};
  }
  // The register 7 of the PSG (the mixer / I/O control register).
  const std::uint32_t mode = impl_->psg->read_via_debugger_data8(7) & 0xff;
  for (int port = 0; port < 2; ++port) {
    MacVmPsgPortState state;
    state.name = port == 0 ? "a" : "b";
    state.reg = port == 0 ? 14 : 15;
    state.mode = mode;
    // The direction bit of the port: D6 for the port A, D7 for the port B.
    const std::uint32_t direction_bit = port == 0 ? 0x40 : 0x80;
    // The effective value of the port: the value the guest reads through
    // the register of the port.
    state.value = impl_->psg->read_via_debugger_data8(state.reg) & 0xff;
    // The value the guest wrote into the register of the port last.  The
    // observer of the ports reports it; the chip hides the written value
    // while the port is an input, so the observer is the source of it.
    state.output_value = impl_->psg_port_output[static_cast<std::size_t>(port)] & 0xff;
    // The value the peripherals drive into the port.  The joystick
    // interface of the machine drives it every frame
    // (src/vm/x1/joystick.cpp), so the value is the joy word of the device
    // of the core with the negative logic of the port.
    state.input_value = psg_port_input_value(port) & 0xff;
    // The pad input of the device: the word the host delivered to the joy
    // buffer of the core, and the word the core maps it onto.
    state.joy_word = psg_port_joy_word(port);
    state.core_joy_word = psg_port_core_joy_word(port);
    // The direction of the port: the bit of the register 7 selects it.
    //
    // The core keeps the direction of a port in its own copy of the
    // register 7, and the value of a port is the written value when the
    // port is an output and the driven value when it is an input.  The
    // register itself reads 0xff after a reset while the core keeps the
    // direction of a reset port at "input", so the written value tells the
    // two apart when the register alone does not.
    const bool register_output = (mode & direction_bit) != 0;
    const bool output = register_output && (state.value == state.output_value);
    state.direction = output ? "output" : "input";
    out->push_back(state);
  }
  return Status{};
#else
  return Status{Status::Unsupported, "the machine has no PSG"};
#endif
}

// TEM-0233: the value the joystick interface of the machine drives into a
// port of the PSG.
//
// The joystick device of the core reads the joy buffer of the emulator every
// frame and drives the value into the port of the PSG (src/vm/x1/joystick.cpp).
// The input of a port is negative: a pressed direction clears its bit.
std::uint32_t MacX1Vm::psg_port_input_value(int port) const {
  const std::uint32_t word = psg_port_core_joy_word(port);
  std::uint32_t value = 0xff;
  if (word & 0x01) value &= ~0x01u;  // up
  if (word & 0x02) value &= ~0x02u;  // down
  if (word & 0x04) value &= ~0x04u;  // left
  if (word & 0x08) value &= ~0x08u;  // right
  if (word & 0x10) value &= ~0x20u;  // the trigger 1
  if (word & 0x20) value &= ~0x40u;  // the trigger 2
  return value;
}

// TEM-0233: the pad input of a device, as the core OSD holds it.
std::uint32_t MacX1Vm::psg_port_joy_word(int port) const {
  if (impl_->osd == nullptr) return 0;
  const std::uint32_t* buffer = impl_->osd->get_joy_buffer();
  if (buffer == nullptr) return 0;
  return buffer[port & 3];
}

// TEM-0233: the word the core maps the pad input onto (the joy buffer of
// the emulator, the one the joystick interface of the machine reads).
std::uint32_t MacX1Vm::psg_port_core_joy_word(int port) const {
#ifdef USE_JOYSTICK
  if (impl_->emu == nullptr) return 0;
  const std::uint32_t* joy = impl_->emu->get_joy_buffer();
  if (joy == nullptr) return 0;
  return joy[port & 3];
#else
  // TEM-0294: the core has no joy buffer on a machine the core was built
  // without a joystick, so there is no word the core maps the pad input
  // onto (the guard of the core is src/emu.h:314).
  (void)port;
  return 0;
#endif
}

Status MacX1Vm::vm_reset() {
  if (impl_->emu == nullptr) {
    return invalid("the core X1 VM is not built");
  }
  impl_->emu->reset();
  impl_->key_aggregator.reset();
  impl_->key_held.fill(0);
  // TEM-0233: a reset drops the input the control plane injected, the way
  // the core drops the state of the devices of the machine.
  impl_->joystick_input.fill(0);
  impl_->psg_port_output.fill(0);
  impl_->mouse_dx = 0;
  impl_->mouse_dy = 0;
  impl_->mouse_buttons = 0;
  impl_->osd = impl_->emu->get_osd();
  refresh_joystick_status();
  if (impl_->emu->get_vm() != nullptr) {
    impl_->device = impl_->emu->get_vm()->device_name();
  }
  ++impl_->reset_count;
  ++impl_->memory_generation;
  refresh_core_device_bindings();
  impl_->device_catalog.set_generation(impl_->memory_generation);
  return Status{};
}

Status MacX1Vm::vm_special_reset() {
  if (impl_->emu == nullptr) {
    return invalid("the core X1 VM is not built");
  }
#ifdef USE_SPECIAL_RESET
  impl_->emu->special_reset();
  ++impl_->reset_count;
  ++impl_->memory_generation;
  impl_->device_catalog.set_generation(impl_->memory_generation);
  return Status{};
#else
  return Status{Status::Unsupported, "the core VM has no special reset"};
#endif
}

bool MacX1Vm::vm_key_pressed(int legacy_code) const {
  if (impl_->emu == nullptr || legacy_code <= 0 || legacy_code >= 256) {
    return false;
  }
  const uint8_t* buffer = impl_->emu->get_key_buffer();
  return buffer != nullptr && buffer[legacy_code] != 0;
}

std::uint64_t MacX1Vm::vm_reset_count() const { return impl_->reset_count; }

const ISemanticProvider* MacX1Vm::semantic_provider() const {
  return &impl_->device_catalog;
}

ISemanticProvider* MacX1Vm::mutable_semantic_provider() {
  return &impl_->device_catalog;
}

Generation MacX1Vm::semantic_generation() const {
  return impl_->memory_generation;
}

MachineKey MacX1Vm::semantic_machine_key() const {
  return impl_->device_catalog.machine_key();
}

std::vector<std::string> MacX1Vm::unsupported_semantic_devices() const {
  return impl_->device_catalog.unsupported_devices();
}

Generation MacX1Vm::raw_catalog_generation() const {
  return impl_->emu != nullptr ? impl_->emu->raw_catalog_generation() : 0;
}

Status MacX1Vm::raw_catalog_metadata(Generation generation,
                                      std::vector<MacRawCatalogMetadata>* out) const {
  if (impl_->emu == nullptr || out == nullptr) return invalid("raw catalog is unavailable");
  std::uint32_t count = 0;
  if (impl_->emu->raw_catalog_slot_count(generation, &count) != RAW_TRANSFER_OK) {
    return Status{Status::StaleGeneration, "raw catalog generation mismatch"};
  }
  out->clear(); out->reserve(count);
  for (std::uint32_t i = 0; i < count; ++i) {
    raw_region_metadata_t raw{};
    if (impl_->emu->raw_catalog_metadata(generation, i, &raw) != RAW_TRANSFER_OK) {
      return Status{Status::Unavailable, "raw catalog metadata enumeration failed"};
    }
    MacRawCatalogMetadata m;
    m.schema_version=raw.schema_version; m.slot_index=raw.slot_index; m.slot_id=raw.slot_id;
    m.machine_name=raw.machine_name; m.config_name=raw.config_name; m.device_name=raw.device_name;
    m.region_name=raw.region_name; m.display_name=raw.display_name; m.region_kind=raw.region_kind;
    m.memory_type=raw.memory_type; m.canonical_form=raw.canonical_form;
    m.present_condition=raw.present_condition; m.size_bytes=raw.size_bytes;
    m.element_size_bytes=raw.element_size_bytes; m.element_count=raw.element_count;
    m.alignment_bytes=raw.alignment_bytes; m.byte_order=raw.byte_order;
    m.read_end_behavior=raw.read_end_behavior; m.write_end_behavior=raw.write_end_behavior;
    m.readable=raw.readable != 0; m.writable=raw.writable != 0;
    m.atomicity=raw.atomicity; m.write_semantics=raw.write_semantics;
    m.direct_accessible=raw.direct_accessible != 0; out->push_back(std::move(m));
  }
  return Status{};
}

MacRawCatalogTransfer MacX1Vm::raw_catalog_copy_out(Generation generation,
    const std::string& slot_id, std::uint64_t offset, std::uint64_t requested_bytes,
    ByteBuffer* out) const {
  MacRawCatalogTransfer reply; if (impl_->emu == nullptr || out == nullptr) { reply.status=RAW_TRANSFER_INVALID_REQUEST; return reply; }
  std::vector<MacRawCatalogMetadata> entries; const Status listed=raw_catalog_metadata(generation,&entries);
  if (!listed.ok()) { reply.status=RAW_TRANSFER_STALE_GENERATION; reply.catalog_generation=raw_catalog_generation(); return reply; }
  for (const auto& e : entries) if (e.slot_id == slot_id) {
    if (offset >= e.size_bytes || requested_bytes > e.size_bytes - offset) { reply.status=RAW_TRANSFER_OUT_OF_RANGE; reply.catalog_generation=generation; return reply; }
    out->assign(static_cast<std::size_t>(requested_bytes), 0);
    const raw_transfer_result_t r=impl_->emu->raw_catalog_copy_out(generation,slot_id.c_str(),offset,out->empty()?nullptr:out->data(),out->size(),out->size());
    reply.status=r.status; reply.bytes_transferred=r.bytes_transferred; reply.changed_units=r.changed_units; reply.catalog_generation=r.catalog_generation; if (r.status != RAW_TRANSFER_OK) out->clear(); return reply;
  }
  reply.status=RAW_TRANSFER_NOT_FOUND; reply.catalog_generation=generation; return reply;
}

MacRawCatalogTransfer MacX1Vm::raw_catalog_copy_in(Generation generation,
    const std::string& slot_id, std::uint64_t offset, const ByteBuffer& input,
    const std::string& expected_sha256_hex) {
  MacRawCatalogTransfer reply; uint8_t hash[32]; raw_write_options_t options;
  std::vector<MacRawCatalogMetadata> entries;
  const Status listed=raw_catalog_metadata(generation,&entries);
  if (!listed.ok()) { reply.status=RAW_TRANSFER_STALE_GENERATION; reply.catalog_generation=raw_catalog_generation(); return reply; }
  bool found=false;
  for (const auto& entry : entries) if (entry.slot_id == slot_id) {
    found=true;
    if (offset >= entry.size_bytes || input.size() > entry.size_bytes-offset) { reply.status=RAW_TRANSFER_OUT_OF_RANGE; reply.catalog_generation=generation; return reply; }
    break;
  }
  if (!found) { reply.status=RAW_TRANSFER_NOT_FOUND; reply.catalog_generation=generation; return reply; }
  if (!expected_sha256_hex.empty()) {
    if (expected_sha256_hex.size() != 64) { reply.status=RAW_TRANSFER_INVALID_REQUEST; return reply; }
    for (std::size_t i=0;i<32;++i) { const char a=expected_sha256_hex[i*2], b=expected_sha256_hex[i*2+1];
      auto nibble=[](char c)->int { return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1; };
      int hi=nibble(a), lo=nibble(b); if(hi<0||lo<0){reply.status=RAW_TRANSFER_INVALID_REQUEST;return reply;} hash[i]=(uint8_t)((hi<<4)|lo); }
    options.expected_sha256=hash;
  }
  const raw_transfer_result_t r=impl_->emu != nullptr ? impl_->emu->raw_catalog_copy_in(generation,slot_id.c_str(),offset,input.empty()?nullptr:input.data(),input.size(),options) : raw_transfer_result_t(RAW_TRANSFER_INTERNAL_ERROR);
  reply.status=r.status; reply.bytes_transferred=r.bytes_transferred; reply.changed_units=r.changed_units; reply.catalog_generation=r.catalog_generation; return reply;
}

// TEM-0224 direct access mode.
//
// Unsupported / no guarantee. The mode is disabled by default and becomes
// reachable only through an explicit opt-in. The copy path above is
// untouched and remains the formal path.
bool MacX1Vm::raw_catalog_set_direct_access(bool enabled) {
  if (impl_->emu == nullptr) return false;
  impl_->emu->raw_catalog_set_direct_access(enabled);
  return impl_->emu->raw_catalog_direct_access_enabled() == enabled;
}

bool MacX1Vm::raw_catalog_direct_access_enabled() const {
  return impl_->emu != nullptr && impl_->emu->raw_catalog_direct_access_enabled();
}

MacRawCatalogTransfer MacX1Vm::raw_catalog_direct_read(Generation generation,
    const std::string& slot_id, std::uint64_t offset, std::uint64_t requested_bytes,
    ByteBuffer* out) const {
  MacRawCatalogTransfer reply;
  if (impl_->emu == nullptr || out == nullptr) { reply.status = kMacRawTransferInvalidRequest; return reply; }
  if (!impl_->emu->raw_catalog_direct_access_enabled()) {
    reply.status = kMacRawTransferDirectDisabled; reply.catalog_generation = generation; return reply;
  }
  raw_direct_handle_t handle;
  const raw_transfer_status_t acquired =
      impl_->emu->raw_catalog_direct_acquire(generation, slot_id.c_str(), &handle);
  if (acquired != RAW_TRANSFER_OK) {
    reply.status = acquired; reply.catalog_generation = impl_->emu->raw_catalog_generation(); return reply;
  }
  out->assign(static_cast<std::size_t>(requested_bytes), 0);
  const raw_transfer_result_t r = impl_->emu->raw_catalog_direct_read(handle, offset,
      out->empty() ? nullptr : out->data(), out->size());
  reply.status = r.status; reply.bytes_transferred = r.bytes_transferred;
  reply.changed_units = r.changed_units; reply.catalog_generation = r.catalog_generation;
  if (r.status != RAW_TRANSFER_OK) out->clear();
  return reply;
}

MacRawCatalogTransfer MacX1Vm::raw_catalog_direct_write(Generation generation,
    const std::string& slot_id, std::uint64_t offset, const ByteBuffer& input) {
  MacRawCatalogTransfer reply;
  if (impl_->emu == nullptr) { reply.status = kMacRawTransferInvalidRequest; return reply; }
  if (!impl_->emu->raw_catalog_direct_access_enabled()) {
    reply.status = kMacRawTransferDirectDisabled; reply.catalog_generation = generation; return reply;
  }
  raw_direct_handle_t handle;
  const raw_transfer_status_t acquired =
      impl_->emu->raw_catalog_direct_acquire(generation, slot_id.c_str(), &handle);
  if (acquired != RAW_TRANSFER_OK) {
    reply.status = acquired; reply.catalog_generation = impl_->emu->raw_catalog_generation(); return reply;
  }
  const raw_transfer_result_t r = impl_->emu->raw_catalog_direct_write(handle, offset,
      input.empty() ? nullptr : input.data(), input.size());
  reply.status = r.status; reply.bytes_transferred = r.bytes_transferred;
  reply.changed_units = r.changed_units; reply.catalog_generation = r.catalog_generation;
  return reply;
}

media::MediaMachineProfile MacX1Vm::media_profile() const {
  media::MediaMachineProfile profile;
  profile.machine_id = std::string(CONFIG_NAME);
#ifdef USE_FLOPPY_DISK
  profile.slots.push_back({media::MediaKind::Floppy,
                           static_cast<std::uint32_t>(USE_FLOPPY_DISK)});
#endif
#ifdef USE_HARD_DISK
  profile.slots.push_back({media::MediaKind::HardDisk,
                           static_cast<std::uint32_t>(USE_HARD_DISK)});
#endif
#ifdef USE_TAPE
  profile.slots.push_back({media::MediaKind::Tape,
                           static_cast<std::uint32_t>(USE_TAPE)});
#endif
#ifdef USE_CART
  profile.slots.push_back({media::MediaKind::Cartridge,
                           static_cast<std::uint32_t>(USE_CART)});
#endif
#ifdef USE_QUICK_DISK
  profile.slots.push_back({media::MediaKind::QuickDisk,
                           static_cast<std::uint32_t>(USE_QUICK_DISK)});
#endif
#ifdef USE_COMPACT_DISC
  profile.slots.push_back({media::MediaKind::CompactDisc,
                           static_cast<std::uint32_t>(USE_COMPACT_DISC)});
#endif
#ifdef USE_LASER_DISC
  profile.slots.push_back({media::MediaKind::LaserDisc,
                           static_cast<std::uint32_t>(USE_LASER_DISC)});
#endif
#ifdef USE_BUBBLE
  profile.slots.push_back({media::MediaKind::Bubble,
                           static_cast<std::uint32_t>(USE_BUBBLE)});
#endif
  return profile;
}

media::IMediaPort* MacX1Vm::media_port() {
  return impl_->media_port.get();
}

const media::IMediaPort* MacX1Vm::media_port() const {
  return impl_->media_port.get();
}

MacVmMediaActivity MacX1Vm::query_media_activity(media::MediaKind kind,
                                                 std::uint32_t slot) const {
  MacVmMediaActivity act;
  if (impl_->emu == nullptr || slot >= 32u) return act;
  [[maybe_unused]] const std::uint32_t bit = 1u << slot;
  switch (kind) {
    case media::MediaKind::Floppy: {
#ifdef USE_FLOPPY_DISK
      if (slot < static_cast<std::uint32_t>(USE_FLOPPY_DISK)) {
#if defined(NEO_MACHINE_DEVICE_MB8877)
        if (impl_->fdc != nullptr) {
          // The medium class is the core FDC's own classification of the
          // inserted image, and the access state is the FDC access pulse:
          // it is set only by an actual transfer or seek and is cleared by
          // reading it, so the lamp shows the access color only while the
          // access lasts and returns to the idle color afterwards
          // (TEM-0144; the motor-based query above latches instead).
          switch (impl_->fdc->get_media_type(static_cast<int>(slot))) {
            case MEDIA_TYPE_2D:
            case MEDIA_TYPE_2DD:
              act.medium_class = media::FloppyMediumClass::Low;
              break;
            case MEDIA_TYPE_2HD:
            case MEDIA_TYPE_144:
              act.medium_class = media::FloppyMediumClass::High;
              break;
            default:
              act.medium_class = media::FloppyMediumClass::Unknown;
              break;
          }
          const auto now = std::chrono::steady_clock::now();
          if (!impl_->fdc_access_valid ||
              now - impl_->fdc_access_at > std::chrono::milliseconds(8)) {
            impl_->fdc_access_mask =
                impl_->fdc->read_signal(SIG_MB8877_ACCESS);
            impl_->fdc_access_at = now;
            impl_->fdc_access_valid = true;
          }
          act.accessed = (impl_->fdc_access_mask & bit) != 0u;
          act.loading = act.accessed;
          act.indicator_green = true;
        } else
#endif
        {
          act.loading = (impl_->emu->is_floppy_disk_accessed() & bit) != 0u;
          act.indicator_green =
              (impl_->emu->floppy_disk_indicator_color() & bit) == 0u;
        }
      }
#endif
      break;
    }
    case media::MediaKind::HardDisk: {
#ifdef USE_HARD_DISK
      if (slot < static_cast<std::uint32_t>(USE_HARD_DISK)) {
        act.loading = (impl_->emu->is_hard_disk_accessed() & bit) != 0u;
        act.indicator_green = true;
      }
#endif
      break;
    }
    case media::MediaKind::QuickDisk: {
#ifdef USE_QUICK_DISK
      if (slot < static_cast<std::uint32_t>(USE_QUICK_DISK)) {
        act.loading = (impl_->emu->is_quick_disk_accessed() & bit) != 0u;
      }
#endif
      break;
    }
    case media::MediaKind::CompactDisc: {
#ifdef USE_COMPACT_DISC
      if (slot < static_cast<std::uint32_t>(USE_COMPACT_DISC)) {
        act.loading = (impl_->emu->is_compact_disc_accessed() & bit) != 0u;
      }
#endif
      break;
    }
    case media::MediaKind::LaserDisc: {
#ifdef USE_LASER_DISC
      if (slot < static_cast<std::uint32_t>(USE_LASER_DISC)) {
        act.loading = (impl_->emu->is_laser_disc_accessed() & bit) != 0u;
      }
#endif
      break;
    }
    case media::MediaKind::Tape:
    case media::MediaKind::Cartridge:
    case media::MediaKind::MemoryCard:
    case media::MediaKind::Bubble:
      break;
  }
  return act;
}

bool MacX1Vm::is_floppy_disk_inserted(int drv) const {
#ifdef USE_FLOPPY_DISK
  if (impl_->emu == nullptr || drv < 0 || drv >= USE_FLOPPY_DISK) return false;
  return impl_->emu->is_floppy_disk_inserted(drv);
#else
  (void)drv;
  return false;
#endif
}

int MacX1Vm::floppy_d88_bank_count(int drv) const {
#ifdef USE_FLOPPY_DISK
  if (impl_->emu == nullptr || drv < 0 || drv >= USE_FLOPPY_DISK) return 0;
  return impl_->emu->d88_file[drv].bank_num;
#else
  (void)drv;
  return 0;
#endif
}

int MacX1Vm::floppy_d88_current_bank(int drv) const {
#ifdef USE_FLOPPY_DISK
  if (impl_->emu == nullptr || drv < 0 || drv >= USE_FLOPPY_DISK) return -1;
  return impl_->emu->d88_file[drv].cur_bank;
#else
  (void)drv;
  return -1;
#endif
}

std::uint32_t MacX1Vm::main_cpu_pc() const {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return 0;
  DEVICE* cpu = impl_->emu->get_vm()->get_cpu(0);
  return cpu != nullptr ? cpu->get_pc() : 0;
}

std::uint32_t MacX1Vm::main_cpu_next_pc() const {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return 0;
  DEVICE* cpu = impl_->emu->get_vm()->get_cpu(0);
  return cpu != nullptr ? cpu->get_next_pc() : 0;
}

std::uint32_t MacX1Vm::event_clock() const {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return 0;
  DEVICE* cpu = impl_->emu->get_vm()->get_cpu(0);
  return cpu != nullptr ? cpu->get_current_clock() : 0;
}

int MacX1Vm::emu_sound_rate() const {
  return impl_->emu != nullptr ? impl_->emu->get_sound_rate() : 0;
}

ISoundSource* MacX1Vm::sound_source() {
  return impl_->sound_source.get();
}

std::vector<std::string> MacX1Vm::sound_device_names() const {
#ifdef USE_SOUND_VOLUME
  // USE_SOUND_VOLUME bounds the persisted mixer slots. Like VolumeWndProc,
  // use the caption prefix for those indices; a core may name additional
  // channels that are not exposed by its config or volume dialog.
  // BX-1 reserves two persisted slots but names/implements only channel zero.
  // Expose only the declared caption prefix, never read beyond the array or
  // invent a mixer device for the spare persisted slot.
  constexpr auto count = std::min<std::size_t>(USE_SOUND_VOLUME,
      sizeof(sound_device_caption) / sizeof(sound_device_caption[0]));
  return {sound_device_caption, sound_device_caption + count};
#else
  return {};
#endif
}

Result<MacSoundDeviceVolume> MacX1Vm::sound_device_volume(std::size_t device) const {
#ifdef USE_SOUND_VOLUME
  if (device >= USE_SOUND_VOLUME ||
      device >= sizeof(sound_device_caption) / sizeof(sound_device_caption[0])) {
    return {invalid("sound device index is out of range"), std::nullopt};
  }
  return {Status{}, MacSoundDeviceVolume{
                        config.sound_volume_l[device], config.sound_volume_r[device]}};
#else
  (void)device;
  return {Status{Status::Unsupported, "the core has no device volume controls"}, std::nullopt};
#endif
}

Status MacX1Vm::set_sound_device_volume(std::size_t device,
                                        MacSoundDeviceVolume volume) {
#ifdef USE_SOUND_VOLUME
  if (device >= USE_SOUND_VOLUME ||
      device >= sizeof(sound_device_caption) / sizeof(sound_device_caption[0]))
    return invalid("sound device index is out of range");
  if (impl_->emu == nullptr) return {Status::Unavailable, "the core VM is unavailable"};
  // Match the generated Mac INI loader and the original Windows dialog range.
  config.sound_volume_l[device] = std::clamp(volume.left_db, -40, 0);
  config.sound_volume_r[device] = std::clamp(volume.right_db, -40, 0);
  impl_->emu->set_sound_device_volume(static_cast<int>(device),
                                      config.sound_volume_l[device],
                                      config.sound_volume_r[device]);
  return {};
#else
  (void)device;
  (void)volume;
  return {Status::Unsupported, "the core has no device volume controls"};
#endif
}

std::uint32_t MacX1Vm::sound_sample_rate() const {
  const int rate = impl_->emu != nullptr ? impl_->emu->get_sound_rate() : 0;
  if (rate > 0) return static_cast<std::uint32_t>(rate);
  if (impl_->osd != nullptr && impl_->osd->get_sound_rate() > 0) {
    return static_cast<std::uint32_t>(impl_->osd->get_sound_rate());
  }
  return 48000u;
}

std::uint32_t MacX1Vm::sound_chunk_frames() const {
  if (impl_->osd != nullptr && impl_->osd->get_sound_samples() > 0) {
    return static_cast<std::uint32_t>(impl_->osd->get_sound_samples());
  }
  return 1024u;
}

void MacX1Vm::attach_sound_sink(IMacSound* sound) {
  if (impl_->osd == nullptr) return;
  if (sound == nullptr) {
    impl_->osd->set_sound_hooks(nullptr, nullptr, nullptr, nullptr);
  } else {
    // Match Android semantics (src/emu.cpp:1606): only update_sound pulls PCM
    // from the core, while mute and lifecycle stop/start are controlled by the
    // shell and SOUND icon rather than permanently latched by core reset/config.
    impl_->osd->set_sound_hooks(sound, &on_core_osd_update_sound, nullptr, nullptr);
  }
}

std::string MacX1Vm::config_name() const { return std::string(CONFIG_NAME); }

bool MacX1Vm::uses_generated_config() const {
#if defined(NEO_MAC_USING_GENERATED_CONFIG)
  return true;
#else
  return false;
#endif
}

std::string MacX1Vm::config_file_path() const { return impl_->config_path; }

Status MacX1Vm::load_core_config(const std::string& path) {
  if (path.empty()) return invalid("the config file path is empty");
  load_config(path.c_str());
  impl_->config_path = path;
  if (impl_->emu != nullptr) {
    impl_->emu->update_config();
#ifdef USE_SOUND_VOLUME
    // update_config alone does not reapply mixer levels on a running VM.
    for (int i = 0; i < USE_SOUND_VOLUME; ++i) {
      impl_->emu->set_sound_device_volume(i, config.sound_volume_l[i], config.sound_volume_r[i]);
    }
#endif
  }
  return Status{};
}

Status MacX1Vm::save_core_config(const std::string& path) const {
  if (path.empty()) return invalid("the config file path is empty");
  save_config(path.c_str());
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) {
    return Status{Status::Unavailable, "generated save_config did not write the ini file"};
  }
  return Status{};
}

int MacX1Vm::device_menu_radio_limit(const std::string& field) const {
  if (field == "cpu_power") return 5;
#ifdef USE_BOOT_MODE
  if (field == "boot_mode") return USE_BOOT_MODE;
#endif
#ifdef USE_CPU_TYPE
  if (field == "cpu_type") return USE_CPU_TYPE;
#endif
#ifdef USE_DEVICE_TYPE
  if (field == "device_type") return USE_DEVICE_TYPE;
#endif
#ifdef USE_DRIVE_TYPE
  if (field == "drive_type") return USE_DRIVE_TYPE;
#endif
#ifdef USE_KEYBOARD_TYPE
  if (field == "keyboard_type") return USE_KEYBOARD_TYPE;
#endif
#ifdef USE_MOUSE_TYPE
  if (field == "mouse_type") return USE_MOUSE_TYPE;
#endif
#ifdef USE_JOYSTICK_TYPE
  if (field == "joystick_type") return USE_JOYSTICK_TYPE;
#endif
#ifdef USE_SOUND_TYPE
  if (field == "sound_type") return USE_SOUND_TYPE;
#endif
#ifdef USE_MONITOR_TYPE
  if (field == "monitor_type") return USE_MONITOR_TYPE;
#endif
#ifdef USE_PRINTER_TYPE
  if (field == "printer_type") return USE_PRINTER_TYPE;
#endif
#ifdef USE_SERIAL_TYPE
  if (field == "serial_type") return USE_SERIAL_TYPE;
#endif
  return 0;
}

bool MacX1Vm::read_core_config_int(const std::string& field,
                                   std::int32_t* value) const {
  if (value == nullptr) return false;
  [[maybe_unused]] int bit = 0;
#ifdef USE_BOOT_MODE
  if (field == "boot_mode") { *value = config.boot_mode; return true; }
#endif
#ifdef USE_CPU_TYPE
  if (field == "cpu_type") { *value = config.cpu_type; return true; }
#endif
#ifdef USE_DEVICE_TYPE
  if (field == "device_type") { *value = config.device_type; return true; }
#endif
#ifdef USE_MOUSE_TYPE
  if (field == "mouse_type") { *value = config.mouse_type; return true; }
#endif
#ifdef USE_JOYSTICK_TYPE
  if (field == "joystick_type") { *value = config.joystick_type; return true; }
#endif
#ifdef USE_DIPSWITCH
  if (parse_indexed_field(field, "dipswitch_bit_", 32, &bit)) {
    *value = (static_cast<std::uint32_t>(config.dipswitch) & (std::uint32_t{1} << bit)) != 0;
    return true;
  }
#endif
#ifdef USE_OPTION_SWITCH
  if (parse_indexed_field(field, "option_switch_bit_", 32, &bit)) {
    *value = (static_cast<std::uint32_t>(config.option_switch) & (std::uint32_t{1} << bit)) != 0;
    return true;
  }
#endif
#ifdef USE_DRIVE_TYPE
  if (field == "drive_type") { *value = config.drive_type; return true; }
#endif
#ifdef USE_KEYBOARD_TYPE
  if (field == "keyboard_type") { *value = config.keyboard_type; return true; }
#endif
#ifdef USE_SOUND_TYPE
  if (field == "sound_type") { *value = config.sound_type; return true; }
#endif
#ifdef USE_MONITOR_TYPE
  if (field == "monitor_type") { *value = config.monitor_type; return true; }
#endif
#ifdef USE_SCANLINE
  if (field == "scan_line") { *value = config.scan_line ? 1 : 0; return true; }
  if (field == "scan_line_auto") { *value = config.scan_line_auto ? 1 : 0; return true; }
#endif
#ifdef USE_PRINTER_TYPE
  if (field == "printer_type") { *value = config.printer_type; return true; }
#endif
#ifdef USE_SERIAL_TYPE
  if (field == "serial_type") { *value = config.serial_type; return true; }
#endif
  if (field == "compress_state") { *value = config.compress_state ? 1 : 0; return true; }
  if (field == "cpu_power") { *value = config.cpu_power; return true; }
  if (field == "full_speed") { *value = config.full_speed ? 1 : 0; return true; }
  if (field == "drive_vm_in_opecode") { *value = config.drive_vm_in_opecode ? 1 : 0; return true; }
  if (field == "window_mode") { *value = config.window_mode; return true; }
  if (field == "window_stretch_type") { *value = config.window_stretch_type; return true; }
  if (field == "fullscreen_stretch_type") { *value = config.fullscreen_stretch_type; return true; }
  if (field == "rotate_type") { *value = config.rotate_type; return true; }
#ifdef USE_SCREEN_FILTER
  if (field == "filter_type") { *value = config.filter_type; return true; }
#endif
  if (field == "sound_frequency") { *value = config.sound_frequency; return true; }
  if (field == "sound_latency") { *value = config.sound_latency; return true; }
  if (field == "sound_strict_rendering") { *value = config.sound_strict_rendering ? 1 : 0; return true; }
#ifdef USE_FLOPPY_DISK
  if (field == "sound_noise_fdd") { *value = config.sound_noise_fdd ? 1 : 0; return true; }
#endif
#ifdef USE_TAPE
  if (field == "sound_noise_cmt") { *value = config.sound_noise_cmt ? 1 : 0; return true; }
  if (field == "sound_tape_signal") { *value = config.sound_tape_signal ? 1 : 0; return true; }
  if (field == "sound_tape_voice") { *value = config.sound_tape_voice ? 1 : 0; return true; }
#endif
#ifdef USE_JOYSTICK
  if (field == "use_joy_to_key") { *value = config.use_joy_to_key ? 1 : 0; return true; }
  if (field == "joy_to_key_type") { *value = config.joy_to_key_type; return true; }
  if (field == "joy_to_key_numpad5") { *value = config.joy_to_key_numpad5 ? 1 : 0; return true; }
#endif
#ifdef USE_AUTO_KEY
  if (field == "romaji_to_kana") { *value = config.romaji_to_kana ? 1 : 0; return true; }
#endif
  if (field == "print_statistics") { *value = config.print_statistics ? 1 : 0; return true; }
  if (field == "special_debug_fdc") { *value = config.special_debug_fdc ? 1 : 0; return true; }
  // TEM-0255: the dipswitch of the machine carries the PCG bit the system
  // icon of the PCG toggles (src/Android/android_main.cpp, switchPCG).
#ifdef USE_DIPSWITCH
  if (field == "dipswitch") { *value = static_cast<std::int32_t>(config.dipswitch); return true; }
#endif

  [[maybe_unused]] int idx = 0;
  // TEM-0291: the pad and the button of the assignment of the buttons.
  // TEM-0294: the two are read only under USE_JOYSTICK, so the machines
  // without a joystick do not use them.
  [[maybe_unused]] int joy_pad = 0;
  [[maybe_unused]] int joy_button = 0;
#ifdef USE_FLOPPY_DISK
  if (parse_indexed_field(field, "floppy_write_protected_", USE_FLOPPY_DISK, &idx)) {
    if (impl_->emu == nullptr || !impl_->emu->is_floppy_disk_inserted(idx)) return false;
    *value = impl_->emu->is_floppy_disk_protected(idx) ? 1 : 0;
    return true;
  }
  if (parse_indexed_field(field, "correct_disk_timing_", USE_FLOPPY_DISK, &idx)) {
    *value = config.correct_disk_timing[idx] ? 1 : 0;
    return true;
  }
  if (parse_indexed_field(field, "ignore_disk_crc_", USE_FLOPPY_DISK, &idx)) {
    *value = config.ignore_disk_crc[idx] ? 1 : 0;
    return true;
  }
#endif
#ifdef USE_TAPE
  if (parse_indexed_field(field, "wave_shaper_", USE_TAPE, &idx)) {
    *value = config.wave_shaper[idx] ? 1 : 0;
    return true;
  }
  if (parse_indexed_field(field, "direct_load_mzt_", USE_TAPE, &idx)) {
    *value = config.direct_load_mzt[idx] ? 1 : 0;
    return true;
  }
  if (parse_indexed_field(field, "baud_high_", USE_TAPE, &idx)) {
    *value = config.baud_high[idx] ? 1 : 0;
    return true;
  }
#endif
#ifdef USE_SOUND_VOLUME
  if (parse_indexed_field(field, "sound_volume_l_", USE_SOUND_VOLUME, &idx)) {
    *value = config.sound_volume_l[idx];
    return true;
  }
  if (parse_indexed_field(field, "sound_volume_r_", USE_SOUND_VOLUME, &idx)) {
    *value = config.sound_volume_r[idx];
    return true;
  }
#endif
#ifdef USE_JOYSTICK
  if (parse_indexed_field(field, "joy_to_key_buttons_", 16, &idx)) {
    *value = config.joy_to_key_buttons[idx];
    return true;
  }
  // TEM-0291: the assignment of the buttons of a pad of the machine
  // (`joy_buttons`, the shape the core reads, src/emu.cpp:1470-1495).
  // The field name carries the pad and the button: "joy_buttons_{pad}_{button}".
  if (parse_joy_buttons_field(field, &joy_pad, &joy_button)) {
    *value = config.joy_buttons[joy_pad][joy_button];
    return true;
  }
#endif
  return false;
}

bool MacX1Vm::write_core_config_int(const std::string& field,
                                    std::int32_t value) {
  [[maybe_unused]] int bit = 0;
#ifdef USE_BOOT_MODE
  if (field == "boot_mode") { config.boot_mode = value; return true; }
#endif
#ifdef USE_CPU_TYPE
  if (field == "cpu_type") { config.cpu_type = value; return true; }
#endif
#ifdef USE_DEVICE_TYPE
  if (field == "device_type") { config.device_type = value; return true; }
#endif
#ifdef USE_MOUSE_TYPE
  if (field == "mouse_type") { config.mouse_type = value; return true; }
#endif
#ifdef USE_JOYSTICK_TYPE
  if (field == "joystick_type") { config.joystick_type = value; return true; }
#endif
#ifdef USE_DIPSWITCH
  if (parse_indexed_field(field, "dipswitch_bit_", 32, &bit)) {
    const auto mask = std::uint32_t{1} << bit;
    auto bits = static_cast<std::uint32_t>(config.dipswitch);
    config.dipswitch = value != 0 ? (bits | mask) : (bits & ~mask);
    return true;
  }
#endif
#ifdef USE_OPTION_SWITCH
  if (parse_indexed_field(field, "option_switch_bit_", 32, &bit)) {
    const auto mask = std::uint32_t{1} << bit;
    auto bits = static_cast<std::uint32_t>(config.option_switch);
    config.option_switch = value != 0 ? (bits | mask) : (bits & ~mask);
    return true;
  }
#endif
#ifdef USE_DRIVE_TYPE
  if (field == "drive_type") { config.drive_type = value; return true; }
#endif
#ifdef USE_KEYBOARD_TYPE
  if (field == "keyboard_type") { config.keyboard_type = value; return true; }
#endif
#ifdef USE_SOUND_TYPE
  if (field == "sound_type") { config.sound_type = value; return true; }
#endif
#ifdef USE_MONITOR_TYPE
  if (field == "monitor_type") { config.monitor_type = value; return true; }
#endif
#ifdef USE_SCANLINE
  if (field == "scan_line") { config.scan_line = (value != 0); return true; }
  if (field == "scan_line_auto") { config.scan_line_auto = (value != 0); return true; }
#endif
#ifdef USE_PRINTER_TYPE
  if (field == "printer_type") { config.printer_type = value; return true; }
#endif
#ifdef USE_SERIAL_TYPE
  if (field == "serial_type") { config.serial_type = value; return true; }
#endif
  if (field == "compress_state") { config.compress_state = (value != 0); return true; }
  if (field == "cpu_power") { config.cpu_power = value; return true; }
  if (field == "full_speed") { config.full_speed = (value != 0); return true; }
  if (field == "drive_vm_in_opecode") { config.drive_vm_in_opecode = (value != 0); return true; }
  if (field == "window_mode") { config.window_mode = value; return true; }
  if (field == "window_stretch_type") { config.window_stretch_type = value; return true; }
  if (field == "fullscreen_stretch_type") { config.fullscreen_stretch_type = value; return true; }
  if (field == "rotate_type") { config.rotate_type = value; return true; }
#ifdef USE_SCREEN_FILTER
  if (field == "filter_type") { config.filter_type = value; return true; }
#endif
  if (field == "sound_frequency") { config.sound_frequency = value; return true; }
  if (field == "sound_latency") { config.sound_latency = value; return true; }
  if (field == "sound_strict_rendering") { config.sound_strict_rendering = (value != 0); return true; }
#ifdef USE_FLOPPY_DISK
  if (field == "sound_noise_fdd") { config.sound_noise_fdd = (value != 0); return true; }
#endif
#ifdef USE_TAPE
  if (field == "sound_noise_cmt") { config.sound_noise_cmt = (value != 0); return true; }
  if (field == "sound_tape_signal") { config.sound_tape_signal = (value != 0); return true; }
  if (field == "sound_tape_voice") { config.sound_tape_voice = (value != 0); return true; }
#endif
#ifdef USE_JOYSTICK
  if (field == "use_joy_to_key") { config.use_joy_to_key = (value != 0); return true; }
  if (field == "joy_to_key_type") { config.joy_to_key_type = value; return true; }
  if (field == "joy_to_key_numpad5") { config.joy_to_key_numpad5 = (value != 0); return true; }
#endif
#ifdef USE_AUTO_KEY
  if (field == "romaji_to_kana") { config.romaji_to_kana = (value != 0); return true; }
#endif
  if (field == "print_statistics") { config.print_statistics = (value != 0); return true; }
  if (field == "special_debug_fdc") { config.special_debug_fdc = (value != 0); return true; }
  // TEM-0255: the dipswitch of the machine carries the PCG bit the system
  // icon of the PCG toggles (src/Android/android_main.cpp, switchPCG).
#ifdef USE_DIPSWITCH
  if (field == "dipswitch") {
    config.dipswitch = static_cast<std::uint32_t>(value);
    return true;
  }
#endif

  [[maybe_unused]] int idx = 0;
  // TEM-0291: the pad and the button of the assignment of the buttons.
  // TEM-0294: the two are read only under USE_JOYSTICK, so the machines
  // without a joystick do not use them.
  [[maybe_unused]] int joy_pad = 0;
  [[maybe_unused]] int joy_button = 0;
#ifdef USE_FLOPPY_DISK
  if (parse_indexed_field(field, "floppy_write_protected_", USE_FLOPPY_DISK, &idx)) {
    if (impl_->emu == nullptr || !impl_->emu->is_floppy_disk_inserted(idx)) return false;
    impl_->emu->is_floppy_disk_protected(idx, value != 0);
    return true;
  }
  if (parse_indexed_field(field, "correct_disk_timing_", USE_FLOPPY_DISK, &idx)) {
    config.correct_disk_timing[idx] = (value != 0);
    return true;
  }
  if (parse_indexed_field(field, "ignore_disk_crc_", USE_FLOPPY_DISK, &idx)) {
    config.ignore_disk_crc[idx] = (value != 0);
    return true;
  }
#endif
#ifdef USE_TAPE
  if (parse_indexed_field(field, "wave_shaper_", USE_TAPE, &idx)) {
    config.wave_shaper[idx] = (value != 0);
    return true;
  }
  if (parse_indexed_field(field, "direct_load_mzt_", USE_TAPE, &idx)) {
    config.direct_load_mzt[idx] = (value != 0);
    return true;
  }
  if (parse_indexed_field(field, "baud_high_", USE_TAPE, &idx)) {
    config.baud_high[idx] = (value != 0);
    return true;
  }
#endif
#ifdef USE_SOUND_VOLUME
  if (parse_indexed_field(field, "sound_volume_l_", USE_SOUND_VOLUME, &idx)) {
    config.sound_volume_l[idx] = value;
    return true;
  }
  if (parse_indexed_field(field, "sound_volume_r_", USE_SOUND_VOLUME, &idx)) {
    config.sound_volume_r[idx] = value;
    return true;
  }
#endif
#ifdef USE_JOYSTICK
  if (parse_indexed_field(field, "joy_to_key_buttons_", 16, &idx)) {
    config.joy_to_key_buttons[idx] = value;
    return true;
  }
  // TEM-0291: the assignment of the buttons of a pad of the machine.
  if (parse_joy_buttons_field(field, &joy_pad, &joy_button)) {
    config.joy_buttons[joy_pad][joy_button] = value;
    return true;
  }
#endif
  return false;
}

bool MacX1Vm::read_core_config_string([[maybe_unused]] const std::string& field,
                                      std::string* value) const {
  if (value == nullptr) return false;
#ifdef USE_FLOPPY_DISK
  if (field == "initial_floppy_disk_dir") {
    *value = config.initial_floppy_disk_dir;
    return true;
  }
#endif
#ifdef USE_HARD_DISK
  if (field == "initial_hard_disk_dir") {
    *value = config.initial_hard_disk_dir;
    return true;
  }
  [[maybe_unused]] int idx = 0;
  if (parse_indexed_field(field, "last_hard_disk_path_", USE_HARD_DISK, &idx)) {
    *value = config.last_hard_disk_path[idx];
    return true;
  }
#endif
#ifdef USE_TAPE
  if (field == "initial_tape_dir") {
    *value = config.initial_tape_dir;
    return true;
  }
#endif
#ifdef USE_PRINTER
  if (field == "printer_dll_path") {
    *value = config.printer_dll_path;
    return true;
  }
#endif
  return false;
}

bool MacX1Vm::write_core_config_string([[maybe_unused]] const std::string& field,
                                       [[maybe_unused]] const std::string& value) {
#ifdef USE_FLOPPY_DISK
  if (field == "initial_floppy_disk_dir") {
    std::snprintf(config.initial_floppy_disk_dir, _MAX_PATH, "%s", value.c_str());
    return true;
  }
#endif
#ifdef USE_HARD_DISK
  if (field == "initial_hard_disk_dir") {
    std::snprintf(config.initial_hard_disk_dir, _MAX_PATH, "%s", value.c_str());
    return true;
  }
  [[maybe_unused]] int idx = 0;
  if (parse_indexed_field(field, "last_hard_disk_path_", USE_HARD_DISK, &idx)) {
    std::snprintf(config.last_hard_disk_path[idx], _MAX_PATH, "%s", value.c_str());
    return true;
  }
#endif
#ifdef USE_TAPE
  if (field == "initial_tape_dir") {
    std::snprintf(config.initial_tape_dir, _MAX_PATH, "%s", value.c_str());
    return true;
  }
#endif
#ifdef USE_PRINTER
  if (field == "printer_dll_path") {
    std::snprintf(config.printer_dll_path, _MAX_PATH, "%s", value.c_str());
    return true;
  }
#endif
  return false;
}

Status MacX1Vm::apply_core_config() {
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  impl_->emu->update_config();
  return Status{};
}

namespace {

std::string to_lower_ascii(const std::string& input) {
  std::string out = input;
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
}

std::string canonical_device_key(DEVICE* device, bool is_primary_cpu) {
  if (is_primary_cpu) return "main";
  const char* raw_name = device != nullptr ? device->get_device_name() : nullptr;
  const std::string lower = to_lower_ascii(raw_name != nullptr ? std::string(raw_name) : std::string());
  if (lower.find("vram") != std::string::npos || lower.find("i/o bus") != std::string::npos) {
    return "vram";
  }
  if (lower.find("ay-3-891") != std::string::npos || lower.find("psg") != std::string::npos) {
    return "psg";
  }
  if (lower.find("ym2151") != std::string::npos) {
    if (lower.find("#2") != std::string::npos) return "opm2";
    return "opm1";
  }
  return "dev:" + std::to_string(device != nullptr ? device->this_device_id : -1);
}

struct ResolvedCoreMemoryDevice {
  DEVICE* device = nullptr;
  std::string key;
  std::string device_name;
  std::uint64_t size_bytes = 0;
};

bool device_matches_key(DEVICE* device,
                        bool is_primary_cpu,
                        const std::string& canonical_key,
                        const std::string& requested_lower) {
  if (requested_lower.empty()) return is_primary_cpu;
  if (requested_lower == canonical_key) return true;
  if (is_primary_cpu &&
      (requested_lower == "cpu0" || requested_lower == "cpu" ||
       requested_lower == "memory" || requested_lower == "ram")) {
    return true;
  }
  if (canonical_key == "vram" &&
      (requested_lower == "iobus" || requested_lower == "i/o bus (vram)")) {
    return true;
  }
  if (canonical_key == "psg" && requested_lower == "ay_3_891x") {
    return true;
  }
  const std::string id_key = "dev:" + std::to_string(device->this_device_id);
  if (requested_lower == id_key) return true;
  const char* raw_name = device->get_device_name();
  if (raw_name != nullptr && requested_lower == to_lower_ascii(raw_name)) {
    return true;
  }
  return false;
}

Status capture_serialized_device_state(DEVICE* device, ByteBuffer* out) {
  if (device == nullptr || out == nullptr) {
    return Status{Status::InvalidArgument, "device state capture requires a device and output"};
  }
  out->clear();
  char path[] = "/tmp/neocscp-device-state-XXXXXX";
  const int fd = ::mkstemp(path);
  if (fd < 0) {
    return Status{Status::Unavailable, "failed to create temporary device state file"};
  }
  ::close(fd);

  FILEIO writer;
  if (!writer.Fopen(path, FILEIO_WRITE_BINARY)) {
    std::remove(path);
    return Status{Status::Unavailable, "failed to open temporary device state file for writing"};
  }
  const bool saved = device->process_state(&writer, false);
  writer.Fclose();
  if (!saved) {
    std::remove(path);
    return Status{Status::Unavailable, "DEVICE::process_state failed while saving device state"};
  }

  FILEIO reader;
  if (!reader.Fopen(path, FILEIO_READ_BINARY)) {
    std::remove(path);
    return Status{Status::Unavailable, "failed to open temporary device state file for reading"};
  }
  const long length = reader.FileLength();
  if (length < 0 || static_cast<unsigned long long>(length) >
                        static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
    reader.Fclose();
    std::remove(path);
    return Status{Status::Unavailable, "serialized device state has an invalid length"};
  }
  out->resize(static_cast<std::size_t>(length));
  const std::size_t read_count = length > 0
                                     ? reader.Fread(out->data(), 1u, out->size())
                                     : 0u;
  reader.Fclose();
  std::remove(path);
  if (read_count != out->size()) {
    out->clear();
    return Status{Status::Unavailable, "failed to read complete serialized device state"};
  }
  return Status{};
}

} // namespace

Generation MacX1Vm::memory_generation() const {
  return impl_->memory_generation;
}

std::vector<MacVmMemoryTarget> MacX1Vm::list_memory_targets() const {
  std::vector<MacVmMemoryTarget> targets;
#ifdef USE_DEBUGGER
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) {
    return targets;
  }
  VM_TEMPLATE* vm = impl_->emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  if (primary_cpu != nullptr && primary_cpu->is_debugger_available()) {
    const std::uint64_t space = primary_cpu->get_debug_data_addr_space();
    if (space > 0) {
      MacVmMemoryTarget t;
      t.key = "main";
      t.device_name = primary_cpu->get_device_name() != nullptr
                          ? std::string(primary_cpu->get_device_name())
                          : std::string("CPU0");
      t.device_id = primary_cpu->this_device_id;
      t.size_bytes = space;
      t.is_cpu = true;
      targets.push_back(std::move(t));
    }
  }
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    if (dev == primary_cpu) continue;
    if (dynamic_cast<I8255*>(dev) != nullptr) {
      MacVmMemoryTarget io;
      io.key = "dev:" + std::to_string(dev->this_device_id) + ".io";
      io.device_name = dev->get_device_name() != nullptr
                           ? std::string(dev->get_device_name())
                           : std::string("8255 PIO");
      io.device_id = dev->this_device_id;
      io.size_bytes = 4;
      io.address_space = "io";
      io.read_requires_side_effects = true;
      targets.push_back(std::move(io));
    }
    if (!dev->is_debugger_available()) continue;
    const std::uint64_t space = dev->get_debug_data_addr_space();
    // Devices that do not override get_debug_data_addr_mask/space report 1.
    if (space <= 1 && !dev->is_cpu()) continue;
    MacVmMemoryTarget t;
    t.key = canonical_device_key(dev, false);
    t.device_name = dev->get_device_name() != nullptr
                        ? std::string(dev->get_device_name())
                        : std::string("Device");
    t.device_id = dev->this_device_id;
    t.size_bytes = space;
    t.is_cpu = dev->is_cpu();
    targets.push_back(std::move(t));
  }
#endif
  if (impl_->emu != nullptr && impl_->emu->get_vm() != nullptr) {
    VM_TEMPLATE* vm = impl_->emu->get_vm();
    for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
      ByteBuffer state;
      const Status captured = capture_serialized_device_state(dev, &state);
      if (!captured.ok() || state.empty()) continue;
      MacVmMemoryTarget target;
      target.key = "dev:" + std::to_string(dev->this_device_id) + ".state";
      target.device_name = dev->get_device_name() != nullptr
                               ? std::string(dev->get_device_name())
                               : std::string("DEVICE");
      target.device_id = dev->this_device_id;
      target.size_bytes = state.size();
      target.address_space = "serialized_state";
      targets.push_back(std::move(target));
    }
  }
  return targets;
}

std::vector<MacVmRawDevice> MacX1Vm::list_raw_devices() const {
  std::vector<MacVmRawDevice> devices;
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return devices;

  VM_TEMPLATE* vm = impl_->emu->get_vm();
  const std::vector<MacVmMemoryTarget> targets = list_memory_targets();
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    MacVmRawDevice raw;
    raw.instance_key = "dev:" + std::to_string(dev->this_device_id);
    raw.device_name = dev->get_device_name() != nullptr
                          ? std::string(dev->get_device_name())
                          : std::string("DEVICE");
    raw.device_id = dev->this_device_id;
#ifdef USE_DEBUGGER
    raw.is_cpu = dev->is_cpu();
    std::array<_TCHAR, 8192> state_text{};
    if (dev->get_debug_regs_info(state_text.data(), state_text.size())) {
      raw.state_values =
          parse_mac_debug_state_values(std::string(state_text.data()));
    }
#endif
    for (const MacVmMemoryTarget& target : targets) {
      if (target.device_id == dev->this_device_id) {
        raw.memory_spaces.push_back(target);
      }
    }
    if (raw.memory_spaces.empty() && raw.state_values.empty()) {
      ByteBuffer state;
      const Status captured = capture_serialized_device_state(dev, &state);
      raw.no_readable_state_reason =
          captured.ok()
              ? "Core exposes no readable raw address space or named debugger state, and device process_state produced no bytes."
              : "Core exposes no readable raw address space or named debugger state; device process_state serialization failed: " +
                    captured.detail;
    }
    devices.push_back(std::move(raw));
  }
  return devices;
}

MacVmNamedStateReadResult MacX1Vm::read_named_state_value(
    const std::string& device_key, const std::string& variable_name) const {
  MacVmNamedStateReadResult result;
  result.device_key = device_key;
  result.variable_name = variable_name;
  result.generation = impl_->memory_generation;
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) {
    result.status = Status{Status::Unavailable, "the core X1 VM is not built"};
    return result;
  }
#ifdef USE_DEBUGGER
  VM_TEMPLATE* vm = impl_->emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  DEVICE* selected = nullptr;
  const std::string requested_device = to_lower_ascii(device_key);
  for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
    const bool is_primary_cpu = dev == primary_cpu;
    if (device_matches_key(dev, is_primary_cpu,
                           canonical_device_key(dev, is_primary_cpu),
                           requested_device)) {
      selected = dev;
      break;
    }
  }
  if (selected == nullptr) {
    result.status = Status{Status::Unavailable,
                           "unknown raw device instance: " + device_key};
    return result;
  }
  result.device_name = selected->get_device_name() != nullptr
                           ? std::string(selected->get_device_name())
                           : std::string("DEVICE");
  std::array<_TCHAR, 8192> state_text{};
  if (!selected->get_debug_regs_info(state_text.data(), state_text.size())) {
    result.status = Status{Status::Unavailable,
                           "device exposes no named debugger state values"};
    return result;
  }
  const std::vector<MacVmNamedStateValue> values =
      parse_mac_debug_state_values(std::string(state_text.data()));
  const std::string requested_name = to_lower_ascii(variable_name);
  for (const MacVmNamedStateValue& value : values) {
    if (to_lower_ascii(value.name) == requested_name) {
      result.variable_name = value.name;
      result.value = value.value;
      result.status = Status{};
      return result;
    }
  }
  result.status = Status{Status::Unavailable,
                         "named debugger state value not found: " + variable_name};
  return result;
#else
  result.status = Status{Status::Unsupported,
                         "the core VM was built without USE_DEBUGGER"};
  return result;
#endif
}

MacVmRawReadResult MacX1Vm::read_raw_memory(const std::string& target_key,
                                            std::uint64_t offset_bytes,
                                            std::uint64_t length_bytes) const {
  return read_raw_memory_with_options(target_key, offset_bytes, length_bytes, false);
}

MacVmRawReadResult MacX1Vm::read_raw_memory_with_options(
    const std::string& target_key, std::uint64_t offset_bytes,
    std::uint64_t length_bytes, bool permit_side_effects) const {
  MacVmRawReadResult out;
  out.logical_length_bytes = length_bytes;
  out.generation = impl_->memory_generation;
  if (length_bytes == 0) {
    out.status = invalid("raw memory read length must be greater than zero");
    return out;
  }
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) {
    out.status = Status{Status::Unavailable, "the core X1 VM is not built"};
    return out;
  }

  VM_TEMPLATE* vm = impl_->emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  const std::string requested_lower = to_lower_ascii(target_key);

  constexpr char kStateSuffix[] = ".state";
  std::string state_device_key;
  if (requested_lower.size() >= sizeof(kStateSuffix) - 1u &&
      requested_lower.compare(requested_lower.size() - (sizeof(kStateSuffix) - 1u),
                              sizeof(kStateSuffix) - 1u, kStateSuffix) == 0) {
    state_device_key = requested_lower.substr(
        0, requested_lower.size() - (sizeof(kStateSuffix) - 1u));
  }
  if (!state_device_key.empty()) {
    for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
      const bool is_primary_cpu = dev == primary_cpu;
      if (!device_matches_key(dev, is_primary_cpu,
                              canonical_device_key(dev, is_primary_cpu),
                              state_device_key)) {
        continue;
      }
      out.resolved_target_key = "dev:" + std::to_string(dev->this_device_id) + ".state";
      out.resolved_device_name = dev->get_device_name() != nullptr
                                     ? std::string(dev->get_device_name())
                                     : std::string("DEVICE");
      ByteBuffer state;
      const Status captured = capture_serialized_device_state(dev, &state);
      if (!captured.ok()) {
        out.status = captured;
        return out;
      }
      out.target_size_bytes = state.size();
      if (state.empty()) {
        out.status = Status{Status::Unavailable,
                            "device process_state exposes no serialized bytes"};
        return out;
      }
      if (offset_bytes >= state.size()) {
        out.status = invalid("serialized device state offset exceeds target size");
        return out;
      }
      const std::uint64_t available = state.size() - offset_bytes;
      const bool partial = length_bytes > available;
      const std::uint64_t to_read = partial ? available : length_bytes;
      const std::size_t begin = static_cast<std::size_t>(offset_bytes);
      const std::size_t end = begin + static_cast<std::size_t>(to_read);
      out.data.assign(state.begin() + static_cast<std::ptrdiff_t>(begin),
                      state.begin() + static_cast<std::ptrdiff_t>(end));
      out.byte_count = to_read;
      out.status = partial
                       ? Status{Status::InvalidArgument,
                                "raw serialized-state read clamped to target end (partial read; no zero-fill)"}
                       : Status{};
      return out;
    }
    out.status = Status{Status::Unavailable,
                        "unknown raw serialized-state target: " + target_key};
    return out;
  }

  // The Core has no generic I/O-space bounds API. Publish only the explicitly
  // recognized I8255's four addresses, and require opt-in because its mode 1/2
  // A/B reads can update handshake state.
  constexpr char kIoSuffix[] = ".io";
  std::string io_device_key;
  if (requested_lower.size() >= sizeof(kIoSuffix) - 1u &&
      requested_lower.compare(requested_lower.size() - (sizeof(kIoSuffix) - 1u),
                              sizeof(kIoSuffix) - 1u, kIoSuffix) == 0) {
    io_device_key = requested_lower.substr(
        0, requested_lower.size() - (sizeof(kIoSuffix) - 1u));
  }
  if (!io_device_key.empty()) {
    for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
      auto* pio = dynamic_cast<I8255*>(dev);
      const bool is_primary_cpu = dev == primary_cpu;
      if (pio == nullptr ||
          !device_matches_key(dev, is_primary_cpu,
                              canonical_device_key(dev, is_primary_cpu),
                              io_device_key)) {
        continue;
      }
      out.resolved_target_key = "dev:" + std::to_string(dev->this_device_id) + ".io";
      out.resolved_device_name = dev->get_device_name() != nullptr
                                     ? std::string(dev->get_device_name())
                                     : std::string("8255 PIO");
      out.target_size_bytes = 4u;
      if (!permit_side_effects) {
        out.status = Status{Status::Unsupported,
                           "8255 I/O reads require permit_side_effects=true"};
        return out;
      }
      if (offset_bytes >= out.target_size_bytes) {
        out.status = invalid("raw I/O read offset exceeds target address space");
        return out;
      }
      const std::uint64_t available = out.target_size_bytes - offset_bytes;
      const bool partial = length_bytes > available;
      const std::uint64_t to_read = partial ? available : length_bytes;
      out.data.resize(static_cast<std::size_t>(to_read));
      for (std::uint64_t i = 0; i < to_read; ++i) {
        out.data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
            pio->read_io8(static_cast<std::uint32_t>(offset_bytes + i)) & 0xFFu);
      }
      out.byte_count = to_read;
      out.status = partial
                       ? Status{Status::InvalidArgument,
                                "raw I/O read clamped to target address space end (partial read; no zero-fill)"}
                       : Status{};
      return out;
    }
  }

#ifdef USE_DEBUGGER
  ResolvedCoreMemoryDevice resolved;
  if (primary_cpu != nullptr && primary_cpu->is_debugger_available()) {
    const std::uint64_t space = primary_cpu->get_debug_data_addr_space();
    if (space > 0 && device_matches_key(primary_cpu, true, "main", requested_lower)) {
      resolved.device = primary_cpu;
      resolved.key = "main";
      resolved.device_name = primary_cpu->get_device_name() != nullptr
                                 ? std::string(primary_cpu->get_device_name())
                                 : std::string("CPU0");
      resolved.size_bytes = space;
    }
  }
  if (resolved.device == nullptr) {
    for (DEVICE* dev = vm->first_device; dev != nullptr; dev = dev->next_device) {
      if (dev == primary_cpu) continue;
      if (!dev->is_debugger_available()) continue;
      const std::uint64_t space = dev->get_debug_data_addr_space();
      if (space <= 1 && !dev->is_cpu()) continue;
      const std::string ckey = canonical_device_key(dev, false);
      if (device_matches_key(dev, false, ckey, requested_lower)) {
        resolved.device = dev;
        resolved.key = ckey;
        resolved.device_name = dev->get_device_name() != nullptr
                                   ? std::string(dev->get_device_name())
                                   : std::string("Device");
        resolved.size_bytes = space;
        break;
      }
    }
  }

  if (resolved.device == nullptr) {
    out.status = Status{Status::Unavailable,
                        "unknown raw memory target: " +
                            (target_key.empty() ? std::string("main") : target_key)};
    return out;
  }

  out.resolved_target_key = resolved.key;
  out.resolved_device_name = resolved.device_name;
  out.target_size_bytes = resolved.size_bytes;
  if (offset_bytes >= resolved.size_bytes) {
    out.status = invalid("raw memory read offset exceeds target address space");
    return out;
  }

  const std::uint64_t max_available = resolved.size_bytes - offset_bytes;
  const bool partial = length_bytes > max_available;
  const std::uint64_t to_read = partial ? max_available : length_bytes;
  out.data.resize(static_cast<std::size_t>(to_read));
  for (std::uint64_t i = 0; i < to_read; ++i) {
    const std::uint32_t addr = static_cast<std::uint32_t>(offset_bytes + i);
    out.data[static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>(resolved.device->read_debug_data8(addr) & 0xFFu);
  }
  out.byte_count = to_read;
  out.status = partial
                   ? Status{Status::InvalidArgument,
                            "raw memory read clamped to target address space end (partial read; no zero-fill)"}
                   : Status{};
  return out;
#else
  (void)offset_bytes;
  (void)permit_side_effects;
  out.status = Status{Status::Unsupported, "the core VM was built without USE_DEBUGGER"};
  return out;
#endif
}

Result<ScreenGeometry> MacX1Vm::query_geometry() const {
  if (impl_->osd == nullptr) {
    return Result<ScreenGeometry>{
        Status{Status::Unsupported, "the core VM has no OSD to draw into"},
        std::nullopt};
  }
  const std::uint32_t width = static_cast<std::uint32_t>(impl_->osd->screen_width());
  const std::uint32_t height = static_cast<std::uint32_t>(impl_->osd->screen_height());
  if (width == 0 || height == 0) {
    return Result<ScreenGeometry>{
        Status{Status::Unsupported, "the core VM has no framebuffer yet"},
        std::nullopt};
  }
  ScreenGeometry geometry;
  geometry.screen_width = width;
  geometry.screen_height = height;
  geometry.window_width = static_cast<std::uint32_t>(impl_->osd->get_vm_window_width());
  geometry.window_height = static_cast<std::uint32_t>(impl_->osd->get_vm_window_height());
  geometry.window_width_aspect =
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_width_aspect());
  geometry.window_height_aspect =
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_height_aspect());
  return Result<ScreenGeometry>{Status{}, geometry};
}

Status MacX1Vm::copy_rows(int first_row, int row_count, ByteBuffer* out) const {
  if (out == nullptr) return invalid("the row destination is missing");
  if (first_row < 0 || row_count < 0) return invalid("the row range is negative");
  if (impl_->width == 0 || impl_->height == 0) {
    return Status{Status::Unsupported, "the core VM has not produced a frame yet"};
  }
  const std::uint64_t last = static_cast<std::uint64_t>(first_row) + row_count;
  if (last > impl_->height) return invalid("the row range is outside of the frame");
  const std::size_t stride = static_cast<std::size_t>(impl_->width) * 4;
  const std::size_t begin = static_cast<std::size_t>(first_row) * stride;
  const std::size_t end = static_cast<std::size_t>(last) * stride;
  out->assign(impl_->snapshot.begin() + begin, impl_->snapshot.begin() + end);
  return Status{};
}

PixelFormat MacX1Vm::native_format() const { return PixelFormat::Rgba8888; }

Result<FramePacket> MacX1Vm::frame() const {
  if (impl_->width == 0 || impl_->height == 0) {
    return Result<FramePacket>{
        Status{Status::Unsupported, "the core VM has not produced a frame yet"},
        std::nullopt};
  }
  FramePacket packet;
  auto lease = std::make_shared<FrameLease>();
  lease->storage = std::make_shared<const ByteBuffer>(impl_->snapshot);
  lease->format = PixelFormat::Rgba8888;
  lease->width = impl_->width;
  lease->height = impl_->height;
  lease->stride_bytes = impl_->width * 4;
  lease->pixel_aspect = Rational{
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_width_aspect()),
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_height_aspect())};
  lease->sequence = impl_->sequence;
  packet.vm_frame = lease;
  return Result<FramePacket>{Status{}, packet};
}

std::uint64_t MacX1Vm::layout_generation() const { return 0; }

std::uint64_t MacX1Vm::frame_sequence() const { return impl_->sequence; }

std::uint32_t MacX1Vm::frame_interval() const {
  if (impl_->emu == nullptr) return 0;
  const int interval = impl_->emu->get_frame_interval();
  return interval > 0 ? static_cast<std::uint32_t>(interval) : 0;
}

std::uint32_t MacX1Vm::frame_rate() const {
  if (impl_->emu == nullptr) return 0;
  const double rate = impl_->emu->get_frame_rate();
  return rate > 0.0 ? static_cast<std::uint32_t>(rate) : 0;
}

namespace {

#ifdef USE_DEBUGGER
struct CoreDebuggerTarget {
  DEVICE* cpu = nullptr;
  DEVICE* device = nullptr;
  DEBUGGER* cpu_debugger = nullptr;
  DEBUGGER* device_debugger = nullptr;
};

bool resolve_core_debugger_target(EMU* emu, const std::string& key,
                                  CoreDebuggerTarget* out) {
  if (emu == nullptr || emu->get_vm() == nullptr || out == nullptr) return false;
  VM_TEMPLATE* vm = emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  if (primary_cpu == nullptr) return false;
  const std::string requested = to_lower_ascii(key.empty() ? "main" : key);
  for (DEVICE* device = vm->first_device; device != nullptr;
       device = device->next_device) {
    if (device->get_debugger() == nullptr) continue;
    const bool is_primary_cpu = device == primary_cpu;
    const std::string canonical = canonical_device_key(device, is_primary_cpu);
    if (requested != canonical && !(is_primary_cpu &&
        (requested == "cpu" || requested == "main"))) continue;
    DEVICE* cpu = device->is_cpu() ? device : primary_cpu;
    if (cpu == nullptr || cpu->get_debugger() == nullptr) return false;
    out->cpu = cpu;
    out->device = device;
    out->cpu_debugger = static_cast<DEBUGGER*>(cpu->get_debugger());
    out->device_debugger = static_cast<DEBUGGER*>(device->get_debugger());
    return out->cpu_debugger != nullptr && out->device_debugger != nullptr;
  }
  return false;
}

break_point_t* debugger_break_table(DEBUGGER* debugger,
                                    MacDebuggerBreakKind kind) {
  if (debugger == nullptr) return nullptr;
  switch (kind) {
    case MacDebuggerBreakKind::Execute: return &debugger->bp;
    case MacDebuggerBreakKind::MemoryRead: return &debugger->rbp;
    case MacDebuggerBreakKind::MemoryWrite: return &debugger->wbp;
    case MacDebuggerBreakKind::IoRead: return &debugger->ibp;
    case MacDebuggerBreakKind::IoWrite: return &debugger->obp;
  }
  return nullptr;
}

std::string nearest_debugger_symbol(DEBUGGER* debugger, std::uint32_t address) {
  if (debugger == nullptr) return {};
  symbol_t* best = nullptr;
  for (symbol_t* symbol = debugger->first_symbol; symbol != nullptr;
       symbol = symbol->next_symbol) {
    if (symbol->addr <= address && (best == nullptr || symbol->addr > best->addr)) {
      best = symbol;
    }
  }
  return best != nullptr && best->name != nullptr ? std::string(best->name) : std::string();
}

bool parse_hex_token(const std::string& text, std::uint32_t* out) {
  if (out == nullptr || text.empty()) return false;
  const char* start = text.c_str();
  if (text.size() > 2 && text[0] == '0' &&
      (text[1] == 'x' || text[1] == 'X')) start += 2;
  char* end = nullptr;
  const unsigned long value = std::strtoul(start, &end, 16);
  if (end == start || *end != '\0' || value > 0xfffffffful) return false;
  *out = static_cast<std::uint32_t>(value);
  return true;
}

std::string trim_debugger_text(const std::string& text) {
  const std::size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const std::size_t last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

bool parse_register_value(const std::string& info, const std::string& name,
                          std::uint32_t* out) {
  std::string wanted = to_lower_ascii(name);
  std::istringstream lines(info);
  std::string line;
  while (std::getline(lines, line)) {
    std::size_t equals = line.find('=');
    while (equals != std::string::npos) {
      std::size_t label_end = equals;
      while (label_end > 0 &&
             std::isspace(static_cast<unsigned char>(line[label_end - 1]))) {
        --label_end;
      }
      std::size_t label_start = label_end;
      while (label_start > 0 &&
             !std::isspace(static_cast<unsigned char>(line[label_start - 1]))) {
        --label_start;
      }
      const std::string label = line.substr(label_start, label_end - label_start);
      const std::size_t value_start = equals + 1;
      equals = line.find('=', value_start);
      if (to_lower_ascii(label) != wanted) continue;
      std::string value = trim_debugger_text(line.substr(value_start));
      const std::size_t end = value.find_first_of(" ,;[]\t");
      if (end != std::string::npos) value.resize(end);
      return parse_hex_token(value, out);
    }
  }
  return false;
}
#endif

} // namespace

void MacX1Vm::set_debugger_wait_service(std::function<void()> service) {
  impl_->debugger_wait_service = std::move(service);
  if (impl_->osd == nullptr) return;
  impl_->osd->set_debugger_wait_service([this]() {
    impl_->debugger_last_wait_had_hit = false;
    if (impl_->debugger_wait_service) impl_->debugger_wait_service();
#ifdef USE_DEBUGGER
    if (impl_->debugger_steps_remaining != 0) {
      CoreDebuggerTarget target;
      if (resolve_core_debugger_target(impl_->emu.get(),
              impl_->debugger_target_key, &target) &&
          target.cpu_debugger->now_suspended && target.cpu_debugger->now_waiting) {
        if (impl_->debugger_last_wait_had_hit) {
          impl_->debugger_steps_remaining = 0;
        } else if (--impl_->debugger_steps_remaining != 0) {
          target.cpu_debugger->now_suspended = false;
        }
      }
    }
#endif
  });
}

std::vector<MacVmDebuggerTarget> MacX1Vm::debugger_targets() const {
  std::vector<MacVmDebuggerTarget> out;
#ifdef USE_DEBUGGER
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return out;
  VM_TEMPLATE* vm = impl_->emu->get_vm();
  DEVICE* primary_cpu = vm->get_cpu(0);
  for (DEVICE* device = vm->first_device; device != nullptr;
       device = device->next_device) {
    if (device->get_debugger() == nullptr) continue;
    MacVmDebuggerTarget target;
    target.key = canonical_device_key(device, device == primary_cpu);
    target.name = device->get_device_name() != nullptr
                      ? std::string(device->get_device_name()) : target.key;
    target.device_id = device->this_device_id;
    target.is_cpu = device->is_cpu();
    out.push_back(std::move(target));
  }
#endif
  return out;
}

Status MacX1Vm::debugger_set_target(const std::string& key) {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget next;
  const std::string requested = key.empty() ? "main" : key;
  if (!resolve_core_debugger_target(impl_->emu.get(), requested, &next)) {
    return Status{Status::InvalidArgument, "unknown debugger target: " + requested};
  }
  CoreDebuggerTarget previous;
  if (resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                   &previous)) {
    if (previous.device != previous.cpu && previous.device_debugger != nullptr) {
      previous.device_debugger->now_device_debugging = false;
    }
    if (previous.cpu_debugger != next.cpu_debugger) {
      previous.cpu_debugger->set_context_child(nullptr);
      previous.cpu_debugger->now_debugging = false;
      previous.cpu_debugger->now_going = false;
      previous.cpu_debugger->now_suspended = false;
    }
  }
  next.cpu_debugger->set_context_child(
      next.device == next.cpu ? nullptr : next.device_debugger);
  next.cpu_debugger->now_debugging = true;
  if (next.device != next.cpu) next.device_debugger->now_device_debugging = true;
  DEVICE* primary_cpu = impl_->emu != nullptr && impl_->emu->get_vm() != nullptr
                            ? impl_->emu->get_vm()->get_cpu(0) : nullptr;
  impl_->debugger_target_key = canonical_device_key(next.device,
                                                      next.device == primary_cpu);
  return Status{};
#else
  (void)key;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_status(MacVmDebuggerStatus* out) const {
  if (out == nullptr) return invalid("debugger status destination is missing");
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) {
    return Status{Status::Unsupported, "no debugger is attached to the VM"};
  }
  out->paused = target.cpu_debugger->now_suspended;
  out->waiting = target.cpu_debugger->now_waiting;
  out->going = target.cpu_debugger->now_going;
  out->pc = target.cpu->get_next_pc();
  out->target_key = impl_->debugger_target_key;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_break_set(MacDebuggerBreakKind kind,
    std::uint32_t address, bool has_mask, std::uint32_t mask,
    bool check_point, std::uint32_t* out_id) {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  break_point_t* table = debugger_break_table(target.device_debugger, kind);
  if (table == nullptr) return invalid("unknown breakpoint kind");
  for (int i = 0; i < MAX_BREAK_POINTS; ++i) {
    if (table->table[i].status != 0) continue;
    std::uint32_t address_mask = kind == MacDebuggerBreakKind::Execute
        ? target.device->get_debug_prog_addr_mask()
        : target.device->get_debug_data_addr_mask();
    if (address_mask == 0) address_mask = 0xffffffffu;
    table->table[i].addr = address & (has_mask ? mask : address_mask);
    table->table[i].mask = has_mask ? mask : address_mask;
    table->table[i].status = 1;
    table->table[i].check_point = check_point;
    if (out_id != nullptr) *out_id = static_cast<std::uint32_t>(i + 1);
    target.cpu_debugger->now_debugging = true;
    target.cpu_debugger->now_going = true;
    return Status{};
  }
  return Status{Status::Backpressure, "all breakpoint slots are occupied"};
#else
  (void)kind; (void)address; (void)has_mask; (void)mask; (void)check_point; (void)out_id;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_break_clear(MacDebuggerBreakKind kind,
    std::uint32_t id, bool all) {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  break_point_t* table = debugger_break_table(target.device_debugger, kind);
  if (table == nullptr) return invalid("unknown breakpoint kind");
  if (!all && (id == 0 || id > MAX_BREAK_POINTS)) return invalid("breakpoint id is out of range");
  const int first = all ? 0 : static_cast<int>(id - 1);
  const int last = all ? MAX_BREAK_POINTS : first + 1;
  for (int i = first; i < last; ++i) {
    std::memset(&table->table[i], 0, sizeof(table->table[i]));
  }
  return Status{};
#else
  (void)kind; (void)id; (void)all;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_break_enable(MacDebuggerBreakKind kind,
    std::uint32_t id, bool all, bool enabled) {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  break_point_t* table = debugger_break_table(target.device_debugger, kind);
  if (table == nullptr) return invalid("unknown breakpoint kind");
  if (!all && (id == 0 || id > MAX_BREAK_POINTS)) return invalid("breakpoint id is out of range");
  const int first = all ? 0 : static_cast<int>(id - 1);
  const int last = all ? MAX_BREAK_POINTS : first + 1;
  for (int i = first; i < last; ++i) {
    if (table->table[i].status != 0) table->table[i].status = enabled ? 1 : 2;
  }
  return Status{};
#else
  (void)kind; (void)id; (void)all; (void)enabled;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_break_list(MacDebuggerBreakKind kind,
    std::vector<MacVmDebuggerBreakpoint>* out) const {
  if (out == nullptr) return invalid("breakpoint list destination is missing");
  out->clear();
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  const break_point_t* table = debugger_break_table(target.device_debugger, kind);
  if (table == nullptr) return invalid("unknown breakpoint kind");
  for (int i = 0; i < MAX_BREAK_POINTS; ++i) {
    if (table->table[i].status == 0) continue;
    MacVmDebuggerBreakpoint item;
    item.id = static_cast<std::uint32_t>(i + 1);
    item.address = table->table[i].addr;
    item.mask = table->table[i].mask;
    item.enabled = table->table[i].status == 1;
    item.check_point = table->table[i].check_point;
    out->push_back(item);
  }
  return Status{};
#else
  (void)kind;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_halt() {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  if (target.cpu_debugger->now_suspended && target.cpu_debugger->now_waiting) {
    return Status{};
  }
  impl_->debugger_steps_remaining = 0;
  target.cpu_debugger->now_debugging = true;
  target.cpu_debugger->now_going = false;
  target.cpu_debugger->now_suspended = false;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_resume() {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  if (impl_->debugger_step_over_active) {
    target.cpu_debugger->restore_break_points();
    impl_->debugger_step_over_active = false;
  }
  impl_->debugger_steps_remaining = 0;
  target.cpu_debugger->clear_hit();
  target.cpu_debugger->now_debugging = true;
  target.cpu_debugger->now_going = true;
  target.cpu_debugger->now_suspended = false;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_step(std::uint32_t count) {
#ifdef USE_DEBUGGER
  if (count == 0 || count > 10000) return invalid("step count must be in 1..10000");
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  if (!target.cpu_debugger->now_suspended || !target.cpu_debugger->now_waiting) {
    return Status{Status::Unavailable, "step requires a suspended CPU"};
  }
  if (impl_->debugger_step_over_active) {
    target.cpu_debugger->restore_break_points();
    impl_->debugger_step_over_active = false;
  }
  target.cpu_debugger->clear_hit();
  impl_->debugger_steps_remaining = count;
  target.cpu_debugger->now_debugging = true;
  target.cpu_debugger->now_going = false;
  target.cpu_debugger->now_suspended = false;
  return Status{};
#else
  (void)count;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_step_over() {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  if (!target.cpu_debugger->now_suspended || !target.cpu_debugger->now_waiting) {
    return Status{Status::Unavailable, "step_over requires a suspended CPU"};
  }
  _TCHAR instruction[256]{};
  const std::uint32_t pc = target.cpu->get_next_pc();
  const int length = target.cpu->debug_dasm(pc, target.cpu->get_next_eip(), false,
                                            instruction, 256);
  if (length <= 0) return Status{Status::Unavailable, "cannot decode the next instruction"};
  target.cpu_debugger->store_break_points();
  const std::uint32_t address_mask = target.cpu->get_debug_prog_addr_mask();
  target.cpu_debugger->bp.table[0].addr = (pc + static_cast<std::uint32_t>(length)) & address_mask;
  target.cpu_debugger->bp.table[0].mask = address_mask;
  target.cpu_debugger->bp.table[0].status = 1;
  target.cpu_debugger->bp.table[0].check_point = false;
  target.cpu_debugger->clear_hit();
  impl_->debugger_step_over_active = true;
  impl_->debugger_steps_remaining = 0;
  target.cpu_debugger->now_debugging = true;
  target.cpu_debugger->now_going = true;
  target.cpu_debugger->now_suspended = false;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_registers(std::string* out) const {
  if (out == nullptr) return invalid("register output is missing");
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  _TCHAR buffer[8192]{};
  if (!target.device->get_debug_regs_info(buffer, 8192)) {
    return Status{Status::Unavailable, "device does not expose register information"};
  }
  *out = buffer;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_register_read(const std::string& name,
                                       std::string* out) const {
  if (out == nullptr || name.empty()) return invalid("register name or output is missing");
#ifdef USE_DEBUGGER
  std::string info;
  Status status = debugger_registers(&info);
  if (!status.ok()) return status;
  std::uint32_t value = 0;
  if (!parse_register_value(info, name, &value)) {
    return Status{Status::Unavailable, "register name is not present in the register snapshot"};
  }
  char text[16];
  std::snprintf(text, sizeof(text), "0x%X", value);
  *out = text;
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_register_write(const std::string& name,
                                         std::uint32_t value) {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  if (!target.device->write_debug_reg(name.c_str(), value)) {
    return Status{Status::Unavailable, "device rejected register write"};
  }
  return Status{};
#else
  (void)name; (void)value;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_disassemble(std::uint32_t start, std::uint32_t end,
    std::vector<MacVmDebuggerInstruction>* out) const {
  if (out == nullptr) return invalid("disassembly output is missing");
  out->clear();
  if (end < start) return invalid("disassembly end precedes start");
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  std::uint64_t address = start;
  for (std::size_t count = 0; address <= end && count < 4096; ++count) {
    _TCHAR buffer[256]{};
    const int length = target.device->debug_dasm(static_cast<std::uint32_t>(address),
                                                  buffer, 256);
    if (length <= 0) return Status{Status::Unavailable, "device disassembler failed"};
    MacVmDebuggerInstruction item;
    item.address = static_cast<std::uint32_t>(address);
    item.instruction = buffer;
    item.symbol = nearest_debugger_symbol(target.device_debugger, item.address);
    out->push_back(std::move(item));
    address += static_cast<std::uint32_t>(length);
  }
  if (address <= end) return Status{Status::Backpressure, "disassembly range exceeds 4096 instructions"};
  return Status{};
#else
  (void)start; (void)end;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_trace(std::uint32_t count,
    std::vector<MacVmDebuggerInstruction>* out) const {
  if (out == nullptr) return invalid("trace output is missing");
  out->clear();
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  const std::uint32_t limit = std::min<std::uint32_t>(count, MAX_CPU_TRACE);
  const int available = MAX_CPU_TRACE;
  const int first = (target.cpu_debugger->cpu_trace_ptr - static_cast<int>(limit) + available) & (available - 1);
  for (std::uint32_t i = 0; i < limit; ++i) {
    const cpu_trace_t& trace = target.cpu_debugger->cpu_trace[(first + static_cast<int>(i)) & (available - 1)];
    if (trace.pc == 0xffffffffu) continue;
    _TCHAR buffer[256]{};
    (void)target.cpu->debug_dasm(trace.pc, trace.eip, trace.mode, buffer, 256);
    MacVmDebuggerInstruction item;
    item.address = trace.pc;
    item.eip = trace.eip;
    item.mode = trace.mode;
    item.instruction = buffer;
    item.symbol = nearest_debugger_symbol(target.cpu_debugger, trace.pc);
    out->push_back(std::move(item));
  }
  return Status{};
#else
  (void)count;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_symbols_load(const std::string& contents,
                                      std::size_t* out_count) {
  if (out_count == nullptr) return invalid("symbol count destination is missing");
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  std::vector<std::pair<std::uint32_t, std::string>> symbols;
  std::istringstream lines(contents);
  std::string line;
  while (std::getline(lines, line)) {
    for (char& ch : line) {
      if (std::isspace(static_cast<unsigned char>(ch)) || ch == '#' || ch == '$' ||
          ch == '*' || ch == ',' || ch == ';') ch = ' ';
    }
    std::istringstream fields(line);
    std::string address_text, name;
    if (!(fields >> address_text >> name)) continue;
    std::uint32_t address = 0;
    if (parse_hex_token(address_text, &address)) symbols.emplace_back(address, name);
  }
  if (symbols.empty()) return invalid(".sym contents contain no address/name entries");
  target.device_debugger->release_symbols();
  for (const auto& symbol : symbols) {
    target.device_debugger->add_symbol(symbol.first, symbol.second.c_str());
  }
  *out_count = symbols.size();
  return Status{};
#else
  (void)contents; (void)out_count;
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_symbols_list(
    std::vector<MacVmDebuggerSymbol>* out) const {
  if (out == nullptr) return invalid("symbol list output is missing");
  out->clear();
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  for (symbol_t* symbol = target.device_debugger->first_symbol;
       symbol != nullptr; symbol = symbol->next_symbol) {
    MacVmDebuggerSymbol item;
    item.address = symbol->addr;
    if (symbol->name != nullptr) item.name = symbol->name;
    out->push_back(std::move(item));
  }
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

Status MacX1Vm::debugger_symbols_clear() {
#ifdef USE_DEBUGGER
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return Status{Status::Unsupported, "debugger target unavailable"};
  target.device_debugger->release_symbols();
  return Status{};
#else
  return Status{Status::Unsupported, "core built without USE_DEBUGGER"};
#endif
}

bool MacX1Vm::debugger_take_break_hit(MacVmDebuggerHit* out) {
#ifdef USE_DEBUGGER
  if (out == nullptr) return false;
  CoreDebuggerTarget target;
  if (!resolve_core_debugger_target(impl_->emu.get(), impl_->debugger_target_key,
                                    &target)) return false;
  DEBUGGER* hit_debugger = target.device_debugger;
  MacDebuggerBreakKind hit_kind = MacDebuggerBreakKind::Execute;
  std::uint32_t hit_address = 0;
  bool found = false;
  for (MacDebuggerBreakKind kind : {MacDebuggerBreakKind::Execute,
       MacDebuggerBreakKind::MemoryRead, MacDebuggerBreakKind::MemoryWrite,
       MacDebuggerBreakKind::IoRead, MacDebuggerBreakKind::IoWrite}) {
    break_point_t* table = debugger_break_table(hit_debugger, kind);
    if (table == nullptr || !table->hit) continue;
    hit_kind = kind;
    hit_address = table->hit_addr;
    found = true;
    break;
  }
  if (!found && hit_debugger != target.cpu_debugger) {
    hit_debugger = target.cpu_debugger;
    for (MacDebuggerBreakKind kind : {MacDebuggerBreakKind::Execute,
         MacDebuggerBreakKind::MemoryRead, MacDebuggerBreakKind::MemoryWrite,
         MacDebuggerBreakKind::IoRead, MacDebuggerBreakKind::IoWrite}) {
      break_point_t* table = debugger_break_table(hit_debugger, kind);
      if (table == nullptr || !table->hit) continue;
      hit_kind = kind;
      hit_address = table->hit_addr;
      found = true;
      break;
    }
  }
  if (!found) return false;
  out->device_key = impl_->debugger_target_key;
  out->kind = hit_kind;
  out->address = hit_address;
  out->pc = target.cpu->get_next_pc();
  if (impl_->debugger_step_over_active) {
    target.cpu_debugger->restore_break_points();
    impl_->debugger_step_over_active = false;
  }
  target.cpu_debugger->clear_hit();
  impl_->debugger_last_wait_had_hit = true;
  return true;
#else
  (void)out;
  return false;
#endif
}

std::uint64_t MacX1Vm::step_count() const { return impl_->steps; }

const std::string& MacX1Vm::device_name() const { return impl_->device; }

namespace {

MacX1VmOptions& registered_options() {
  static MacX1VmOptions options;
  return options;
}

bool& registered() {
  static bool value = false;
  return value;
}

} // namespace

void register_mac_vm_x1_backend(const MacX1VmOptions& options) {
  registered_options() = options;
  register_mac_vm_factory([options]() { return MacX1Vm::create(options); });
  registered() = true;
}

void clear_mac_vm_x1_backend() {
  if (!registered()) return;
  clear_mac_vm_factory();
  registered() = false;
}

namespace {

// The backend registers itself when the module is loaded, so the shell of the
// Mac version finds the core VM through the registry without knowing the
// machine.
struct Registrar {
  Registrar() { register_mac_vm_x1_backend(); }
};

const Registrar g_registrar;

} // namespace

} // namespace neo::mac
