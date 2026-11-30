#pragma once

// The layout of the STATE LOAD thumbnail grid (TEM-0151).
//
// While the Load State page of the menu is open, the shell draws every
// state slot as a thumbnail cell beside the menu panel, so the saved
// slots are visible from the start, each with its save timestamp.  The
// geometry is shared by the two places that need it: the overlay that
// draws the grid (mac_shell.cpp) and the menu input handler that maps a
// tap on a cell back to the slot's menu row (mac_main.mm).  Everything
// here is pure geometry: no textures, no files, no state.
//
// The original (Android / Win32) puts the thumbnail and the timestamp
// on the menu items themselves (SetMenuItemThumbnail); the rows of the
// Mac menu are glyph runs of a font atlas and cannot carry images, so
// the grid beside the panel is the Mac form of the same screen.

#include "mac_state.hpp"
#include "neo/types.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace neo::mac {

struct StateGridCell {
  int slot = 0;
  // The whole cell, frame included.  Hit tests use this rectangle.
  Rect cell;
  // The thumbnail area inside the cell, above the label strip.
  Rect image;
  // The save-timestamp strip at the bottom of the cell.
  Rect label;
};

struct StateGridLayout {
  // The area the grid occupies (right of the menu panel).
  Rect area;
  // One cell per state slot, in slot order, laid out row by row.
  // Empty when the space beside the panel is too small for a grid.
  std::vector<StateGridCell> cells;

  bool empty() const { return cells.empty(); }
};

// Lays out the grid in the space right of the menu panel: two columns
// of cells, one row per pair of slots, a save-timestamp strip at the
// bottom of each cell.  Returns an empty layout when the space is too
// small (the caller then falls back to the single-slot preview).
inline StateGridLayout layout_state_grid(const Rect& viewport, const Rect& panel) {
  StateGridLayout out;
  const std::int32_t margin = 12;
  const std::int32_t gap = 6;
  const std::int32_t x0 = panel.x + panel.width + margin;
  const std::int32_t avail_w = viewport.x + viewport.width - x0 - margin;
  const std::int32_t avail_h = viewport.height - margin * 2;
  if (avail_w < 160 || avail_h < 200) return out;
  out.area = Rect{x0, viewport.y + margin, avail_w, avail_h};
  const std::int32_t cols = 2;
  const std::int32_t rows = (kStateSlotCount + cols - 1) / cols;
  const std::int32_t cell_w = (avail_w - gap * (cols - 1)) / cols;
  const std::int32_t cell_h = (avail_h - gap * (rows - 1)) / rows;
  if (cell_w < 48 || cell_h < 40) {
    out.area = Rect{};
    return out;
  }
  const std::int32_t label_h = std::min<std::int32_t>(24, cell_h / 3);
  for (int slot = 0; slot < kStateSlotCount; ++slot) {
    const std::int32_t col = slot % cols;
    const std::int32_t row = slot / cols;
    StateGridCell cell;
    cell.slot = slot;
    cell.cell = Rect{out.area.x + col * (cell_w + gap),
                     out.area.y + row * (cell_h + gap), cell_w, cell_h};
    cell.label = Rect{cell.cell.x, cell.cell.y + cell_h - label_h, cell_w, label_h};
    cell.image = Rect{cell.cell.x, cell.cell.y, cell_w, cell_h - label_h};
    out.cells.push_back(cell);
  }
  return out;
}

// The slot whose cell contains the point, or -1.
inline int state_grid_hit(const StateGridLayout& layout, std::int32_t x, std::int32_t y) {
  for (const StateGridCell& cell : layout.cells) {
    if (x >= cell.cell.x && x < cell.cell.x + cell.cell.width && y >= cell.cell.y &&
        y < cell.cell.y + cell.cell.height) {
      return cell.slot;
    }
  }
  return -1;
}

// The viewport a menu panel belongs to.  The panel is centered
// horizontally in the viewport and spans its full height
// (MacMenuController::panel_rect), so the viewport can be reconstructed
// from the panel alone.  The menu input handler has the panel (through
// the menu's last draw) but not the viewport, and lays the grid out
// with this reconstruction so it taps the same cells the overlay drew.
inline Rect viewport_for_panel(const Rect& panel) {
  return Rect{0, panel.y, panel.width + 2 * panel.x, panel.height};
}

}  // namespace neo::mac
