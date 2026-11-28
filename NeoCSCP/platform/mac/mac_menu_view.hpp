#pragma once

// The menu of the Mac version: the model of the menu, its state and its
// painting on the surface of the render chain.
//
// The menu is the hierarchical menu of the custom GUI of the M4 work: the
// model is built by the builder of the GUI (neo::gui::build_menu_view) from
// the menu tree of the persistent menu data, and the drawing is done here,
// on the screen of the Mac version.
//
// The display of the menu follows the grammar of the menu of the Android
// version:
//
//   * the hierarchy is shown from the root to the submenus: the breadcrumb
//     on the top of the menu names the path that is open, and the items of
//     the level that is open are stacked vertically under it;
//   * the items that open a submenu are the hierarchy of the menu and they
//     are drawn in yellow;
//   * the item that is selected is drawn on the dark purple of the
//     selection;
//   * the item that is not available on this host is drawn in gray;
//   * the items that do not fit in the panel are scrolled: the panel shows
//     a window of the items and the scroll bar on its side shows the
//     position of the window.

#include "mac_menu_font.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <functional>
#include <utility>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// The metrics of the menu panel.
//
// The values are the display values of the M5 menu of the Mac version.  The
// question of the layout policy (Q-ORAL-A-H) is still open, so the values
// are kept here, in one place, and they are the ones the reproducer checks.
struct MacMenuMetrics {
  // The height of one row of the menu.
  std::int32_t row_height = 24;
  // The height of the breadcrumb on the top of the menu.
  std::int32_t breadcrumb_height = 24;
  // The height of the fixed [BACK] / [CANCEL] footer bar at the bottom.
  std::int32_t footer_height = 32;
  // The indentation of one level of the hierarchy.
  std::int32_t indent_width = 12;
  // The width of the mark column (the check mark and the radio mark).
  std::int32_t mark_width = 16;
  // The width of the scroll bar.
  std::int32_t scrollbar_width = 8;
  // The smallest and the biggest width of the menu panel.
  std::int32_t min_panel_width = 200;
  std::int32_t max_panel_width = 480;
  // The fraction of the width of the surface the panel takes.
  std::int32_t panel_width_numerator = 1;
  std::int32_t panel_width_denominator = 3;
};

// The colours of the menu.
//
// The colours are premultiplied: the alpha of every colour is 255 and every
// channel is the channel of the colour.
struct MacMenuColors {
  // The background of the panel.
  PackedRgba8 panel = PackedRgba8{0x1C1C28FF};
  // The background of the breadcrumb.
  PackedRgba8 breadcrumb = PackedRgba8{0x2A2A3CFF};
  // The selection: the dark purple of the selected row.
  PackedRgba8 selected = PackedRgba8{0x4A237DFF};
  // The label of an item that is available.
  PackedRgba8 foreground = PackedRgba8{0xE6E6EBFF};
  // The hierarchy: the label of an item that opens a submenu.
  PackedRgba8 hierarchy = PackedRgba8{0xFFD600FF};
  // The label of an item that is not available.
  PackedRgba8 disabled = PackedRgba8{0x808084FF};
  // The separator between the items.
  PackedRgba8 separator = PackedRgba8{0x3C3C46FF};
  // The scroll bar.
  PackedRgba8 scrollbar_track = PackedRgba8{0x16161EFF};
  PackedRgba8 scrollbar_thumb = PackedRgba8{0x9696A0FF};
  // The fixed footer bar and its [BACK] / [CANCEL] buttons.
  PackedRgba8 footer = PackedRgba8{0x222232FF};
  PackedRgba8 button = PackedRgba8{0x34344AFF};
};

// Hit-test result for a point against the visible menu panel.
enum class MacMenuHitKind {
  None,
  Row,
  BackButton,
  CancelButton,
  OutsidePanel,
};

struct MacMenuHitResult {
  MacMenuHitKind kind = MacMenuHitKind::None;
  std::string row_id;
};

// One row of the menu, in surface pixels.
struct MacMenuRowInfo {
  std::string id;
  std::string label;
  bool hierarchy = false;
  bool enabled = true;
  std::uint32_t depth = 0;
  Rect rect{};
};

// The controller of the menu of the Mac version.
//
// The controller owns the tree of the persistent menu data, the atlas of the
// font of the locale and the state of the menu: the selected item, the path
// of the open submenus and the offset of the scroll.
class MacMenuController {
 public:
  ~MacMenuController();
  MacMenuController(const MacMenuController&) = delete;
  MacMenuController& operator=(const MacMenuController&) = delete;

  // Creates the controller.
  //
  // The font path is the path of the DotGothic16 file of the port, the
  // locale names the character set of the atlas, and the pixel size is the
  // size of the em box of the font.
  static Result<std::unique_ptr<MacMenuController>> create(const std::string& font_path,
                                                            const std::string& locale,
                                                            std::int32_t pixel_size);

  // The atlas of the font of the locale.
  const MacFontAtlas& atlas() const { return *atlas_; }

  // The rectangle of the panel of the menu on a surface of the given size.
  //
  // The panel is on the left of the surface: the frame of the machine stays
  // visible on the right of it.
  static Rect panel_rect(const MacMenuMetrics& metrics, const Rect& viewport);

  // The metrics and the colours of the menu.
  const MacMenuMetrics& metrics() const { return metrics_; }
  const MacMenuColors& colors() const { return colors_; }

  // The state of the menu.
  bool visible() const { return visible_; }
  void set_visible(bool visible) { visible_ = visible; }
  // Opens the menu at the Root level (Android extendMenu / CONFIG icon parity).
  void open_root();
  // Returns one level up, or closes the menu when already at Root ([BACK]).
  void go_back();
  // Closes the menu immediately and resets navigation state ([CANCEL]).
  void cancel();
  const std::string& selected_id() const { return selected_id_; }
  const std::vector<std::string>& open_path() const { return open_path_; }
  std::int32_t scroll_offset() const { return scroll_offset_; }

  // Looks up a node ID by its command key or a root popup ID by its label.
  std::string node_id_for_command(const std::string& command) const;
  std::string popup_id_by_label(const std::string& label) const;

  // Selects an item.  An id that is not in the menu is ignored.
  void select(const std::string& id);

  // Opens the submenu of an item.  It returns false when the item does not
  // open a submenu, and the state of the menu is then unchanged.
  bool open_popup(const std::string& id);

  // Closes the open submenu and returns to the level above it.
  void close_popup();

  // Scrolls the panel.  The offset is clamped to the content of the panel.
  void scroll(std::int32_t lines);

  // The command key of an item of the menu.
  //
  // The key is empty when the item does not open a submenu and does not
  // carry a command.
  std::string command_of(const std::string& id) const;

  // Performs the click of an item of the menu.
  //
  // The click of an item that carries a command is handed to the hook of
  // the click.  The click of an item that opens a submenu is ignored here:
  // the open of the submenu is the work of open_popup.
  void activate(const std::string& id);

  // The rows of the menu, in surface pixels, after the last draw.
  const std::vector<MacMenuRowInfo>& rows() const { return rows_; }

  // The id of the row at a point of the surface, or the empty string.
  std::string row_at(std::int32_t x, std::int32_t y) const;

  // Hit-tests a point against the menu panel, rows, and fixed [BACK]/[CANCEL]
  // footer buttons.
  MacMenuHitResult hit_test(std::int32_t x, std::int32_t y) const;

  // Returns true when the given row id is enabled in the last drawn frame.
  bool is_row_enabled(const std::string& id) const;

  // The rectangles of the panel and fixed [BACK] / [CANCEL] buttons from the
  // last draw.
  Rect last_panel_rect() const { return panel_rect_; }
  Rect back_button_rect() const { return back_button_rect_; }
  Rect cancel_button_rect() const { return cancel_button_rect_; }

  // The breadcrumb of the menu: the path that is open.
  std::string breadcrumb() const;

  // The hook that answers the state of the items of the menu.
  //
  // The hook is called with the command key of an item of the menu.  It
  // reports whether the item is checked, and whether the item is a radio
  // item.  The host of the menu owns the configuration, so the host of the
  // menu answers the state of the items.
  using StateHook = std::function<bool(const std::string& command, bool* radio)>;

  // The hook that performs the click of an item of the menu.
  //
  // The hook is called with the command key of the item.
  using ClickHook = std::function<void(const std::string& command)>;

  // Optional full command-state hook (TEM-0092 media wiring): when returning
  // true for `command`, overrides enabled/checked/radio/dynamic_label over the
  // static menu table while leaving non-matching commands untouched.
  using CommandStateHook = std::function<bool(const std::string& command,
                                              bool* enabled,
                                              bool* checked,
                                              bool* radio,
                                              std::optional<std::string>* dynamic_label)>;

  // Sets the hook that answers the state of the items of the menu.
  void set_state_hook(StateHook hook) { state_hook_ = std::move(hook); }

  // Sets the optional full command-state override hook.
  void set_command_state_hook(CommandStateHook hook) {
    command_state_hook_ = std::move(hook);
  }

  // Sets the hook that performs the click of an item of the menu.
  void set_click_hook(ClickHook hook) { click_hook_ = std::move(hook); }

  // Builds the draw list of the menu.
  //
  // The generation is the generation of the surface: the draw list is
  // rejected by the backend when it does not match the surface.  The atlas
  // is the texture of the font atlas on the backend.
  Result<std::shared_ptr<const DrawList>> draw(Generation generation,
                                               const TextureKey& atlas,
                                               const Rect& viewport) const;

 private:
  MacMenuController();

  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::shared_ptr<const MacFontAtlas> atlas_;
  MacMenuMetrics metrics_{};
  MacMenuColors colors_{};
  bool visible_ = false;
  std::string selected_id_;
  std::vector<std::string> open_path_;
  StateHook state_hook_;
  CommandStateHook command_state_hook_;
  ClickHook click_hook_;
  mutable std::int32_t scroll_offset_ = 0;
  mutable std::vector<MacMenuRowInfo> rows_;
  mutable Rect panel_rect_{};
  mutable Rect back_button_rect_{};
  mutable Rect cancel_button_rect_{};
};

} // namespace neo::mac
