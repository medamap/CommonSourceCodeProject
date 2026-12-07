#pragma once

// Portable in-canvas software media file browser for NeoCSCP (TEM-0092).
//
// Design rationale:
//   - NeoCSCP draws the entire user interface onto its backend-neutral render
//     surface (Metal -> CoreGraphics -> Direct; zero native GUI controls).
//   - Relying primarily on native macOS file panels would break fullscreen
//     presentation, couple file selection to AppKit's modal runloop, prevent
//     consistent cross-platform rollout (iOS, Android, Windows, Linux, RPi,
//     Wasm), and block headless mechanical verification.
//   - Therefore, MediaFilePicker implements a portable, extension-filtered,
//     scrollable in-canvas file browser directly on DrawList, backed by an
//     injectable IFileSystemPort (POSIX std::filesystem by default, or
//     in-memory/sandboxed directory views in tests/Wasm).
//   - An optional IMediaFilePickerPort seam allows a host to plug in an
//     external/native picker if explicitly desired (e.g., macOS App Sandbox
//     security-scoped bookmarks) without modifying core media wiring.

#include "../include/neo/media.hpp"
#include "../include/neo/render.hpp"
#include "../include/neo/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::gui {

// ---------------------------------------------------------------------------
// Portable filesystem abstraction
// ---------------------------------------------------------------------------

struct FileSystemEntry {
  std::string name;
  std::string full_path;
  bool is_directory = false;
  std::uint64_t size_bytes = 0;
};

class IFileSystemPort {
 public:
  virtual ~IFileSystemPort() = default;

  // Lists entries inside `directory`. Implementations need not filter by
  // extension; MediaFilePicker applies MediaCatalog/MediaMachineProfile filters.
  virtual Result<std::vector<FileSystemEntry>> list_directory(
      const std::string& directory) const = 0;

  // Returns the parent directory of `directory`, or std::nullopt if at root
  // (or clamped at a configured root jail).
  virtual std::optional<std::string> parent_directory(
      const std::string& directory) const = 0;

  // Returns true if `path` exists as a regular file.
  virtual bool is_regular_file(const std::string& path) const = 0;

  // Returns true if `path` exists as a directory.
  virtual bool is_directory(const std::string& path) const = 0;
};

// Default POSIX / std::filesystem implementation.
// Optional `root_limit` clamps parent traversal so the browser cannot escape
// a workspace/sandbox root directory.
class PosixFileSystemPort final : public IFileSystemPort {
 public:
  explicit PosixFileSystemPort(std::string root_limit = "");

  Result<std::vector<FileSystemEntry>> list_directory(
      const std::string& directory) const override;
  std::optional<std::string> parent_directory(
      const std::string& directory) const override;
  bool is_regular_file(const std::string& path) const override;
  bool is_directory(const std::string& path) const override;

  const std::string& root_limit() const { return root_limit_; }

 private:
  std::string root_limit_;
};

// ---------------------------------------------------------------------------
// File picker request / outcome & optional external picker seam
// ---------------------------------------------------------------------------

struct MediaPickerRequest {
  media::MediaKind kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::string title;
  std::string initial_directory;
  std::vector<std::string> allowed_extensions;  // lower-case with leading dot
  std::vector<std::string> recent_paths;
  bool slot_occupied = false;
  std::string mounted_label;
  bool banked = false;
  std::uint32_t initial_bank = 0;
  bool focus_recent = false;
  // TEM-0290: when true, reserves one footer-height band directly above the
  // picker footer for host-owned controls (e.g. the blank-media filename bar)
  // so they never overlap the picker footer text.
  bool reserve_host_band = false;
};

enum class MediaPickerOutcomeKind {
  None = 0,
  SelectedFile,
  EjectRequested,
  Cancelled,
};

struct MediaPickerOutcome {
  MediaPickerOutcomeKind kind = MediaPickerOutcomeKind::None;
  media::MediaKind media_kind = media::MediaKind::Floppy;
  std::uint32_t slot = 0;
  std::string path;
  std::uint32_t bank = 0;
};

// Optional seam for hosts that explicitly want to substitute an external
// (e.g. OS-native or remote-controlled) file picker. When absent, Neo's
// in-canvas MediaFilePicker handles selection with zero native panels.
class IMediaFilePickerPort {
 public:
  virtual ~IMediaFilePickerPort() = default;
  virtual Result<MediaPickerOutcome> pick_media(const MediaPickerRequest& request) = 0;
};

// ---------------------------------------------------------------------------
// In-canvas MediaFilePicker metrics, colors, rows, and controller
// ---------------------------------------------------------------------------

struct MediaPickerMetrics {
  // The dimensions of the picker on the reference surface (960x640).  The
  // dimensions of another surface are these scaled by the scale of the
  // viewport (see MediaFilePicker::scaled_metrics).  The picker applies
  // its own 0.75 factor on top of that scale (TEM-0164), independently of
  // the letters of the hierarchical menu.
  std::int32_t header_height = 28;
  std::int32_t row_height = 24;
  std::int32_t footer_height = 28;
  std::int32_t padding_x = 12;
  std::int32_t scrollbar_width = 8;
  std::int32_t min_panel_width = 320;
  std::int32_t max_panel_width = 640;
  std::int32_t min_panel_height = 200;
  std::int32_t max_panel_height = 560;
  std::int32_t panel_margin = 16;
};

struct MediaPickerColors {
  PackedRgba8 backdrop{0x0A0A12C0u};        // Semi-transparent modal scrim
  PackedRgba8 panel{0x181C26FFu};           // Main panel surface
  PackedRgba8 border{0x4A6080FFu};          // Panel border
  PackedRgba8 header{0x243044FFu};          // Title / breadcrumb bar
  PackedRgba8 footer{0x202634FFu};          // Status / filter / cancel bar
  PackedRgba8 selected{0x38548AFFu};        // Selected row highlight
  PackedRgba8 text_file{0xE8ECF4FFu};       // Matching media file
  PackedRgba8 text_dir{0xFFD600FFu};        // Directory / parent nav
  PackedRgba8 text_recent{0x7CE898FFu};     // Recent mounted item
  PackedRgba8 text_eject{0xFF7070FFu};      // Eject action row
  PackedRgba8 text_cancel{0xC8CED8FFu};     // Cancel / close action row
  PackedRgba8 text_error{0xFF5555FFu};      // Inline error banner
  PackedRgba8 scrollbar_track{0x12161EFFu};
  PackedRgba8 scrollbar_thumb{0x8894A8FFu};
};

enum class MediaPickerRowKind : std::uint8_t {
  EjectCurrent = 0,
  RecentFile,
  ParentDir,
  Directory,
  MediaFile,
  Cancel,
};

struct MediaPickerRow {
  std::string id;
  MediaPickerRowKind kind = MediaPickerRowKind::MediaFile;
  std::string label;
  std::string full_path;
  Rect rect{};
};

// Optional text-shaping callback supplied by the host (e.g., DotGothic16
// MacFontAtlas) so MediaFilePicker stays 100% OS-font independent.
//
// The `glyph_scale` is the scale of the interface of the viewport: the host
// draws the glyphs of the atlas with that scale, so that the letters of the
// picker have the same size as the letters of the hierarchical menu.
using MediaPickerTextFn = std::function<void(
    const std::string& text, std::int32_t x, std::int32_t y,
    PackedRgba8 tint, double glyph_scale, DrawList* out_list)>;

class MediaFilePicker {
 public:
  // The window of the double tap that activates a row.
  //
  // The Android original of the media select dialog activates an item of the
  // list on the second tap of a double tap: the original keeps the time of
  // the last tap of every button and selects the item when the next tap of
  // the same button comes inside this window (500 ms).
  static constexpr std::uint64_t kDoubleTapTimeoutMs = 500;

  explicit MediaFilePicker(std::shared_ptr<const IFileSystemPort> fs = nullptr);

  // Opens the in-canvas browser for `request`. Reads `request.initial_directory`
  // via IFileSystemPort, filters files by `request.allowed_extensions`, and
  // builds the navigable row list.
  Status open(const MediaPickerRequest& request);

  // Closes the browser without emitting a selection.
  void close();

  bool is_open() const { return open_; }
  const MediaPickerRequest& request() const { return request_; }
  const std::string& current_directory() const { return current_dir_; }
  const std::string& error_banner() const { return error_banner_; }
  void set_error_banner(const std::string& message) { error_banner_ = message; }

  // Selected row index and scroll offset (in rows).
  std::size_t selected_index() const { return selected_index_; }
  std::int32_t scroll_offset() const { return scroll_offset_; }

  // Bank selection for banked media (Floppy d88, Bubble b77).
  std::uint32_t selected_bank() const { return selected_bank_; }
  void set_selected_bank(std::uint32_t bank) { selected_bank_ = bank; }

  // All logical rows (unclipped) and currently visible rows (populated by layout/draw).
  const std::vector<MediaPickerRow>& entries() const { return entries_; }
  const std::vector<MediaPickerRow>& visible_rows() const { return visible_rows_; }

  // Computes the centered panel rectangle inside `viewport`.
  static Rect panel_rect(const MediaPickerMetrics& metrics, const Rect& viewport);

  // Computes the host-owned band directly above the footer bar (used when
  // `request.reserve_host_band` is true).
  static Rect host_band_rect(const Rect& panel, const MediaPickerMetrics& metrics);

  // Computes the footer bar rectangle at the bottom of `panel`.
  static Rect footer_rect(const Rect& panel, const MediaPickerMetrics& metrics);

  // The scale of the interface for a viewport.
  //
  // The scale is the ratio of the viewport to the reference surface
  // (960x640), raised by the base multiplier of the letters.  The formula is
  // the shared source of the scale of the interface (neo/scale.hpp), the same
  // one the hierarchical menu uses.
  static double scale_for_viewport(const Rect& viewport);

  // The metrics of the picker on a viewport: the metrics of the reference
  // surface scaled by the scale of the viewport.
  static MediaPickerMetrics scaled_metrics(const MediaPickerMetrics& base, const Rect& viewport);

  // The metrics in use for the layout of the last viewport (the metrics of
  // the reference surface scaled by the scale of that viewport).
  const MediaPickerMetrics& metrics() const { return effective_metrics_; }
  // The metrics of the reference surface (before the scaling).
  const MediaPickerMetrics& base_metrics() const { return metrics_; }
  // The scale of the interface of the last layout.
  double glyph_scale() const { return glyph_scale_; }
  const MediaPickerColors& colors() const { return colors_; }

  // Navigation & activation primitives (used by pointer, wheel, and keyboard).
  void select_index(std::size_t index);
  void move_selection(std::int32_t delta);
  void scroll_lines(std::int32_t delta_lines);
  Status navigate_directory(const std::string& directory);

  // Moves the browser to the parent directory of the current one.
  //
  // It is the movement of the [..] Parent Directory row of the list, and it
  // is the movement of the BackSpace key of the host.  It returns false when
  // the current directory has no parent: the browser stays where it is.
  bool go_to_parent();
  MediaPickerOutcome activate_selected();
  MediaPickerOutcome activate_row_id(const std::string& row_id);

  // Moves the selection to the row with the given id (no activation).
  void select_row_id(const std::string& row_id);

  // The kind of the row with the given id (MediaFilePickerRowKind::MediaFile
  // when the row is unknown).
  MediaPickerRowKind row_kind_of(const std::string& row_id) const;

  // Hit-tests `x, y` against `visible_rows_` (computed by update_layout/draw).
  std::string row_at(std::int32_t x, std::int32_t y) const;

  // Pointer click at surface pixels (x, y).
  //
  // The rules follow the Android original of the media select dialog:
  //   - a row of the list ([..], a folder, a file, a recent item, the eject
  //     row) is activated by a double tap: the first tap only moves the
  //     selection, the second tap of the same row inside the double tap
  //     window activates it;
  //   - the cancel row is the cancel button of the original and answers a
  //     single tap;
  //   - a click outside the panel is swallowed by the modal browser and
  //     changes nothing (the dialog of the original is not closed by a touch
  //     outside; the Escape key is the analog of the back key of the
  //     original).
  //
  // `timestamp_ms` is the time of the pointer event (0 = the internal clock)
  // and `native_click_count` is the click count of the native event (2 = the
  // second click of a native double click).
  MediaPickerOutcome click_at(std::int32_t x, std::int32_t y, const Rect& viewport,
                              std::uint64_t timestamp_ms = 0,
                              std::uint64_t native_click_count = 0);

  // Updates visible row rectangles for `viewport` (without requiring a DrawList).
  //
  // The layout is the single source of the geometry of the picker: the
  // rectangles of the rows computed here are the ones the drawing uses and
  // the ones the hit test uses.
  void layout_for_viewport(const Rect& viewport) const;

  // Emits a backend-neutral DrawList for the in-canvas picker overlay.
  Result<DrawList> build_draw_list(Generation generation,
                                   const Rect& viewport,
                                   const MediaPickerTextFn& text_fn = {}) const;

  // Header text showing media kind, slot, and current directory.
  std::string header_text() const;
  // Footer text showing active extension filter summary and bank (if banked).
  std::string footer_text() const;

 private:
  // The geometry of the list of the panel.
  //
  // The cancel row is the cancel button of the Android original: it sits
  // under the list, outside the scrollable area, and never scrolls away.
  struct ListLayout {
    Rect items{};                 // the area of the list (the pinned row included)
    std::int32_t scroll_height = 0;  // the scrollable height (the pinned row excluded)
    std::int32_t visible_cap = 0;    // the number of rows of the scrollable area
    bool has_cancel_row = false;
  };

  // The geometry of the list for the given panel rectangle and metrics.
  static ListLayout compute_list_layout(const Rect& panel, const MediaPickerMetrics& metrics,
                                        bool has_cancel_row,
                                        std::int32_t host_band_height = 0);

  // The index of the cancel row in `entries_` (none when there is no cancel
  // row).
  std::optional<std::size_t> cancel_row_index() const;

  // Forgets the state of the last tap (the double tap needs two taps).
  void reset_tap_state();

  Status refresh_entries();
  bool extension_allowed(const std::string& path) const;

  std::shared_ptr<const IFileSystemPort> fs_;
  // The metrics of the reference surface.
  MediaPickerMetrics metrics_{};
  // The metrics in use for the last layout (the metrics of the reference
  // surface scaled by the scale of the last viewport).
  mutable MediaPickerMetrics effective_metrics_{};
  // The scale of the interface of the last layout.
  mutable double glyph_scale_ = 1.0;
  MediaPickerColors colors_{};
  bool open_ = false;
  MediaPickerRequest request_{};
  std::string current_dir_;
  std::string error_banner_;
  std::uint32_t selected_bank_ = 0;
  std::size_t selected_index_ = 0;
  mutable std::int32_t scroll_offset_ = 0;
  std::vector<MediaPickerRow> entries_;
  mutable std::vector<MediaPickerRow> visible_rows_;
  mutable Rect last_panel_rect_{};
  // The geometry of the list of the last layout (the single source of the
  // rectangles of the drawing and of the hit test).
  mutable ListLayout list_layout_{};
  // The state of the last tap of the pointer (the double tap of the Android
  // original).
  std::string last_tap_row_id_;
  std::uint64_t last_tap_ms_ = 0;
  std::uint64_t last_tap_click_count_ = 0;
  bool has_last_tap_ = false;
};

} // namespace neo::gui
