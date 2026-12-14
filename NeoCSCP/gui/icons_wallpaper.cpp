#include "icons_wallpaper.hpp"

#include "../render/pixel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace neo::gui {
namespace {

using U64 = std::uint64_t;
using I64 = std::int64_t;

Status make_status(Status::Code code, const char* detail) { return Status{code, detail}; }

U64 gcd_u64(U64 a, U64 b) {
  while (b != 0) {
    const U64 t = a % b;
    a = b;
    b = t;
  }
  return a == 0 ? 1 : a;
}

bool mul_u64(U64 a, U64 b, U64* out) {
  if (a != 0 && b > std::numeric_limits<U64>::max() / a) return false;
  *out = a * b;
  return true;
}

bool mul_div_u64(U64 a, U64 b, U64 d, U64* out) {
  if (d == 0) return false;
  const U64 bq = b / d;
  const U64 br = b % d;
  U64 q = 0;
  U64 r = 0;
  for (int bit = 63; bit >= 0; --bit) {
    const U64 add = ((a >> bit) & 1u) ? br : 0u;
    U64 q_part = 0;
    U64 rem = 0;
    if (r >= d - r) {
      rem = r - (d - r);
      q_part = 1;
    } else {
      rem = r + r;
    }
    if (add != 0) {
      if (rem >= d - add) {
        rem = rem - (d - add);
        ++q_part;
      } else {
        rem += add;
      }
    }
    if (((a >> bit) & 1u) != 0) {
      if (q_part > std::numeric_limits<U64>::max() - bq) return false;
      q_part += bq;
    }
    if (q > (std::numeric_limits<U64>::max() - q_part) / 2u) return false;
    q = q * 2u + q_part;
    r = rem;
  }
  *out = q;
  return true;
}

bool fits_i32(I64 v) {
  return v >= std::numeric_limits<std::int32_t>::min() &&
         v <= std::numeric_limits<std::int32_t>::max();
}

bool fits_u32_i32(U64 v) {
  return v <= static_cast<U64>(std::numeric_limits<std::int32_t>::max());
}

bool positive_rect(const Rect& r) { return r.width > 0 && r.height > 0; }

Rect intersect_rect(const Rect& a, const Rect& b) {
  if (!positive_rect(a) || !positive_rect(b)) return {};
  const I64 left = std::max<I64>(a.x, b.x);
  const I64 top = std::max<I64>(a.y, b.y);
  const I64 right = std::min<I64>(static_cast<I64>(a.x) + a.width,
                                  static_cast<I64>(b.x) + b.width);
  const I64 bottom = std::min<I64>(static_cast<I64>(a.y) + a.height,
                                   static_cast<I64>(b.y) + b.height);
  if (right <= left || bottom <= top) return {};
  const I64 w = right - left;
  const I64 h = bottom - top;
  if (!fits_i32(left) || !fits_i32(top) || !fits_i32(w) || !fits_i32(h)) return {};
  return Rect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
              static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
}

bool contains_half_open(const Rect& r, std::int32_t x, std::int32_t y) {
  return positive_rect(r) && x >= r.x && y >= r.y &&
         static_cast<I64>(x) < static_cast<I64>(r.x) + r.width &&
         static_cast<I64>(y) < static_cast<I64>(r.y) + r.height;
}

bool valid_margin_px(std::uint32_t px) { return px <= 270u && (px % 30u) == 0u; }

bool valid_icon_band_px(std::uint32_t px) {
  if (px < 12u) return false;
  const std::uint32_t off = px - 12u;
  return (off % 7u) == 0u && (off / 7u) <= 7u;
}

Status validate_overlay_policy(const LayoutPolicy& policy) {
  if (!valid_margin_px(policy.top_margin) || !valid_margin_px(policy.bottom_margin)) {
    return make_status(Status::InvalidArgument, "overlay margin must be on 0..270 step 30 table");
  }
  if (!valid_icon_band_px(policy.horizontal_media_icon) ||
      !valid_icon_band_px(policy.horizontal_system_icon) ||
      !valid_icon_band_px(policy.vertical_media_icon) ||
      !valid_icon_band_px(policy.vertical_system_icon)) {
    return make_status(Status::InvalidArgument, "overlay icon band must be on 12..61 step 7 table");
  }
  if (policy.seekbar.height != static_cast<std::int32_t>(kOverlayProgressThicknessEmu)) {
    return make_status(Status::InvalidArgument, "overlay progress thickness must be 5 emu px");
  }
  if (policy.pivot_x != 0 || policy.pivot_y != 0) {
    return make_status(Status::InvalidArgument, "overlay pivot must be (0, 0)");
  }
  return Status{};
}

constexpr std::uint32_t kSystemKindCount = 12;
constexpr std::uint32_t kMediaKindCount = 10;
constexpr std::uint32_t kTotalAtlasTiles = kSystemKindCount + kMediaKindCount;

// Draws a crisp 16x16 alpha coverage glyph into the atlas tile.
// Every glyph covers a solid center badge around (7..8, 7..8) with alpha=255
// plus a distinct per-icon perimeter/symbol motif so both visual legibility
// and center-pixel color readback are deterministic across Metal/CG/Direct.
void paint_atlas_tile(IconAtlasImage& atlas, std::uint32_t tile_index, bool is_media,
                      std::uint32_t variant_bits) {
  const std::uint32_t tile = atlas.tile_px;
  const std::uint32_t ox = tile_index * tile;
  const std::uint32_t media_kind = is_media ? (variant_bits - 1u) : 0u;
  for (std::uint32_t y = 0; y < tile; ++y) {
    for (std::uint32_t x = 0; x < tile; ++x) {
      bool on = false;
      const bool border = (x == 1 || x == tile - 2 || y == 1 || y == tile - 2) &&
                          (x >= 1 && x <= tile - 2 && y >= 1 && y <= tile - 2);
      const bool center_badge = (x >= 5 && x <= 10 && y >= 5 && y <= 10);
      if (is_media) {
        // Distinct 16x16 per-MediaIconKind silhouettes, all sharing the solid
        // center LED/badge (5..10, 5..10) for deterministic color readback.
        switch (media_kind) {
          case static_cast<std::uint32_t>(MediaIconKind::Floppy): {
            const bool corner_cut = (x >= tile - 4 && y <= 3);
            const bool body = (x >= 2 && x <= tile - 3 && y >= 2 && y <= tile - 3) && !corner_cut;
            const bool shutter = (y >= 2 && y <= 4 && x >= 5 && x <= 9);
            const bool bottom_notch = (y == tile - 3 && x >= 6 && x <= 9);
            on = (body && !shutter && !bottom_notch) || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::HardDisk): {
            const bool chassis = (x >= 1 && x <= 14 && y >= 3 && y <= 12);
            const bool top_bevel = (y == 3 && (x == 1 || x == 14));
            const bool vent = (y == 11 && (x == 3 || x == 5 || x == 10 || x == 12));
            const bool led_bar = (y == 14 && x >= 3 && x <= 12);
            on = (chassis && !top_bevel && !vent) || led_bar || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::CompactDisc): {
            const int dx = static_cast<int>(x) * 2 - 15;
            const int dy = static_cast<int>(y) * 2 - 15;
            const int r2 = dx * dx + dy * dy;
            const bool disc = (r2 <= 196 && r2 >= 96);
            on = disc || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::QuickDisk): {
            const bool sq = (x >= 2 && x <= 13 && y >= 2 && y <= 13);
            const bool notch_tl = (x <= 3 && y <= 3);
            const bool notch_br = (x >= 12 && y >= 12);
            const bool slot = (y == 12 && x >= 4 && x <= 10);
            on = (sq && !notch_tl && !notch_br && !slot) || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::Tape): {
            const bool shell = (x >= 1 && x <= 14 && y >= 3 && y <= 12);
            const bool left_reel = (x >= 2 && x <= 3 && y >= 7 && y <= 8);
            const bool right_reel = (x >= 12 && x <= 13 && y >= 7 && y <= 8);
            const bool capstan = (y == 12 && (x <= 3 || x >= 12));
            on = (shell && !left_reel && !right_reel && !capstan) || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::Cartridge): {
            const bool body = (x >= 2 && x <= 13 && y >= 3 && y <= 12);
            const bool grip = (y == 1 && (x == 3 || x == 6 || x == 9 || x == 12));
            const bool pins = (y == 14 && x >= 4 && x <= 11 && ((x & 1u) == 0u));
            on = body || grip || pins || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::Bubble): {
            const bool tab = (y >= 1 && y <= 2 && x >= 5 && x <= 10);
            const bool capsule = (x >= 2 && x <= 13 && y >= 3 && y <= 13);
            const bool track = (y >= 4 && y <= 11 && (x == 3 || x == 12));
            on = tab || (capsule && !track) || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::Binary): {
            const bool left_b = (x == 2 && y >= 2 && y <= 13) ||
                                ((y == 2 || y == 13) && x >= 2 && x <= 4);
            const bool right_b = (x == 13 && y >= 2 && y <= 13) ||
                                 ((y == 2 || y == 13) && x >= 11 && x <= 13);
            on = left_b || right_b || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::MemoryCard): {
            const bool card = (x >= 3 && x <= 12 && y >= 1 && y <= 14);
            const bool bevel = (x + y <= 6);
            const bool contacts = (x == 14 && (y == 4 || y == 7 || y == 10));
            on = (card && !bevel) || contacts || center_badge;
            break;
          }
          case static_cast<std::uint32_t>(MediaIconKind::LaserDisc): {
            const int dx = static_cast<int>(x) * 2 - 15;
            const int dy = static_cast<int>(y) * 2 - 15;
            const int r2 = dx * dx + dy * dy;
            const bool ring = (r2 <= 225 && r2 >= 144);
            const bool compass = ((x == 7 || x == 8) && (y == 1 || y == 14)) ||
                                 ((y == 7 || y == 8) && (x == 1 || x == 14));
            on = ring || compass || center_badge;
            break;
          }
          default: {
            const bool body = (x >= 2 && x <= tile - 3 && y >= 2 && y <= tile - 3);
            on = (body && border) || center_badge;
            break;
          }
        }
      } else {
        // System icon rounded frame + solid center badge + kind-specific ticks.
        const bool inner_cross = (x == 7 || x == 8 || y == 7 || y == 8) &&
                                 (x >= 3 && x <= 12 && y >= 3 && y <= 12);
        const bool variant_mark = ((variant_bits & 1u) != 0u && x == 3 && y == 3) ||
                                  ((variant_bits & 2u) != 0u && x == 12 && y == 3) ||
                                  ((variant_bits & 4u) != 0u && x == 3 && y == 12) ||
                                  ((variant_bits & 8u) != 0u && x == 12 && y == 12);
        on = border || center_badge || inner_cross || variant_mark;
      }
      const std::uint8_t v = on ? 255u : 0u;
      const std::size_t idx =
          (static_cast<std::size_t>(y) * atlas.width + (ox + x)) * 4u;
      atlas.premultiplied_rgba8[idx + 0] = v;
      atlas.premultiplied_rgba8[idx + 1] = v;
      atlas.premultiplied_rgba8[idx + 2] = v;
      atlas.premultiplied_rgba8[idx + 3] = v;
    }
  }
}

PackedRgba8 maybe_transform(PackedRgba8 color, const ColorTransformFn& fn) {
  return fn ? fn(color) : color;
}

} // namespace

// ---------------------------------------------------------------------------
// Helpers & Naming
// ---------------------------------------------------------------------------

MediaIconKind media_icon_kind_from_media(neo::media::MediaKind kind) {
  switch (kind) {
    case neo::media::MediaKind::Floppy: return MediaIconKind::Floppy;
    case neo::media::MediaKind::HardDisk: return MediaIconKind::HardDisk;
    case neo::media::MediaKind::CompactDisc: return MediaIconKind::CompactDisc;
    case neo::media::MediaKind::QuickDisk: return MediaIconKind::QuickDisk;
    case neo::media::MediaKind::Tape: return MediaIconKind::Tape;
    case neo::media::MediaKind::Cartridge: return MediaIconKind::Cartridge;
    case neo::media::MediaKind::Bubble: return MediaIconKind::Bubble;
    case neo::media::MediaKind::MemoryCard: return MediaIconKind::MemoryCard;
    case neo::media::MediaKind::LaserDisc: return MediaIconKind::LaserDisc;
  }
  return MediaIconKind::Floppy;
}

MachineIconCapabilities make_machine_icon_capabilities(
    const neo::media::MediaMachineProfile& profile,
    bool has_joystick, bool has_mouse, bool has_pcg,
    bool pcg_initial_on, bool sound_initial_on, bool has_midi) {
  MachineIconCapabilities caps;
  caps.machine_id = profile.machine_id;
  caps.has_joystick = has_joystick;
  caps.has_mouse = has_mouse;
  caps.has_pcg = has_pcg;
  caps.has_midi = has_midi;
  caps.pcg_initial_on = pcg_initial_on;
  caps.sound_initial_on = sound_initial_on;

  // Canonical media order matching Android setFileSelectIcon (android_main.cpp:7512-7579)
  // plus MemoryCard and LaserDisc from Neo MediaKind.
  static constexpr std::array<neo::media::MediaKind, 9> kOrder = {
      neo::media::MediaKind::Floppy,
      neo::media::MediaKind::HardDisk,
      neo::media::MediaKind::CompactDisc,
      neo::media::MediaKind::QuickDisk,
      neo::media::MediaKind::Tape,
      neo::media::MediaKind::Cartridge,
      neo::media::MediaKind::Bubble,
      neo::media::MediaKind::MemoryCard,
      neo::media::MediaKind::LaserDisc,
  };
  for (const neo::media::MediaKind mk : kOrder) {
    const std::uint32_t count = profile.slot_count(mk);
    const MediaIconKind icon_kind = media_icon_kind_from_media(mk);
    for (std::uint32_t d = 0; d < count; ++d) {
      caps.media_slots.push_back(MediaSlotDescriptor{icon_kind, d});
    }
  }
  return caps;
}

const char* system_icon_name(SystemIconKind kind) {
  switch (kind) {
    case SystemIconKind::Exit: return "EXIT";
    case SystemIconKind::Reset: return "RESET";
    case SystemIconKind::Keyboard: return "KEYBOARD";
    case SystemIconKind::Joystick: return "JOYSTICK";
    case SystemIconKind::Mouse: return "MOUSE";
    case SystemIconKind::Sound: return "SOUND";
    case SystemIconKind::Wallpaper: return "WALLPAPER";
    case SystemIconKind::Screenshot: return "SCREENSHOT";
    case SystemIconKind::Midi: return "MIDI";
    case SystemIconKind::ColorBlind: return "COLORBLIND";
    case SystemIconKind::Pcg: return "PCG";
    case SystemIconKind::Config: return "CONFIG";
  }
  return "UNKNOWN";
}

const char* media_icon_prefix(MediaIconKind kind) {
  switch (kind) {
    case MediaIconKind::Floppy: return "FDD";
    case MediaIconKind::HardDisk: return "HDD";
    case MediaIconKind::CompactDisc: return "CD";
    case MediaIconKind::QuickDisk: return "QD";
    case MediaIconKind::Tape: return "TAPE";
    case MediaIconKind::Cartridge: return "CART";
    case MediaIconKind::Bubble: return "BUBBLE";
    case MediaIconKind::Binary: return "BIN";
    case MediaIconKind::MemoryCard: return "MEMCARD";
    case MediaIconKind::LaserDisc: return "LD";
  }
  return "MEDIA";
}

std::string make_system_icon_id(SystemIconKind kind) {
  return std::string("icon.system.") + system_icon_name(kind);
}

std::string make_media_icon_id(MediaIconKind kind, std::uint32_t drive_index) {
  return std::string("icon.media.") + media_icon_prefix(kind) + std::to_string(drive_index);
}

PackedRgba8 resolve_system_icon_color(const SystemIconState& icon) {
  if (!icon.is_toggle) return kColorIconWhite;
  return icon.toggle_on ? kColorIconWhite : kColorIconDimGray;
}

PackedRgba8 resolve_media_icon_color(const MediaIconState& icon) {
  switch (icon.lamp_tone) {
    case media::MediaLampTone::Unmounted: return kColorIconDimGray;
    case media::MediaLampTone::IdleLow: return kColorFloppyIdleLow;
    case media::MediaLampTone::AccessLow: return kColorFloppyAccessLow;
    case media::MediaLampTone::IdleHigh: return kColorFloppyIdleHigh;
    case media::MediaLampTone::AccessHigh: return kColorFloppyAccessHigh;
    case media::MediaLampTone::Legacy: break;
  }
  if (icon.loading) {
    return icon.indicator_green ? kColorMediaLoadingGreen : kColorMediaLoadingRed;
  }
  if (icon.inserted) {
    return kColorMediaIdle;
  }
  return kColorIconDimGray;
}

Rect compute_lower_progress_fill_rect(const Rect& bar_rect, std::uint32_t percent) {
  if (!positive_rect(bar_rect) || percent == 0u) {
    return Rect{bar_rect.x, bar_rect.y, 0, bar_rect.height > 0 ? bar_rect.height : 0};
  }
  // Per Android GlProgress::UpdateProgress (android_main.cpp:384), >= 99% is full.
  const std::uint32_t clamped = percent >= 99u ? 100u : percent;
  const U64 fill_w = (static_cast<U64>(bar_rect.width) * clamped) / 100u;
  return Rect{bar_rect.x, bar_rect.y, static_cast<std::int32_t>(fill_w), bar_rect.height};
}

LayoutPolicy make_default_overlay_policy() {
  LayoutPolicy policy{};
  policy.top_margin = 90;
  policy.bottom_margin = 60;
  policy.vertical_system_icon = 54;
  policy.horizontal_system_icon = 54;
  policy.vertical_media_icon = 54;
  policy.horizontal_media_icon = 54;
  policy.seekbar = Rect{0, -5, 0, static_cast<std::int32_t>(kOverlayProgressThicknessEmu)};
  policy.pivot_x = 0;
  policy.pivot_y = 0;
  return policy;
}

// ---------------------------------------------------------------------------
// Procedural Icon Atlas
// ---------------------------------------------------------------------------

Rect IconAtlasImage::source_rect_for_system(SystemIconKind kind) const {
  const std::uint32_t idx = static_cast<std::uint32_t>(kind);
  return Rect{static_cast<std::int32_t>(idx * tile_px), 0,
              static_cast<std::int32_t>(tile_px), static_cast<std::int32_t>(tile_px)};
}

Rect IconAtlasImage::source_rect_for_media(MediaIconKind kind) const {
  const std::uint32_t idx = kSystemKindCount + static_cast<std::uint32_t>(kind);
  return Rect{static_cast<std::int32_t>(idx * tile_px), 0,
              static_cast<std::int32_t>(tile_px), static_cast<std::int32_t>(tile_px)};
}

IconAtlasImage build_icon_atlas() {
  IconAtlasImage atlas;
  atlas.tile_px = kOverlayIconAtlasTilePx;
  atlas.width = kTotalAtlasTiles * atlas.tile_px;
  atlas.height = atlas.tile_px;
  atlas.premultiplied_rgba8.assign(
      static_cast<std::size_t>(atlas.width) * atlas.height * 4u, 0u);
  for (std::uint32_t i = 0; i < kSystemKindCount; ++i) {
    paint_atlas_tile(atlas, i, false, i + 1u);
  }
  for (std::uint32_t i = 0; i < kMediaKindCount; ++i) {
    paint_atlas_tile(atlas, kSystemKindCount + i, true, i + 1u);
  }
  return atlas;
}

Status IconsWallpaperController::load_icon_assets(const IconAssetLoader& load) {
  // Indexed by SystemIconKind followed by MediaIconKind. The Android lookup
  // uses different numeric IDs, so match by kind here.
  constexpr std::array<const char*, kTotalAtlasTiles> filenames{
      "exit.png", "reset.png", "keyboard.png", "joystick.png", "mouse.png",
      "sound.png", "wallpaper.png", "screenshot.png", "midi.png", "blindness.png",
      "pcg.png", "config.png",
      "floppy.png", "hdd.png", "cd.png", "qd.png", "tape.png", "cart.png",
      "bubble.png", "binary.png", nullptr, nullptr};

  IconAtlasImage atlas;
  atlas.tile_px = kCanonicalIconTilePx;
  atlas.width = kTotalAtlasTiles * atlas.tile_px;
  atlas.height = atlas.tile_px;
  atlas.premultiplied_rgba8.resize(static_cast<std::size_t>(atlas.width) * atlas.height * 4);
  const IconAtlasImage fallback = build_icon_atlas();
  for (std::size_t tile = 0; tile < filenames.size(); ++tile) {
    ByteBuffer pixels;
    if (filenames[tile] != nullptr) {
      auto decoded = load(filenames[tile]);
      if (!decoded.status.ok()) return decoded.status;
      if (!decoded.value || decoded.value->size() != atlas.tile_px * atlas.tile_px * 4) {
        return make_status(Status::InvalidArgument, "invalid icon tile dimensions");
      }
      pixels = std::move(*decoded.value);
    }
    for (std::size_t y = 0; y < atlas.tile_px; ++y) {
      for (std::size_t x = 0; x < atlas.tile_px; ++x) {
        std::uint8_t coverage;
        if (filenames[tile] != nullptr) {
          // The glyph renderer uses alpha as coverage. Premultiplied gray
          // keeps PNG shading as well as the alpha at antialiased edges.
          coverage = pixels[(y * atlas.tile_px + x) * 4];
        } else {
          // MemoryCard and LaserDisc have no Android artwork.
          const auto fx = tile * fallback.tile_px + x * fallback.tile_px / atlas.tile_px;
          const auto fy = y * fallback.tile_px / atlas.tile_px;
          coverage = fallback.premultiplied_rgba8[(fy * fallback.width + fx) * 4 + 3];
        }
        const auto offset = (y * atlas.width + tile * atlas.tile_px + x) * 4;
        std::fill_n(atlas.premultiplied_rgba8.data() + offset, 4, coverage);
      }
    }
  }
  icon_atlas_ = std::move(atlas);
  return Status{};
}

// ---------------------------------------------------------------------------
// IconsWallpaperController
// ---------------------------------------------------------------------------

IconsWallpaperController::IconsWallpaperController()
    : policy_(make_default_overlay_policy()),
      icon_atlas_(build_icon_atlas()) {
  MachineIconCapabilities defaults;
  defaults.machine_id = "default";
  defaults.sound_initial_on = true;
  (void)configure_machine(defaults);
}

Status IconsWallpaperController::configure_machine(
    const MachineIconCapabilities& capabilities) {
  capabilities_ = capabilities;
  system_icons_.clear();
  media_icons_.clear();
  captures_.clear();

  const auto add_sys = [&](SystemIconKind kind, bool is_toggle, bool initial_on) {
    SystemIconState st;
    st.kind = kind;
    st.id = make_system_icon_id(kind);
    st.label = system_icon_name(kind);
    st.is_toggle = is_toggle;
    st.toggle_on = initial_on;
    system_icons_.push_back(std::move(st));
  };

  // Canonical Android system icon order (android_main.cpp:5533-5559):
  //   EXIT, RESET, KEYBOARD, [JOYSTICK], [MOUSE], SOUND, WALLPAPER,
  //   SCREENSHOT, [MIDI], COLORBLIND, [PCG], CONFIG.
  add_sys(SystemIconKind::Exit, false, false);
  add_sys(SystemIconKind::Reset, false, false);
  add_sys(SystemIconKind::Keyboard, true, capabilities.keyboard_initial_on);
  if (capabilities.has_joystick) {
    add_sys(SystemIconKind::Joystick, false, false);
  }
  if (capabilities.has_mouse) {
    add_sys(SystemIconKind::Mouse, true, capabilities.mouse_initial_on);
  }
  add_sys(SystemIconKind::Sound, true, capabilities.sound_initial_on);
  add_sys(SystemIconKind::Wallpaper, false, false);
  add_sys(SystemIconKind::Screenshot, false, false);
  if (capabilities.has_midi) {
    add_sys(SystemIconKind::Midi, false, false);
  }
  add_sys(SystemIconKind::ColorBlind, false, true);
  if (capabilities.has_pcg) {
    add_sys(SystemIconKind::Pcg, true, capabilities.pcg_initial_on);
  }
  add_sys(SystemIconKind::Config, false, false);

  // Machine-variable media slots.
  for (const MediaSlotDescriptor& slot : capabilities.media_slots) {
    MediaIconState st;
    st.kind = slot.kind;
    st.drive_index = slot.drive_index;
    st.id = make_media_icon_id(slot.kind, slot.drive_index);
    st.label = std::string(media_icon_prefix(slot.kind)) + std::to_string(slot.drive_index);
    st.inserted = false;
    st.loading = false;
    st.indicator_green = true;
    media_icons_.push_back(std::move(st));
  }
  return Status{};
}

Status IconsWallpaperController::set_media_state(
    MediaIconKind kind, std::uint32_t drive_index,
    bool inserted, bool loading, bool indicator_green,
    media::MediaLampTone lamp_tone) {
  for (MediaIconState& icon : media_icons_) {
    if (icon.kind == kind && icon.drive_index == drive_index) {
      icon.inserted = inserted;
      icon.loading = loading;
      icon.indicator_green = indicator_green;
      icon.lamp_tone = lamp_tone;
      return Status{};
    }
  }
  return make_status(Status::InvalidArgument, "media icon slot does not exist for this machine");
}

std::optional<MediaIconState> IconsWallpaperController::media_state(
    MediaIconKind kind, std::uint32_t drive_index) const {
  for (const MediaIconState& icon : media_icons_) {
    if (icon.kind == kind && icon.drive_index == drive_index) return icon;
  }
  return std::nullopt;
}

Status IconsWallpaperController::set_system_toggle(SystemIconKind kind, bool on) {
  for (SystemIconState& icon : system_icons_) {
    if (icon.kind == kind) {
      if (!icon.is_toggle) {
        return make_status(Status::InvalidArgument, "system icon is not a toggle");
      }
      icon.toggle_on = on;
      return Status{};
    }
  }
  return make_status(Status::InvalidArgument, "system icon does not exist for this machine");
}

std::optional<SystemIconState> IconsWallpaperController::system_state(
    SystemIconKind kind) const {
  for (const SystemIconState& icon : system_icons_) {
    if (icon.kind == kind) return icon;
  }
  return std::nullopt;
}

Status IconsWallpaperController::set_static_wallpaper(const ImageView& image) {
  if (image.format != PixelFormat::Rgba8888) {
    return make_status(Status::UnsupportedFormat, "wallpaper requires Rgba8888 static image");
  }
  if (image.width == 0 || image.height == 0 || image.bytes.data == nullptr) {
    return make_status(Status::InvalidArgument, "wallpaper image is empty");
  }
  const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4u;
  if (image.stride_bytes < row_bytes ||
      image.bytes.size < static_cast<std::size_t>(image.height - 1u) * image.stride_bytes + row_bytes) {
    return make_status(Status::InvalidArgument, "wallpaper image buffer is malformed");
  }

  const std::size_t pixel_count = static_cast<std::size_t>(image.width) * image.height;
  ByteBuffer out(pixel_count * 4u);
  std::vector<pixel::Rgba8> straight;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const std::uint8_t* row = image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t src = static_cast<std::size_t>(x) * 4u;
      const std::size_t dst = (static_cast<std::size_t>(y) * image.width + x) * 4u;
      out[dst + 0] = row[src + 0];
      out[dst + 1] = row[src + 1];
      out[dst + 2] = row[src + 2];
      out[dst + 3] = row[src + 3];
      if (row[src + 0] > row[src + 3] || row[src + 1] > row[src + 3] ||
          row[src + 2] > row[src + 3]) {
        straight.push_back(pixel::Rgba8{row[src + 0], row[src + 1], row[src + 2], row[src + 3]});
      }
    }
  }
  if (!straight.empty()) {
    const Status premul = pixel::premultiply_rgba(straight.data(), straight.size());
    if (!premul.ok()) return premul;
    std::size_t si = 0;
    for (std::size_t i = 0; i < out.size(); i += 4u) {
      if (out[i] > out[i + 3] || out[i + 1] > out[i + 3] || out[i + 2] > out[i + 3]) {
        const pixel::Rgba8& p = straight[si++];
        out[i + 0] = p.red;
        out[i + 1] = p.green;
        out[i + 2] = p.blue;
        out[i + 3] = p.alpha;
      }
    }
  }

  WallpaperImage wp;
  wp.width = image.width;
  wp.height = image.height;
  wp.stride_bytes = static_cast<std::uint32_t>(row_bytes);
  wp.premultiplied_rgba8 = std::move(out);
  wp.version = ++wallpaper_version_;
  wallpaper_ = std::move(wp);
  return Status{};
}

void IconsWallpaperController::clear_wallpaper() {
  if (wallpaper_.has_value()) {
    wallpaper_.reset();
    ++wallpaper_version_;
  }
}

Status IconsWallpaperController::set_movie_background(const std::string& movie_path) {
  (void)movie_path;
  return make_status(Status::Unsupported,
                     "movie background is out of scope for TEM-0090 (future feature)");
}

Status IconsWallpaperController::set_superimpose_mode(std::int32_t mode) {
  if (mode == 0) return Status{};
  return make_status(Status::UnsupportedComposition,
                     "superimpose is out of scope for TEM-0090 (future feature)");
}

void IconsWallpaperController::set_progress(bool visible, std::uint32_t percent) {
  progress_.visible = visible;
  progress_.percent = percent;
}

Status IconsWallpaperController::set_policy(const LayoutPolicy& policy) {
  const Status ok = validate_overlay_policy(policy);
  if (!ok.ok()) return ok;
  policy_ = policy;
  return Status{};
}

Result<std::shared_ptr<const OverlayLayout>> IconsWallpaperController::update_layout(
    const OverlaySurfaceInput& surface,
    std::uint32_t vm_width, std::uint32_t vm_height) {
  if (surface.surface_width_px == 0 || surface.surface_height_px == 0 ||
      !fits_u32_i32(surface.surface_width_px) || !fits_u32_i32(surface.surface_height_px)) {
    return {make_status(Status::InvalidArgument, "surface dimensions must be positive int32"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  if (surface.retina_scale == 0) {
    return {make_status(Status::InvalidArgument, "retina scale must be positive"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  if (vm_width == 0 || vm_height == 0 || !fits_u32_i32(vm_width) || !fits_u32_i32(vm_height)) {
    return {make_status(Status::InvalidArgument, "VM dimensions must be positive int32"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  const Status policy_ok = validate_overlay_policy(policy_);
  if (!policy_ok.ok()) {
    return {policy_ok,
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  Rect safe_rect = surface.safe_rect_px;
  if (safe_rect.width == 0 && safe_rect.height == 0 && safe_rect.x == 0 && safe_rect.y == 0) {
    safe_rect = Rect{0, 0, static_cast<std::int32_t>(surface.surface_width_px),
                     static_cast<std::int32_t>(surface.surface_height_px)};
  }
  if (!positive_rect(safe_rect) || safe_rect.x < 0 || safe_rect.y < 0 ||
      static_cast<I64>(safe_rect.x) + safe_rect.width > static_cast<I64>(surface.surface_width_px) ||
      static_cast<I64>(safe_rect.y) + safe_rect.height > static_cast<I64>(surface.surface_height_px)) {
    return {make_status(Status::InvalidArgument, "safe rect is empty or outside surface"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  bool is_landscape = false;
  Orientation orientation = Orientation::Portrait;
  switch (surface.orientation_lock) {
    case OverlayOrientationLock::Auto:
      is_landscape = (safe_rect.width > safe_rect.height);
      orientation = is_landscape ? Orientation::LandscapeLeft : Orientation::Portrait;
      break;
    case OverlayOrientationLock::Landscape:
      is_landscape = true;
      orientation = Orientation::LandscapeLeft;
      break;
    case OverlayOrientationLock::Portrait:
      is_landscape = false;
      orientation = Orientation::Portrait;
      break;
    case OverlayOrientationLock::PortraitInverted:
      if (surface.profile_rejects_portrait_inverted) {
        return {make_status(Status::UnsupportedOrientation, "profile rejects portrait-inverted"),
                current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                : std::nullopt};
      }
      is_landscape = false;
      orientation = Orientation::PortraitInverted;
      break;
  }

  // Authoritative M4 / m5-icons-wallpaper.md band assignment:
  //   Landscape: Left = Media, Right = System.
  //   Portrait:  Top  = System, Bottom = Media (above bottom progress bar).
  const std::uint32_t om = policy_.top_margin;
  const std::uint32_t bm = policy_.bottom_margin;
  const std::uint32_t pb = kOverlayProgressThicknessEmu;
  std::uint32_t bl = 0, br = 0, bt_sys = 0, bb_media = 0;
  if (is_landscape) {
    bl = policy_.horizontal_media_icon;
    br = policy_.horizontal_system_icon;
  } else {
    bt_sys = policy_.vertical_system_icon;
    bb_media = policy_.vertical_media_icon;
  }

  const U64 scr_w = static_cast<U64>(safe_rect.width);
  const I64 scr_h64 = static_cast<I64>(safe_rect.height) - static_cast<I64>(om) - static_cast<I64>(bm);
  if (scr_h64 <= 0) {
    return {make_status(Status::InvalidArgument, "surface height is consumed by margins"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  const U64 scr_h = static_cast<U64>(scr_h64);
  const U64 emu_w = static_cast<U64>(vm_width) + bl + br;
  const U64 emu_h = static_cast<U64>(vm_height) + bt_sys + bb_media + pb;
  if (emu_w == 0 || emu_h == 0 || !fits_u32_i32(emu_w) || !fits_u32_i32(emu_h)) {
    return {make_status(Status::InvalidArgument, "emu dimensions overflow int32"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  U64 lhs = 0, rhs = 0;
  if (!mul_u64(scr_w, emu_h, &lhs) || !mul_u64(scr_h, emu_w, &rhs)) {
    return {make_status(Status::InvalidArgument, "rate comparison overflow"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  U64 rate_num = (lhs < rhs) ? scr_w : scr_h;
  U64 rate_den = (lhs < rhs) ? emu_w : emu_h;
  const U64 g = gcd_u64(rate_num, rate_den);
  rate_num /= g;
  rate_den /= g;
  if (rate_num == 0 || rate_den == 0 ||
      rate_num > std::numeric_limits<std::uint32_t>::max() ||
      rate_den > std::numeric_limits<std::uint32_t>::max()) {
    return {make_status(Status::InvalidArgument, "screen rate is not representable"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  U64 real_w = 0, real_h = 0;
  if (!mul_div_u64(emu_w, rate_num, rate_den, &real_w) ||
      !mul_div_u64(emu_h, rate_num, rate_den, &real_h) ||
      real_w == 0 || real_h == 0 || real_w > scr_w || real_h > scr_h ||
      !fits_u32_i32(real_w) || !fits_u32_i32(real_h)) {
    return {make_status(Status::InvalidArgument, "composite viewport dimensions are invalid"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  // Center composite within safe_rect honoring top_margin and bottom_margin.
  const I64 vp_x = static_cast<I64>(safe_rect.x) + static_cast<I64>((scr_w - real_w) / 2u);
  const I64 vp_y = static_cast<I64>(safe_rect.y) + static_cast<I64>(om) +
                   static_cast<I64>((scr_h - real_h) / 2u);
  if (!fits_i32(vp_x) || !fits_i32(vp_y) || vp_x < 0 || vp_y < 0 ||
      vp_x + static_cast<I64>(real_w) > static_cast<I64>(surface.surface_width_px) ||
      vp_y + static_cast<I64>(real_h) > static_cast<I64>(surface.surface_height_px)) {
    return {make_status(Status::InvalidArgument, "composite viewport is outside surface"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  const Rect composite_rect{static_cast<std::int32_t>(vp_x), static_cast<std::int32_t>(vp_y),
                            static_cast<std::int32_t>(real_w), static_cast<std::int32_t>(real_h)};

  // Progress bar height from exact Android NDC ratio, placed at the BOTTOM edge
  // of the composite (matching Android visual screen after ortho Y-flip & m5-icons-wallpaper.md).
  const U64 lower_denom = emu_h + 2u * (static_cast<U64>(bb_media) + pb);
  U64 pb_h = 0;
  if (!mul_div_u64(pb, real_h, lower_denom, &pb_h)) {
    return {make_status(Status::InvalidArgument, "progress bar height overflow"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }
  if (pb_h == 0 && real_h > 0) pb_h = 1u;

  U64 vm_x0 = 0, vm_x1 = real_w;
  U64 vm_y0 = 0, vm_y1 = real_h;
  if (is_landscape) {
    const U64 left_denom = emu_w + 2u * static_cast<U64>(bl);
    const U64 right_denom = emu_w + 2u * static_cast<U64>(br);
    if (!mul_div_u64(bl, real_w, left_denom, &vm_x0) ||
        !mul_div_u64(emu_w + br, real_w, right_denom, &vm_x1)) {
      return {make_status(Status::InvalidArgument, "VM landscape quad overflow"),
              current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                              : std::nullopt};
    }
    // VM sits at top of composite down to top of the lower progress bar.
    vm_y0 = 0u;
    vm_y1 = (real_h > pb_h) ? (real_h - pb_h) : 0u;
  } else {
    // Portrait: top = system band (bt_sys), middle = VM, lower = media band (bb_media),
    // bottom edge = progress bar (pb_h).
    const U64 top_sys_denom = emu_h + 2u * static_cast<U64>(bt_sys);
    U64 bottom_reserve = 0;
    if (!mul_div_u64(bt_sys, real_h, top_sys_denom, &vm_y0) ||
        !mul_div_u64(static_cast<U64>(bb_media) + pb, real_h, lower_denom, &bottom_reserve)) {
      return {make_status(Status::InvalidArgument, "VM portrait quad overflow"),
              current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                              : std::nullopt};
    }
    vm_y1 = (real_h > bottom_reserve) ? (real_h - bottom_reserve) : 0u;
  }
  if (vm_x1 <= vm_x0 || vm_y1 <= vm_y0) {
    return {make_status(Status::InvalidArgument, "VM screen quad is empty"),
            current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                            : std::nullopt};
  }

  const Rect vm_screen_rect{
      static_cast<std::int32_t>(vp_x + static_cast<I64>(vm_x0)),
      static_cast<std::int32_t>(vp_y + static_cast<I64>(vm_y0)),
      static_cast<std::int32_t>(vm_x1 - vm_x0),
      static_cast<std::int32_t>(vm_y1 - vm_y0)};

  // Progress bar: ALWAYS at the bottom edge of the composite with width == vm_screen_rect.width!
  const Rect progress_bar_rect{
      vm_screen_rect.x,
      static_cast<std::int32_t>(vp_y + static_cast<I64>(real_h) - static_cast<I64>(pb_h)),
      vm_screen_rect.width,
      static_cast<std::int32_t>(pb_h)};

  OverlayBandMetrics media_band{};
  OverlayBandMetrics system_band{};
  std::vector<OverlayIconPlacement> icons;
  icons.reserve(media_icons_.size() + system_icons_.size());

  if (is_landscape) {
    // Landscape: Left = Media icons (top-to-bottom), Right = System icons (top-to-bottom).
    // Matches Android GlIcon::Draw NDC projection:
    //   icon_w = distance * 0.95 * (realW / 2)
    //   icon_h = distance * 0.95 * (realH / 2)
    //   pitch  = distance * 1.15 * (realH / 2)  (strictly > icon_h -> zero overlap)
    const auto compute_hband = [&](IconBandKind kind, IconBandSide side,
                                   std::uint32_t band, OverlayBandMetrics* out_band) -> Status {
      const U64 denom = (emu_w + 2u * static_cast<U64>(band)) * 100u;
      U64 icon_w = 0, icon_h = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(band) * 95u, real_w, denom, &icon_w) ||
          !mul_div_u64(static_cast<U64>(band) * 95u, real_h, denom, &icon_h) ||
          !mul_div_u64(static_cast<U64>(band) * 115u, real_h, denom, &pitch_u) ||
          !fits_u32_i32(icon_w) || !fits_u32_i32(icon_h) || !fits_u32_i32(pitch_u)) {
        return make_status(Status::InvalidArgument, "landscape icon band arithmetic overflow");
      }
      out_band->kind = kind;
      out_band->side = side;
      out_band->band_px = band;
      out_band->icon_width_px = static_cast<std::int32_t>(icon_w);
      out_band->icon_height_px = static_cast<std::int32_t>(icon_h);
      out_band->icon_pitch_px = static_cast<std::int32_t>(pitch_u);
      if (band == 0 || icon_w == 0 || icon_h == 0) return Status{};
      const I64 ix = (side == IconBandSide::Left)
                         ? vp_x
                         : (vp_x + static_cast<I64>(real_w) - static_cast<I64>(icon_w));
      if (kind == IconBandKind::Media) {
        for (std::uint32_t i = 0; i < media_icons_.size(); ++i) {
          const I64 iy = vp_y + static_cast<I64>(pitch_u) * static_cast<I64>(i);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return make_status(Status::InvalidArgument, "landscape media icon coordinate overflow");
          }
          const Rect r{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                       static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h)};
          const Rect clipped = intersect_rect(r, composite_rect);
          OverlayIconPlacement p;
          p.index = i;
          p.band = IconBandKind::Media;
          p.side = IconBandSide::Left;
          p.id = media_icons_[i].id;
          p.label = media_icons_[i].label;
          p.media_kind = media_icons_[i].kind;
          p.drive_index = media_icons_[i].drive_index;
          p.rect = r;
          p.clipped_rect = clipped;
          p.visible = positive_rect(clipped);
          icons.push_back(std::move(p));
        }
      } else {
        for (std::uint32_t i = 0; i < system_icons_.size(); ++i) {
          const I64 iy = vp_y + static_cast<I64>(pitch_u) * static_cast<I64>(i);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return make_status(Status::InvalidArgument, "landscape system icon coordinate overflow");
          }
          const Rect r{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                       static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h)};
          const Rect clipped = intersect_rect(r, composite_rect);
          OverlayIconPlacement p;
          p.index = i;
          p.band = IconBandKind::System;
          p.side = IconBandSide::Right;
          p.id = system_icons_[i].id;
          p.label = system_icons_[i].label;
          p.system_kind = system_icons_[i].kind;
          p.rect = r;
          p.clipped_rect = clipped;
          p.visible = positive_rect(clipped);
          icons.push_back(std::move(p));
        }
      }
      return Status{};
    };
    const Status left_ok = compute_hband(IconBandKind::Media, IconBandSide::Left, bl, &media_band);
    if (!left_ok.ok()) {
      return {left_ok, current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                       : std::nullopt};
    }
    const Status right_ok = compute_hband(IconBandKind::System, IconBandSide::Right, br, &system_band);
    if (!right_ok.ok()) {
      return {right_ok, current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                        : std::nullopt};
    }
  } else {
    // Portrait: Top = System icons (right-to-left from top-right edge),
    //           Bottom = Media icons (left-to-right just above lower progress bar).
    // Matches Android GlIcon::Draw NDC projection:
    //   icon_w = distance * 0.90 * (realW / 2)
    //   icon_h = distance * 0.90 * (realH / 2)
    //   pitch  = distance * 1.00 * (realW / 2)  (strictly > icon_w -> zero overlap)
    {
      const U64 sys_denom = emu_h + 2u * static_cast<U64>(bt_sys);
      const U64 size_denom = sys_denom * 100u;
      U64 icon_w = 0, icon_h = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(bt_sys) * 90u, real_w, size_denom, &icon_w) ||
          !mul_div_u64(static_cast<U64>(bt_sys) * 90u, real_h, size_denom, &icon_h) ||
          !mul_div_u64(static_cast<U64>(bt_sys), real_w, sys_denom, &pitch_u) ||
          !fits_u32_i32(icon_w) || !fits_u32_i32(icon_h) || !fits_u32_i32(pitch_u)) {
        return {make_status(Status::InvalidArgument, "portrait top system band overflow"),
                current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                : std::nullopt};
      }
      system_band = {IconBandKind::System, IconBandSide::Top, bt_sys,
                     static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h),
                     static_cast<std::int32_t>(pitch_u)};
      if (bt_sys > 0 && icon_w > 0 && icon_h > 0) {
        const I64 iy = vp_y;
        for (std::uint32_t i = 0; i < system_icons_.size(); ++i) {
          const I64 ix = vp_x + static_cast<I64>(real_w) -
                         static_cast<I64>(pitch_u) * static_cast<I64>(i + 1u);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return {make_status(Status::InvalidArgument, "portrait top system icon overflow"),
                    current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                    : std::nullopt};
          }
          const Rect r{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                       static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h)};
          const Rect clipped = intersect_rect(r, composite_rect);
          OverlayIconPlacement p;
          p.index = i;
          p.band = IconBandKind::System;
          p.side = IconBandSide::Top;
          p.id = system_icons_[i].id;
          p.label = system_icons_[i].label;
          p.system_kind = system_icons_[i].kind;
          p.rect = r;
          p.clipped_rect = clipped;
          p.visible = positive_rect(clipped);
          icons.push_back(std::move(p));
        }
      }
    }
    {
      const U64 size_denom = lower_denom * 100u;
      U64 icon_w = 0, icon_h = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(bb_media) * 90u, real_w, size_denom, &icon_w) ||
          !mul_div_u64(static_cast<U64>(bb_media) * 90u, real_h, size_denom, &icon_h) ||
          !mul_div_u64(static_cast<U64>(bb_media), real_w, lower_denom, &pitch_u) ||
          !fits_u32_i32(icon_w) || !fits_u32_i32(icon_h) || !fits_u32_i32(pitch_u)) {
        return {make_status(Status::InvalidArgument, "portrait bottom media band overflow"),
                current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                : std::nullopt};
      }
      media_band = {IconBandKind::Media, IconBandSide::Bottom, bb_media,
                    static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h),
                    static_cast<std::int32_t>(pitch_u)};
      if (bb_media > 0 && icon_w > 0 && icon_h > 0) {
        const I64 iy = static_cast<I64>(progress_bar_rect.y) - static_cast<I64>(icon_h);
        for (std::uint32_t i = 0; i < media_icons_.size(); ++i) {
          const I64 ix = vp_x + static_cast<I64>(pitch_u) * static_cast<I64>(i);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return {make_status(Status::InvalidArgument, "portrait bottom media icon overflow"),
                    current_layout_ ? std::optional<std::shared_ptr<const OverlayLayout>>(current_layout_)
                                    : std::nullopt};
          }
          const Rect r{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                       static_cast<std::int32_t>(icon_w), static_cast<std::int32_t>(icon_h)};
          const Rect clipped = intersect_rect(r, composite_rect);
          OverlayIconPlacement p;
          p.index = i;
          p.band = IconBandKind::Media;
          p.side = IconBandSide::Bottom;
          p.id = media_icons_[i].id;
          p.label = media_icons_[i].label;
          p.media_kind = media_icons_[i].kind;
          p.drive_index = media_icons_[i].drive_index;
          p.rect = r;
          p.clipped_rect = clipped;
          p.visible = positive_rect(clipped);
          icons.push_back(std::move(p));
        }
      }
    }
  }

  // Build unified LayoutSnapshot (single source of truth for draw + hit-test).
  const Generation gen = next_generation_++;
  auto layout = std::make_shared<OverlayLayout>();
  layout->generation = gen;
  layout->surface_width_px = surface.surface_width_px;
  layout->surface_height_px = surface.surface_height_px;
  layout->retina_scale = surface.retina_scale;
  layout->safe_rect_px = safe_rect;
  layout->vm_width = vm_width;
  layout->vm_height = vm_height;
  layout->is_landscape = is_landscape;
  layout->orientation = orientation;
  layout->screen_rate = Rational{static_cast<std::uint32_t>(rate_num),
                                 static_cast<std::uint32_t>(rate_den)};
  layout->composite_rect = composite_rect;
  layout->vm_screen_rect = vm_screen_rect;
  layout->progress_bar_rect = progress_bar_rect;
  layout->media_band = media_band;
  layout->system_band = system_band;
  layout->icons = std::move(icons);
  layout->policy = policy_;

  LayoutSnapshot& snap = layout->snapshot;
  snap.generation = gen;
  snap.surface.width_px = surface.surface_width_px;
  snap.surface.height_px = surface.surface_height_px;
  snap.surface.logical_scale = Rational{surface.retina_scale, 1u};
  snap.surface.safe_rect_px = safe_rect;
  snap.surface.orientation = orientation;
  snap.surface.generation = gen;
  snap.board_to_surface.xx = static_cast<I64>(rate_num);
  snap.board_to_surface.yy = static_cast<I64>(rate_num);
  snap.board_to_surface.tx = composite_rect.x;
  snap.board_to_surface.ty = composite_rect.y;
  snap.board_to_surface.denominator = static_cast<std::uint32_t>(rate_den);

  // z=0 wallpaper (non-interactive)
  {
    Placement wp;
    wp.id = "wallpaper";
    wp.asset_key = "wallpaper.static";
    wp.source = Rect{0, 0, static_cast<std::int32_t>(surface.surface_width_px),
                     static_cast<std::int32_t>(surface.surface_height_px)};
    wp.destination = wp.source;
    wp.z = 0;
    wp.enabled = false;
    snap.placements.push_back(std::move(wp));
  }
  // z=1 VM screen (non-interactive for icon band hit-test)
  {
    Placement vm;
    vm.id = "vm.screen";
    vm.asset_key = "vm.framebuffer";
    vm.source = Rect{0, 0, static_cast<std::int32_t>(vm_width),
                     static_cast<std::int32_t>(vm_height)};
    vm.destination = vm_screen_rect;
    vm.z = 1;
    vm.enabled = false;
    snap.placements.push_back(std::move(vm));
  }
  // z=2 lower progress bar (non-interactive)
  {
    Placement pb_p;
    pb_p.id = "progress.bar";
    pb_p.source = Rect{0, 0, 100, 1};
    pb_p.destination = progress_bar_rect;
    pb_p.z = 2;
    pb_p.enabled = false;
    snap.placements.push_back(std::move(pb_p));
  }
  // z=3 media icons, z=4 system icons (interactive iff visible in composite_rect)
  for (const OverlayIconPlacement& icon : layout->icons) {
    Placement p;
    p.id = icon.id;
    p.asset_key = icon.id;
    p.source = Rect{0, 0, icon.rect.width, icon.rect.height};
    p.destination = icon.clipped_rect;
    p.z = (icon.band == IconBandKind::Media) ? 3 : 4;
    p.command = CommandKey{icon.id};
    p.enabled = icon.visible;
    snap.placements.push_back(std::move(p));
  }
  std::stable_sort(snap.placements.begin(), snap.placements.end(),
                   [](const Placement& a, const Placement& b) { return a.z < b.z; });

  current_layout_ = layout;
  return {Status{}, current_layout_};
}

Result<std::shared_ptr<const OverlayLayout>> IconsWallpaperController::adopt_layout(OverlayLayout layout) {
  layout.generation = next_generation_++;
  layout.policy = policy_;
  for (auto& icon : layout.icons) {
    if (icon.band == IconBandKind::Media) {
      if (icon.index >= media_icons_.size()) return {make_status(Status::InvalidArgument, "media geometry count"), std::nullopt};
      const auto& state = media_icons_[icon.index];
      icon.id=state.id; icon.label=state.label; icon.media_kind=state.kind; icon.drive_index=state.drive_index;
    } else {
      if (icon.index >= system_icons_.size()) return {make_status(Status::InvalidArgument, "system geometry count"), std::nullopt};
      const auto& state=system_icons_[icon.index];
      icon.id=state.id; icon.label=state.label; icon.system_kind=state.kind;
    }
  }
  auto& snap=layout.snapshot;
  snap.generation=layout.generation;
  snap.surface.generation=layout.generation;
  snap.placements.clear();
  for (const auto& icon:layout.icons) {
    Placement p; p.id=icon.id; p.asset_key=icon.id; p.destination=icon.clipped_rect;
    p.source={0,0,icon.rect.width,icon.rect.height};
    p.z=icon.band==IconBandKind::Media?3:4;
    p.command=CommandKey{icon.id}; p.enabled=icon.visible;
    snap.placements.push_back(std::move(p));
  }
  current_layout_=std::make_shared<const OverlayLayout>(std::move(layout));
  return {Status{},current_layout_};
}

Result<std::optional<OverlayHitResult>> IconsWallpaperController::hit_test(
    Generation expected_generation, std::int32_t x, std::int32_t y) const {
  if (!current_layout_) {
    return {make_status(Status::InvalidArgument, "no overlay layout snapshot is published"),
            std::nullopt};
  }
  if (current_layout_->generation != expected_generation) {
    return {make_status(Status::StaleGeneration, "overlay hit-test generation mismatch"),
            std::nullopt};
  }
  // Reverse placement order (topmost wins), testing half-open [x, x+w) x [y, y+h)
  // against the exact same LayoutSnapshot rectangles used for drawing.
  const auto& placements = current_layout_->snapshot.placements;
  for (auto it = placements.rbegin(); it != placements.rend(); ++it) {
    if (!it->enabled || !contains_half_open(it->destination, x, y)) continue;
    for (const OverlayIconPlacement& icon : current_layout_->icons) {
      if (icon.id != it->id) continue;
      OverlayHitResult hit;
      hit.band = icon.band;
      hit.side = icon.side;
      hit.index = icon.index;
      hit.id = icon.id;
      hit.label = icon.label;
      hit.system_kind = icon.system_kind;
      hit.media_kind = icon.media_kind;
      hit.drive_index = icon.drive_index;
      hit.command = it->command.value_or(CommandKey{icon.id});
      hit.clipped_rect = it->destination;
      return {Status{}, std::optional<OverlayHitResult>(std::move(hit))};
    }
  }
  return {Status{}, std::optional<OverlayHitResult>{}};
}

Result<OverlayPointerOutcome> IconsWallpaperController::handle_pointer(
    const OverlayPointerEvent& event) {
  if (event.pointer_id == 0) {
    return {make_status(Status::InvalidArgument, "pointer_id must be nonzero"), std::nullopt};
  }
  if (!current_layout_) {
    return {make_status(Status::InvalidArgument, "no overlay layout snapshot is published"),
            std::nullopt};
  }

  auto cap_it = std::find_if(captures_.begin(), captures_.end(),
                             [&](const Capture& c) { return c.pointer_id == event.pointer_id; });

  if (event.phase == OverlayPointerPhase::Down) {
    if (event.layout_generation != current_layout_->generation) {
      return {make_status(Status::StaleGeneration, "pointer down layout generation is stale"),
              std::nullopt};
    }
    if (cap_it != captures_.end()) {
      return {make_status(Status::InvalidArgument, "duplicate pointer down for active capture"),
              std::nullopt};
    }
    auto hit_res = hit_test(event.layout_generation, event.x, event.y);
    if (!hit_res.status.ok()) return {hit_res.status, std::nullopt};
    OverlayPointerOutcome out;
    if (!hit_res.value.has_value() || !hit_res.value->has_value()) {
      return {Status{}, std::move(out)};
    }
    const OverlayHitResult& hit = **hit_res.value;
    captures_.push_back(Capture{event.pointer_id, hit, current_layout_->generation});

    OverlayActionEvent act;
    act.band = hit.band;
    act.icon_id = hit.id;
    act.command = hit.command;
    act.system_kind = hit.system_kind;
    act.media_kind = hit.media_kind;
    act.drive_index = hit.drive_index;
    act.pointer_id = event.pointer_id;
    act.layout_generation = current_layout_->generation;

    if (hit.band == IconBandKind::System) {
      for (SystemIconState& sys : system_icons_) {
        if (sys.kind == hit.system_kind) {
          act.is_toggle = sys.is_toggle;
          if (sys.is_toggle) {
            sys.toggle_on = !sys.toggle_on;
          }
          act.toggle_on = sys.toggle_on;
          break;
        }
      }
    }

    out.consumed = true;
    out.hit = hit;
    out.action = std::move(act);
    return {Status{}, std::move(out)};
  }

  // Move / Up / Cancel: only consumed if this pointer is captured.
  OverlayPointerOutcome out;
  if (cap_it == captures_.end()) {
    return {Status{}, std::move(out)};
  }
  out.consumed = true;
  out.hit = cap_it->hit;
  if (event.phase == OverlayPointerPhase::Up || event.phase == OverlayPointerPhase::Cancel) {
    captures_.erase(cap_it);
  }
  return {Status{}, std::move(out)};
}

std::size_t IconsWallpaperController::cancel_captures() {
  const std::size_t n = captures_.size();
  captures_.clear();
  return n;
}

Result<DrawList> IconsWallpaperController::build_draw_list(const DrawInputs& inputs) const {
  if (!current_layout_) {
    return {make_status(Status::InvalidArgument, "no overlay layout snapshot is published"),
            std::nullopt};
  }
  if (inputs.surface_generation == 0) {
    return {make_status(Status::InvalidArgument, "surface generation must be nonzero"),
            std::nullopt};
  }

  DrawList list;
  list.layout_generation = inputs.surface_generation;
  const OverlayLayout& lay = *current_layout_;

  // z=0: Static wallpaper covering the full surface, or the default opaque
  // blue background matching Android glClearColor(0.0, 0.0, 0.5, 1.0)
  // (TEM-0033 / TEM-0128).
  if (wallpaper_.has_value() && inputs.wallpaper_texture.has_value() &&
      inputs.wallpaper_texture->slot != 0) {
    DrawCommand wp_cmd;
    wp_cmd.kind = DrawKind::Image;
    wp_cmd.destination = Rect{0, 0, static_cast<std::int32_t>(lay.surface_width_px),
                              static_cast<std::int32_t>(lay.surface_height_px)};
    wp_cmd.source = Rect{0, 0, static_cast<std::int32_t>(wallpaper_->width),
                         static_cast<std::int32_t>(wallpaper_->height)};
    wp_cmd.texture = *inputs.wallpaper_texture;
    wp_cmd.sampling = Sampling::Nearest;
    list.commands.push_back(std::move(wp_cmd));
  } else {
    constexpr PackedRgba8 kDefaultBackgroundBlue{0x000080FFu};
    DrawCommand bg_cmd;
    bg_cmd.kind = DrawKind::FillRect;
    bg_cmd.destination = Rect{0, 0, static_cast<std::int32_t>(lay.surface_width_px),
                              static_cast<std::int32_t>(lay.surface_height_px)};
    bg_cmd.sampling = Sampling::Nearest;
    bg_cmd.premultiplied_rgba = maybe_transform(kDefaultBackgroundBlue, inputs.ui_color_transform);
    list.commands.push_back(std::move(bg_cmd));
  }

  // z=1: VM screen quad inside composite_rect.
  if (inputs.vm_texture.has_value() && inputs.vm_texture->slot != 0 &&
      inputs.vm_source_width > 0 && inputs.vm_source_height > 0) {
    DrawCommand vm_cmd;
    vm_cmd.kind = DrawKind::Image;
    vm_cmd.destination = lay.vm_screen_rect;
    vm_cmd.source = Rect{0, 0, static_cast<std::int32_t>(inputs.vm_source_width),
                         static_cast<std::int32_t>(inputs.vm_source_height)};
    vm_cmd.texture = *inputs.vm_texture;
    vm_cmd.sampling = inputs.vm_sampling;
    list.commands.push_back(std::move(vm_cmd));
  }

  // z=2: Lower progress bar (bottom edge of composite, width == VM screen width).
  if (progress_.visible && positive_rect(lay.progress_bar_rect)) {
    const Rect fill_rect =
        compute_lower_progress_fill_rect(lay.progress_bar_rect, progress_.percent);
    if (positive_rect(fill_rect)) {
      DrawCommand pb_cmd;
      pb_cmd.kind = DrawKind::FillRect;
      pb_cmd.destination = fill_rect;
      pb_cmd.sampling = Sampling::Nearest;
      pb_cmd.premultiplied_rgba = maybe_transform(progress_.fill_color, inputs.ui_color_transform);
      list.commands.push_back(std::move(pb_cmd));
    }
  }

  // z=3 (media) & z=4 (system) icon bands, clipped to composite_rect.
  if (!lay.icons.empty()) {
    DrawCommand push_clip;
    push_clip.kind = DrawKind::PushClip;
    push_clip.destination = lay.composite_rect;
    list.commands.push_back(push_clip);

    const bool has_atlas = inputs.icon_atlas_texture.has_value() &&
                           inputs.icon_atlas_texture->slot != 0;
    const PackedRgba8 backing_color =
        maybe_transform(kColorIconBacking, inputs.ui_color_transform);

    const auto emit_band = [&](IconBandKind band_filter) {
      for (const OverlayIconPlacement& icon : lay.icons) {
        if (icon.band != band_filter || !icon.visible) continue;
        PackedRgba8 tint = kColorIconDimGray;
        Rect glyph_src{};
        if (icon.band == IconBandKind::Media) {
          if (icon.index < media_icons_.size()) {
            tint = resolve_media_icon_color(media_icons_[icon.index]);
          }
          glyph_src = icon_atlas_.source_rect_for_media(icon.media_kind);
        } else {
          if (icon.index < system_icons_.size()) {
            tint = resolve_system_icon_color(system_icons_[icon.index]);
          }
          glyph_src = icon_atlas_.source_rect_for_system(icon.system_kind);
        }
        tint = maybe_transform(tint, inputs.ui_color_transform);

        if (has_atlas) {
          DrawCommand bg;
          bg.kind = DrawKind::FillRect;
          bg.destination = icon.clipped_rect;
          bg.sampling = Sampling::Nearest;
          bg.premultiplied_rgba = backing_color;
          list.commands.push_back(std::move(bg));

          DrawCommand gr;
          gr.kind = DrawKind::GlyphRun;
          gr.sampling = inputs.vm_sampling;
          gr.premultiplied_rgba = tint;
          gr.glyphs.push_back(Glyph{*inputs.icon_atlas_texture, glyph_src,
                                    icon.clipped_rect, tint});
          list.commands.push_back(std::move(gr));
        } else {
          DrawCommand fill;
          fill.kind = DrawKind::FillRect;
          fill.destination = icon.clipped_rect;
          fill.sampling = Sampling::Nearest;
          fill.premultiplied_rgba = tint;
          list.commands.push_back(std::move(fill));
        }
      }
    };

    emit_band(IconBandKind::Media);   // z=3
    emit_band(IconBandKind::System);  // z=4

    DrawCommand pop_clip;
    pop_clip.kind = DrawKind::PopClip;
    list.commands.push_back(pop_clip);
  }

  return {Status{}, std::move(list)};
}

} // namespace neo::gui
