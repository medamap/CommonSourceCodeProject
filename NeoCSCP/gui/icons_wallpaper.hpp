#pragma once

// Neo GUI-layer icons (GlIcon), wallpaper (GlWallPaper), and progress bar
// (GlProgress) foundation for TEM-0090.
//
// Authoritative semantics (MewMew/Instructions/m5-icons-wallpaper.md & M4):
//   - Landscape (W > H): left = media icons, right = system icons.
//   - Portrait (W <= H): top = system icons, bottom = media icons.
//   - Progress bar: bottom edge of the composite, width equal to VM screen width,
//     green fill (RGB 0,255,0), >= 99% treated as 100% full, drawn when visible.
//   - Loading-media icon: lit green (RGB 77,255,77).
//   - Icon counts and kinds are machine-dependent (system icons vary with
//     joystick / mouse / PCG / etc.; media icons vary with machine drive slots).
//   - Movie background and superimpose are explicitly excluded as future
//     features (rejected with Status::Unsupported / Status::UnsupportedComposition).
//
// This module is portable C++17 inside NeoCSCP/gui/ with zero native GUI,
// zero OS font/icon dependencies, zero GLES, and zero protected core includes.

#include "../include/neo/layout.hpp"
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
// Fixed product constants & colors (matching Android GlIcon/GlProgress & M4)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kOverlayProgressThicknessEmu = 5;
constexpr std::uint32_t kOverlayIconAtlasTilePx = 16;
constexpr std::uint32_t kCanonicalIconTilePx = 64;

// Canonical premultiplied RGBA8 colors (0xRRGGBBAA).
constexpr PackedRgba8 kColorIconDimGray{0x4D4D4DFFu};       // RGB(0.3, 0.3, 0.3)
constexpr PackedRgba8 kColorIconWhite{0xFFFFFFFFu};         // RGB(1.0, 1.0, 1.0)
constexpr PackedRgba8 kColorMediaIdle{0xCCCCCCFFu};         // RGB(0.8, 0.8, 0.8)
constexpr PackedRgba8 kColorMediaLoadingGreen{0x4DFF4DFFu}; // RGB(0.3, 1.0, 0.3)
constexpr PackedRgba8 kColorMediaLoadingRed{0xFF4D4DFFu};   // RGB(1.0, 0.3, 0.3)
// The floppy lamp colors of the boss specification (TEM-0144).  The hues are
// chosen so that the four states are separable by their dominant channels in
// a screenshot: red, pink, green, yellow-green.
constexpr PackedRgba8 kColorFloppyIdleLow{0xFF2020FFu};     // RGB(255, 32, 32) red
constexpr PackedRgba8 kColorFloppyAccessLow{0xFF70C8FFu};   // RGB(255, 112, 200) pink
constexpr PackedRgba8 kColorFloppyIdleHigh{0x20C820FFu};    // RGB(32, 200, 32) green
constexpr PackedRgba8 kColorFloppyAccessHigh{0xADFF2FFFu};  // RGB(173, 255, 47) yellow-green
constexpr PackedRgba8 kColorIconBacking{0x14141CFFu};       // Subtle dark backing
constexpr PackedRgba8 kColorProgressGreen{0x00FF00FFu};     // RGB(0, 255, 0)

// ---------------------------------------------------------------------------
// Machine-variable icon catalog & state
// ---------------------------------------------------------------------------

enum class IconBandKind { Media, System };
enum class IconBandSide { Left, Right, Top, Bottom };

// System icon kinds in canonical Android order (android_main.cpp:5533-5559).
enum class SystemIconKind : std::uint8_t {
  Exit = 0,
  Reset,
  Keyboard,
  Joystick,
  Mouse,
  Sound,
  Wallpaper,
  Screenshot,
  Midi,
  ColorBlind,
  Pcg,
  Config,
};

// Media (file) icon kinds in canonical Android order (android_main.cpp:7512-7579)
// extended with Neo MediaKind entries (MemoryCard, LaserDisc).
enum class MediaIconKind : std::uint8_t {
  Floppy = 0,
  HardDisk,
  CompactDisc,
  QuickDisk,
  Tape,
  Cartridge,
  Bubble,
  Binary,
  MemoryCard,
  LaserDisc,
};

struct MediaSlotDescriptor {
  MediaIconKind kind = MediaIconKind::Floppy;
  std::uint32_t drive_index = 0;
};

// Machine-specific icon configuration.  Both system and media bands vary by
// machine (for example PCG on MZ-700/PC-8801 vs absent on X1turbo; FDD/HDD/CD/
// QD/TAPE/CART/BUBBLE/BIN drive counts).
struct MachineIconCapabilities {
  std::string machine_id;
  bool has_joystick = false;
  bool has_mouse = false;
  bool has_pcg = false;
  bool has_midi = false;
  bool pcg_initial_on = false;
  bool sound_initial_on = true;
  bool mouse_initial_on = false;
  bool keyboard_initial_on = false;
  std::vector<MediaSlotDescriptor> media_slots;
};

// Converts neo::media::MediaKind <-> MediaIconKind and builds capabilities
// from a neo::media::MediaMachineProfile.
MediaIconKind media_icon_kind_from_media(neo::media::MediaKind kind);
MachineIconCapabilities make_machine_icon_capabilities(
    const neo::media::MediaMachineProfile& profile,
    bool has_joystick = false,
    bool has_mouse = false,
    bool has_pcg = false,
    bool pcg_initial_on = false,
    bool sound_initial_on = true,
    bool has_midi = false);

const char* system_icon_name(SystemIconKind kind);
const char* media_icon_prefix(MediaIconKind kind);
std::string make_system_icon_id(SystemIconKind kind);
std::string make_media_icon_id(MediaIconKind kind, std::uint32_t drive_index);

struct SystemIconState {
  SystemIconKind kind = SystemIconKind::Exit;
  std::string id;
  std::string label;
  bool is_toggle = false;
  bool toggle_on = false;
};

struct MediaIconState {
  MediaIconKind kind = MediaIconKind::Floppy;
  std::uint32_t drive_index = 0;
  std::string id;
  std::string label;
  bool inserted = false;
  bool loading = false;
  // Default true so loading media lights bright green (0x4DFF4DFF).
  // Dual-color FDD drives can set false for red access indicator.
  bool indicator_green = true;
  // The floppy lamp tone decided by the media base (TEM-0144).  Legacy keeps
  // the loading / idle behavior above; any other tone decides the color.
  media::MediaLampTone lamp_tone = media::MediaLampTone::Legacy;
};

PackedRgba8 resolve_system_icon_color(const SystemIconState& icon);
PackedRgba8 resolve_media_icon_color(const MediaIconState& icon);

// ---------------------------------------------------------------------------
// Wallpaper (GlWallPaper equivalent) & explicit exclusions
// ---------------------------------------------------------------------------

struct WallpaperImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t stride_bytes = 0;
  ByteBuffer premultiplied_rgba8;
  std::uint64_t version = 0;
};

// ---------------------------------------------------------------------------
// Progress bar (GlProgress equivalent)
// ---------------------------------------------------------------------------

struct ProgressBarState {
  bool visible = false;
  std::uint32_t percent = 0;
  PackedRgba8 fill_color = kColorProgressGreen;
};

Rect compute_lower_progress_fill_rect(const Rect& bar_rect, std::uint32_t percent);

// ---------------------------------------------------------------------------
// Procedural icon atlas (zero OS fonts / zero native GUI assets)
// ---------------------------------------------------------------------------

struct IconAtlasImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t tile_px = kOverlayIconAtlasTilePx;
  ByteBuffer premultiplied_rgba8;

  Rect source_rect_for_system(SystemIconKind kind) const;
  Rect source_rect_for_media(MediaIconKind kind) const;
};

// Generates the deterministic 16x16 per-icon coverage atlas (premultiplied RGBA8).
IconAtlasImage build_icon_atlas();

// Loads one tightly packed 64x64 image in premultiplied RGBA8.
using IconAssetLoader = std::function<Result<ByteBuffer>(const char* filename)>;

// ---------------------------------------------------------------------------
// Composite & band layout (single snapshot shared by draw and hit-testing)
// ---------------------------------------------------------------------------

enum class OverlayOrientationLock { Auto, Portrait, Landscape, PortraitInverted };

struct OverlaySurfaceInput {
  std::uint32_t surface_width_px = 0;
  std::uint32_t surface_height_px = 0;
  std::uint32_t retina_scale = 1;
  Rect safe_rect_px{};  // If width/height == 0, defaults to full surface.
  OverlayOrientationLock orientation_lock = OverlayOrientationLock::Auto;
  bool profile_rejects_portrait_inverted = false;
};

struct OverlayBandMetrics {
  IconBandKind kind = IconBandKind::Media;
  IconBandSide side = IconBandSide::Left;
  std::uint32_t band_px = 0;
  std::int32_t icon_width_px = 0;
  std::int32_t icon_height_px = 0;
  std::int32_t icon_pitch_px = 0;
};

struct OverlayIconPlacement {
  std::uint32_t index = 0;
  IconBandKind band = IconBandKind::Media;
  IconBandSide side = IconBandSide::Left;
  std::string id;
  std::string label;
  SystemIconKind system_kind = SystemIconKind::Exit;
  MediaIconKind media_kind = MediaIconKind::Floppy;
  std::uint32_t drive_index = 0;
  Rect rect{};          // Full geometry placed in the band.
  Rect clipped_rect{};  // Clipped to composite_rect (draw + hit-test rect).
  bool visible = false; // True iff clipped_rect has positive area.
};

struct OverlayLayout {
  Generation generation = 0;
  std::uint32_t surface_width_px = 0;
  std::uint32_t surface_height_px = 0;
  std::uint32_t retina_scale = 1;
  Rect safe_rect_px{};
  std::uint32_t vm_width = 0;
  std::uint32_t vm_height = 0;
  bool is_landscape = true;
  Orientation orientation = Orientation::LandscapeLeft;

  Rational screen_rate{};
  Rect composite_rect{};    // Composite viewport containing bands + VM + progress.
  Rect vm_screen_rect{};    // VM framebuffer quad inside composite_rect.
  Rect progress_bar_rect{}; // Bottom edge of composite_rect, width == vm_screen_rect.width.

  OverlayBandMetrics media_band{};
  OverlayBandMetrics system_band{};
  std::vector<OverlayIconPlacement> icons;

  LayoutPolicy policy{};
  LayoutSnapshot snapshot{};
};

// ---------------------------------------------------------------------------
// Tap / click hit-testing & pointer interaction
// ---------------------------------------------------------------------------

enum class OverlayPointerPhase { Down, Move, Up, Cancel };

struct OverlayPointerEvent {
  std::uint64_t pointer_id = 0;
  std::int32_t x = 0;
  std::int32_t y = 0;
  OverlayPointerPhase phase = OverlayPointerPhase::Move;
  Generation layout_generation = 0;
};

struct OverlayHitResult {
  IconBandKind band = IconBandKind::Media;
  IconBandSide side = IconBandSide::Left;
  std::uint32_t index = 0;
  std::string id;
  std::string label;
  SystemIconKind system_kind = SystemIconKind::Exit;
  MediaIconKind media_kind = MediaIconKind::Floppy;
  std::uint32_t drive_index = 0;
  CommandKey command{};
  Rect clipped_rect{};
};

struct OverlayActionEvent {
  IconBandKind band = IconBandKind::Media;
  std::string icon_id;
  CommandKey command{};
  SystemIconKind system_kind = SystemIconKind::Exit;
  MediaIconKind media_kind = MediaIconKind::Floppy;
  std::uint32_t drive_index = 0;
  bool is_toggle = false;
  bool toggle_on = false;
  std::uint64_t pointer_id = 0;
  Generation layout_generation = 0;
};

struct OverlayPointerOutcome {
  bool consumed = false;
  std::optional<OverlayHitResult> hit;
  std::optional<OverlayActionEvent> action;
};

// Optional pixel color transform hook (e.g. color-vision mode when ui_color_vision is true).
using ColorTransformFn = std::function<PackedRgba8(PackedRgba8)>;

// ---------------------------------------------------------------------------
// IconsWallpaperController: GUI-layer owner of icons, wallpaper, progress,
// layout snapshot, DrawList emission, and tap/click hit-testing.
// ---------------------------------------------------------------------------

class IconsWallpaperController {
 public:
  IconsWallpaperController();

  // Configures the machine-dependent system and media icon sets.
  Status configure_machine(const MachineIconCapabilities& capabilities);

  const MachineIconCapabilities& capabilities() const { return capabilities_; }
  const std::vector<SystemIconState>& system_icons() const { return system_icons_; }
  const std::vector<MediaIconState>& media_icons() const { return media_icons_; }

  // Media slot state updates (inserted / loading -> green indicator).
  Status set_media_state(MediaIconKind kind, std::uint32_t drive_index,
                         bool inserted, bool loading, bool indicator_green = true,
                         media::MediaLampTone lamp_tone = media::MediaLampTone::Legacy);
  std::optional<MediaIconState> media_state(MediaIconKind kind, std::uint32_t drive_index) const;

  // System icon toggle state updates (e.g. PCG ON/OFF, SOUND, MOUSE, KEYBOARD).
  Status set_system_toggle(SystemIconKind kind, bool on);
  std::optional<SystemIconState> system_state(SystemIconKind kind) const;

  // Static wallpaper (GlWallPaper equivalent).
  // Accepts Rgba8888 (premultiplied or straight; straight pixels are premultiplied once).
  Status set_static_wallpaper(const ImageView& image);
  void clear_wallpaper();
  bool has_wallpaper() const { return wallpaper_.has_value(); }
  const WallpaperImage* wallpaper() const {
    return wallpaper_.has_value() ? &(*wallpaper_) : nullptr;
  }

  // Explicit exclusions per MewMew/Instructions/m5-icons-wallpaper.md (boss ruling):
  // Movie background and superimpose are future features and MUST be rejected.
  static constexpr bool movie_background_supported() { return false; }
  static constexpr bool superimpose_supported() { return false; }
  Status set_movie_background(const std::string& movie_path);
  Status set_superimpose_mode(std::int32_t mode);
  std::int32_t superimpose_mode() const { return 0; }

  // Progress bar (GlProgress equivalent): bottom of composite, VM screen width.
  void set_progress(bool visible, std::uint32_t percent);
  const ProgressBarState& progress() const { return progress_; }

  // Policy and layout update (single snapshot for draw and hit-testing).
  Status set_policy(const LayoutPolicy& policy);
  const LayoutPolicy& policy() const { return policy_; }

  // Recalculates composite + icon bands + VM quad + lower progress bar.
  // On invalid input, retains the previous valid snapshot and returns an error.
  Result<std::shared_ptr<const OverlayLayout>> update_layout(
      const OverlaySurfaceInput& surface,
      std::uint32_t vm_width, std::uint32_t vm_height);

  // Adopt platform-computed geometry; draw and hit-test share this snapshot.
  Result<std::shared_ptr<const OverlayLayout>> adopt_layout(OverlayLayout layout);

  std::shared_ptr<const OverlayLayout> layout() const { return current_layout_; }
  Generation layout_generation() const {
    return current_layout_ ? current_layout_->generation : 0;
  }

  // Pure half-open [x, x+w) x [y, y+h) hit-test against the current snapshot.
  // Rejects mismatched generation with Status::StaleGeneration.
  Result<std::optional<OverlayHitResult>> hit_test(
      Generation expected_generation, std::int32_t x, std::int32_t y) const;

  // Stateful pointer handling: captures on Down, releases on Up/Cancel,
  // triggers toggle updates & action emission on icon tap/click.
  Result<OverlayPointerOutcome> handle_pointer(const OverlayPointerEvent& event);

  // Cancels all active pointer captures (e.g. on focus loss or window resize).
  std::size_t cancel_captures();
  std::size_t active_capture_count() const { return captures_.size(); }

  // Replaces the atlas once all canonical images have been decoded.
  Status load_icon_assets(const IconAssetLoader& load);

  // Icon atlas image (upload once per backend generation).
  const IconAtlasImage& icon_atlas() const { return icon_atlas_; }

  // Emits a backend-neutral DrawList in z-order:
  //   z=0: wallpaper (full surface, if loaded & wallpaper_texture valid)
  //   z=1: VM screen (vm_screen_rect, if vm_texture valid)
  //   z=2: lower progress bar (progress_bar_rect, VM width, if visible)
  //   z=3: media icons (clipped to composite_rect, loading lit green)
  //   z=4: system icons (clipped to composite_rect, toggle on/off)
  struct DrawInputs {
    Generation surface_generation = 0;
    std::optional<TextureKey> wallpaper_texture;
    std::optional<TextureKey> vm_texture;
    std::uint32_t vm_source_width = 0;
    std::uint32_t vm_source_height = 0;
    Sampling vm_sampling = Sampling::Nearest;
    std::optional<TextureKey> icon_atlas_texture;
    ColorTransformFn ui_color_transform;
  };
  Result<DrawList> build_draw_list(const DrawInputs& inputs) const;

 private:
  struct Capture {
    std::uint64_t pointer_id = 0;
    OverlayHitResult hit{};
    Generation layout_generation = 0;
  };

  LayoutPolicy policy_{};
  MachineIconCapabilities capabilities_{};
  std::vector<SystemIconState> system_icons_;
  std::vector<MediaIconState> media_icons_;
  std::optional<WallpaperImage> wallpaper_;
  std::uint64_t wallpaper_version_ = 0;
  ProgressBarState progress_{};
  IconAtlasImage icon_atlas_{};
  std::shared_ptr<const OverlayLayout> current_layout_;
  Generation next_generation_ = 1;
  std::vector<Capture> captures_;
};

// Default layout policy matching TEM-0033 / Android defaults (90/60, 54x4, pb=5).
LayoutPolicy make_default_overlay_policy();

} // namespace neo::gui
