#include "mac_layout.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>
#include <utility>

namespace neo::mac {
namespace {

using U64 = std::uint64_t;
using I64 = std::int64_t;

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// ---------------------------------------------------------------------------
// Self-contained FIPS 180-4 SHA-256 (for LayoutPolicy §4.4 digest)
// ---------------------------------------------------------------------------

std::uint32_t rotr32(std::uint32_t x, std::uint32_t n) { return (x >> n) | (x << (32u - n)); }

std::string sha256_hex(const std::string& input) {
  static constexpr std::array<std::uint32_t, 64> k = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
      0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
      0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
      0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
      0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
      0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
      0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

  std::array<std::uint32_t, 8> h = {
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  std::vector<std::uint8_t> msg(input.begin(), input.end());
  const std::uint64_t bit_len = static_cast<std::uint64_t>(msg.size()) * 8u;
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));
  }

  for (std::size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16u; ++i) {
      w[i] = (static_cast<std::uint32_t>(msg[chunk + i * 4u]) << 24) |
             (static_cast<std::uint32_t>(msg[chunk + i * 4u + 1u]) << 16) |
             (static_cast<std::uint32_t>(msg[chunk + i * 4u + 2u]) << 8) |
             static_cast<std::uint32_t>(msg[chunk + i * 4u + 3u]);
    }
    for (std::size_t i = 16u; i < 64u; ++i) {
      const std::uint32_t s0 = rotr32(w[i - 15u], 7) ^ rotr32(w[i - 15u], 18) ^ (w[i - 15u] >> 3);
      const std::uint32_t s1 = rotr32(w[i - 2u], 17) ^ rotr32(w[i - 2u], 19) ^ (w[i - 2u] >> 10);
      w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (std::size_t i = 0; i < 64u; ++i) {
      const std::uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
      const std::uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = S0 + maj;

      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }

    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(64);
  for (std::uint32_t word : h) {
    for (int shift = 28; shift >= 0; shift -= 4) {
      hex.push_back(kHex[(word >> shift) & 0xFu]);
    }
  }
  return hex;
}

// ---------------------------------------------------------------------------
// Overflow-safe exact integer/rational helpers (TEM-0033 §5.5 / §5.9)
// ---------------------------------------------------------------------------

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

// Exact floor(a * b / d) keeping every intermediate inside uint64_t.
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

bool fits_u32_and_i32(U64 v) {
  return v <= static_cast<U64>(std::numeric_limits<std::int32_t>::max());
}

Rect intersect_rect(const Rect& a, const Rect& b) {
  if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0) return {};
  const I64 left = std::max<I64>(a.x, b.x);
  const I64 top = std::max<I64>(a.y, b.y);
  const I64 right = std::min<I64>(static_cast<I64>(a.x) + a.width, static_cast<I64>(b.x) + b.width);
  const I64 bottom = std::min<I64>(static_cast<I64>(a.y) + a.height, static_cast<I64>(b.y) + b.height);
  if (right <= left || bottom <= top) return {};
  const I64 w = right - left;
  const I64 h = bottom - top;
  if (!fits_i32(left) || !fits_i32(top) || !fits_i32(w) || !fits_i32(h)) return {};
  return Rect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
              static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
}

bool contains_half_open(const Rect& r, std::int32_t x, std::int32_t y) {
  return r.width > 0 && r.height > 0 && x >= r.x && y >= r.y &&
         static_cast<I64>(x) < static_cast<I64>(r.x) + r.width &&
         static_cast<I64>(y) < static_cast<I64>(r.y) + r.height;
}

// Canonical system icon order (TEM-0033 §6.1).
const char* system_icon_name(std::uint32_t index) {
  static constexpr const char* kNames[] = {
      "EXIT", "RESET", "KEYBOARD", "JOYSTICK", "MOUSE", "SOUND",
      "WALLPAPER", "SCREENSHOT", "COLORBLIND", "PCG", "CONFIG"};
  if (index < sizeof(kNames) / sizeof(kNames[0])) return kNames[index];
  return nullptr;
}

std::string make_icon_id(MacIconBandKind kind, std::uint32_t index) {
  if (kind == MacIconBandKind::File) {
    return "icon.file." + std::to_string(index);
  }
  const char* name = system_icon_name(index);
  if (name != nullptr) {
    return std::string("icon.system.") + name;
  }
  return "icon.system." + std::to_string(index);
}

std::string to_lower_ascii(const std::string& input) {
  std::string out;
  out.reserve(input.size());
  for (const char ch : input) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

// Exact integer thousandths for the 3x3 color-vision matrices from
// src/Android/android_main.cpp:948-972.  Every row sums to exactly 1000, so
// premultiplied RGBA8 channels (R,G,B <= A) remain <= A after rounding.
struct ColorMatrix1000 {
  std::uint32_t rr, rg, rb;
  std::uint32_t gr, gg, gb;
  std::uint32_t br, bg, bb;
};

ColorMatrix1000 matrix_for_mode(MacColorVisionMode mode) {
  switch (mode) {
    case MacColorVisionMode::P:
      return {567u, 433u, 0u, 558u, 442u, 0u, 0u, 242u, 758u};
    case MacColorVisionMode::PA:
      return {817u, 183u, 0u, 333u, 667u, 0u, 0u, 125u, 875u};
    case MacColorVisionMode::D:
      return {625u, 375u, 0u, 700u, 300u, 0u, 0u, 300u, 700u};
    case MacColorVisionMode::DA:
      return {800u, 200u, 0u, 258u, 742u, 0u, 0u, 142u, 858u};
    case MacColorVisionMode::C:
    default:
      return {1000u, 0u, 0u, 0u, 1000u, 0u, 0u, 0u, 1000u};
  }
}

void transform_rgb_premultiplied(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                 std::uint8_t a, const ColorMatrix1000& m,
                                 std::uint8_t* out_r, std::uint8_t* out_g,
                                 std::uint8_t* out_b) {
  const auto apply_row = [r, g, b, a](std::uint32_t wr, std::uint32_t wg, std::uint32_t wb) {
    const std::uint32_t sum = wr * r + wg * g + wb * b + 500u;
    const std::uint32_t val = sum / 1000u;
    return static_cast<std::uint8_t>(std::min<std::uint32_t>(val, a));
  };
  *out_r = apply_row(m.rr, m.rg, m.rb);
  *out_g = apply_row(m.gr, m.gg, m.gb);
  *out_b = apply_row(m.br, m.bg, m.bb);
}

// TEM-0284: the icon size steps of the TEM-0033 table (12, 19, 26, ... 61).
// The step down of a band never leaves the table and never goes below the
// smallest step (the index 0).
std::uint32_t icon_band_px_stepped_down(std::uint32_t band_px, std::uint32_t steps) {
  if (band_px < kIconBandBasePx) return band_px;
  const std::uint32_t index = (band_px - kIconBandBasePx) / kIconBandStepPx;
  const std::uint32_t stepped = (index > steps) ? (index - steps) : 0u;
  return stepped * kIconBandStepPx + kIconBandBasePx;
}

// The number of steps that are available for a band (down to the index 0).
std::uint32_t icon_band_max_steps(std::uint32_t band_px) {
  if (band_px < kIconBandBasePx) return 0u;
  return (band_px - kIconBandBasePx) / kIconBandStepPx;
}

// The layout of ONE attempt: the orientation, the bands and the icons of that
// attempt.  The forced portrait switch and the icon step-down are applied
// through the parameters of this function, never through the policy.
Result<MacLayoutState> compute_layout_core_stepped(
    std::uint32_t window_width_pt, std::uint32_t window_height_pt,
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count,
    Generation generation, bool force_portrait,
    std::uint32_t system_step_down, std::uint32_t file_step_down) {
  if (generation == 0) {
    return {status(Status::InvalidArgument, "layout generation must be positive"), std::nullopt};
  }
  if (surface_policy.retina_scale == 0) {
    return {status(Status::InvalidArgument, "retina scale must be positive"), std::nullopt};
  }
  if (surface_width_px == 0 || surface_height_px == 0 ||
      !fits_u32_and_i32(surface_width_px) || !fits_u32_and_i32(surface_height_px)) {
    return {status(Status::InvalidArgument, "surface dimensions must be positive int32"), std::nullopt};
  }
  if (vm_width == 0 || vm_height == 0 ||
      !fits_u32_and_i32(vm_width) || !fits_u32_and_i32(vm_height)) {
    return {status(Status::InvalidArgument, "VM dimensions must be positive int32"), std::nullopt};
  }

  const Status policy_ok = validate_layout_policy(policy);
  if (!policy_ok.ok()) {
    return {policy_ok, std::nullopt};
  }

  // §8.2 safe rect validation.
  if (surface_policy.safe_inset_left < 0 || surface_policy.safe_inset_top < 0 ||
      surface_policy.safe_inset_right < 0 || surface_policy.safe_inset_bottom < 0) {
    return {status(Status::InvalidArgument, "safe rect is outside surface"), std::nullopt};
  }
  const I64 safe_w64 = static_cast<I64>(surface_width_px) -
                       static_cast<I64>(surface_policy.safe_inset_left) -
                       static_cast<I64>(surface_policy.safe_inset_right);
  const I64 safe_h64 = static_cast<I64>(surface_height_px) -
                       static_cast<I64>(surface_policy.safe_inset_top) -
                       static_cast<I64>(surface_policy.safe_inset_bottom);
  if (safe_w64 <= 0 || safe_h64 <= 0) {
    return {status(Status::InvalidArgument, "safe rect is empty"), std::nullopt};
  }
  if (!fits_i32(safe_w64) || !fits_i32(safe_h64) ||
      static_cast<I64>(surface_policy.safe_inset_left) + safe_w64 > static_cast<I64>(surface_width_px) ||
      static_cast<I64>(surface_policy.safe_inset_top) + safe_h64 > static_cast<I64>(surface_height_px)) {
    return {status(Status::InvalidArgument, "safe rect is outside surface"), std::nullopt};
  }
  const Rect safe_rect{
      surface_policy.safe_inset_left,
      surface_policy.safe_inset_top,
      static_cast<std::int32_t>(safe_w64),
      static_cast<std::int32_t>(safe_h64)};

  // §5.2 / §8.3 orientation determination.
  bool is_landscape = false;
  Orientation orientation = Orientation::Portrait;
  switch (surface_policy.orientation_lock) {
    case MacOrientationLock::Auto:
      is_landscape = (safe_rect.width > safe_rect.height);
      orientation = is_landscape ? Orientation::LandscapeLeft : Orientation::Portrait;
      break;
    case MacOrientationLock::Landscape:
      is_landscape = true;
      orientation = Orientation::LandscapeLeft;
      break;
    case MacOrientationLock::Portrait:
      is_landscape = false;
      orientation = Orientation::Portrait;
      break;
    case MacOrientationLock::PortraitInverted:
      if (surface_policy.profile_rejects_portrait_inverted) {
        return {status(Status::UnsupportedOrientation, "profile rejects portrait-inverted"),
                std::nullopt};
      }
      is_landscape = false;
      orientation = Orientation::PortraitInverted;
      break;
  }
  // TEM-0284: the forced portrait switch.  It applies to this layout
  // computation only (the policy and the ini are never rewritten).
  bool forced_portrait = false;
  if (force_portrait && is_landscape) {
    is_landscape = false;
    orientation = Orientation::Portrait;
    forced_portrait = true;
  }

  // §5.3 band assignment (Android/TEM-0130 parity):
  //   Landscape: Left = Media (file), Right = System.
  //   Portrait:  Top  = System,       Bottom = Media (file).
  // TEM-0256: when maximized, no icons and no progress bar are drawn.
  const std::uint32_t om = policy.top_margin;
  const std::uint32_t bm = policy.bottom_margin;
  const bool maximized = surface_policy.maximized;
  const std::uint32_t pb = maximized ? 0u : kProgressThicknessEmu;
  std::uint32_t bt = 0, bb = 0, bl = 0, br = 0;
  if (!maximized) {
    if (is_landscape) {
      bl = policy.horizontal_media_icon;
      br = policy.horizontal_system_icon;
    } else {
      // TEM-0284: the effective band of the portrait layout is the configured
      // band stepped down for this computation only.
      bt = icon_band_px_stepped_down(policy.vertical_system_icon, system_step_down);
      bb = icon_band_px_stepped_down(policy.vertical_media_icon, file_step_down);
    }
  }

  // §5.4 drawing region (emu rect).
  const U64 scr_w = static_cast<U64>(safe_rect.width);
  const I64 scr_h64 = static_cast<I64>(safe_rect.height) - static_cast<I64>(om) - static_cast<I64>(bm);
  if (scr_h64 <= 0) {
    return {status(Status::InvalidArgument, "surface height is fully consumed by margins"),
            std::nullopt};
  }
  const U64 scr_h = static_cast<U64>(scr_h64);
  const U64 emu_w = static_cast<U64>(vm_width) + bl + br;
  const U64 emu_h = static_cast<U64>(vm_height) + bt + bb + pb;
  if (emu_w == 0 || emu_h == 0 || !fits_u32_and_i32(emu_w) || !fits_u32_and_i32(emu_h)) {
    return {status(Status::InvalidArgument, "emu dimensions overflow int32"), std::nullopt};
  }

  // §5.5 exact rational screenRate = min(scrW / emuW, scrH / emuH).
  U64 lhs = 0, rhs = 0;
  if (!mul_u64(scr_w, emu_h, &lhs) || !mul_u64(scr_h, emu_w, &rhs)) {
    return {status(Status::InvalidArgument, "rate comparison overflow"), std::nullopt};
  }
  U64 rate_num = 0, rate_den = 1;
  if (lhs < rhs) {
    rate_num = scr_w;
    rate_den = emu_w;
  } else {
    rate_num = scr_h;
    rate_den = emu_h;
  }
  const U64 g = gcd_u64(rate_num, rate_den);
  rate_num /= g;
  rate_den /= g;
  if (rate_num == 0 || rate_den == 0 ||
      rate_num > std::numeric_limits<std::uint32_t>::max() ||
      rate_den > std::numeric_limits<std::uint32_t>::max()) {
    return {status(Status::InvalidArgument, "screen rate is not representable"), std::nullopt};
  }

  // §5.6 real dimensions & §9.4 viewport (NOT legacy formula).
  U64 real_w = 0, real_h = 0;
  if (!mul_div_u64(emu_w, rate_num, rate_den, &real_w) ||
      !mul_div_u64(emu_h, rate_num, rate_den, &real_h)) {
    return {status(Status::InvalidArgument, "real screen size overflow"), std::nullopt};
  }
  if (real_w == 0 || real_h == 0 || !fits_u32_and_i32(real_w) || !fits_u32_and_i32(real_h)) {
    return {status(Status::InvalidArgument, "real screen size is invalid"), std::nullopt};
  }
  if (real_w > scr_w || real_h > scr_h) {
    return {status(Status::InvalidArgument, "viewport exceeds available surface"), std::nullopt};
  }

  const I64 vp_local_x = static_cast<I64>((scr_w - real_w) / 2u);
  // TEM-0147: portrait is top-anchored at screen_top_margin (android_main.cpp
  // calculateScreenInfo: bottomOffset = height - topOffsetSystem - realScreenHeight).
  // Landscape (and TEM-0256 maximized) keeps vertical centering within the margins.
  const I64 vp_local_y = (is_landscape || maximized)
                             ? static_cast<I64>(om) + static_cast<I64>((scr_h - real_h) / 2u)
                             : static_cast<I64>(om);
  if (vp_local_x < 0 || vp_local_y < 0 ||
      vp_local_x + static_cast<I64>(real_w) > static_cast<I64>(safe_rect.width) ||
      vp_local_y + static_cast<I64>(real_h) > static_cast<I64>(safe_rect.height)) {
    return {status(Status::InvalidArgument, "viewport is outside safe rect"), std::nullopt};
  }

  const I64 vp_x = static_cast<I64>(safe_rect.x) + vp_local_x;
  const I64 vp_y = static_cast<I64>(safe_rect.y) + vp_local_y;
  if (!fits_i32(vp_x) || !fits_i32(vp_y) ||
      vp_x < 0 || vp_y < 0 ||
      vp_x + static_cast<I64>(real_w) > static_cast<I64>(surface_width_px) ||
      vp_y + static_cast<I64>(real_h) > static_cast<I64>(surface_height_px)) {
    return {status(Status::InvalidArgument, "viewport is outside surface"), std::nullopt};
  }

  const Rect viewport_rect{
      static_cast<std::int32_t>(vp_x),
      static_cast<std::int32_t>(vp_y),
      static_cast<std::int32_t>(real_w),
      static_cast<std::int32_t>(real_h)};

  // §7 progress bar & VM screen quad inside viewport.
  // Progress bar is ALWAYS at the bottom edge of the composite with width == vm_screen_rect.width,
  // except in TEM-0256 maximized mode where no progress bar is drawn.
  const U64 lower_denom = emu_h + 2u * (static_cast<U64>(bb) + pb);
  U64 pb_h = 0;
  if (!maximized) {
    if (!mul_div_u64(pb, real_h, lower_denom, &pb_h)) {
      return {status(Status::InvalidArgument, "progress bar height overflow"), std::nullopt};
    }
    if (pb_h == 0 && real_h > 0) pb_h = 1u;
  }

  U64 vm_x0 = 0, vm_x1 = real_w;
  U64 vm_y0 = 0, vm_y1 = real_h;
  if (!maximized) {
    if (is_landscape) {
      const U64 left_denom = emu_w + 2u * static_cast<U64>(bl);
      const U64 right_denom = emu_w + 2u * static_cast<U64>(br);
      if (!mul_div_u64(bl, real_w, left_denom, &vm_x0) ||
          !mul_div_u64(emu_w + br, real_w, right_denom, &vm_x1)) {
        return {status(Status::InvalidArgument, "VM horizontal quad overflow"), std::nullopt};
      }
      vm_y0 = 0u;
      vm_y1 = (real_h > pb_h) ? (real_h - pb_h) : 0u;
    } else {
      const U64 top_sys_denom = emu_h + 2u * static_cast<U64>(bt);
      U64 bottom_reserve = 0;
      if (!mul_div_u64(static_cast<U64>(bt), real_h, top_sys_denom, &vm_y0) ||
          !mul_div_u64(static_cast<U64>(bb) + pb, real_h, lower_denom, &bottom_reserve)) {
        return {status(Status::InvalidArgument, "VM vertical quad overflow"), std::nullopt};
      }
      vm_y1 = (real_h > bottom_reserve) ? (real_h - bottom_reserve) : 0u;
    }
  }
  if (vm_x1 <= vm_x0 || vm_y1 <= vm_y0) {
    return {status(Status::InvalidArgument, "VM screen quad is empty"), std::nullopt};
  }

  const Rect vm_screen_rect{
      static_cast<std::int32_t>(vp_x + static_cast<I64>(vm_x0)),
      static_cast<std::int32_t>(vp_y + static_cast<I64>(vm_y0)),
      static_cast<std::int32_t>(vm_x1 - vm_x0),
      static_cast<std::int32_t>(vm_y1 - vm_y0)};
  const Rect progress_bar_rect =
      maximized ? Rect{0, 0, 0, 0}
                : Rect{vm_screen_rect.x,
                       static_cast<std::int32_t>(vp_y + static_cast<I64>(real_h) -
                                                 static_cast<I64>(pb_h)),
                       vm_screen_rect.width,
                       static_cast<std::int32_t>(pb_h)};

  // §6.2 & §6.3 icon band geometry & placements.
  MacIconBandMetrics file_band{};
  MacIconBandMetrics system_band{};
  std::vector<MacIconPlacement> icons;
  // TEM-0284: the fit results of this attempt.
  bool landscape_column_overflow = false;
  bool portrait_row_overflow_system = false;
  bool portrait_row_overflow_file = false;
  if (!maximized) {
    icons.reserve(static_cast<std::size_t>(file_icon_count) + system_icon_count);
  }

  if (maximized) {
    // No media icons and no system icons in maximized mode.
  } else if (is_landscape) {
    // Left = file (media) icons, Right = system icons; stacked top-to-bottom.
    bool column_overflow = false;
    const auto compute_hband = [&](MacIconBandKind kind, MacIconBandSide side,
                                   std::uint32_t band, std::uint32_t count,
                                   MacIconBandMetrics* out_band) -> Status {
      const U64 denom = (emu_w + 2u * static_cast<U64>(band)) * 100u;
      U64 size_u = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(band) * 95u, real_w, denom, &size_u) ||
          !mul_div_u64(static_cast<U64>(band) * 115u, real_h, denom, &pitch_u) ||
          !fits_u32_and_i32(size_u) || !fits_u32_and_i32(pitch_u)) {
        return status(Status::InvalidArgument, "landscape icon band arithmetic overflow");
      }
      out_band->kind = kind;
      out_band->side = side;
      out_band->band_px = band;
      out_band->icon_size_px = static_cast<std::int32_t>(size_u);
      out_band->icon_pitch_px = static_cast<std::int32_t>(pitch_u);
      out_band->icon_count = count;
      // TEM-0284: the vertical extent the column needs: the icon sizes plus
      // the margins between them (pitch * (count - 1) + size).  It is
      // compared with the height of the emulator screen (real_h).
      U64 required_u = 0;
      if (count > 0) {
        required_u = pitch_u * static_cast<U64>(count - 1u) + size_u;
      }
      if (!fits_u32_and_i32(required_u)) {
        return status(Status::InvalidArgument, "landscape icon column extent overflow");
      }
      out_band->required_extent_px = static_cast<std::uint32_t>(required_u);
      if (count > 0 && required_u > static_cast<U64>(real_h)) {
        column_overflow = true;
      }
      if (band == 0 || count == 0) return Status{};
      for (std::uint32_t i = 0; i < count; ++i) {
        const I64 ix = (side == MacIconBandSide::Left)
                           ? vp_x
                           : (vp_x + static_cast<I64>(real_w) - static_cast<I64>(size_u));
        const I64 iy = vp_y + static_cast<I64>(pitch_u) * static_cast<I64>(i);
        if (!fits_i32(ix) || !fits_i32(iy)) {
          return status(Status::InvalidArgument, "icon coordinate overflow");
        }
        const Rect rect{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                        static_cast<std::int32_t>(size_u), static_cast<std::int32_t>(size_u)};
        const Rect clipped = intersect_rect(rect, viewport_rect);
        MacIconPlacement p;
        p.index = i;
        p.kind = kind;
        p.side = side;
        p.id = make_icon_id(kind, i);
        p.rect = rect;
        p.clipped_rect = clipped;
        p.visible_in_viewport = (clipped.width > 0 && clipped.height > 0);
        icons.push_back(std::move(p));
      }
      return Status{};
    };
    const Status left_ok = compute_hband(MacIconBandKind::File, MacIconBandSide::Left,
                                         bl, file_icon_count, &file_band);
    if (!left_ok.ok()) return {left_ok, std::nullopt};
    const Status right_ok = compute_hband(MacIconBandKind::System, MacIconBandSide::Right,
                                          br, system_icon_count, &system_band);
    if (!right_ok.ok()) return {right_ok, std::nullopt};
    landscape_column_overflow = column_overflow;
  } else {
    // Portrait: Top = system icons (right-to-left), Bottom = file/media icons (left-to-right above progress bar).
    {
      const U64 top_sys_denom = emu_h + 2u * static_cast<U64>(bt);
      const U64 size_denom = top_sys_denom * 100u;
      U64 size_u = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(bt) * 90u, real_h, size_denom, &size_u) ||
          !mul_div_u64(static_cast<U64>(bt), real_w, top_sys_denom, &pitch_u) ||
          !fits_u32_and_i32(size_u) || !fits_u32_and_i32(pitch_u)) {
        return {status(Status::InvalidArgument, "portrait top icon band arithmetic overflow"),
                std::nullopt};
      }
      system_band = {MacIconBandKind::System, MacIconBandSide::Top, bt,
                     static_cast<std::int32_t>(size_u), static_cast<std::int32_t>(pitch_u)};
      system_band.icon_count = system_icon_count;
      system_band.step_down = system_step_down;
      // TEM-0284: the horizontal extent the row needs: the icons are placed
      // from the right edge to the left, so the row needs pitch * count.  It
      // is compared with the width of the emulator screen (real_w).
      U64 required_u = 0;
      if (system_icon_count > 0) {
        required_u = pitch_u * static_cast<U64>(system_icon_count);
      }
      if (!fits_u32_and_i32(required_u)) {
        return {status(Status::InvalidArgument, "portrait top icon row extent overflow"),
                std::nullopt};
      }
      system_band.required_extent_px = static_cast<std::uint32_t>(required_u);
      if (system_icon_count > 0 && required_u > static_cast<U64>(real_w)) {
        portrait_row_overflow_system = true;
      }
      if (bt > 0) {
        const I64 iy = vp_y;
        for (std::uint32_t i = 0; i < system_icon_count; ++i) {
          const I64 ix = vp_x + static_cast<I64>(real_w) -
                         static_cast<I64>(pitch_u) * static_cast<I64>(i + 1u);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return {status(Status::InvalidArgument, "portrait top icon coordinate overflow"),
                    std::nullopt};
          }
          const Rect rect{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                          static_cast<std::int32_t>(size_u), static_cast<std::int32_t>(size_u)};
          const Rect clipped = intersect_rect(rect, viewport_rect);
          icons.push_back(MacIconPlacement{
              i, MacIconBandKind::System, MacIconBandSide::Top,
              make_icon_id(MacIconBandKind::System, i), rect, clipped,
              clipped.width > 0 && clipped.height > 0});
        }
      }
    }
    {
      const U64 size_denom = lower_denom * 100u;
      U64 size_u = 0, pitch_u = 0;
      if (!mul_div_u64(static_cast<U64>(bb) * 90u, real_h, size_denom, &size_u) ||
          !mul_div_u64(static_cast<U64>(bb), real_w, lower_denom, &pitch_u) ||
          !fits_u32_and_i32(size_u) || !fits_u32_and_i32(pitch_u)) {
        return {status(Status::InvalidArgument, "portrait bottom icon band arithmetic overflow"),
                std::nullopt};
      }
      file_band = {MacIconBandKind::File, MacIconBandSide::Bottom, bb,
                   static_cast<std::int32_t>(size_u), static_cast<std::int32_t>(pitch_u)};
      file_band.icon_count = file_icon_count;
      file_band.step_down = file_step_down;
      // TEM-0284: the horizontal extent the row needs: the icons are placed
      // from the left edge to the right, so the row needs pitch * (count - 1)
      // + size.  It is compared with the width of the emulator screen
      // (real_w).
      U64 required_u = 0;
      if (file_icon_count > 0) {
        required_u = pitch_u * static_cast<U64>(file_icon_count - 1u) + size_u;
      }
      if (!fits_u32_and_i32(required_u)) {
        return {status(Status::InvalidArgument, "portrait bottom icon row extent overflow"),
                std::nullopt};
      }
      file_band.required_extent_px = static_cast<std::uint32_t>(required_u);
      if (file_icon_count > 0 && required_u > static_cast<U64>(real_w)) {
        portrait_row_overflow_file = true;
      }
      if (bb > 0) {
        const I64 iy = vp_y + static_cast<I64>(real_h) - static_cast<I64>(pb_h) -
                       static_cast<I64>(size_u);
        for (std::uint32_t i = 0; i < file_icon_count; ++i) {
          const I64 ix = vp_x + static_cast<I64>(pitch_u) * static_cast<I64>(i);
          if (!fits_i32(ix) || !fits_i32(iy)) {
            return {status(Status::InvalidArgument, "portrait bottom icon coordinate overflow"),
                    std::nullopt};
          }
          const Rect rect{static_cast<std::int32_t>(ix), static_cast<std::int32_t>(iy),
                          static_cast<std::int32_t>(size_u), static_cast<std::int32_t>(size_u)};
          const Rect clipped = intersect_rect(rect, viewport_rect);
          icons.push_back(MacIconPlacement{
              i, MacIconBandKind::File, MacIconBandSide::Bottom,
              make_icon_id(MacIconBandKind::File, i), rect, clipped,
              clipped.width > 0 && clipped.height > 0});
        }
      }
    }
  }

  // Assemble unified LayoutSnapshot (§8.4: single snapshot for draw & hit-test).
  MacLayoutState state;
  state.generation = generation;
  state.window_width_pt = window_width_pt;
  state.window_height_pt = window_height_pt;
  state.retina_scale = surface_policy.retina_scale;
  state.surface_width_px = surface_width_px;
  state.surface_height_px = surface_height_px;
  state.safe_rect_px = safe_rect;
  state.vm_width = vm_width;
  state.vm_height = vm_height;
  state.is_landscape = is_landscape;
  state.orientation = orientation;
  state.top_offset_system = om;
  state.bottom_offset_system = bm;
  state.top_offset_icon = bt;
  state.bottom_offset_icon = bb;
  state.left_offset_icon = bl;
  state.right_offset_icon = br;
  state.top_offset_progress = pb;
  state.scr_width = static_cast<std::uint32_t>(scr_w);
  state.scr_height = static_cast<std::uint32_t>(scr_h);
  state.emu_width = static_cast<std::uint32_t>(emu_w);
  state.emu_height = static_cast<std::uint32_t>(emu_h);
  state.screen_rate = Rational{static_cast<std::uint32_t>(rate_num),
                               static_cast<std::uint32_t>(rate_den)};
  state.real_screen_width = static_cast<std::uint32_t>(real_w);
  state.real_screen_height = static_cast<std::uint32_t>(real_h);
  state.viewport_rect = viewport_rect;
  state.vm_screen_rect = vm_screen_rect;
  state.progress_bar_rect = progress_bar_rect;
  state.file_band = file_band;
  state.system_band = system_band;
  state.icons = std::move(icons);
  // TEM-0284: the fit results of this attempt are part of the result, so the
  // effective step of the layout is observable.
  state.forced_portrait = forced_portrait;
  state.landscape_column_overflow = landscape_column_overflow;
  state.portrait_row_overflow_system = portrait_row_overflow_system;
  state.portrait_row_overflow_file = portrait_row_overflow_file;
  state.portrait_row_overflow = portrait_row_overflow_system || portrait_row_overflow_file;
  state.policy = policy;
  if (state.policy.digest.empty()) {
    state.policy.digest = layout_policy_digest(state.policy);
  }

  LayoutSnapshot& snap = state.snapshot;
  snap.generation = generation;
  snap.surface.width_px = surface_width_px;
  snap.surface.height_px = surface_height_px;
  snap.surface.logical_scale = Rational{surface_policy.retina_scale, 1u};
  snap.surface.safe_rect_px = safe_rect;
  snap.surface.orientation = orientation;
  snap.surface.generation = generation;
  snap.board_to_surface.xx = static_cast<I64>(rate_num);
  snap.board_to_surface.yy = static_cast<I64>(rate_num);
  snap.board_to_surface.tx = viewport_rect.x;
  snap.board_to_surface.ty = viewport_rect.y;
  snap.board_to_surface.denominator = static_cast<std::uint32_t>(rate_den);

  // z-order (§5.8): z=1 VM screen, z=2 progress bar, z=3 file icons, z=4 system icons.
  {
    Placement vm_p;
    vm_p.id = "vm.screen";
    vm_p.asset_key = "vm.framebuffer";
    vm_p.source = Rect{0, 0, static_cast<std::int32_t>(vm_width),
                       static_cast<std::int32_t>(vm_height)};
    vm_p.destination = vm_screen_rect;
    vm_p.z = 1;
    vm_p.pivot_x = policy.pivot_x;
    vm_p.pivot_y = policy.pivot_y;
    vm_p.enabled = false;
    snap.placements.push_back(std::move(vm_p));
  }
  if (!maximized) {
    Placement pb_p;
    pb_p.id = "progress.bar";
    pb_p.source = Rect{0, 0, 100, 1};
    pb_p.destination = progress_bar_rect;
    pb_p.z = 2;
    pb_p.pivot_x = policy.pivot_x;
    pb_p.pivot_y = policy.pivot_y;
    pb_p.enabled = false;
    snap.placements.push_back(std::move(pb_p));
  }
  for (const MacIconPlacement& icon : state.icons) {
    Placement p;
    p.id = icon.id;
    p.asset_key = icon.id;
    p.source = Rect{0, 0, icon.rect.width, icon.rect.height};
    p.destination = icon.clipped_rect;
    p.z = (icon.kind == MacIconBandKind::File) ? 3 : 4;
    p.pivot_x = policy.pivot_x;
    p.pivot_y = policy.pivot_y;
    p.command = CommandKey{icon.id};
    // §6.4: icons outside viewport must NOT be hittable.
    p.enabled = icon.visible_in_viewport;
    snap.placements.push_back(std::move(p));
  }
  std::stable_sort(snap.placements.begin(), snap.placements.end(),
                   [](const Placement& a, const Placement& b) { return a.z < b.z; });

  return {Status{}, std::move(state)};
}

// TEM-0284: the layout of one computation.
//
//  1. the landscape layout is computed; when a vertical icon column (the
//     system column or the media column) needs more vertical space than the
//     emulator screen has, the computation is redone in the portrait layout
//     (the forced portrait switch of the boss's specification);
//  2. in the portrait layout a horizontal icon row (the top system row or the
//     bottom media row) that needs more width than the emulator screen has
//     is stepped DOWN on the icon size table of the TEM-0033 specification
//     (12, 19, 26, ... 61 px), one step at a time, until it fits.
//
// Neither the forced switch nor the step-down rewrites the policy of the
// caller: the configured bands stay in the result (state.policy) and the
// effective bands are visible in state.system_band / state.file_band.
Result<MacLayoutState> compute_layout_core(
    std::uint32_t window_width_pt, std::uint32_t window_height_pt,
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count,
    Generation generation) {
  const auto attempt = [&](bool force_portrait, std::uint32_t system_step_down,
                           std::uint32_t file_step_down) {
    return compute_layout_core_stepped(
        window_width_pt, window_height_pt, surface_width_px, surface_height_px,
        vm_width, vm_height, policy, surface_policy, file_icon_count,
        system_icon_count, generation, force_portrait, system_step_down,
        file_step_down);
  };

  auto current = attempt(false, 0u, 0u);
  if (!current.status.ok() || !current.value.has_value()) return current;

  // (1) the forced portrait switch.
  bool forced_portrait = false;
  if (current.value->is_landscape && current.value->landscape_column_overflow) {
    forced_portrait = true;
    current = attempt(true, 0u, 0u);
    if (!current.status.ok() || !current.value.has_value()) return current;
  }

  // (2) the step-down of the portrait rows.
  const std::uint32_t max_system_steps = icon_band_max_steps(policy.vertical_system_icon);
  const std::uint32_t max_file_steps = icon_band_max_steps(policy.vertical_media_icon);
  std::uint32_t system_step_down = 0u;
  std::uint32_t file_step_down = 0u;
  bool minimum_reached = false;
  while (!current.value->is_landscape &&
         (current.value->portrait_row_overflow_system ||
          current.value->portrait_row_overflow_file)) {
    bool stepped = false;
    if (current.value->portrait_row_overflow_system && system_step_down < max_system_steps) {
      ++system_step_down;
      stepped = true;
    } else if (current.value->portrait_row_overflow_file && file_step_down < max_file_steps) {
      ++file_step_down;
      stepped = true;
    }
    if (!stepped) {
      // Even the smallest step of the table does not fit.  Nothing is
      // invented here: the situation is reported in the result and in the
      // report of the ticket.
      minimum_reached = true;
      break;
    }
    current = attempt(forced_portrait, system_step_down, file_step_down);
    if (!current.status.ok() || !current.value.has_value()) return current;
  }

  current.value->forced_portrait = forced_portrait;
  current.value->icon_step_down_minimum_reached = minimum_reached;
  if (forced_portrait) {
    // The reason of the forced switch stays observable.
    current.value->landscape_column_overflow = true;
  }
  return current;
}

} // namespace

// ---------------------------------------------------------------------------
// Table validation & LayoutPolicy (§3, §4)
// ---------------------------------------------------------------------------

bool is_valid_margin_px(std::uint32_t px) {
  return px <= kMarginIndexMax * kMarginStepPx && (px % kMarginStepPx) == 0;
}

bool is_valid_icon_band_px(std::uint32_t px) {
  if (px < kIconBandBasePx) return false;
  const std::uint32_t offset = px - kIconBandBasePx;
  return (offset % kIconBandStepPx) == 0 && (offset / kIconBandStepPx) <= kIconSizeIndexMax;
}

Result<std::uint32_t> margin_px_from_index(std::uint32_t index) {
  if (index > kMarginIndexMax) {
    return {status(Status::InvalidArgument, "margin index out of range (0..9)"), std::nullopt};
  }
  return {Status{}, index * kMarginStepPx};
}

Result<std::uint32_t> icon_band_px_from_index(std::uint32_t index) {
  if (index > kIconSizeIndexMax) {
    return {status(Status::InvalidArgument, "icon size index out of range (0..7)"), std::nullopt};
  }
  return {Status{}, index * kIconBandStepPx + kIconBandBasePx};
}

std::string layout_policy_digest_text(const LayoutPolicy& policy, const std::string& profile) {
  std::ostringstream out;
  out << "layout-policy/v1\n"
      << "profile=" << profile << "\n"
      << "top_margin=" << policy.top_margin << "\n"
      << "bottom_margin=" << policy.bottom_margin << "\n"
      << "vertical_system_icon=" << policy.vertical_system_icon << "\n"
      << "horizontal_system_icon=" << policy.horizontal_system_icon << "\n"
      << "vertical_media_icon=" << policy.vertical_media_icon << "\n"
      << "horizontal_media_icon=" << policy.horizontal_media_icon << "\n"
      << "seekbar=0,-5,0,5\n"
      << "pivot=" << policy.pivot_x << "," << policy.pivot_y << "\n";
  return out.str();
}

std::string layout_policy_digest(const LayoutPolicy& policy, const std::string& profile) {
  return sha256_hex(layout_policy_digest_text(policy, profile));
}

LayoutPolicy make_default_layout_policy() {
  LayoutPolicy policy{};
  policy.top_margin = kDefaultTopMarginPx;
  policy.bottom_margin = kDefaultBottomMarginPx;
  policy.vertical_system_icon = kDefaultIconBandPx;
  policy.horizontal_system_icon = kDefaultIconBandPx;
  policy.vertical_media_icon = kDefaultIconBandPx;
  policy.horizontal_media_icon = kDefaultIconBandPx;
  policy.seekbar = Rect{0, -5, 0, static_cast<std::int32_t>(kProgressThicknessEmu)};
  policy.pivot_x = 0;
  policy.pivot_y = 0;
  policy.digest = layout_policy_digest(policy, kDefaultLayoutProfile);
  return policy;
}

Result<LayoutPolicy> make_layout_policy_from_indices(
    std::uint32_t top_margin_index, std::uint32_t bottom_margin_index,
    std::uint32_t h_system_icon_index, std::uint32_t h_file_icon_index,
    std::uint32_t v_system_icon_index, std::uint32_t v_file_icon_index,
    const std::string& profile) {
  const auto om = margin_px_from_index(top_margin_index);
  if (!om.status.ok()) return {om.status, std::nullopt};
  const auto bm = margin_px_from_index(bottom_margin_index);
  if (!bm.status.ok()) return {bm.status, std::nullopt};
  const auto hs = icon_band_px_from_index(h_system_icon_index);
  if (!hs.status.ok()) return {hs.status, std::nullopt};
  const auto hf = icon_band_px_from_index(h_file_icon_index);
  if (!hf.status.ok()) return {hf.status, std::nullopt};
  const auto vs = icon_band_px_from_index(v_system_icon_index);
  if (!vs.status.ok()) return {vs.status, std::nullopt};
  const auto vf = icon_band_px_from_index(v_file_icon_index);
  if (!vf.status.ok()) return {vf.status, std::nullopt};

  LayoutPolicy policy{};
  policy.top_margin = *om.value;
  policy.bottom_margin = *bm.value;
  policy.horizontal_system_icon = *hs.value;
  policy.horizontal_media_icon = *hf.value;
  policy.vertical_system_icon = *vs.value;
  policy.vertical_media_icon = *vf.value;
  policy.seekbar = Rect{0, -5, 0, static_cast<std::int32_t>(kProgressThicknessEmu)};
  policy.pivot_x = 0;
  policy.pivot_y = 0;
  policy.digest = layout_policy_digest(policy, profile);
  return {Status{}, std::move(policy)};
}

Result<LayoutPolicy> make_layout_policy_from_menu_config(const MacMenuConfig& config,
                                                         const std::string& profile) {
  if (config.screen_top_margin < 0 || config.screen_bottom_margin < 0 ||
      config.screen_horizontal_system_iconsize < 0 ||
      config.screen_horizontal_file_iconsize < 0 ||
      config.screen_vertical_system_iconsize < 0 ||
      config.screen_vertical_file_iconsize < 0) {
    return {status(Status::InvalidArgument, "menu layout configuration has negative value"),
            std::nullopt};
  }
  const auto om = static_cast<std::uint32_t>(config.screen_top_margin);
  const auto bm = static_cast<std::uint32_t>(config.screen_bottom_margin);
  if (!is_valid_margin_px(om) || !is_valid_margin_px(bm)) {
    return {status(Status::InvalidArgument, "menu margin value is not on the TEM-0033 table"),
            std::nullopt};
  }
  return make_layout_policy_from_indices(
      om / kMarginStepPx, bm / kMarginStepPx,
      static_cast<std::uint32_t>(config.screen_horizontal_system_iconsize),
      static_cast<std::uint32_t>(config.screen_horizontal_file_iconsize),
      static_cast<std::uint32_t>(config.screen_vertical_system_iconsize),
      static_cast<std::uint32_t>(config.screen_vertical_file_iconsize),
      profile);
}

Status validate_layout_policy(const LayoutPolicy& policy, const std::string& profile) {
  if (!is_valid_margin_px(policy.top_margin)) {
    return status(Status::InvalidArgument, "top_margin is not on the TEM-0033 table (0..270 step 30)");
  }
  if (!is_valid_margin_px(policy.bottom_margin)) {
    return status(Status::InvalidArgument, "bottom_margin is not on the TEM-0033 table (0..270 step 30)");
  }
  if (!is_valid_icon_band_px(policy.vertical_system_icon) ||
      !is_valid_icon_band_px(policy.horizontal_system_icon) ||
      !is_valid_icon_band_px(policy.vertical_media_icon) ||
      !is_valid_icon_band_px(policy.horizontal_media_icon)) {
    return status(Status::InvalidArgument, "icon band width is not on the TEM-0033 table (12..61 step 7)");
  }
  if (policy.seekbar.x != 0 || policy.seekbar.width != 0 ||
      policy.seekbar.height != static_cast<std::int32_t>(kProgressThicknessEmu) ||
      (policy.seekbar.y != -5 && policy.seekbar.y != 0)) {
    return status(Status::InvalidArgument, "seekbar does not match TEM-0033 fixed definition");
  }
  if (policy.pivot_x != 0 || policy.pivot_y != 0) {
    return status(Status::InvalidArgument, "pivot must be (0, 0) per TEM-0033 §4.3");
  }
  if (!policy.digest.empty() && policy.digest != layout_policy_digest(policy, profile)) {
    return status(Status::InvalidArgument, "layout policy digest mismatch");
  }
  return Status{};
}

// ---------------------------------------------------------------------------
// Public layout entry points (§5 - §9)
// ---------------------------------------------------------------------------

Result<MacLayoutState> calculate_mac_layout_points(
    std::uint32_t window_width_pt, std::uint32_t window_height_pt,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count,
    Generation generation) {
  if (window_width_pt == 0 || window_height_pt == 0 || surface_policy.retina_scale == 0) {
    return {status(Status::InvalidArgument, "window points and retina scale must be positive"),
            std::nullopt};
  }
  U64 sw = 0, sh = 0;
  if (!mul_u64(window_width_pt, surface_policy.retina_scale, &sw) ||
      !mul_u64(window_height_pt, surface_policy.retina_scale, &sh) ||
      !fits_u32_and_i32(sw) || !fits_u32_and_i32(sh)) {
    return {status(Status::InvalidArgument, "surface dimensions overflow int32"), std::nullopt};
  }
  return compute_layout_core(
      window_width_pt, window_height_pt,
      static_cast<std::uint32_t>(sw), static_cast<std::uint32_t>(sh),
      vm_width, vm_height, policy, surface_policy,
      file_icon_count, system_icon_count, generation);
}

Result<MacLayoutState> calculate_mac_layout_px(
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count,
    Generation generation) {
  if (surface_policy.retina_scale == 0) {
    return {status(Status::InvalidArgument, "retina scale must be positive"), std::nullopt};
  }
  const std::uint32_t win_w_pt = surface_width_px / surface_policy.retina_scale;
  const std::uint32_t win_h_pt = surface_height_px / surface_policy.retina_scale;
  return compute_layout_core(
      win_w_pt, win_h_pt, surface_width_px, surface_height_px,
      vm_width, vm_height, policy, surface_policy,
      file_icon_count, system_icon_count, generation);
}

// ---------------------------------------------------------------------------
// Color-vision mode & filter negotiation (§8.5, M4 §8 / §18)
// ---------------------------------------------------------------------------

const char* to_string(MacColorVisionMode mode) {
  switch (mode) {
    case MacColorVisionMode::C: return "C";
    case MacColorVisionMode::P: return "P";
    case MacColorVisionMode::PA: return "PA";
    case MacColorVisionMode::D: return "D";
    case MacColorVisionMode::DA: return "DA";
  }
  return "C";
}

const char* color_vision_display_name(MacColorVisionMode mode) {
  switch (mode) {
    case MacColorVisionMode::C: return "Normal";
    case MacColorVisionMode::P: return "Protanopia";
    case MacColorVisionMode::PA: return "Protanomaly";
    case MacColorVisionMode::D: return "Deuteranopia";
    case MacColorVisionMode::DA: return "Deuteranomaly";
  }
  return "Normal";
}

const char* color_vision_display_name_ja(MacColorVisionMode mode) {
  switch (mode) {
    case MacColorVisionMode::C: return "正常色覚";
    case MacColorVisionMode::P: return "1型色覚";
    case MacColorVisionMode::PA: return "1型色覚";
    case MacColorVisionMode::D: return "2型色覚";
    case MacColorVisionMode::DA: return "2型色覚";
  }
  return "正常色覚";
}

Result<MacColorVisionMode> parse_color_vision_mode(const std::string& name) {
  const std::string lower = to_lower_ascii(name);
  if (lower.empty() || lower == "c" || lower == "normal" || lower == "none" || lower == "0") {
    return {Status{}, MacColorVisionMode::C};
  }
  if (lower == "p" || lower == "protanopia" || lower == "protanope" || lower == "1") {
    return {Status{}, MacColorVisionMode::P};
  }
  if (lower == "pa" || lower == "protanomaly" || lower == "2") {
    return {Status{}, MacColorVisionMode::PA};
  }
  if (lower == "d" || lower == "deuteranopia" || lower == "deuteranope" || lower == "3") {
    return {Status{}, MacColorVisionMode::D};
  }
  if (lower == "da" || lower == "deuteranomaly" || lower == "4") {
    return {Status{}, MacColorVisionMode::DA};
  }
  return {status(Status::InvalidArgument, "unknown color-vision mode"), std::nullopt};
}

MacColorVisionMode cycle_color_vision_mode(MacColorVisionMode mode) {
  return static_cast<MacColorVisionMode>((static_cast<std::int32_t>(mode) + 1) % 5);
}

PackedRgba8 apply_color_vision_packed(PackedRgba8 color, MacColorVisionMode mode) {
  if (mode == MacColorVisionMode::C) return color;
  const ColorMatrix1000 m = matrix_for_mode(mode);
  std::uint8_t r = 0, g = 0, b = 0;
  transform_rgb_premultiplied(color.red(), color.green(), color.blue(), color.alpha(),
                              m, &r, &g, &b);
  const std::uint32_t packed = (static_cast<std::uint32_t>(r) << 24) |
                               (static_cast<std::uint32_t>(g) << 16) |
                               (static_cast<std::uint32_t>(b) << 8) |
                               static_cast<std::uint32_t>(color.alpha());
  return PackedRgba8{packed};
}

Status apply_color_vision_rgba8(std::uint8_t* pixels, std::uint32_t width,
                                std::uint32_t height, std::uint32_t stride_bytes,
                                MacColorVisionMode mode) {
  if (pixels == nullptr || width == 0 || height == 0) {
    return status(Status::InvalidArgument, "color-vision target image is empty");
  }
  if (stride_bytes < width * 4u) {
    return status(Status::InvalidArgument, "color-vision image stride is shorter than one row");
  }
  if (mode == MacColorVisionMode::C) return Status{};
  const ColorMatrix1000 m = matrix_for_mode(mode);
  for (std::uint32_t y = 0; y < height; ++y) {
    std::uint8_t* row = pixels + static_cast<std::size_t>(y) * stride_bytes;
    for (std::uint32_t x = 0; x < width; ++x) {
      std::uint8_t* px = row + static_cast<std::size_t>(x) * 4u;
      std::uint8_t r = 0, g = 0, b = 0;
      transform_rgb_premultiplied(px[0], px[1], px[2], px[3], m, &r, &g, &b);
      px[0] = r;
      px[1] = g;
      px[2] = b;
    }
  }
  return Status{};
}

Sampling select_icon_sampling(std::uint32_t src_width, std::uint32_t src_height,
                              std::uint32_t dst_width, std::uint32_t dst_height,
                              const Capabilities& capabilities,
                              Sampling requested,
                              std::string* reason) {
  if (requested == Sampling::Nearest) {
    if (reason != nullptr) *reason = "nearest requested";
    return Sampling::Nearest;
  }
  if (src_width == 0 || src_height == 0 || dst_width == 0 || dst_height == 0) {
    if (reason != nullptr) *reason = "degenerate icon dimensions; using Nearest";
    return Sampling::Nearest;
  }
  if (!capabilities.bilinear) {
    if (reason != nullptr) *reason = "backend lacks bilinear capability; using Nearest";
    return Sampling::Nearest;
  }
  // §8.5: different scale per axis -> Nearest.
  const U64 cross_x = static_cast<U64>(dst_width) * static_cast<U64>(src_height);
  const U64 cross_y = static_cast<U64>(dst_height) * static_cast<U64>(src_width);
  if (cross_x != cross_y) {
    if (reason != nullptr) *reason = "axis scale mismatch; using Nearest per TEM-0033 §8.5";
    return Sampling::Nearest;
  }
  // §8.5 / M4 §18: magnification (or 1:1) -> Nearest; minification -> Bilinear allowed.
  if (dst_width >= src_width || dst_height >= src_height) {
    if (reason != nullptr) *reason = "icon magnification uses Nearest per TEM-0033 §8.5";
    return Sampling::Nearest;
  }
  if (reason != nullptr) *reason = "uniform icon minification with bilinear capability";
  return Sampling::Bilinear;
}

Result<FilterSelection> negotiate_mac_filters(const FilterSettings& requested,
                                              const Capabilities& capabilities) {
  const auto cv = parse_color_vision_mode(requested.color_vision);
  if (!cv.status.ok() || !cv.value.has_value()) {
    return {cv.status, std::nullopt};
  }

  FilterSelection selection;
  selection.requested = requested;
  selection.effective = requested;
  selection.effective.color_vision = to_string(*cv.value);

  // Sampling negotiation (M4 §8: environments without bilinear fall back to Nearest).
  if (requested.sampling == Sampling::Bilinear && !capabilities.bilinear) {
    selection.effective.sampling = Sampling::Nearest;
    selection.reasons.push_back(
        "backend lacks bilinear sampling capability; falling back to Nearest");
  }

  // Shader effect negotiation.
  const std::string lower_effect = to_lower_ascii(requested.effect);
  const bool effect_active = !lower_effect.empty() && lower_effect != "normal" &&
                             lower_effect != "none";
  if (effect_active && !capabilities.shader_effects) {
    selection.effective.effect = "normal";
    selection.reasons.push_back(
        "backend lacks shader_effects capability; falling back to normal effect");
  } else if (lower_effect.empty() || lower_effect == "none") {
    selection.effective.effect = "normal";
  }

  // Canonical digest for effective filter parameters.
  std::ostringstream digest_in;
  digest_in << "mac-filters/v1\n"
            << "effect=" << selection.effective.effect << "\n"
            << "color_vision=" << selection.effective.color_vision << "\n"
            << "sampling=" << (selection.effective.sampling == Sampling::Bilinear ? "bilinear" : "nearest") << "\n"
            << "ui_color_vision=" << (selection.effective.ui_color_vision ? "1" : "0") << "\n";
  selection.effective.parameters_digest = sha256_hex(digest_in.str());

  return {Status{}, std::move(selection)};
}

// ---------------------------------------------------------------------------
// Progress bar fill geometry (§3.3 / §7)
// ---------------------------------------------------------------------------

Rect compute_progress_fill_rect(const Rect& bar_rect, std::uint32_t progress_percent) {
  if (bar_rect.width <= 0 || bar_rect.height <= 0 || progress_percent == 0) {
    return Rect{bar_rect.x, bar_rect.y, 0, bar_rect.height > 0 ? bar_rect.height : 0};
  }
  // §3.3: progress >= 99 is treated as 100% full.
  const std::uint32_t clamped = progress_percent >= 99u ? 100u : progress_percent;
  const U64 fill_w = (static_cast<U64>(bar_rect.width) * clamped) / 100u;
  return Rect{bar_rect.x, bar_rect.y, static_cast<std::int32_t>(fill_w), bar_rect.height};
}

// ---------------------------------------------------------------------------
// MacLayoutController (§5.9 / §8.4)
// ---------------------------------------------------------------------------

Status MacLayoutController::publish(MacLayoutState state) {
  const bool size_or_orientation_changed =
      !current_ ||
      current_->surface_width_px != state.surface_width_px ||
      current_->surface_height_px != state.surface_height_px ||
      current_->orientation != state.orientation;
  current_ = std::make_shared<const MacLayoutState>(std::move(state));
  ++next_generation_;
  if (size_or_orientation_changed) ++resize_count_;
  return Status{};
}

Result<std::shared_ptr<const MacLayoutState>> MacLayoutController::update_px(
    std::uint32_t surface_width_px, std::uint32_t surface_height_px,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count) {
  auto computed = calculate_mac_layout_px(
      surface_width_px, surface_height_px, vm_width, vm_height,
      policy, surface_policy, file_icon_count, system_icon_count, next_generation_);
  if (!computed.status.ok() || !computed.value.has_value()) {
    ++rejected_updates_;
    // §5.9: retain previous valid snapshot on rejection.
    return {computed.status, current_ ? std::optional<std::shared_ptr<const MacLayoutState>>(current_)
                                      : std::nullopt};
  }
  const Status pub = publish(std::move(*computed.value));
  if (!pub.ok()) return {pub, std::nullopt};
  return {Status{}, current_};
}

Result<std::shared_ptr<const MacLayoutState>> MacLayoutController::update_points(
    std::uint32_t window_width_pt, std::uint32_t window_height_pt,
    std::uint32_t vm_width, std::uint32_t vm_height,
    const LayoutPolicy& policy, const MacSurfacePolicy& surface_policy,
    std::uint32_t file_icon_count, std::uint32_t system_icon_count) {
  auto computed = calculate_mac_layout_points(
      window_width_pt, window_height_pt, vm_width, vm_height,
      policy, surface_policy, file_icon_count, system_icon_count, next_generation_);
  if (!computed.status.ok() || !computed.value.has_value()) {
    ++rejected_updates_;
    // §5.9: retain previous valid snapshot on rejection.
    return {computed.status, current_ ? std::optional<std::shared_ptr<const MacLayoutState>>(current_)
                                      : std::nullopt};
  }
  const Status pub = publish(std::move(*computed.value));
  if (!pub.ok()) return {pub, std::nullopt};
  return {Status{}, current_};
}

Result<std::optional<Placement>> MacLayoutController::hit_test(
    Generation expected_generation, std::int32_t x, std::int32_t y) const {
  if (!current_) {
    return {status(Status::InvalidArgument, "no layout snapshot is published"), std::nullopt};
  }
  if (current_->generation != expected_generation) {
    return {status(Status::StaleGeneration, "hit-test generation mismatch"), std::nullopt};
  }
  const auto& placements = current_->snapshot.placements;
  for (auto it = placements.rbegin(); it != placements.rend(); ++it) {
    if (it->enabled && contains_half_open(it->destination, x, y)) {
      return {Status{}, std::optional<Placement>(*it)};
    }
  }
  return {Status{}, std::optional<Placement>{}};
}

} // namespace neo::mac
