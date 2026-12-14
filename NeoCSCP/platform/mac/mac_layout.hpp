#pragma once

// TEM-0033 layout application, resize tracking, scaling selection, and
// color-vision application point for the Mac frontend.
//
// All layout calculations use exact integer/rational arithmetic on physical
// pixels per accepted specification TEM-0033 (datastore/m5/TEM-0033/worker/
// layout-spec.md).  This module lives strictly in the Mac frontend, contains
// no GLES and no native GUI controls, and preserves all M4 public headers.

#include "mac_menu_config.hpp"
#include "neo/layout.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// Internal numeric compatibility: Stretch/StretchAspect both mean native
// Aspect Stretch; Fill means full-area Stretch. The menu exposes three modes.
enum class FullscreenStretch { DotByDot = 0, Stretch = 1, StretchAspect = 2, Fill = 3 };

// Computes the VM destination rectangle inside `available` according to `mode`
// inside the margin/band-free view. Dot by Dot uses integer multiples,
// falling back to aspect-fit when even 1x cannot fit.
Rect compute_stretched_vm_rect(const Rect& available,
                               std::uint32_t window_w, std::uint32_t window_h,
                               std::uint32_t aspect_w, std::uint32_t aspect_h,
                               FullscreenStretch mode);

// ---------------------------------------------------------------------------
// Fixed product constants (TEM-0033 §3)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kProgressThicknessEmu = 5;
constexpr std::uint32_t kIconBandBasePx = 12;
constexpr std::uint32_t kIconBandStepPx = 7;
constexpr std::uint32_t kIconSizeIndexMin = 0;
constexpr std::uint32_t kIconSizeIndexMax = 7;
constexpr std::uint32_t kMarginStepPx = 30;
constexpr std::uint32_t kMarginIndexMin = 0;
constexpr std::uint32_t kMarginIndexMax = 9;
constexpr std::uint32_t kDefaultTopMarginPx = 90;
constexpr std::uint32_t kDefaultBottomMarginPx = 60;
constexpr std::uint32_t kDefaultIconBandPx = 54;
constexpr std::uint32_t kDefaultSystemIconCount = 11;

// Validates table membership (§3.1 / §3.2).
bool is_valid_margin_px(std::uint32_t px);
bool is_valid_icon_band_px(std::uint32_t px);
Result<std::uint32_t> margin_px_from_index(std::uint32_t index);
Result<std::uint32_t> icon_band_px_from_index(std::uint32_t index);

// Canonical profile name and LayoutPolicy constructors / validators (§4).
constexpr const char* kDefaultLayoutProfile = "cscp-default";

std::string layout_policy_digest_text(const LayoutPolicy& policy,
                                      const std::string& profile = kDefaultLayoutProfile);
std::string layout_policy_digest(const LayoutPolicy& policy,
                                 const std::string& profile = kDefaultLayoutProfile);
LayoutPolicy make_default_layout_policy();
Result<LayoutPolicy> make_layout_policy_from_indices(
    std::uint32_t top_margin_index, std::uint32_t bottom_margin_index,
    std::uint32_t h_system_icon_index, std::uint32_t h_file_icon_index,
    std::uint32_t v_system_icon_index, std::uint32_t v_file_icon_index,
    const std::string& profile = kDefaultLayoutProfile);
Result<LayoutPolicy> make_layout_policy_from_menu_config(
    const MacMenuConfig& config, const std::string& profile = kDefaultLayoutProfile);
Status validate_layout_policy(const LayoutPolicy& policy,
                              const std::string& profile = kDefaultLayoutProfile);

// ---------------------------------------------------------------------------
// Mac surface policy & orientation (§8)
// ---------------------------------------------------------------------------

enum class MacOrientationLock { Auto, Portrait, Landscape, PortraitInverted };

struct MacSurfacePolicy {
  // Backing scale multiplier (1 = non-Retina, 2 = Retina default per §8.1).
  std::uint32_t retina_scale = 2;
  // Safe area insets in physical pixels (default 0 = full surface per §8.2).
  std::int32_t safe_inset_left = 0;
  std::int32_t safe_inset_top = 0;
  std::int32_t safe_inset_right = 0;
  std::int32_t safe_inset_bottom = 0;
  // Orientation lock (default Auto = width > height per §5.2 / §8.3).
  MacOrientationLock orientation_lock = MacOrientationLock::Auto;
  // Only iPhone profile rejects portrait-inverted (§8.3).
  bool profile_rejects_portrait_inverted = false;
  // TEM-0256: maximized rendering inside the window (no icons, no progress bar;
  // guest screen fills the interior minus all four margins).
  bool maximized = false;
};

// ---------------------------------------------------------------------------
// Icon band and full layout geometry (§5, §6, §7, §9.4)
// ---------------------------------------------------------------------------

enum class MacIconBandKind { File, System };
enum class MacIconBandSide { Left, Right, Top, Bottom };

struct MacIconBandMetrics {
  MacIconBandKind kind = MacIconBandKind::File;
  MacIconBandSide side = MacIconBandSide::Left;
  std::uint32_t band_px = 0;
  // Kept as the smaller pixel edge for existing observers; use the explicit
  // width/height below when reproducing Android's NDC-square geometry.
  std::int32_t icon_size_px = 0;
  // Android draws NDC-square quads; their pixel width and height differ when
  // the composite viewport is not square.
  std::int32_t icon_width_px = 0;
  std::int32_t icon_height_px = 0;
  std::int32_t icon_pitch_px = 0;
  // TEM-0284: the number of icons in the band and the vertical (landscape) or
  // horizontal (portrait) extent the band needs: the icon sizes plus the
  // margins between them.  The extent is compared with the size of the
  // emulator screen to decide whether the band fits.
  std::uint32_t icon_count = 0;
  std::uint32_t required_extent_px = 0;
  // TEM-0284: the number of icon size steps (the TEM-0033 index table) the
  // effective band of this layout was stepped DOWN for this computation only.
  // 0 means the configured band was used as it is.
  std::uint32_t step_down = 0;
};

struct MacIconPlacement {
  std::uint32_t index = 0;
  MacIconBandKind kind = MacIconBandKind::File;
  MacIconBandSide side = MacIconBandSide::Left;
  std::string id;
  // Full geometry placed from viewport edge (§6.3), possibly extending past viewport.
  Rect rect{};
  // Intersection with viewport_rect used for clipping & hit-testing (§6.3 / §6.4).
  Rect clipped_rect{};
  bool visible_in_viewport = false;
};

struct MacLayoutState {
  Generation generation = 0;
  std::uint32_t window_width_pt = 0;
  std::uint32_t window_height_pt = 0;
  std::uint32_t retina_scale = 1;
  std::uint32_t surface_width_px = 0;
  std::uint32_t surface_height_px = 0;
  Rect safe_rect_px{};
  std::uint32_t vm_width = 0;
  std::uint32_t vm_height = 0;
  bool is_landscape = true;
  Orientation orientation = Orientation::LandscapeLeft;

  // Resolved band thicknesses (px in emu coordinates).
  std::uint32_t top_offset_system = 0;
  std::uint32_t bottom_offset_system = 0;
  std::uint32_t top_offset_icon = 0;
  std::uint32_t bottom_offset_icon = 0;
  std::uint32_t left_offset_icon = 0;
  std::uint32_t right_offset_icon = 0;
  std::uint32_t top_offset_progress = kProgressThicknessEmu;

  // Derived dimensions and exact rational rate (§5.4 - §5.6, §9.4).
  std::uint32_t scr_width = 0;
  std::uint32_t scr_height = 0;
  std::uint32_t emu_width = 0;
  std::uint32_t emu_height = 0;
  Rational screen_rate{};
  // Physical-pixel size of the complete Android-scaled composite viewport.
  std::uint32_t real_screen_width = 0;
  std::uint32_t real_screen_height = 0;

  // Surface-pixel rectangles (origin top-left, x right, y down).
  Rect viewport_rect{}; // VM + bands + progress, centered and top-anchored.
  Rect screen_area_rect{}; // VM viewport after Android band deductions.
  Rect vm_screen_rect{};
  Rect progress_bar_rect{};

  // Active icon bands (2 bands: left+right in landscape, top+bottom in portrait).
  MacIconBandMetrics file_band{};
  MacIconBandMetrics system_band{};
  std::vector<MacIconPlacement> icons;

  // TEM-0284: the forced portrait switch and the icon step-down.  They apply
  // to THIS layout computation only; the configured policy (state.policy) is
  // never rewritten, so the difference between the configured band and the
  // effective band (system_band.band_px / file_band.band_px) is observable.
  bool forced_portrait = false;
  // A vertical icon column of the landscape layout did not fit into the
  // height of the emulator screen (the reason of the forced switch).
  bool landscape_column_overflow = false;
  // A horizontal icon row of the portrait layout does not fit into the width
  // of the emulator screen at the effective step.
  bool portrait_row_overflow = false;
  bool portrait_row_overflow_system = false;
  bool portrait_row_overflow_file = false;
  // Even the smallest step of the icon size table does not fit: the situation
  // is reported (and not resolved by any invented behaviour).
  bool icon_step_down_minimum_reached = false;

  // Policy & unified M4 snapshot (single source of truth for draw + hit-test, §8.4).
  LayoutPolicy policy{};
  LayoutSnapshot snapshot{};
};

// Calculates TEM-0033 layout from window size in logical points (§8.1 - §8.4).
Result<MacLayoutState> calculate_mac_layout_points(
    std::uint32_t window_width_pt, std::uint32_t window_height_pt,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count = 0,
    std::uint32_t system_icon_count = kDefaultSystemIconCount,
    Generation generation = 1);

// Calculates TEM-0033 layout directly from physical surface pixels.
Result<MacLayoutState> calculate_mac_layout_px(
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count = 0,
    std::uint32_t system_icon_count = kDefaultSystemIconCount,
    Generation generation = 1);

// ---------------------------------------------------------------------------
// Scaling / filter selection & color-vision mode application point (§8.5, M4 §8)
// ---------------------------------------------------------------------------

// Canonical color-vision modes matching Android/M4 shader_color_blindness (0..4).
enum class MacColorVisionMode : std::int32_t {
  C = 0,   // Normal trichromacy
  P = 1,   // Protanopia (1型2色覚)
  PA = 2,  // Protanomaly (1型3色覚)
  D = 3,   // Deuteranopia (2型2色覚)
  DA = 4   // Deuteranomaly (2型3色覚)
};

const char* to_string(MacColorVisionMode mode);
// The human-readable name of a mode, for messages such as the toast
// that reports a filter change (TEM-0153): "Normal", "Protanopia",
// "Protanomaly", "Deuteranopia", "Deuteranomaly".
const char* color_vision_display_name(MacColorVisionMode mode);
// The Japanese name of a mode for the toast (TEM-0175): "正常色覚",
// "1型色覚", "2型色覚", "3型色覚" (red/green/blue families, normal).
const char* color_vision_display_name_ja(MacColorVisionMode mode);
Result<MacColorVisionMode> parse_color_vision_mode(const std::string& name);
MacColorVisionMode cycle_color_vision_mode(MacColorVisionMode mode);

// Applies the exact color-vision 3x3 matrix to a premultiplied RGBA8 pixel
// or image buffer.  Preserves the premultiplied invariant (R,G,B <= A).
PackedRgba8 apply_color_vision_packed(PackedRgba8 color, MacColorVisionMode mode);
Status apply_color_vision_rgba8(std::uint8_t* pixels, std::uint32_t width,
                                std::uint32_t height, std::uint32_t stride_bytes,
                                MacColorVisionMode mode);

// Selects icon sampling per TEM-0033 §8.5 / M4 §18:
//   - magnification or 1:1 -> Nearest
//   - non-uniform axis scale -> Nearest
//   - backend lacks bilinear -> Nearest
//   - uniform minification with bilinear capability -> requested (Bilinear allowed)
Sampling select_icon_sampling(std::uint32_t src_width, std::uint32_t src_height,
                              std::uint32_t dst_width, std::uint32_t dst_height,
                              const Capabilities& capabilities,
                              Sampling requested,
                              std::string* reason = nullptr);

// Negotiates VM/presentation FilterSettings against backend capabilities.
// Preserves requested settings and downgrades effective settings with reasons
// when the backend lacks bilinear or shader capabilities.
Result<FilterSelection> negotiate_mac_filters(const FilterSettings& requested,
                                              const Capabilities& capabilities);

// ---------------------------------------------------------------------------
// Progress bar fill geometry (§3.3 / §7)
// ---------------------------------------------------------------------------

// Computes the filled sub-rectangle of progress_bar_rect for progress 0..100.
// Per §3.3, progress >= 99 is treated as 100% full.
Rect compute_progress_fill_rect(const Rect& bar_rect, std::uint32_t progress_percent);

// ---------------------------------------------------------------------------
// Layout controller: monotonic snapshots, resize tracking, hit-testing (§5.9 / §8.4)
// ---------------------------------------------------------------------------

class MacLayoutController {
 public:
  MacLayoutController() = default;

  // Updates layout from physical pixel dimensions.  On invalid input (§5.9),
  // retains the previous valid snapshot and returns the error status.
  Result<std::shared_ptr<const MacLayoutState>> update_px(
      std::uint32_t surface_width_px, std::uint32_t surface_height_px,
      std::uint32_t vm_width, std::uint32_t vm_height,
      const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
      std::uint32_t file_icon_count, std::uint32_t system_icon_count);

  // Updates layout from logical window points and retina scale.  On invalid
  // input (§5.9), retains the previous valid snapshot and returns the error.
  Result<std::shared_ptr<const MacLayoutState>> update_points(
      std::uint32_t window_width_pt, std::uint32_t window_height_pt,
      std::uint32_t vm_width, std::uint32_t vm_height,
      const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
      std::uint32_t file_icon_count, std::uint32_t system_icon_count);

  // Current published valid layout state (single snapshot for draw & hit-test).
  std::shared_ptr<const MacLayoutState> current() const { return current_; }

  Generation generation() const { return current_ ? current_->generation : 0; }
  std::uint64_t resize_count() const { return resize_count_; }
  std::uint64_t rejected_updates() const { return rejected_updates_; }

  // Half-open [x, x+w) x [y, y+h) hit-test against the current snapshot (§6.4).
  // Rejects mismatched generation with Status::StaleGeneration (§8.4).
  Result<std::optional<Placement>> hit_test(Generation expected_generation,
                                            std::int32_t x, std::int32_t y) const;

 private:
  Status publish(MacLayoutState state);

  std::shared_ptr<const MacLayoutState> current_;
  Generation next_generation_ = 1;
  std::uint64_t resize_count_ = 0;
  std::uint64_t rejected_updates_ = 0;
};

} // namespace neo::mac
