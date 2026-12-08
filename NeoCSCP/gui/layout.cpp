#include "../include/neo/layout.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace neo::gui {

// Viewport policy is deliberately an input to the mechanism.  No product
// dimensions live here; callers provide board dimensions and LayoutPolicy.
enum class ViewportMode { AspectFit, IntegerScale, Fill, Stretch };

struct LayoutRequest {
  std::uint32_t surface_width = 0, surface_height = 0;
  Rect safe_rect;
  std::int64_t scale_numerator = 0, scale_denominator = 1;
  Orientation orientation = Orientation::Portrait;
  Generation generation = 0;
  std::uint32_t board_width = 0, board_height = 0;
  ViewportMode viewport_mode = ViewportMode::AspectFit;
  bool profile_rejects_portrait_inverted = false;
  LayoutPolicy policy{};
  std::vector<Placement> placements;
};

struct LayoutFrame {
  std::shared_ptr<const LayoutSnapshot> snapshot;
};

namespace {

Status invalid(const char* detail) { return {Status::InvalidArgument, detail}; }
Status stale(const char* detail) { return {Status::StaleGeneration, detail}; }

bool positive_rect(const Rect& r) { return r.width > 0 && r.height > 0; }

using U64 = std::uint64_t;
using I64 = std::int64_t;

bool add_i64(I64 a, I64 b, I64* out) {
  if ((b > 0 && a > std::numeric_limits<I64>::max() - b) ||
      (b < 0 && a < std::numeric_limits<I64>::min() - b)) return false;
  *out = static_cast<I64>(a + b); return true;
}

bool mul_u64(U64 a, U64 b, U64* out) {
  if (a != 0 && b > std::numeric_limits<U64>::max() / a) return false;
  *out = a * b; return true;
}

U64 gcd_u64(U64 a, U64 b) {
  while (b != 0) { U64 t = a % b; a = b; b = t; }
  return a == 0 ? 1 : a;
}

// Computes floor(a*b/d) without a non-standard wide integer type.  `a` is
// bounded by a signed coordinate in this layout engine; the bitwise quotient
// recurrence keeps every intermediate bounded by uint64_t.
bool mul_div_u64(U64 a, U64 b, U64 d, U64* out) {
  if (d == 0) return false;
  const U64 bq = b / d, br = b % d;
  U64 q = 0, r = 0;
  for (int bit = 63; bit >= 0; --bit) {
    U64 add = ((a >> bit) & 1U) ? br : 0;
    U64 q_part = 0, rem = 0;
    // Reduce 2*r + add without forming an overflowing intermediate.
    if (r >= d - r) { rem = r - (d - r); q_part = 1; }
    else rem = r + r;
    if (add != 0) {
      if (rem >= d - add) { rem = rem - (d - add); ++q_part; }
      else rem += add;
    }
    if (((a >> bit) & 1U) != 0) {
      if (q_part > std::numeric_limits<U64>::max() - bq) return false;
      q_part += bq;
    }
    if (q > (std::numeric_limits<U64>::max() - q_part) / 2) return false;
    q = q * 2 + q_part;
    r = rem;
  }
  *out = q; return true;
}

bool mul_div_signed(I64 value, U64 num, U64 den, I64* out) {
  if (value == 0) { *out = 0; return den != 0; }
  U64 magnitude = value < 0 ? static_cast<U64>(-(value + 1)) + 1U : static_cast<U64>(value);
  U64 result = 0;
  if (!mul_div_u64(magnitude, num, den, &result)) return false;
  const U64 max_positive = static_cast<U64>(std::numeric_limits<I64>::max());
  if (value < 0) {
    if (result > max_positive + 1U) return false;
    if (result == max_positive + 1U) *out = std::numeric_limits<I64>::min();
    else *out = -static_cast<I64>(result);
  } else {
    if (result > max_positive) return false;
    *out = static_cast<I64>(result);
  }
  return true;
}

struct Scale { U64 x_num = 1, y_num = 1, denominator = 1; };

bool scaled_size(U64 size, U64 num, U64 den, I64* out) {
  U64 value = 0;
  if (size == 0 || num == 0 || !mul_div_u64(size, num, den, &value) ||
      value == 0 || value > static_cast<U64>(std::numeric_limits<I64>::max())) return false;
  *out = static_cast<I64>(value); return true;
}

std::optional<Scale> viewport_scale(const LayoutRequest& r, std::uint32_t ow,
                                    std::uint32_t oh) {
  const U64 vw = static_cast<U64>(r.safe_rect.width), vh = static_cast<U64>(r.safe_rect.height);
  const U64 bw = ow, bh = oh;
  if (vw <= 0 || vh <= 0 || bw == 0 || bh == 0) return std::nullopt;
  if (r.viewport_mode == ViewportMode::Stretch) {
    // Keep both independent ratios in one rational: x = vw/ow and y = vh/oh.
    // The common denominator makes the affine and placement mapping exact.
    U64 x = 0, y = 0, d = 0;
    if (!mul_u64(vw, oh, &x) || !mul_u64(vh, ow, &y) || !mul_u64(ow, oh, &d)) return std::nullopt;
    U64 g = gcd_u64(gcd_u64(x, y), d);
    return Scale{x / g, y / g, d / g};
  }
  U64 num = 1, den = 1;
  if (r.viewport_mode == ViewportMode::IntegerScale) {
    U64 sx = vw / bw, sy = vh / bh;
    U64 s = std::min(sx, sy);
    if (s <= 0) return std::nullopt;
    return Scale{s, s, 1};
  }
  // Compare vw/bw and vh/bh without floating point.  AspectFit uses the
  // smaller ratio; Fill uses the larger ratio and consequently crops.
  U64 x_num = vw, x_den = bw, y_num = vh, y_den = bh;
  const bool choose_x = r.viewport_mode == ViewportMode::AspectFit
      ? x_num * y_den <= y_num * x_den
      : x_num * y_den >= y_num * x_den;
  if (choose_x) { num = x_num; den = x_den; }
  else { num = y_num; den = y_den; }
  U64 g = gcd_u64(num, den);
  num /= g; den /= g;
  return Scale{num, num, den};
}

bool oriented_dimensions(Orientation o, std::uint32_t bw, std::uint32_t bh,
                         std::uint32_t* ow, std::uint32_t* oh) {
  if (bw == 0 || bh == 0) return false;
  if (o == Orientation::LandscapeLeft || o == Orientation::LandscapeRight) {
    *ow = bh; *oh = bw;
  } else { *ow = bw; *oh = bh; }
  return true;
}

bool transform_rect(const Rect& source, Orientation o, std::uint32_t bw,
                    std::uint32_t bh, Rect* result) {
  I64 x = source.x, y = source.y, w = source.width, h = source.height;
  I64 rx = x, ry = y, rw = w, rh = h, sum = 0;
  switch (o) {
    case Orientation::Portrait: break;
    case Orientation::PortraitInverted:
      if (!add_i64(x, w, &sum)) return false; rx = static_cast<I64>(bw) - sum;
      if (!add_i64(y, h, &sum)) return false; ry = static_cast<I64>(bh) - sum;
      break;
    case Orientation::LandscapeLeft:
      rx = y; if (!add_i64(x, w, &sum)) return false; ry = static_cast<I64>(bw) - sum;
      rw = h; rh = w; break;
    case Orientation::LandscapeRight:
      if (!add_i64(y, h, &sum)) return false; rx = static_cast<I64>(bh) - sum;
      ry = x; rw = h; rh = w; break;
  }
  if (rx < std::numeric_limits<std::int32_t>::min() || rx > std::numeric_limits<std::int32_t>::max() ||
      ry < std::numeric_limits<std::int32_t>::min() || ry > std::numeric_limits<std::int32_t>::max() ||
      rw < std::numeric_limits<std::int32_t>::min() || rw > std::numeric_limits<std::int32_t>::max() ||
      rh < std::numeric_limits<std::int32_t>::min() || rh > std::numeric_limits<std::int32_t>::max()) return false;
  *result = {static_cast<std::int32_t>(rx), static_cast<std::int32_t>(ry),
             static_cast<std::int32_t>(rw), static_cast<std::int32_t>(rh)};
  return true;
}

Rect intersect(const Rect& a, const Rect& b) {
  I64 a_right = 0, b_right = 0, a_bottom = 0, b_bottom = 0;
  if (!add_i64(a.x, a.width, &a_right) || !add_i64(b.x, b.width, &b_right) ||
      !add_i64(a.y, a.height, &a_bottom) || !add_i64(b.y, b.height, &b_bottom)) return {};
  I64 left = std::max(a.x, b.x), top = std::max(a.y, b.y);
  I64 right = std::min(a_right, b_right), bottom = std::min(a_bottom, b_bottom);
  if (right <= left || bottom <= top) return {};
  I64 width = right - left, height = bottom - top;
  if (width > std::numeric_limits<std::int32_t>::max() || height > std::numeric_limits<std::int32_t>::max()) return {};
  return {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
          static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)};
}

bool map_rect(const Rect& in, const Rect& viewport, Orientation o,
              std::uint32_t bw, std::uint32_t bh, const Scale& s,
              Rect* out) {
  Rect oriented;
  if (!transform_rect(in, o, bw, bh, &oriented)) return false;
  I64 x_end = 0, y_end = 0, x_offset = 0, y_offset = 0, right_offset = 0, bottom_offset = 0;
  if (!add_i64(oriented.x, oriented.width, &x_end) || !add_i64(oriented.y, oriented.height, &y_end) ||
      !mul_div_signed(oriented.x, s.x_num, s.denominator, &x_offset) ||
      !mul_div_signed(oriented.y, s.y_num, s.denominator, &y_offset) ||
      !mul_div_signed(x_end, s.x_num, s.denominator, &right_offset) ||
      !mul_div_signed(y_end, s.y_num, s.denominator, &bottom_offset)) return false;
  I64 x = 0, y = 0, right = 0, bottom = 0;
  if (!add_i64(viewport.x, x_offset, &x) || !add_i64(viewport.y, y_offset, &y) ||
      !add_i64(viewport.x, right_offset, &right) || !add_i64(viewport.y, bottom_offset, &bottom) ||
      x < std::numeric_limits<std::int32_t>::min() || x > std::numeric_limits<std::int32_t>::max() ||
      y < std::numeric_limits<std::int32_t>::min() || y > std::numeric_limits<std::int32_t>::max() ||
      right < std::numeric_limits<std::int32_t>::min() || right > std::numeric_limits<std::int32_t>::max() ||
      bottom < std::numeric_limits<std::int32_t>::min() || bottom > std::numeric_limits<std::int32_t>::max() ||
      right <= x || bottom <= y) return false;
  *out = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y),
          static_cast<std::int32_t>(right - x), static_cast<std::int32_t>(bottom - y)};
  return positive_rect(*out);
}

bool contains_half_open(const Rect& r, std::int32_t x, std::int32_t y) {
  return positive_rect(r) && x >= r.x && y >= r.y &&
      static_cast<I64>(x) < static_cast<I64>(r.x) + r.width &&
      static_cast<I64>(y) < static_cast<I64>(r.y) + r.height;
}

} // namespace

Result<LayoutSnapshot> build_snapshot(const LayoutRequest& r) {
  if (r.surface_width == 0 || r.surface_height == 0 || r.generation == 0 ||
      r.surface_width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
      r.surface_height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
    return {invalid("surface dimensions and generation must be positive"), std::nullopt};
  if (r.scale_numerator <= 0 || r.scale_denominator <= 0)
    return {invalid("scale must be a positive rational"), std::nullopt};
  if (static_cast<std::uint64_t>(r.scale_numerator) > std::numeric_limits<std::uint32_t>::max() ||
      static_cast<std::uint64_t>(r.scale_denominator) > std::numeric_limits<std::uint32_t>::max())
    return {invalid("scale rational is not representable by the public metric"), std::nullopt};
  if (!positive_rect(r.safe_rect)) return {invalid("safe rect is empty"), std::nullopt};
  Rect surface{0, 0, static_cast<std::int32_t>(r.surface_width),
               static_cast<std::int32_t>(r.surface_height)};
  if (intersect(surface, r.safe_rect).width != r.safe_rect.width ||
      intersect(surface, r.safe_rect).height != r.safe_rect.height)
    return {invalid("safe rect is outside surface"), std::nullopt};
  if (r.profile_rejects_portrait_inverted && r.orientation == Orientation::PortraitInverted)
    return {{Status::UnsupportedOrientation, "profile rejects portrait-inverted"}, std::nullopt};
  std::uint32_t ow = 0, oh = 0;
  if (!oriented_dimensions(r.orientation, r.board_width, r.board_height, &ow, &oh))
    return {invalid("board dimensions are empty"), std::nullopt};
  auto scale = viewport_scale(r, ow, oh);
  if (!scale) return {invalid("viewport has no representable scale"), std::nullopt};
  Scale effective_scale;
  if (!mul_u64(scale->x_num, static_cast<U64>(r.scale_numerator), &effective_scale.x_num) ||
      !mul_u64(scale->y_num, static_cast<U64>(r.scale_numerator), &effective_scale.y_num) ||
      !mul_u64(scale->denominator, static_cast<U64>(r.scale_denominator), &effective_scale.denominator) ||
      effective_scale.x_num == 0 || effective_scale.y_num == 0 || effective_scale.denominator == 0 ||
      effective_scale.denominator > std::numeric_limits<std::uint32_t>::max())
    return {invalid("composite affine scale is not representable"), std::nullopt};
  I64 scaled_w = 0, scaled_h = 0;
  if (!scaled_size(ow, scale->x_num, scale->denominator, &scaled_w) ||
      !scaled_size(oh, scale->y_num, scale->denominator, &scaled_h) ||
      scaled_w <= 0 || scaled_h <= 0 ||
      scaled_w > std::numeric_limits<std::int32_t>::max() ||
      scaled_h > std::numeric_limits<std::int32_t>::max())
    return {invalid("viewport arithmetic overflow"), std::nullopt};
  Rect viewport = r.safe_rect;
  if (r.viewport_mode != ViewportMode::Stretch) {
    I64 vx_delta = static_cast<I64>(r.safe_rect.width) - scaled_w;
    I64 vy_delta = static_cast<I64>(r.safe_rect.height) - scaled_h;
    I64 vx = 0, vy = 0;
    if (!add_i64(r.safe_rect.x, vx_delta / 2, &vx) ||
        !add_i64(r.safe_rect.y, vy_delta / 2, &vy) ||
        vx < std::numeric_limits<std::int32_t>::min() || vx > std::numeric_limits<std::int32_t>::max() ||
        vy < std::numeric_limits<std::int32_t>::min() || vy > std::numeric_limits<std::int32_t>::max())
      return {invalid("viewport offset overflow"), std::nullopt};
    viewport = {static_cast<std::int32_t>(vx), static_cast<std::int32_t>(vy),
                static_cast<std::int32_t>(scaled_w), static_cast<std::int32_t>(scaled_h)};
  }
  U64 denom = effective_scale.denominator;
  U64 sx = effective_scale.x_num, sy = effective_scale.y_num;
  Affine affine;
  if (sx > static_cast<U64>(std::numeric_limits<I64>::max()) ||
      sy > static_cast<U64>(std::numeric_limits<I64>::max()))
    return {invalid("scale arithmetic overflow"), std::nullopt};
  affine.denominator = static_cast<std::uint32_t>(denom);
  if (affine.denominator == 0) return {invalid("scale denominator overflow"), std::nullopt};
  affine.xx = static_cast<I64>(sx); affine.yy = static_cast<I64>(sy);
  affine.tx = viewport.x; affine.ty = viewport.y;
  switch (r.orientation) {
    case Orientation::Portrait: affine.xy = 0; affine.yx = 0; break;
    case Orientation::PortraitInverted: affine.xx = -affine.xx; affine.yy = -affine.yy;
      if (!add_i64(viewport.x, viewport.width, &affine.tx) || !add_i64(viewport.y, viewport.height, &affine.ty))
        return {invalid("affine offset overflow"), std::nullopt};
      break;
    case Orientation::LandscapeLeft: affine.xx = 0; affine.xy = static_cast<I64>(sx);
      affine.yx = -static_cast<I64>(sy); affine.yy = 0;
      affine.tx = viewport.x;
      if (!add_i64(viewport.y, viewport.height, &affine.ty)) return {invalid("affine offset overflow"), std::nullopt}; break;
    case Orientation::LandscapeRight: affine.xx = 0; affine.xy = -static_cast<I64>(sx);
      affine.yx = static_cast<I64>(sy); affine.yy = 0;
      if (!add_i64(viewport.x, viewport.width, &affine.tx)) return {invalid("affine offset overflow"), std::nullopt};
      affine.ty = viewport.y; break;
  }
  LayoutSnapshot snapshot;
  snapshot.generation = r.generation;
  snapshot.surface = {r.surface_width, r.surface_height,
                      {static_cast<std::uint32_t>(r.scale_numerator),
                       static_cast<std::uint32_t>(r.scale_denominator)},
                      r.safe_rect, r.orientation, r.generation};
  snapshot.board_to_surface = affine;
  for (const Placement& p : r.placements) {
    if (!positive_rect(p.source)) continue;
    Rect mapped;
    if (!map_rect(p.destination, viewport, r.orientation, r.board_width, r.board_height,
                  effective_scale, &mapped))
      return {invalid("placement arithmetic overflow"), std::nullopt};
    mapped = intersect(mapped, r.safe_rect); // clip-outside regions are not hittable/drawable.
    if (!positive_rect(mapped)) continue;
    Placement copy = p;
    copy.destination = mapped;
    snapshot.placements.push_back(std::move(copy));
  }
  std::stable_sort(snapshot.placements.begin(), snapshot.placements.end(),
                   [](const Placement& a, const Placement& b) { return a.z < b.z; });
  return {{}, std::move(snapshot)};
}

class SnapshotStore {
 public:
  Status publish(std::shared_ptr<const LayoutSnapshot> snapshot) {
    if (!snapshot || snapshot->generation == 0) return invalid("empty snapshot");
    auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    if (current && snapshot->generation <= current->generation)
      return stale("publication generation is not newer");
    std::atomic_store_explicit(&current_, std::move(snapshot), std::memory_order_release);
    return {};
  }
  std::shared_ptr<const LayoutSnapshot> acquire() const {
    return std::atomic_load_explicit(&current_, std::memory_order_acquire);
  }
 private:
  std::shared_ptr<const LayoutSnapshot> current_;
};

Result<DrawList> draw(const LayoutFrame& frame, Generation expected_generation) {
  if (!frame.snapshot) return {invalid("missing snapshot"), std::nullopt};
  if (frame.snapshot->generation != expected_generation) return {stale("draw generation mismatch"), std::nullopt};
  DrawList list; list.layout_generation = frame.snapshot->generation;
  for (const Placement& p : frame.snapshot->placements) {
    DrawCommand command;
    command.kind = p.asset_key.empty() ? DrawKind::FillRect : DrawKind::Image;
    command.destination = p.destination;
    list.commands.push_back(std::move(command));
  }
  return {{}, std::move(list)};
}

Result<std::optional<Placement>> hit_test(const LayoutFrame& frame,
                                          Generation expected_generation,
                                          std::int32_t x, std::int32_t y) {
  if (!frame.snapshot) return {invalid("missing snapshot"), std::nullopt};
  if (frame.snapshot->generation != expected_generation) return {stale("hit generation mismatch"), std::nullopt};
  for (auto it = frame.snapshot->placements.rbegin(); it != frame.snapshot->placements.rend(); ++it)
    if (it->enabled && contains_half_open(it->destination, x, y)) {
      Result<std::optional<Placement>> result;
      result.status = {};
      result.value = std::optional<Placement>(*it);
      return result;
    }
  Result<std::optional<Placement>> result;
  result.status = {};
  result.value = std::optional<Placement>{};
  return result;
}

} // namespace neo::gui
