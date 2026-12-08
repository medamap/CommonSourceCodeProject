#pragma once

// The metrics of the dialogs of the app's own GUI (TEM-0253).
//
// The dialogs of the own GUI (the home folder wizard and the quit
// confirmation) are drawn into the overlay of the canvas with the font
// atlas of the menu.  TEM-0253 replaced the old combination (a fixed
// 560x340 panel with the 16 pixel atlas of the menu drawn at 0.8..0.9
// for the body and at 0.72 for the legend): the size of the panel and
// the size of the text follow the size of the window now.
//
// The rules:
//
//   * the title and the content of the dialog are drawn with the same
//     factor, and that factor is the scale of the menu of the window
//     (`mac_ui_scale_for_viewport`): both of them follow the size of
//     the window (the boss, supplement 5);
//   * the factor of the window is the ratio of the window to the
//     reference window (960x640), limited by the axis that is the
//     tighter one, so the panel and the text fit into the window in
//     every shape of it (a portrait window as well as a landscape one);
//   * the text never shrinks below the size of the font of the atlas
//     (the `menu_pixel_size`, 16 pixels by default);
//   * the panel is never larger than the window, and the legend of the
//     keys is a band inside the panel, at its bottom;
//   * no text touches the edge of the panel: the lines of the message,
//     the rows of the choices and the legend of the keys keep a margin
//     on the left and on the right (the boss, supplement 5).
//
// The metrics of a window are the metrics of the reference window
// (960x640) scaled by the ratio of the window to the reference.

#include "mac_ui_scale.hpp"

#include "neo/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace neo::mac {

// The number of the pixels of the font of the atlas (`menu_pixel_size`,
// 16 pixels by default).
inline constexpr std::int32_t kDialogAtlasPixelSize = 16;

// The text of the dialogs never shrinks below the size of the atlas
// itself (the readable minimum).
inline constexpr double kDialogMinContentScale = 1.0;

// The margin of the panel in the window.
inline constexpr std::int32_t kDialogWindowMargin = 8;

// The width of the panel of the wizard, in the heights of a line of the
// content: the legend of the keys (28 of them in the English) has to fit
// into it with its margins.
inline constexpr std::int32_t kDialogPanelWidthEm = 32;

// The width of the panel of the quit confirmation, in the heights of a
// line of the content (its legend is shorter).
inline constexpr std::int32_t kDialogQuitPanelWidthEm = 26;

// The number of the lines of the message of the wizard: the explanation
// of the first run needs four lines in the Japanese and five in the
// English (measured with the atlas of the menu, at the reference
// window).
inline constexpr std::int32_t kDialogMessageLines = 5;

// The metrics of a dialog of the own GUI.
struct DialogMetrics {
  // The factor of the atlas of the title and of the content: they are
  // the same (the boss, supplement 5).
  double title_scale = 1.0;
  double content_scale = 1.0;
  // The effective height of the text of the title, in pixels.
  std::int32_t title_height = kDialogAtlasPixelSize;
  // The effective height of the text of the content, in pixels.
  std::int32_t content_height = kDialogAtlasPixelSize;
  // The padding of the panel, the margin of the text inside it, the gap
  // between the bands and the heights of the bands, in pixels.
  std::int32_t pad = 0;
  std::int32_t margin = 0;
  std::int32_t gap = 0;
  std::int32_t title_box = 0;
  std::int32_t message_box = 0;
  std::int32_t field_box = 0;
  std::int32_t row_height = 0;
  std::int32_t footer_box = 0;
  // The number of the lines of the message.
  std::int32_t message_lines = 0;
  // The dialog shows the field of the path.
  bool has_field = true;
  // The size of the panel, in pixels.
  std::int32_t panel_width = 0;
  std::int32_t panel_height = 0;
  // The width of the text inside the panel (the inner width without the
  // margins on the left and on the right).
  std::int32_t text_width = 0;
};

// The factor of the title of a dialog: the scale of the menu of the
// window (the title keeps the size it had before TEM-0253).
inline double mac_dialog_title_scale(const Rect& viewport) {
  const double scale = mac_ui_scale_for_viewport(viewport);
  return scale > 0.0 ? scale : 1.0;
}

// The factor of the window: the ratio of the window to the reference
// window (960x640), limited by the axis that is the tighter one.  A
// portrait window is measured by its width, a landscape window by its
// height, so the panel and the text fit into the window in every shape
// of the window.
inline double mac_dialog_window_factor(const Rect& viewport) {
  if (viewport.width <= 0 || viewport.height <= 0) return 1.0;
  return std::min(static_cast<double>(viewport.width) /
                      static_cast<double>(neo::kReferenceSurfaceWidth),
                  static_cast<double>(viewport.height) /
                      static_cast<double>(neo::kReferenceSurfaceHeight));
}

// The factor of the content of a dialog: the same factor as the title
// (the boss, supplement 5: the body text is drawn at the same size as
// the title of the dialog).  The factor follows the size of the window.
inline double mac_dialog_content_scale(const Rect& viewport) {
  return std::max(kDialogMinContentScale, mac_dialog_title_scale(viewport));
}

// The metrics of a dialog.
//
//   viewport     the window the dialog is drawn into;
//   width_em     the width of the panel, in the heights of a line of the
//                content (the legend of the keys has to fit into it);
//   visible_rows the number of the rows of the list of the dialog;
//   message_lines the number of the lines of the message (0: the dialog
//                has no message);
//   with_field   the dialog shows the field of the path.
//
// The panel is proportional to the window: its bands are measured in
// the heights of a line of the content, and the content itself is
// proportional to the window, so the panel fits into the window in
// every shape of the window.
inline DialogMetrics mac_dialog_metrics(const Rect& viewport, std::int32_t width_em,
                                         std::int32_t visible_rows,
                                         std::int32_t message_lines,
                                         bool with_field) {
  const auto round_to = [](double value) {
    return static_cast<std::int32_t>(std::lround(value));
  };
  DialogMetrics m;
  m.title_scale = mac_dialog_title_scale(viewport);
  m.content_scale = mac_dialog_content_scale(viewport);
  m.message_lines = message_lines > 0 ? message_lines : 0;
  m.has_field = with_field;
  const std::int32_t tc = round_to(kDialogAtlasPixelSize * m.content_scale);
  m.content_height = tc;
  m.title_height = round_to(kDialogAtlasPixelSize * m.title_scale);
  m.pad = std::max(4, round_to(0.7 * tc));
  m.margin = std::max(2, round_to(0.4 * tc));
  m.gap = std::max(2, round_to(0.3 * tc));
  m.title_box = round_to(1.6 * m.title_height);
  m.message_box = m.message_lines > 0 ? round_to(1.15 * tc) * m.message_lines : 0;
  m.field_box = with_field ? round_to(1.3 * tc) : 0;
  m.row_height = round_to(1.5 * tc);
  m.footer_box = round_to(1.5 * tc);
  m.panel_width = std::min(width_em * tc,
                           std::max(0, viewport.width - 2 * kDialogWindowMargin));
  const std::int32_t content =
      2 * m.pad + m.title_box + m.gap +
      (m.message_lines > 0 ? m.message_box + m.gap : 0) +
      (with_field ? m.field_box + m.gap : 0) +
      visible_rows * m.row_height + m.gap + m.footer_box;
  m.panel_height = std::min(content,
                            std::max(0, viewport.height - 2 * kDialogWindowMargin));
  // The width of the text inside the panel: the inner width of the panel
  // without the margins on the left and on the right.
  m.text_width = std::max(0, m.panel_width - 2 * m.pad - 2 * m.margin);
  return m;
}

// The rectangle of the panel of a dialog: it is centered in the window.
inline Rect mac_dialog_panel_rect(const Rect& viewport, const DialogMetrics& metrics) {
  const std::int32_t x = viewport.x + (viewport.width - metrics.panel_width) / 2;
  const std::int32_t y = viewport.y + (viewport.height - metrics.panel_height) / 2;
  return Rect{x, y, metrics.panel_width, metrics.panel_height};
}

// The rectangle of a band of the panel: the inner width of the panel
// without the margins on the left and on the right.  No text of the
// dialog touches the edge of the panel (the boss, supplement 5).
inline Rect mac_dialog_text_rect(const Rect& panel, const DialogMetrics& metrics,
                                 std::int32_t y, std::int32_t height) {
  const std::int32_t width = std::max(0, metrics.text_width);
  const std::int32_t x = panel.x + metrics.pad + metrics.margin;
  return Rect{x, y, width, height};
}

// The rectangle of the legend of the keys: a band inside the panel, at
// its bottom.
inline Rect mac_dialog_footer_rect(const Rect& panel, const DialogMetrics& metrics) {
  const std::int32_t height =
      std::min(metrics.footer_box, std::max(0, panel.height - 2 * metrics.pad));
  return mac_dialog_text_rect(panel, metrics,
                               panel.y + panel.height - metrics.pad - height,
                               height);
}

}  // namespace neo::mac
