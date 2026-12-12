#pragma once

// Shared settings-dialog bands and focus rules (TEM-0346).
#include "mac_dialog_layout.hpp"
#include <array>
#include <vector>

namespace neo::mac {
inline int mac_settings_move(int selected, int delta, int rows, int buttons, int& last) {
  selected = std::clamp(selected + delta, 0, rows + buttons - 1);
  if (selected < rows) last = selected;
  return selected;
}
inline int mac_settings_switch(int selected, int rows, int last) {
  if (rows <= 0) return 0;
  return selected < rows ? rows : std::clamp(last, 0, rows - 1);
}
// Reserve one decision band independently of any scrolling content.
template<std::size_t N>
inline std::array<Rect, N> mac_settings_buttons(const Rect& band, int gap) {
  std::array<Rect, N> buttons{};
  const int width = std::max(0, (band.width - static_cast<int>(N - 1) * gap) / static_cast<int>(N));
  for (std::size_t i = 0; i < N; ++i)
    buttons[i] = {band.x + static_cast<int>(i) * (width + gap), band.y, width, band.height};
  return buttons;
}
struct MacSettingsListLayout {
  Rect panel{}, title{}, footer{};
  std::vector<Rect> rows;
  std::array<Rect, 2> buttons{};
  double title_scale = 1, content_scale = 1;
};
inline MacSettingsListLayout mac_settings_list_layout(const Rect& v, int count,
                                                     int first, int visible) {
  MacSettingsListLayout l;
  l.rows.resize(count);
  if (v.width < 60 || v.height < 56) return l;
  const auto m = mac_dialog_metrics(v, kDialogPanelWidthEm, visible + 3, 0, false);
  l.panel = mac_dialog_panel_rect(v, m);
  l.title_scale = m.title_scale;
  l.content_scale = m.content_scale;
  const int h = std::max(1, std::min(m.row_height, l.panel.height / (visible + 5)));
  const int x = l.panel.x + m.pad, w = std::max(0, l.panel.width - 2 * m.pad);
  l.title = {x, l.panel.y + m.pad, w, h};
  const int by = l.panel.y + l.panel.height - m.pad - h;
  l.buttons = mac_settings_buttons<2>({x, by, w, h}, m.gap);
  l.footer = {x, by - 2 * h, w, 2 * h};
  const int y = l.title.y + h + m.gap;
  const int rh = std::max(1, (l.footer.y - y) / visible);
  for (int i = first; i < count && i < first + visible; ++i)
    l.rows[i] = {x, y + (i - first) * rh, w, rh};
  return l;
}
} // namespace neo::mac
