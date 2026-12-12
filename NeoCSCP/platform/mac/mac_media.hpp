#pragma once

// Mac frontend media wiring connecting TEM-0091 (neo::media::MediaManager /
// MediaCatalog / IMediaPort) with TEM-0090 (MacIconsWallpaperLayer /
// IconsWallpaperController), TEM-0087/88 (MacMenuController / MacMenuActions),
// and the portable in-canvas MediaFilePicker (TEM-0092).
//
// Zero native macOS file panels or controls are required on the
// primary path; an optional IMediaFilePickerPort override seam is exposed for
// hosts that explicitly request external/native integration.

#include "gui/icons_wallpaper.hpp"
#include "gui/media_picker.hpp"
#include "mac_events.hpp"
#include "mac_create_media_dialog.hpp"
#include "mac_d88_bank_dialog.hpp"
#include "mac_icons_wallpaper.hpp"
#include "mac_menu_font.hpp"
#include "neo/media.hpp"
#include "neo/render.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

// ---------------------------------------------------------------------------
// TEM-0250: the initial folder of the media picker of a media kind
// ---------------------------------------------------------------------------

// The name of the folder of a media kind in the home tree.  The name of the
// kind IS the name of the folder (the original names the folder of a media
// kind after the kind itself: "DISK" / "HDD" / "CD" / "QD" / "TAPE" / "CART" /
// "BUBBLE" / "BIN" -- see the addPath of selectDialog in
// src/Android/android_main.cpp).  There is no conversion table and no
// machine name in the decision.  nullptr is returned for a kind that has no
// folder of its own (the laser disc: the original has no laser disc picker).
const char* mac_media_kind_folder_name(media::MediaKind kind);

// The directory the picker of a media kind opens on:
//   * the place the user left this kind (`remembered_directory`), when it is
//     still a directory -- the picker of a kind reopens there;
//   * otherwise the folder of the kind in the home (`home_directory`), when
//     it exists -- the first open of a kind is on the folder of the kind;
//   * otherwise the home itself;
//   * otherwise the empty string (the picker still opens).
std::string mac_media_initial_directory_for_kind(
    const std::string& home_directory, const std::string& remembered_directory,
    media::MediaKind kind, const std::function<bool(const std::string&)>& is_directory);

// ---------------------------------------------------------------------------
// Media access / loading indicator source (VM -> icon green/red illumination)
// ---------------------------------------------------------------------------

struct MediaAccessState {
  bool loading = false;
  // True for bright green (RGB 77,255,77), false for red (RGB 255,77,77) on
  // dual-color floppy access indicators.
  bool indicator_green = true;
  // The class of the mounted floppy medium (TEM-0144); Unknown for the
  // other kinds.  For the floppy, `loading` carries the access pulse.
  media::FloppyMediumClass medium_class = media::FloppyMediumClass::Unknown;
};

class IMediaActivitySource {
 public:
  virtual ~IMediaActivitySource() = default;
  virtual MediaAccessState query_activity(media::MediaKind kind,
                                          std::uint32_t slot) const = 0;
};

// ---------------------------------------------------------------------------
// Menu command decoding (CSCP resource command keys <-> MediaKind / slot)
// ---------------------------------------------------------------------------

enum class MacMediaMenuAction : std::uint8_t {
  Open = 0,
  Close,
  Recent,
  // TEM-0252: the transport buttons of the tape deck.  One action per
  // command of the original (the play button, the stop button, the fast
  // forward, the fast rewind, the APSS forward and the APSS rewind).
  PlayButton,
  StopButton,
  FastForward,
  FastRewind,
  ApssForward,
  ApssRewind,
};

struct MacBlankFloppyCommand {
  std::uint32_t slot = 0;
  std::uint8_t d88_type = 0;  // 0x00=2D, 0x10=2DD, 0x20=2HD
};

struct MacMediaMenuCommand {
  MacMediaMenuAction action = MacMediaMenuAction::Open;
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;  // 0-based (ID_OPEN_FD1 -> slot 0)
};

// Parses CSCP media menu command keys (e.g. ID_OPEN_FD1, ID_CLOSE_FD1,
// ID_RECENT_FD1, ID_PLAY_TAPE1, ID_CLOSE_TAPE1, ID_OPEN_HD1, ID_CLOSE_HD1,
// ID_OPEN_CD1, ID_OPEN_QD1, ID_OPEN_CART1, ID_OPEN_BUBBLE1, ID_OPEN_LD1,
// ID_LOAD_BINARY1, ID_OPEN_MEMCARD1). Returns std::nullopt for non-media items.
std::optional<MacMediaMenuCommand> parse_media_menu_command(const std::string& command);
std::optional<MacBlankFloppyCommand> parse_blank_floppy_menu_command(
    const std::string& command);

// The CHS format passed to EMU::create_blank_hard_disk.  It remains a Mac
// frontend detail so the frozen portable media API and core headers stay
// unchanged.
struct MacBlankHardDiskGeometry {
  std::int32_t sector_size = 0;
  std::int32_t sectors = 0;
  std::int32_t surfaces = 0;
  std::int32_t cylinders = 0;
};

struct MacBlankHardDiskCommand {
  std::uint32_t slot = 0;
  MacBlankHardDiskGeometry geometry{};
  const char* default_filename = "blank.hdi";
};

std::optional<MacBlankHardDiskCommand> parse_blank_hard_disk_menu_command(
    const std::string& command);

// Optional Mac extension implemented by the live X1 media port.  Keeping the
// image-creation operation beside IMediaPort avoids changing the portable
// media API or the frozen core while still reusing EMU's canonical D88 writer.
class IMacBlankMediaPort {
 public:
  virtual ~IMacBlankMediaPort() = default;
  virtual Status create_blank_floppy(const std::string& path,
                                     std::uint8_t d88_type,
                                     bool overwrite_confirmed) = 0;
  virtual Status create_blank_hard_disk(const std::string& path,
                                        const MacBlankHardDiskGeometry& geometry,
                                        bool overwrite_confirmed) {
    (void)path;
    (void)geometry;
    (void)overwrite_confirmed;
    return {Status::Unsupported, "the media port cannot create hard disks"};
  }
};

// Maps gui::MediaIconKind back to neo::media::MediaKind.
std::optional<media::MediaKind> media_kind_from_icon(gui::MediaIconKind icon_kind);

// TEM-0254: the command keys that identify the menu of a media slot.
//
// The menu of a media is the popup of the menu tree that carries the
// commands of that media: the popup that carries "ID_OPEN_FD1" is the menu
// of the floppy slot 0, the popup that carries "ID_PLAY_TAPE1" is the menu
// of the tape deck, and so on.  The keys are the candidates of the lookup,
// in the order of the priority: the first key that the menu of the machine
// carries names the menu of the media.
//
// The number of the key is the number of the slot in the machine, counted
// from one, as the commands of the original count it.
std::vector<std::string> mac_media_menu_command_keys(media::MediaKind kind,
                                                      std::uint32_t slot);

// ---------------------------------------------------------------------------
// TEM-0252: the transport of the tape deck
// ---------------------------------------------------------------------------

// The transport operations of the tape deck.  The names are the names of the
// core API they reach (EMU::push_play / push_stop / push_fast_forward /
// push_fast_rewind / push_apss_forward / push_apss_rewind).
enum class MacTapeTransport : std::uint8_t {
  Play = 0,
  Stop,
  FastForward,
  FastRewind,
  ApssForward,
  ApssRewind,
};

// The transport of the tape deck as the original wires it: the transport
// commands of the media menu reach the core through the VM adapter (the
// live media port), which pushes the operation of the deck into the core.
// The observation of the transport (the playing state and the position of
// the tape) is the observation of the core, so that the effect of a pushed
// transport is measurable.
class IMacTapeTransportPort {
 public:
  virtual ~IMacTapeTransportPort() = default;
  // Pushes one transport operation of the deck of the tape slot.
  virtual Status push_tape_transport(MacTapeTransport transport,
                                      std::uint32_t slot) = 0;
  // True while the tape of the slot plays (the core is_tape_playing).
  virtual bool tape_playing(std::uint32_t slot) const = 0;
  // The position of the tape of the slot (the core get_tape_position).
  virtual int tape_position(std::uint32_t slot) const = 0;
};

// ---------------------------------------------------------------------------
// Media event log entry for verification & diagnostics
// ---------------------------------------------------------------------------

struct MacMediaEvent {
  enum class Kind : std::uint8_t {
    PickerOpened = 0,
    PickerCancelled,
    MediaOpened,
    MediaClosed,
    MediaError,
    DropProcessed,
    // TEM-0252: a transport operation of the tape deck was pushed.
    TapeTransport,
    // TEM-0254: the menu of a media was opened by the tap of its icon.
    MediaMenuOpened,
  };
  Kind event_kind = Kind::PickerOpened;
  media::MediaKind media_kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::uint32_t bank = 0;
  std::string path;
  std::string detail;
};

// ---------------------------------------------------------------------------
// Configuration & controller
// ---------------------------------------------------------------------------

struct MacMediaOptions {
  // Initial directory shown by the in-canvas MediaFilePicker.  It is the
  // fallback that is used when the home folder is unknown.
  std::string initial_directory;
  // TEM-0250: the home folder of the machine.  The picker of a media kind
  // opens on the subfolder of the home that carries the name of the kind
  // (DISK / HDD / CD / QD / TAPE / CART / BUBBLE / BIN); the home itself is
  // the fallback when the folder of the kind does not exist.
  std::string home_directory;
  // Optional root directory limit for PosixFileSystemPort (when filesystem is null).
  std::string root_directory_limit;
  // Optional injected filesystem port (defaults to PosixFileSystemPort).
  std::shared_ptr<const gui::IFileSystemPort> filesystem;
  // Optional activity source queried during sync_icons() for live loading state.
  const IMediaActivitySource* activity_source = nullptr;
  // Optional external/native picker override. When null (default), Neo's
  // portable in-canvas MediaFilePicker is used with zero native panels.
  gui::IMediaFilePickerPort* external_picker = nullptr;
  // Optional downstream icon action target receiving non-media system icons.
  IMacIconActionTarget* downstream_icon_target = nullptr;
  // TEM-0254: the opener of the media menu.  The tap of a media icon opens
  // the menu of that media ("Root > {media}") through this hook; the file
  // picker is not opened by the tap, it opens when the "insert" item of the
  // menu is chosen.  The hook reports whether it opened a menu.
  using MediaMenuOpener = std::function<bool(media::MediaKind, std::uint32_t)>;
  MediaMenuOpener media_menu_opener;
};

// Connects MediaManager + IMediaPort + IconsWallpaperLayer + MacMenuController
// + portable in-canvas MediaFilePicker (with optional external picker seam).
class MacMediaController final : public IMacIconActionTarget,
                                 public IWsObjectHandler {
 public:
  static Result<std::unique_ptr<MacMediaController>> create(
      media::MediaMachineProfile profile,
      media::IMediaPort* port,
      MacIconsWallpaperLayer* icons_layer,
      const MacMediaOptions& options = {});

  ~MacMediaController() override = default;
  MacMediaController(const MacMediaController&) = delete;
  MacMediaController& operator=(const MacMediaController&) = delete;

  // Underlying TEM-0091 MediaManager, IMediaPort, and portable in-canvas picker.
  media::MediaManager& manager() { return *manager_; }
  const media::MediaManager& manager() const { return *manager_; }
  media::IMediaPort* port() { return port_; }
  const media::IMediaPort* port() const { return port_; }
  gui::MediaFilePicker& picker() { return bank_dialog_.is_open() ? bank_dialog_.picker() : picker_; }
  const gui::MediaFilePicker& picker() const { return bank_dialog_.is_open() ? bank_dialog_.picker() : picker_; }
  bool picker_open() const { return picker().is_open() || create_dialog_.is_open(); }
  bool bank_dialog_open() const { return bank_dialog_.is_open(); }
  bool create_dialog_open() const { return create_dialog_.is_open(); }
  MacCreateMediaDialog& create_dialog() { return create_dialog_; }
  const MacCreateMediaDialog& create_dialog() const { return create_dialog_; }

  void set_ui_locale(const std::string& locale) {
    ui_locale_ = locale;
    create_dialog_.set_locale(locale);
  }
  const std::string& ui_locale() const { return ui_locale_; }

  // Runtime seam updates.
  void set_icons_layer(MacIconsWallpaperLayer* icons_layer);
  void set_activity_source(const IMediaActivitySource* source);
  void set_external_picker(gui::IMediaFilePickerPort* external_picker) {
    external_picker_ = external_picker;
  }
  void set_downstream_icon_target(IMacIconActionTarget* target) {
    downstream_icon_target_ = target;
  }
  // TEM-0254: the opener of the media menu (the hook of the host that owns
  // the menu).  The tap of a media icon opens the menu of that media.
  void set_media_menu_opener(MacMediaOptions::MediaMenuOpener opener) {
    media_menu_opener_ = std::move(opener);
  }
  void set_viewport(const Rect& viewport) { viewport_ = viewport; }
  const Rect& viewport() const { return viewport_; }

  // Direct media operations (route through MediaManager -> IMediaPort -> icons).
  Status open_media(media::MediaKind kind, std::uint32_t slot,
                    const std::string& path, std::uint32_t bank = 0);
  Status close_media(media::MediaKind kind, std::uint32_t slot);
  std::vector<media::MediaManager::DropOutcome> accept_drop(
      const std::vector<std::string>& paths);

  // TEM-0250: the directory the picker of a media kind opens on.  It is the
  // folder of the home that carries the name of the kind (DISK / HDD / CD /
  // QD / TAPE / CART / BUBBLE / BIN); the home itself is the fallback when
  // the folder of the kind does not exist (the picker always opens).
  std::string initial_directory_for_kind(media::MediaKind kind) const;
  // The home folder the per-kind folders live in ("" when it is unknown).
  const std::string& home_directory() const { return home_directory_; }

  // Explicit loading indicator control (combined with IMediaActivitySource).
  Status set_slot_loading(media::MediaKind kind, std::uint32_t slot,
                          bool loading, bool indicator_green = true);
  void clear_slot_loading(media::MediaKind kind, std::uint32_t slot);

  // Synchronizes all machine media slots from MediaManager + activity/loading
  // state into MacIconsWallpaperLayer (empty dim / mounted idle / loading lit).
  void sync_icons();

  // Triggers file selection for `(kind, slot)` using external_picker_ if set
  // or the portable in-canvas MediaFilePicker otherwise.
  Status request_open_for_slot(media::MediaKind kind, std::uint32_t slot,
                               bool focus_recent = false);

  // TEM-0254: opens the menu of the media slot ("Root > {media}") through
  // the opener of the host.  It reports whether a menu was opened; the
  // file picker is not opened here.
  bool open_media_menu(media::MediaKind kind, std::uint32_t slot);

  // Applies an outcome emitted by MediaFilePicker or IMediaFilePickerPort.
  Status apply_picker_outcome(const gui::MediaPickerOutcome& outcome);
  Status request_create_blank_floppy(std::uint32_t slot, std::uint8_t d88_type);
  Status request_create_blank_hard_disk(const MacBlankHardDiskCommand& command);

  // TEM-0252: the transport of the tape deck.  The transport port is the
  // media port of the live VM when it can drive the deck (it reaches the
  // core EMU API); it is null on a port without the tape deck.
  const IMacTapeTransportPort* tape_transport_port() const;
  gui::ProgressBarState tape_progress() const;
  // Pushes one transport operation of the deck of a tape slot into the core.
  Status push_tape_transport(MacTapeTransport transport, std::uint32_t slot);

  // Menu integration:
  //   - query_menu_command_state: fills dynamic enabled/checked/label for media
  //     menu items; returns false for non-media commands so TEM-0088 handles them.
  //   - handle_menu_command: executes media menu commands; returns std::nullopt
  //     for non-media commands.
  bool query_menu_command_state(const std::string& command,
                                bool* enabled,
                                bool* checked,
                                bool* radio,
                                std::optional<std::string>* dynamic_label) const;
  std::optional<Status> handle_menu_command(const std::string& command);

  // Builds the in-canvas picker overlay DrawList (empty when picker is closed).
  // Uses `font_atlas` + `font_atlas_key` (DotGothic16) when provided; falls
  // back to geometric rects without OS fonts if unavailable.
  Result<std::shared_ptr<const DrawList>> draw_picker(
      Generation generation,
      const TextureKey* font_atlas_key,
      const MacFontAtlas* font_atlas,
      const Rect& viewport) const;

  // Diagnostic event history.
  const std::vector<MacMediaEvent>& event_history() const { return history_; }
  void clear_event_history() { history_.clear(); }
  const std::string& last_error() const { return last_error_; }

  // IMacIconActionTarget: intercepts media icon taps/clicks to open the
  // menu of that media (TEM-0254); forwards system icon taps/clicks to
  // downstream_icon_target_.
  void on_icon_action(const gui::OverlayActionEvent& action) override;

  // IWsObjectHandler: topmost modal handler for the in-canvas MediaFilePicker.
  bool pointer(const MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override;
  bool scroll(const MacScrollIntent& intent, const std::string& object_id) override;
  bool key(const MacHostKeyEvent& event, const std::string& object_id) override;

 private:
  using SlotKey = std::pair<media::MediaKind, std::uint32_t>;

  MacMediaController(std::unique_ptr<media::MediaManager> manager,
                     media::IMediaPort* port,
                     MacIconsWallpaperLayer* icons_layer,
                     std::shared_ptr<const gui::IFileSystemPort> fs,
                     const MacMediaOptions& options);

  // Scrolls the picker list so the selected row stays visible after a
  // keyboard selection move (TEM-0150).
  void follow_selection_scroll();
  Status apply_create_outcome(const MacCreateMediaOutcome& outcome);

  void record_event(MacMediaEvent::Kind event_kind,
                    media::MediaKind media_kind,
                    std::uint32_t slot,
                    std::uint32_t bank,
                    const std::string& path,
                    const std::string& detail);
  // TEM-0250: true when `path` is a directory (the filesystem port of the
  // picker is used when it is available).
  bool path_is_directory(const std::string& path) const;

  std::unique_ptr<media::MediaManager> manager_;
  media::IMediaPort* port_ = nullptr;
  MacIconsWallpaperLayer* icons_layer_ = nullptr;
  const IMediaActivitySource* activity_source_ = nullptr;
  gui::IMediaFilePickerPort* external_picker_ = nullptr;
  IMacIconActionTarget* downstream_icon_target_ = nullptr;
  // TEM-0254: the opener of the media menu (the host that owns the menu).
  MacMediaOptions::MediaMenuOpener media_menu_opener_;
  gui::MediaFilePicker picker_;
  MacCreateMediaDialog create_dialog_;
  MacD88BankDialog bank_dialog_;
  std::string ui_locale_ = "en";
  std::uint8_t pending_blank_floppy_type_ = 0;
  std::optional<MacBlankHardDiskGeometry> pending_blank_hard_disk_;
  std::string current_directory_;
  // TEM-0250: the home folder and the last directory of every media kind
  // (the picker of a kind reopens on the folder of the kind, and on the
  // place the user left the kind after that).
  std::string home_directory_;
  std::map<media::MediaKind, std::string> kind_directories_;
  std::shared_ptr<const gui::IFileSystemPort> filesystem_;
  mutable Rect viewport_{};
  std::map<SlotKey, MediaAccessState> loading_overrides_;
  std::vector<MacMediaEvent> history_;
  std::string last_error_;
};

} // namespace neo::mac
