#pragma once

#include "render.hpp"
#include "input.hpp"

#include <optional>
#include <string>
#include <vector>

namespace neo {

struct Affine { std::int64_t xx = 0, xy = 0, yx = 0, yy = 0, tx = 0, ty = 0; std::uint32_t denominator = 1; };
struct Placement {
  std::string id, asset_key;
  Rect source, destination;
  std::int32_t z = 0, pivot_x = 0, pivot_y = 0;
  std::optional<CommandKey> command;
  std::optional<VirtualKey> held_key;
  bool enabled = false;
};
// Values are required approved input; this declaration supplies no product defaults.
struct LayoutPolicy {
  std::string digest;
  std::uint32_t top_margin, bottom_margin;
  std::uint32_t vertical_system_icon, horizontal_system_icon;
  std::uint32_t vertical_media_icon, horizontal_media_icon;
  Rect seekbar;
  std::int32_t pivot_x, pivot_y;
};
struct LayoutSnapshot { Generation generation = 0; SurfaceMetrics surface; Affine board_to_surface; std::vector<Placement> placements; };

} // namespace neo
