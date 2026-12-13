#include "mac_media.hpp"
#include "mac_strings.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>

// Kept as an included implementation unit so the reusable dialog remains
// entirely under platform/mac without changing the repository-wide source
// manifest (the ticket explicitly limits product changes to this directory).
#include "mac_create_media_dialog.inc"

namespace neo::mac {
namespace {

struct CommandPattern {
  const char* prefix;
  MacMediaMenuAction action;
  media::MediaKind kind;
};

// Table of CSCP menu command prefixes mapped to media actions and kinds.
// Drive numbers in resource command IDs are 1-based (FD1 -> slot 0).
constexpr CommandPattern kCommandPatterns[] = {
    {"ID_OPEN_FD", MacMediaMenuAction::Open, media::MediaKind::Floppy},
    {"ID_CLOSE_FD", MacMediaMenuAction::Close, media::MediaKind::Floppy},
    {"ID_RECENT_FD", MacMediaMenuAction::Recent, media::MediaKind::Floppy},

    {"ID_OPEN_HD", MacMediaMenuAction::Open, media::MediaKind::HardDisk},
    {"ID_CLOSE_HD", MacMediaMenuAction::Close, media::MediaKind::HardDisk},
    {"ID_RECENT_HD", MacMediaMenuAction::Recent, media::MediaKind::HardDisk},

    {"ID_PLAY_TAPE", MacMediaMenuAction::Open, media::MediaKind::Tape},
    {"ID_CLOSE_TAPE", MacMediaMenuAction::Close, media::MediaKind::Tape},
    {"ID_RECENT_TAPE", MacMediaMenuAction::Recent, media::MediaKind::Tape},
    // TEM-0252: the transport buttons of the tape deck (the original binds
    // them to emu->push_play / push_stop / push_fast_forward /
    // push_fast_rewind / push_apss_forward / push_apss_rewind).  The slot
    // is the trailing digit of the command, exactly as for the other
    // commands; there is no machine name in the table.
    {"ID_PLAY_BUTTON", MacMediaMenuAction::PlayButton, media::MediaKind::Tape},
    {"ID_STOP_BUTTON", MacMediaMenuAction::StopButton, media::MediaKind::Tape},
    {"ID_FAST_FORWARD", MacMediaMenuAction::FastForward, media::MediaKind::Tape},
    {"ID_FAST_REWIND", MacMediaMenuAction::FastRewind, media::MediaKind::Tape},
    {"ID_APSS_FORWARD", MacMediaMenuAction::ApssForward, media::MediaKind::Tape},
    {"ID_APSS_REWIND", MacMediaMenuAction::ApssRewind, media::MediaKind::Tape},

    {"ID_OPEN_CD", MacMediaMenuAction::Open, media::MediaKind::CompactDisc},
    {"ID_CLOSE_CD", MacMediaMenuAction::Close, media::MediaKind::CompactDisc},
    {"ID_RECENT_CD", MacMediaMenuAction::Recent, media::MediaKind::CompactDisc},
    {"ID_OPEN_COMPACT_DISC", MacMediaMenuAction::Open, media::MediaKind::CompactDisc},
    {"ID_CLOSE_COMPACT_DISC", MacMediaMenuAction::Close, media::MediaKind::CompactDisc},
    {"ID_RECENT_COMPACT_DISC", MacMediaMenuAction::Recent, media::MediaKind::CompactDisc},

    {"ID_OPEN_QD", MacMediaMenuAction::Open, media::MediaKind::QuickDisk},
    {"ID_CLOSE_QD", MacMediaMenuAction::Close, media::MediaKind::QuickDisk},
    {"ID_RECENT_QD", MacMediaMenuAction::Recent, media::MediaKind::QuickDisk},

    {"ID_OPEN_CART", MacMediaMenuAction::Open, media::MediaKind::Cartridge},
    {"ID_CLOSE_CART", MacMediaMenuAction::Close, media::MediaKind::Cartridge},
    {"ID_RECENT_CART", MacMediaMenuAction::Recent, media::MediaKind::Cartridge},

    {"ID_OPEN_BUBBLE", MacMediaMenuAction::Open, media::MediaKind::Bubble},
    {"ID_CLOSE_BUBBLE", MacMediaMenuAction::Close, media::MediaKind::Bubble},
    {"ID_RECENT_BUBBLE", MacMediaMenuAction::Recent, media::MediaKind::Bubble},

    {"ID_OPEN_LD", MacMediaMenuAction::Open, media::MediaKind::LaserDisc},
    {"ID_CLOSE_LD", MacMediaMenuAction::Close, media::MediaKind::LaserDisc},
    {"ID_RECENT_LD", MacMediaMenuAction::Recent, media::MediaKind::LaserDisc},
    {"ID_OPEN_LASER_DISC", MacMediaMenuAction::Open, media::MediaKind::LaserDisc},
    {"ID_CLOSE_LASER_DISC", MacMediaMenuAction::Close, media::MediaKind::LaserDisc},
    {"ID_RECENT_LASER_DISC", MacMediaMenuAction::Recent, media::MediaKind::LaserDisc},

    {"ID_OPEN_MEMCARD", MacMediaMenuAction::Open, media::MediaKind::MemoryCard},
    {"ID_CLOSE_MEMCARD", MacMediaMenuAction::Close, media::MediaKind::MemoryCard},
    {"ID_RECENT_MEMCARD", MacMediaMenuAction::Recent, media::MediaKind::MemoryCard},
    {"ID_LOAD_BINARY", MacMediaMenuAction::Open, media::MediaKind::MemoryCard},
    {"ID_RECENT_BINARY", MacMediaMenuAction::Recent, media::MediaKind::MemoryCard},
};

const char* tape_transport_name(MacTapeTransport transport) {
  switch (transport) {
    case MacTapeTransport::Play: return "play";
    case MacTapeTransport::Stop: return "stop";
    case MacTapeTransport::FastForward: return "fast_forward";
    case MacTapeTransport::FastRewind: return "fast_rewind";
    case MacTapeTransport::ApssForward: return "apss_forward";
    case MacTapeTransport::ApssRewind: return "apss_rewind";
  }
  return "unknown";
}

// TEM-0252: the transport operation of a tape command of the media menu.
// The action of the command table is the transport of the tape deck.
std::optional<MacTapeTransport> tape_transport_of(MacMediaMenuAction action) {
  switch (action) {
    case MacMediaMenuAction::PlayButton: return MacTapeTransport::Play;
    case MacMediaMenuAction::StopButton: return MacTapeTransport::Stop;
    case MacMediaMenuAction::FastForward: return MacTapeTransport::FastForward;
    case MacMediaMenuAction::FastRewind: return MacTapeTransport::FastRewind;
    case MacMediaMenuAction::ApssForward: return MacTapeTransport::ApssForward;
    case MacMediaMenuAction::ApssRewind: return MacTapeTransport::ApssRewind;
    case MacMediaMenuAction::Open:
    case MacMediaMenuAction::Close:
    case MacMediaMenuAction::Recent:
      return std::nullopt;
  }
  return std::nullopt;
}

bool parse_positive_suffix(const std::string& text, std::size_t pos, std::uint32_t* out) {
  if (pos >= text.size()) return false;
  std::uint32_t value = 0;
  for (std::size_t i = pos; i < text.size(); ++i) {
    const unsigned char ch = static_cast<unsigned char>(text[i]);
    if (!std::isdigit(ch)) return false;
    value = value * 10u + static_cast<std::uint32_t>(ch - '0');
    if (value > 64u) return false;
  }
  if (value == 0u) return false;
  *out = value;
  return true;
}

std::vector<std::uint32_t> decode_utf8(const std::string& text) {
  std::vector<std::uint32_t> out;
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t cp = 0;
    std::size_t len = 0;
    if (lead < 0x80) {
      cp = lead;
      len = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      cp = lead & 0x1Fu;
      len = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      cp = lead & 0x0Fu;
      len = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      cp = lead & 0x07u;
      len = 4;
    } else {
      ++index;
      continue;
    }
    if (index + len > text.size()) break;
    bool valid = true;
    for (std::size_t offset = 1; offset < len; ++offset) {
      const auto next = static_cast<unsigned char>(text[index + offset]);
      if ((next & 0xC0) != 0x80) {
        valid = false;
        break;
      }
      cp = (cp << 6) | (next & 0x3Fu);
    }
    if (!valid) {
      ++index;
      continue;
    }
    out.push_back(cp);
    index += len;
  }
  return out;
}

std::string parent_dir_of_file(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  if (slash == std::string::npos || slash == 0) return {};
  return path.substr(0, slash);
}

// macOS virtual key codes for in-canvas picker keyboard navigation.
constexpr std::uint32_t kMacKeyReturn = 36u;
constexpr std::uint32_t kMacKeyEscape = 53u;
constexpr std::uint32_t kMacKeyEnter = 76u;
constexpr std::uint32_t kMacKeyDownArrow = 125u;
constexpr std::uint32_t kMacKeyUpArrow = 126u;
// The Delete key of the macOS domain is the BackSpace key of the keyboard.
constexpr std::uint32_t kMacKeyBackSpace = 51u;

} // namespace

std::optional<MacMediaMenuCommand> parse_media_menu_command(const std::string& command) {
  for (const auto& pat : kCommandPatterns) {
    const std::string prefix(pat.prefix);
    if (command.size() <= prefix.size()) continue;
    if (command.compare(0, prefix.size(), prefix) != 0) continue;
    std::uint32_t one_based = 0;
    if (!parse_positive_suffix(command, prefix.size(), &one_based)) continue;
    return MacMediaMenuCommand{pat.action, pat.kind, one_based - 1u};
  }
  return std::nullopt;
}

std::optional<MacBlankFloppyCommand> parse_blank_floppy_menu_command(
    const std::string& command) {
  struct BlankPattern { const char* prefix; std::uint8_t type; };
  constexpr BlankPattern patterns[] = {
      {"ID_OPEN_BLANK_2DD_FD", 0x10u},
      {"ID_OPEN_BLANK_2HD_FD", 0x20u},
      {"ID_OPEN_BLANK_2D_FD", 0x00u},
  };
  for (const BlankPattern& pattern : patterns) {
    const std::string prefix(pattern.prefix);
    if (command.compare(0, prefix.size(), prefix) != 0) continue;
    std::uint32_t one_based = 0;
    if (!parse_positive_suffix(command, prefix.size(), &one_based)) continue;
    return MacBlankFloppyCommand{one_based - 1u, pattern.type};
  }
  return std::nullopt;
}

std::optional<MacBlankHardDiskCommand> parse_blank_hard_disk_menu_command(
    const std::string& command) {
  struct BlankPattern {
    const char* prefix;
    MacBlankHardDiskGeometry geometry;
    const char* default_filename;
  };
  // These are the X1turbo geometries used by the reference Windows handler.
  constexpr BlankPattern patterns[] = {
      {"ID_OPEN_BLANK_20MB_1024_HD", {1024, 8, 4, 615}, "blank-20mb-1024.hdi"},
      {"ID_OPEN_BLANK_20MB_HD", {256, 33, 4, 615}, "blank-20mb.hdi"},
      {"ID_OPEN_BLANK_40MB_HD", {256, 33, 8, 615}, "blank-40mb.hdi"},
  };
  for (const BlankPattern& pattern : patterns) {
    const std::string prefix(pattern.prefix);
    if (command.compare(0, prefix.size(), prefix) != 0) continue;
    std::uint32_t one_based = 0;
    if (!parse_positive_suffix(command, prefix.size(), &one_based)) continue;
    return MacBlankHardDiskCommand{one_based - 1u, pattern.geometry,
                                   pattern.default_filename};
  }
  return std::nullopt;
}

// TEM-0250: the name of the folder of a media kind in the home tree.  The
// names are the names of the media kinds of the original (the original
// names the folder of a media kind after the kind itself: "DISK" / "HDD" /
// "CD" / "QD" / "TAPE" / "CART" / "BUBBLE" / "BIN" -- see the addPath of
// selectDialog in src/Android/android_main.cpp).  There is no conversion
// table: the name of the kind IS the name of the folder.
const char* mac_media_kind_folder_name(media::MediaKind kind) {
  switch (kind) {
    case media::MediaKind::Floppy: return "DISK";
    case media::MediaKind::HardDisk: return "HDD";
    case media::MediaKind::CompactDisc: return "CD";
    case media::MediaKind::Cartridge: return "CART";
    case media::MediaKind::QuickDisk: return "QD";
    case media::MediaKind::Tape: return "TAPE";
    case media::MediaKind::Bubble: return "BUBBLE";
    case media::MediaKind::MemoryCard: return "BIN";
    // The original has no laser disc picker and therefore no folder of its
    // own: the laser disc picker falls back to the home itself.
    case media::MediaKind::LaserDisc: return nullptr;
  }
  return nullptr;
}

std::string mac_media_initial_directory_for_kind(
    const std::string& home_directory, const std::string& remembered_directory,
    media::MediaKind kind, const std::function<bool(const std::string&)>& is_directory) {
  // The place the user left this kind is remembered: the picker of the kind
  // reopens there (the first open of a kind is on the folder of the kind).
  if (!remembered_directory.empty() && is_directory &&
      is_directory(remembered_directory)) {
    return remembered_directory;
  }
  const char* const folder = mac_media_kind_folder_name(kind);
  if (folder != nullptr && !home_directory.empty()) {
    const std::string path = home_directory + "/" + folder;
    if (is_directory && is_directory(path)) return path;
  }
  // The folder of the kind does not exist (a home of an older layout): the
  // picker opens on the home itself; the picker always opens.
  if (!home_directory.empty() && is_directory && is_directory(home_directory)) {
    return home_directory;
  }
  return std::string();
}

std::optional<media::MediaKind> media_kind_from_icon(gui::MediaIconKind icon_kind) {
  switch (icon_kind) {
    case gui::MediaIconKind::Floppy: return media::MediaKind::Floppy;
    case gui::MediaIconKind::HardDisk: return media::MediaKind::HardDisk;
    case gui::MediaIconKind::CompactDisc: return media::MediaKind::CompactDisc;
    case gui::MediaIconKind::QuickDisk: return media::MediaKind::QuickDisk;
    case gui::MediaIconKind::Tape: return media::MediaKind::Tape;
    case gui::MediaIconKind::Cartridge: return media::MediaKind::Cartridge;
    case gui::MediaIconKind::Bubble: return media::MediaKind::Bubble;
    case gui::MediaIconKind::Binary: return media::MediaKind::MemoryCard;
    case gui::MediaIconKind::MemoryCard: return media::MediaKind::MemoryCard;
    case gui::MediaIconKind::LaserDisc: return media::MediaKind::LaserDisc;
  }
  return std::nullopt;
}

std::vector<std::string> mac_media_menu_command_keys(media::MediaKind kind,
                                                      std::uint32_t slot) {
  // The prefixes of the commands of a media kind, in the order of the
  // priority of the lookup.  The first prefix that the menu of the machine
  // carries names the menu of the media: the machines name the drive of a
  // media differently ("FD0", "5inch-FD1", "CD-ROM"), but the commands of
  // the media are the same everywhere ("ID_OPEN_FD1", "ID_PLAY_TAPE1").
  const std::string number = std::to_string(slot + 1u);
  std::vector<std::string> prefixes;
  switch (kind) {
    case media::MediaKind::Floppy:
      prefixes = {"ID_OPEN_FD", "ID_CLOSE_FD", "ID_RECENT_FD"};
      break;
    case media::MediaKind::HardDisk:
      prefixes = {"ID_OPEN_HD", "ID_CLOSE_HD", "ID_RECENT_HD"};
      break;
    case media::MediaKind::Tape:
      prefixes = {"ID_PLAY_TAPE", "ID_CLOSE_TAPE", "ID_RECENT_TAPE"};
      break;
    case media::MediaKind::CompactDisc:
      prefixes = {"ID_OPEN_CD", "ID_OPEN_COMPACT_DISC", "ID_CLOSE_CD",
                  "ID_CLOSE_COMPACT_DISC"};
      break;
    case media::MediaKind::QuickDisk:
      prefixes = {"ID_OPEN_QD", "ID_CLOSE_QD", "ID_RECENT_QD"};
      break;
    case media::MediaKind::Cartridge:
      prefixes = {"ID_OPEN_CART", "ID_CLOSE_CART", "ID_RECENT_CART"};
      break;
    case media::MediaKind::Bubble:
      prefixes = {"ID_OPEN_BUBBLE", "ID_CLOSE_BUBBLE", "ID_RECENT_BUBBLE"};
      break;
    case media::MediaKind::MemoryCard:
      prefixes = {"ID_OPEN_MEMCARD", "ID_LOAD_BINARY", "ID_CLOSE_MEMCARD"};
      break;
    case media::MediaKind::LaserDisc:
      prefixes = {"ID_OPEN_LD", "ID_OPEN_LASER_DISC", "ID_CLOSE_LD",
                  "ID_CLOSE_LASER_DISC"};
      break;
  }
  std::vector<std::string> keys;
  for (const std::string& prefix : prefixes) {
    keys.push_back(prefix + number);
  }
  return keys;
}

MacMediaController::MacMediaController(
    std::unique_ptr<media::MediaManager> manager,
    media::IMediaPort* port,
    MacIconsWallpaperLayer* icons_layer,
    std::shared_ptr<const gui::IFileSystemPort> fs,
    const MacMediaOptions& options)
    : manager_(std::move(manager)),
      port_(port),
      icons_layer_(icons_layer),
      activity_source_(options.activity_source),
      external_picker_(options.external_picker),
      downstream_icon_target_(options.downstream_icon_target),
      media_menu_opener_(options.media_menu_opener),
      picker_(fs),
      create_dialog_(fs),
      current_directory_(options.initial_directory),
      home_directory_(options.home_directory),
      filesystem_(std::move(fs)) {
  // TEM-0250: a trailing slash would make the path of the folder of a kind
  // carry a double slash; the home is stored without it.
  while (home_directory_.size() > 1 && home_directory_.back() == '/') {
    home_directory_.pop_back();
  }
}

Result<std::unique_ptr<MacMediaController>> MacMediaController::create(
    media::MediaMachineProfile profile,
    media::IMediaPort* port,
    MacIconsWallpaperLayer* icons_layer,
    const MacMediaOptions& options) {
  if (port == nullptr) {
    return {Status{Status::InvalidArgument, "media controller requires a non-null IMediaPort"},
            std::nullopt};
  }
  auto catalog = media::MediaCatalog::create();
  if (!catalog.status.ok() || !catalog.value.has_value()) {
    return {catalog.status.ok()
                ? Status{Status::Unavailable, "media catalog creation returned empty"}
                : catalog.status,
            std::nullopt};
  }
  auto manager = std::unique_ptr<media::MediaManager>(
      new media::MediaManager(*catalog.value, std::move(profile)));
  std::shared_ptr<const gui::IFileSystemPort> fs = options.filesystem;
  if (!fs) {
    fs = std::make_shared<gui::PosixFileSystemPort>(options.root_directory_limit);
  }
  std::unique_ptr<MacMediaController> ctrl(new MacMediaController(
      std::move(manager), port, icons_layer, std::move(fs), options));
  if (icons_layer != nullptr) {
    icons_layer->set_action_target(ctrl.get());
  }
  ctrl->sync_icons();
  return {Status{}, std::move(ctrl)};
}

void MacMediaController::set_icons_layer(MacIconsWallpaperLayer* icons_layer) {
  icons_layer_ = icons_layer;
  if (icons_layer_ != nullptr) {
    icons_layer_->set_action_target(this);
    sync_icons();
  }
}

void MacMediaController::set_activity_source(const IMediaActivitySource* source) {
  activity_source_ = source;
  sync_icons();
}

void MacMediaController::record_event(MacMediaEvent::Kind event_kind,
                                      media::MediaKind media_kind,
                                      std::uint32_t slot,
                                      std::uint32_t bank,
                                      const std::string& path,
                                      const std::string& detail) {
  MacMediaEvent ev;
  ev.event_kind = event_kind;
  ev.media_kind = media_kind;
  ev.slot = slot;
  ev.bank = bank;
  ev.path = path;
  ev.detail = detail;
  history_.push_back(std::move(ev));
}

bool MacMediaController::path_is_directory(const std::string& path) const {
  if (path.empty()) return false;
  if (filesystem_ != nullptr) return filesystem_->is_directory(path);
  std::error_code ec;
  return std::filesystem::is_directory(path, ec);
}

std::string MacMediaController::initial_directory_for_kind(media::MediaKind kind) const {
  // TEM-0250: the picker of a media kind opens on the folder of the home
  // that carries the name of the kind (DISK / HDD / CD / QD / TAPE / CART /
  // BUBBLE / BIN).  The name of the kind IS the name of the folder; there is
  // no conversion table and no machine name in the decision.
  if (home_directory_.empty()) return current_directory_;
  const auto last = kind_directories_.find(kind);
  const std::string remembered =
      last == kind_directories_.end() ? std::string() : last->second;
  const std::string resolved = mac_media_initial_directory_for_kind(
      home_directory_, remembered, kind,
      [this](const std::string& path) { return path_is_directory(path); });
  if (!resolved.empty()) return resolved;
  return current_directory_;
}

Status MacMediaController::open_media(media::MediaKind kind, std::uint32_t slot,
                                      const std::string& path, std::uint32_t bank) {
  if (port_ == nullptr) {
    last_error_ = "media port is not attached";
    return {Status::Unavailable, last_error_};
  }
  const Status st = manager_->open(kind, slot, path, *port_, bank);
  if (!st.ok()) {
    last_error_ = st.detail;
    record_event(MacMediaEvent::Kind::MediaError, kind, slot, bank, path, st.detail);
    sync_icons();
    return st;
  }
  last_error_.clear();
  const std::string parent = parent_dir_of_file(path);
  if (!parent.empty()) {
    current_directory_ = parent;
    // TEM-0250: the place the file of this kind was taken from is the place
    // the picker of this kind reopens on.
    kind_directories_[kind] = parent;
  }
  record_event(MacMediaEvent::Kind::MediaOpened, kind, slot, bank, path, "mounted");
  sync_icons();
  return Status{};
}

Status MacMediaController::close_media(media::MediaKind kind, std::uint32_t slot) {
  if (port_ == nullptr) {
    last_error_ = "media port is not attached";
    return {Status::Unavailable, last_error_};
  }
  const Status st = manager_->close(kind, slot, *port_);
  if (!st.ok()) {
    last_error_ = st.detail;
    record_event(MacMediaEvent::Kind::MediaError, kind, slot, 0u, "", st.detail);
    sync_icons();
    return st;
  }
  loading_overrides_.erase(SlotKey{kind, slot});
  last_error_.clear();
  record_event(MacMediaEvent::Kind::MediaClosed, kind, slot, 0u, "", "ejected");
  sync_icons();
  return Status{};
}

std::vector<media::MediaManager::DropOutcome> MacMediaController::accept_drop(
    const std::vector<std::string>& paths) {
  if (port_ == nullptr) return {};
  auto outcomes = manager_->accept_drop(paths, *port_);
  for (const auto& outcome : outcomes) {
    const media::MediaKind kind = outcome.kind.value_or(media::MediaKind::Floppy);
    const std::uint32_t slot = outcome.slot.value_or(0u);
    record_event(MacMediaEvent::Kind::DropProcessed, kind, slot, 0u, outcome.path,
                 outcome.status.ok() ? "dropped" : outcome.status.detail);
  }
  sync_icons();
  return outcomes;
}

Status MacMediaController::set_slot_loading(media::MediaKind kind, std::uint32_t slot,
                                            bool loading, bool indicator_green) {
  if (slot >= manager_->profile().slot_count(kind)) {
    return {Status::InvalidArgument, "the machine has no such media slot"};
  }
  if (!loading) {
    loading_overrides_.erase(SlotKey{kind, slot});
  } else {
    loading_overrides_[SlotKey{kind, slot}] = MediaAccessState{true, indicator_green};
  }
  sync_icons();
  return Status{};
}

void MacMediaController::clear_slot_loading(media::MediaKind kind, std::uint32_t slot) {
  loading_overrides_.erase(SlotKey{kind, slot});
  sync_icons();
}

void MacMediaController::sync_icons() {
  if (icons_layer_ == nullptr) return;
  const auto& profile = manager_->profile();
  const auto kinds = manager_->catalog()->kinds();
  for (const media::MediaKind kind : kinds) {
    const std::uint32_t count = profile.slot_count(kind);
    const gui::MediaIconKind icon_kind = gui::media_icon_kind_from_media(kind);
    for (std::uint32_t slot = 0; slot < count; ++slot) {
      bool inserted = false;
      const auto st = manager_->state(kind, slot);
      if (st.status.ok() && st.value.has_value()) {
        inserted = st.value->occupied;
      }
      bool loading = false;
      bool green = true;
      media::MediaLampTone tone = media::MediaLampTone::Legacy;
      if (activity_source_ != nullptr) {
        const MediaAccessState act = activity_source_->query_activity(kind, slot);
        if (act.loading) {
          loading = true;
          green = act.indicator_green;
        }
        if (kind == media::MediaKind::Floppy) {
          // The floppy lamp color is the tone of the boss specification
          // (TEM-0144): the medium class and the access pulse of the slot,
          // under the rule of the machine series.
          tone = media::media_lamp_tone(
              media::media_series_for_machine(profile.machine_id), inserted,
              act.medium_class, act.loading);
        }
      }
      const auto ov = loading_overrides_.find(SlotKey{kind, slot});
      if (ov != loading_overrides_.end() && ov->second.loading) {
        loading = true;
        green = ov->second.indicator_green;
      }
      (void)icons_layer_->set_media_state(icon_kind, slot, inserted, loading, green, tone);
    }
  }
}

Status MacMediaController::request_open_for_slot(media::MediaKind kind, std::uint32_t slot,
                                                 bool focus_recent) {
  bank_dialog_.close();
  const auto st = manager_->state(kind, slot);
  if (!st.status.ok() || !st.value.has_value()) {
    last_error_ = st.status.detail;
    return st.status;
  }
  const auto& desc = manager_->catalog()->descriptor(kind);
  gui::MediaPickerRequest req;
  req.kind = kind;
  req.slot = slot;
  req.title = desc.label + " #" + std::to_string(slot);
  req.initial_directory = initial_directory_for_kind(kind);
  req.allowed_extensions = manager_->profile().extensions_for(kind, desc);
  req.recent_paths = manager_->recent_items(kind, slot);
  req.slot_occupied = st.value->occupied;
  req.mounted_label = st.value->label;
  req.banked = desc.banked && kind != media::MediaKind::Floppy;
  req.initial_bank = req.banked ? st.value->bank : 0u;
  req.focus_recent = focus_recent;

  record_event(MacMediaEvent::Kind::PickerOpened, kind, slot, req.initial_bank,
               req.initial_directory,
               external_picker_ != nullptr ? "external_picker" : "in_canvas_picker");

  // TEM-0250: the folder the picker opens on is written to the log of the
  // app: it is the folder of the home that carries the name of the kind.
  {
    const char* const folder = mac_media_kind_folder_name(kind);
    std::fprintf(stderr, "media picker: kind=%s slot=%u directory=%s\n",
                 folder != nullptr ? folder : "LASER_DISC", slot,
                 req.initial_directory.c_str());
  }

  if (external_picker_ != nullptr) {
    const auto picked = external_picker_->pick_media(req);
    if (!picked.status.ok() || !picked.value.has_value()) {
      last_error_ = picked.status.detail;
      return picked.status;
    }
    return apply_picker_outcome(*picked.value);
  }

  const Status opened = picker_.open(req);
  if (opened.ok() && viewport_.width > 0 && viewport_.height > 0) {
    picker_.layout_for_viewport(viewport_);
  }
  return opened;
}

Status MacMediaController::apply_picker_outcome(const gui::MediaPickerOutcome& input) {
  const bool choosing_bank = bank_dialog_.is_open();
  auto outcome = choosing_bank ? bank_dialog_.resolve(input) : input;
  switch (outcome.kind) {
    case gui::MediaPickerOutcomeKind::None:
      return Status{};
    case gui::MediaPickerOutcomeKind::SelectedFile: {
      if (!choosing_bank) {
        const Status prepared = bank_dialog_.prepare(outcome);
        if (!prepared.ok()) {
          last_error_ = prepared.detail;
          if (picker_.is_open()) picker_.set_error_banner(prepared.detail);
          return prepared;
        }
        if (bank_dialog_.is_open()) {
          picker_.close();
          return Status{};
        }
        if (outcome.media_kind == media::MediaKind::Floppy) outcome.bank = 0;
      }
      const Status opened =
          open_media(outcome.media_kind, outcome.slot, outcome.path, outcome.bank);
      if (opened.ok()) {
        bank_dialog_.close();
        picker_.close();
      } else if (picker().is_open()) {
        picker().set_error_banner(opened.detail);
      }
      return opened;
    }
    case gui::MediaPickerOutcomeKind::EjectRequested: {
      const Status closed = close_media(outcome.media_kind, outcome.slot);
      if (closed.ok()) {
        picker_.close();
      } else if (picker_.is_open()) {
        picker_.set_error_banner(closed.detail);
      }
      return closed;
    }
    case gui::MediaPickerOutcomeKind::Cancelled:
      bank_dialog_.close();
      picker_.close();
      record_event(MacMediaEvent::Kind::PickerCancelled, outcome.media_kind,
                   outcome.slot, 0u, "", "cancelled");
      return Status{};
  }
  return Status{};
}

Status MacMediaController::request_create_blank_floppy(std::uint32_t slot,
                                                        std::uint8_t d88_type) {
  if (slot >= manager_->profile().slot_count(media::MediaKind::Floppy)) {
    return {Status::InvalidArgument, "the machine has no such floppy drive"};
  }
  if (dynamic_cast<IMacBlankMediaPort*>(port_) == nullptr) {
    return {Status::Unsupported, "the active media port cannot create blank disks"};
  }
  picker_.close();
  MacCreateMediaRequest request;
  request.kind = media::MediaKind::Floppy;
  request.slot = slot;
  request.title = mac_ui_string("create.title.floppy", ui_locale_);
  request.initial_directory = initial_directory_for_kind(media::MediaKind::Floppy);
  request.default_filename = d88_type == 0x20u ? "blank-2hd.d88"
                             : d88_type == 0x10u ? "blank-2dd.d88"
                                                 : "blank-2d.d88";
  request.default_extension = ".d88";
  request.allowed_extensions = {".d88", ".d77"};
  const Status opened = create_dialog_.open(request);
  if (!opened.ok()) return opened;
  // The format is a property of the selected menu command rather than the
  // generic dialog. Store it until the dialog emits its submit outcome.
  pending_blank_floppy_type_ = d88_type;
  pending_blank_hard_disk_.reset();
  if (viewport_.width > 0 && viewport_.height > 0) {
    create_dialog_.browser().layout_for_viewport(viewport_);
  }
  return Status{};
}

Status MacMediaController::request_create_blank_hard_disk(
    const MacBlankHardDiskCommand& command) {
  if (command.slot >= manager_->profile().slot_count(media::MediaKind::HardDisk)) {
    return {Status::InvalidArgument, "the machine has no such hard disk drive"};
  }
  if (dynamic_cast<IMacBlankMediaPort*>(port_) == nullptr) {
    return {Status::Unsupported, "the active media port cannot create blank disks"};
  }
  picker_.close();
  MacCreateMediaRequest request;
  request.kind = media::MediaKind::HardDisk;
  request.slot = command.slot;
  request.title = mac_ui_string("create.title.hard_disk", ui_locale_);
  request.initial_directory = initial_directory_for_kind(media::MediaKind::HardDisk);
  request.default_filename = command.default_filename;
  request.default_extension = ".hdi";
  // The current core HDI reader parses its full geometry in the first 256
  // bytes. Its NHD reader accesses fields beyond the 256 bytes it reads;
  // expose only the format verified by the live-core read/write fixture.
  request.allowed_extensions = {".hdi"};
  const Status opened = create_dialog_.open(request);
  if (!opened.ok()) return opened;
  pending_blank_hard_disk_ = command.geometry;
  if (viewport_.width > 0 && viewport_.height > 0) {
    create_dialog_.browser().layout_for_viewport(viewport_);
  }
  return Status{};
}

Status MacMediaController::apply_create_outcome(const MacCreateMediaOutcome& outcome) {
  if (outcome.kind == MacCreateMediaOutcomeKind::None ||
      outcome.kind == MacCreateMediaOutcomeKind::Cancelled) {
    return Status{};
  }
  IMacBlankMediaPort* blank_port = dynamic_cast<IMacBlankMediaPort*>(port_);
  if (blank_port == nullptr) {
    return {Status::Unsupported, "the active media port cannot create blank disks"};
  }
  Status created;
  if (outcome.media_kind == media::MediaKind::Floppy) {
    created = blank_port->create_blank_floppy(
        outcome.path, pending_blank_floppy_type_, outcome.overwrite_confirmed);
  } else if (outcome.media_kind == media::MediaKind::HardDisk &&
             pending_blank_hard_disk_.has_value()) {
    created = blank_port->create_blank_hard_disk(
        outcome.path, *pending_blank_hard_disk_, outcome.overwrite_confirmed);
  } else {
    return {Status::InvalidArgument, "unknown blank media creation request"};
  }
  if (!created.ok()) {
    create_dialog_.browser().set_error_banner(created.detail);
    return created;
  }
  const Status mounted = open_media(outcome.media_kind, outcome.slot, outcome.path, 0u);
  if (!mounted.ok()) {
    create_dialog_.browser().set_error_banner(mounted.detail);
    return mounted;
  }
  create_dialog_.close();
  return Status{};
}

bool MacMediaController::query_menu_command_state(
    const std::string& command,
    bool* enabled,
    bool* checked,
    bool* radio,
    std::optional<std::string>* dynamic_label) const {
  const auto blank = parse_blank_floppy_menu_command(command);
  if (blank.has_value()) {
    if (enabled != nullptr) {
      *enabled = blank->slot < manager_->profile().slot_count(media::MediaKind::Floppy) &&
                 dynamic_cast<const IMacBlankMediaPort*>(port_) != nullptr;
    }
    if (checked != nullptr) *checked = false;
    if (radio != nullptr) *radio = false;
    if (dynamic_label != nullptr) dynamic_label->reset();
    return true;
  }
  const auto blank_hd = parse_blank_hard_disk_menu_command(command);
  if (blank_hd.has_value()) {
    if (enabled != nullptr) {
      *enabled = blank_hd->slot < manager_->profile().slot_count(media::MediaKind::HardDisk) &&
                 dynamic_cast<const IMacBlankMediaPort*>(port_) != nullptr;
    }
    if (checked != nullptr) *checked = false;
    if (radio != nullptr) *radio = false;
    if (dynamic_label != nullptr) dynamic_label->reset();
    return true;
  }
  const auto parsed = parse_media_menu_command(command);
  if (!parsed.has_value()) return false;

  if (radio != nullptr) *radio = false;
  if (checked != nullptr) *checked = false;
  if (dynamic_label != nullptr) dynamic_label->reset();

  if (parsed->slot >= manager_->profile().slot_count(parsed->kind)) {
    if (enabled != nullptr) *enabled = false;
    return true;
  }

  const auto st = manager_->state(parsed->kind, parsed->slot);
  const bool occupied = st.status.ok() && st.value.has_value() && st.value->occupied;
  const std::string label =
      (st.status.ok() && st.value.has_value()) ? st.value->label : std::string();

  // TEM-0252: the rule of the original (update_tape_menu) asks the VM
  // whether a tape is inserted in the slot (the core is_tape_inserted), so
  // the transport buttons follow the state of the core and not only the
  // bookkeeping of the media manager.
  bool tape_inserted = occupied;
  if (parsed->kind == media::MediaKind::Tape && port_ != nullptr) {
    const auto port_state = port_->query(parsed->kind, parsed->slot);
    if (port_state.status.ok() && port_state.value.has_value()) {
      tape_inserted = port_state.value->occupied;
    }
  }

  switch (parsed->action) {
    case MacMediaMenuAction::Open:
      if (enabled != nullptr) *enabled = true;
      if (checked != nullptr) *checked = occupied;
      if (occupied && dynamic_label != nullptr) {
        const std::string verb =
            parsed->kind == media::MediaKind::Tape ? "Play" : "Insert";
        *dynamic_label = verb + " [" + label + "]";
      }
      return true;
    case MacMediaMenuAction::Close:
      if (enabled != nullptr) *enabled = occupied;
      if (occupied && dynamic_label != nullptr) {
        const std::string verb =
            parsed->kind == media::MediaKind::HardDisk ? "Unmount" : "Eject";
        *dynamic_label = verb + " (" + label + ")";
      }
      return true;
    case MacMediaMenuAction::Recent: {
      const auto recent = manager_->recent_items(parsed->kind, parsed->slot);
      if (enabled != nullptr) *enabled = !recent.empty();
      if (!recent.empty() && dynamic_label != nullptr) {
        *dynamic_label = "Recent (" + media::media_file_name_of(recent.front()) + ")";
      }
      return true;
    }
    // TEM-0252: the rule of the original (update_tape_menu): the transport
    // buttons of the deck are enabled exactly while a tape is inserted in the
    // slot of the command, and gray otherwise.
    case MacMediaMenuAction::PlayButton:
    case MacMediaMenuAction::StopButton:
    case MacMediaMenuAction::FastForward:
    case MacMediaMenuAction::FastRewind:
    case MacMediaMenuAction::ApssForward:
    case MacMediaMenuAction::ApssRewind:
      if (enabled != nullptr) *enabled = tape_inserted;
      if (checked != nullptr) *checked = false;
      return true;
  }
  return false;
}

gui::ProgressBarState MacMediaController::tape_progress() const {
  gui::ProgressBarState progress;
  const auto* transport=tape_transport_port();
  if (!transport) return progress;
  for (std::uint32_t slot=0;slot<manager_->profile().slot_count(media::MediaKind::Tape);++slot) {
    const auto state=manager_->state(media::MediaKind::Tape,slot);
    if (state.status.ok() && state.value && state.value->occupied && transport->tape_playing(slot)) {
      progress.visible=true;
      progress.percent=static_cast<std::uint32_t>(std::clamp(transport->tape_position(slot),0,100));
      break;
    }
  }
  return progress;
}

const IMacTapeTransportPort* MacMediaController::tape_transport_port() const {
  return dynamic_cast<const IMacTapeTransportPort*>(port_);
}

Status MacMediaController::push_tape_transport(MacTapeTransport transport,
                                                std::uint32_t slot) {
  if (port_ == nullptr) {
    last_error_ = "media port is not attached";
    return {Status::Unavailable, last_error_};
  }
  auto* transport_port = dynamic_cast<IMacTapeTransportPort*>(port_);
  if (transport_port == nullptr) {
    last_error_ = "the active media port cannot drive the tape deck";
    return {Status::Unsupported, last_error_};
  }
  const Status st = transport_port->push_tape_transport(transport, slot);
  if (!st.ok()) {
    last_error_ = st.detail;
    record_event(MacMediaEvent::Kind::MediaError, media::MediaKind::Tape, slot,
                 0u, "", st.detail);
    return st;
  }
  last_error_.clear();
  // The transport of the deck is an operation of the VM: the log of the app
  // carries it with the state of the core after the push (the playing state
  // and the position of the tape), so that the effect of a pushed transport
  // is observable on the real app.
  std::fprintf(stderr, "tape transport: operation=%s slot=%u playing=%d position=%d\n",
               tape_transport_name(transport), slot,
               transport_port->tape_playing(slot) ? 1 : 0,
               transport_port->tape_position(slot));
  record_event(MacMediaEvent::Kind::TapeTransport, media::MediaKind::Tape, slot,
               0u, "", "tape transport");
  return Status{};
}

std::optional<Status> MacMediaController::handle_menu_command(const std::string& command) {
  if (const auto blank = parse_blank_floppy_menu_command(command); blank.has_value()) {
    return request_create_blank_floppy(blank->slot, blank->d88_type);
  }
  if (const auto blank_hd = parse_blank_hard_disk_menu_command(command); blank_hd.has_value()) {
    return request_create_blank_hard_disk(*blank_hd);
  }
  const auto parsed = parse_media_menu_command(command);
  if (!parsed.has_value()) return std::nullopt;
  switch (parsed->action) {
    case MacMediaMenuAction::Open:
      return request_open_for_slot(parsed->kind, parsed->slot, false);
    case MacMediaMenuAction::Close:
      return close_media(parsed->kind, parsed->slot);
    case MacMediaMenuAction::Recent:
      return request_open_for_slot(parsed->kind, parsed->slot, true);
    // TEM-0252: the transport commands of the tape deck push their
    // operation into the core through the VM adapter.
    case MacMediaMenuAction::PlayButton:
    case MacMediaMenuAction::StopButton:
    case MacMediaMenuAction::FastForward:
    case MacMediaMenuAction::FastRewind:
    case MacMediaMenuAction::ApssForward:
    case MacMediaMenuAction::ApssRewind: {
      const auto transport = tape_transport_of(parsed->action);
      if (!transport.has_value()) return std::nullopt;
      return push_tape_transport(*transport, parsed->slot);
    }
  }
  return std::nullopt;
}

Result<std::shared_ptr<const DrawList>> MacMediaController::draw_picker(
    Generation generation,
    const TextureKey* font_atlas_key,
    const MacFontAtlas* font_atlas,
    const Rect& viewport) const {
  viewport_ = viewport;
  if (!picker().is_open() && !create_dialog_.is_open()) {
    return {Status{}, std::nullopt};
  }
  gui::MediaPickerTextFn text_fn;
  if (font_atlas_key != nullptr && font_atlas_key->slot != 0 &&
      font_atlas_key->generation == generation && font_atlas != nullptr) {
    const TextureKey atlas_key = *font_atlas_key;
    // The dimensions of the picker are derived from the viewport, so the
    // glyphs of the atlas are drawn with the same scale as the glyphs of the
    // hierarchical menu (the menu scales the same atlas with the same scale).
    picker().layout_for_viewport(viewport);
    const double default_scale = picker().glyph_scale();
    text_fn = [atlas_key, font_atlas, default_scale](const std::string& text,
                                                     std::int32_t x, std::int32_t y,
                                                     PackedRgba8 tint, double glyph_scale,
                                                     DrawList* out_list) {
      if (out_list == nullptr) return;
      const double scale = glyph_scale > 0.0 ? glyph_scale : default_scale;
      const auto scaled = [&](double pixels) {
        return static_cast<std::int32_t>(std::lround(pixels * scale));
      };
      // TEM-0290: derive baseline from y + scaled(ascent) rather than a fixed
      // row_height offset so every caller's y and glyph_scale are respected.
      const std::int32_t ascent = scaled(font_atlas->ascent());
      DrawCommand run{DrawKind::GlyphRun, {}, {}, {}, Sampling::Nearest, tint, {}};
      std::int32_t pen = x;
      for (const std::uint32_t cp : decode_utf8(text)) {
        const MacFontGlyph& glyph = font_atlas->glyph(cp);
        if (glyph.source.width <= 0 || glyph.source.height <= 0) {
          pen += scaled(8);
          continue;
        }
        const Rect dst{pen + scaled(glyph.offset_left), y + ascent - scaled(glyph.offset_up),
                       std::max(1, scaled(glyph.source.width)),
                       std::max(1, scaled(glyph.source.height))};
        run.glyphs.push_back(Glyph{atlas_key, glyph.source, dst, tint});
        pen += scaled(glyph.advance);
      }
      if (!run.glyphs.empty()) {
        out_list->commands.push_back(std::move(run));
      }
    };
  }
  text_fn = mac_picker_labels(text_fn, ui_locale_);
  auto built = create_dialog_.is_open()
                   ? create_dialog_.build_draw_list(generation, viewport, text_fn)
                   : bank_dialog_.is_open()
                         ? bank_dialog_.build_draw_list(generation, viewport, text_fn, ui_locale_)
                         : picker().build_draw_list(generation, viewport, text_fn);
  if (!built.status.ok() || !built.value.has_value()) {
    return {built.status, std::nullopt};
  }
  return {Status{}, std::make_shared<const DrawList>(std::move(*built.value))};
}

void MacMediaController::on_icon_action(const gui::OverlayActionEvent& action) {
  if (action.band == gui::IconBandKind::Media) {
    const auto kind = media_kind_from_icon(action.media_kind);
    if (kind.has_value()) {
      // TEM-0254: the tap of a media icon opens the menu of that media
      // ("Root > {media}").  The file picker is not opened by the tap: the
      // picker opens when the "insert" item of the menu is chosen.
      if (!open_media_menu(*kind, action.drive_index)) {
        // No menu is bound to the controller, or the menu of the machine
        // has no entry for this media: the picker opens, so that the media
        // stays reachable.
        (void)request_open_for_slot(*kind, action.drive_index, false);
      }
    }
    return;
  }
  if (downstream_icon_target_ != nullptr) {
    downstream_icon_target_->on_icon_action(action);
  }
}

bool MacMediaController::open_media_menu(media::MediaKind kind, std::uint32_t slot) {
  if (!media_menu_opener_) return false;
  if (!media_menu_opener_(kind, slot)) return false;
  record_event(MacMediaEvent::Kind::MediaMenuOpened, kind, slot, 0u, "",
               "media menu");
  return true;
}

bool MacMediaController::pointer(const MacPointerEvent& event,
                                 const std::string& object_id,
                                 const std::string& region) {
  (void)object_id;
  (void)region;
  if (!picker().is_open() && !create_dialog_.is_open()) return false;
  if (event.phase != MacPointerPhase::Down) return true;
  Rect vp = viewport_;
  if (vp.width <= 0 || vp.height <= 0) {
    vp = Rect{0, 0, 960, 640};
  }
  // The timestamp and the click count of the native event reach the picker:
  // a row of the list is activated by a double tap (the rule of the Android
  // original), and the native click count of the second click of a double
  // click is the same double tap.
  if (create_dialog_.is_open()) {
    (void)apply_create_outcome(create_dialog_.pointer(event, vp));
  } else {
    const gui::MediaPickerOutcome outcome =
        picker().click_at(event.x, event.y, vp, event.timestamp_ms, event.native_click_count);
    (void)apply_picker_outcome(outcome);
  }
  return true;
}

bool MacMediaController::scroll(const MacScrollIntent& intent,
                                const std::string& object_id) {
  (void)object_id;
  if (!picker().is_open() && !create_dialog_.is_open()) return false;
  if (create_dialog_.is_open()) {
    create_dialog_.scroll(-intent.dy);
  } else {
    picker().scroll_lines(-intent.dy);
  }
  return true;
}

void MacMediaController::follow_selection_scroll() {
  if (!picker().is_open()) return;
  Rect vp = viewport_;
  if (vp.width <= 0 || vp.height <= 0) {
    vp = Rect{0, 0, 960, 640};
  }
  // Lay out with the current viewport first, so the scroll offset and the
  // visible rows read below are the ones actually on screen (the layout
  // clamps the scroll offset to the scrollable range).
  picker().layout_for_viewport(vp);
  const std::vector<gui::MediaPickerRow>& entries = picker().entries();
  const std::size_t sel = picker().selected_index();
  if (sel >= entries.size()) return;
  // The cancel row is pinned under the list and always visible: it never
  // needs follow scrolling.
  if (entries[sel].kind == gui::MediaPickerRowKind::Cancel) return;
  // The number of scrollable rows on screen: visible_rows() also carries
  // the pinned cancel row, so count every row except that one.
  std::int32_t visible = 0;
  for (const auto& row : picker().visible_rows()) {
    if (row.kind != gui::MediaPickerRowKind::Cancel) ++visible;
  }
  if (visible <= 0) return;
  const std::int32_t offset = picker().scroll_offset();
  const std::int64_t target = static_cast<std::int64_t>(sel);
  if (target < offset) {
    picker().scroll_lines(static_cast<std::int32_t>(target - offset));
  } else if (target > offset + visible - 1) {
    picker().scroll_lines(static_cast<std::int32_t>(target - (offset + visible - 1)));
  }
}

bool MacMediaController::key(const MacHostKeyEvent& event,
                             const std::string& object_id) {
  (void)object_id;
  if (!picker().is_open() && !create_dialog_.is_open()) return false;
  if (create_dialog_.is_open()) {
    (void)apply_create_outcome(create_dialog_.key(event));
    return true;
  }
  if (event.phase != KeyPhase::Down) return true;
  if (event.native_code == kMacKeyUpArrow) {
    picker().move_selection(-1);
    follow_selection_scroll();
  } else if (event.native_code == kMacKeyDownArrow) {
    picker().move_selection(1);
    follow_selection_scroll();
  } else if (event.native_code == kMacKeyReturn || event.native_code == kMacKeyEnter) {
    (void)apply_picker_outcome(picker().activate_selected());
  } else if (event.native_code == kMacKeyBackSpace) {
    // BackSpace: the browser goes to the parent directory, like the
    // [..] Parent Directory row of the list.  A directory without a parent
    // changes nothing.
    (void)picker().go_to_parent();
  } else if (event.native_code == kMacKeyEscape) {
    gui::MediaPickerOutcome cancel;
    cancel.kind = gui::MediaPickerOutcomeKind::Cancelled;
    cancel.media_kind = picker().request().kind;
    cancel.slot = picker().request().slot;
    (void)apply_picker_outcome(cancel);
  }
  return true;
}

} // namespace neo::mac
