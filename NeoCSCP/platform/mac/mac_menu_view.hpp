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
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo::mac {

// Menu dimensions in surface pixels. The defaults are the unscaled values.
struct MacMenuMetrics {
  double glyph_scale = 1.0;
  // The height of one row of the menu.
  std::int32_t row_height = 24;
  // The height of the breadcrumb on the top of the menu.
  std::int32_t breadcrumb_height = 24;
  // The height of the fixed [BACK] / [CANCEL] footer bar at the bottom.
  std::int32_t footer_height = 32;
  // The height of the key-hint line under the footer bar (TEM-0160).
  std::int32_t footer_hint_height = 24;
  // The width of the mark column (the check mark and the radio mark).
  std::int32_t mark_width = 16;
  // The width of the scroll bar.
  std::int32_t scrollbar_width = 8;
  std::int32_t footer_padding = 4;
  std::int32_t button_text_inset = 8;
  // Half the surface width keeps the original text capacity at 1.5x.
  std::int32_t panel_width_numerator = 1;
  std::int32_t panel_width_denominator = 2;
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

// The kind of an item of the menu that carries a state.
//
// The kinds follow the origin of the Windows reference (src/win32/winmain.cpp):
// a radio group is a single selection (CheckMenuRadioItem) and a check item is
// a multiple selection (CheckMenuItem).  A select item is a check item whose
// value cycles (the rule of the item is a cycle), so it shows the value it
// selects instead of a plain tick.
enum class MacMenuItemKind {
  // The item is a command: it writes no state and keeps the menu open.
  kCommand,
  // The item is a check item: its state is flipped when it is activated.
  kCheck,
  // The item is a member of a radio group: the group selects one of its
  // members.
  kRadio,
  // The item is a select item: its value cycles when it is activated.
  kSelect,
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
  // The state of the item: the mark of the row is drawn from it.
  bool checked = false;
  bool radio = false;
  MacMenuItemKind item_kind = MacMenuItemKind::kCommand;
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
  //
  // The machine names the machine the shell runs.  A machine that has its
  // own registered menu (persistent/menu-data/{machine}.json) gets the menu
  // of that data; every other machine (x1turbo included) gets the menu of
  // the shared dataset.
  static Result<std::unique_ptr<MacMenuController>> create(const std::string& font_path,
                                                            const std::string& locale,
                                                            std::int32_t pixel_size,
                                                            const std::string& machine = std::string());

  // The items of the menu in the display order: the label and the command
  // of every node of the tree, the roots first.  It is the dump of the menu
  // (the verification of the menu of a machine reads it).
  std::vector<std::pair<std::string, std::string>> items() const;

  // The atlas of the font of the locale.
  const MacFontAtlas& atlas() const { return *atlas_; }
  void replace_atlas(std::shared_ptr<const MacFontAtlas> atlas) { atlas_ = std::move(atlas); }

  // The rectangle of the panel of the menu on a surface of the given size.
  //
  // The panel is centered on the surface: the frame of the machine stays
  // visible on both sides of it.
  static Rect panel_rect(const MacMenuMetrics& metrics, const Rect& viewport);

  // The dimensions from the last visible draw, and the menu colours.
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

  // TEM-0254: the id of the root popup that carries the given command, or
  // the empty string when the command is not in the menu.
  //
  // The menu of a media is found by the command of that media: the popup
  // that carries "ID_OPEN_FD1" is the menu of the floppy slot 0 ("FD0" on
  // the machines whose menu names the drive that way, "5inch-FD1" on the
  // others), and the popup that carries "ID_PLAY_TAPE1" is the menu of the
  // tape deck ("CMT").  The lookup answers the machine specific name of
  // the menu without a table of names.
  std::string root_popup_id_for_command(const std::string& command) const;

  // The items of the level that is open: the label and the command key of
  // every row, in the display order.  A row that carries no command (the
  // separator and the popup) has an empty command key.
  std::vector<std::pair<std::string, std::string>> current_level_items() const;

  // Selects an item.  An id that is not in the menu is ignored.
  void select(const std::string& id);

  // Moves the selection of the menu by the given number of rows.
  //
  // The movement stops at the ends of the level that is open and skips the
  // separators.  The scroll of the panel follows the selection: the drawing
  // of the menu keeps the selected row inside the panel.
  void move_selection(std::int32_t delta);

  // The ids of the rows of the level that is open, in the display order.
  //
  // The level of the root is the list of the root items, and the level of a
  // submenu is the list of the items of that submenu.
  std::vector<std::string> current_level_ids() const;

  // The kind of an item of the menu.
  //
  // An item that is not in the menu is a command.
  MacMenuItemKind item_kind_of(const std::string& id) const;

  // True when the item carries a state: a check item, a radio item or a
  // select item.  The activation of such an item changes the state and the
  // menu stays open.
  bool item_is_stateful(const std::string& id) const;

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

  // Performs the activation of an item of the menu and reports whether the
  // menu stays open.
  //
  // Activation preserves navigation:
  //   * an item that opens a submenu opens it and the menu stays open;
  //   * an item that carries a state (a check item, a radio item, a select
  //     item) is performed, its state changes and the menu stays open;
  //   * a command is performed and the menu stays open;
  //   * explicit host closure (picker handoff / hidden modal) is respected.
  bool activate_item(const std::string& id);

  // The activation of the item that is selected.
  //
  // It reports whether the menu stays open, like activate_item.
  bool activate_selected();

  // The fingerprint of the states of the items of the menu.
  //
  // The fingerprint changes when the state of an item changes, so the host
  // knows that the menu has to be drawn again after an item was toggled.
  std::uint64_t state_fingerprint() const;

  // Replaces the labels of the menu from a map keyed by the current
  // (base) label (TEM-0156, the UI locale switch).  Nodes whose base
  // label is absent keep it.  The map is part of the state
  // fingerprint, so a change repaints the menu.
  void set_label_overrides(const std::map<std::string, std::string>& overrides);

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

  // The hook that answers the kind of the item of a command.
  //
  // The hook is called with the command key of an item of the menu.  It
  // answers false when the menu has no item for the command.  The state hook
  // reports the state of an item (checked and radio), but it cannot tell an
  // unchecked check item from a command, so the kind of the item is asked to
  // this hook.  When the hook is absent, the radio flag of the state hook is
  // the only kind the menu knows.
  using ItemKindHook = std::function<bool(const std::string& command, MacMenuItemKind* kind)>;

  // Sets the hook that answers the kind of the items of the menu.
  void set_item_kind_hook(ItemKindHook hook) { item_kind_hook_ = std::move(hook); }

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
  mutable MacMenuMetrics metrics_{};
  MacMenuColors colors_{};
  bool visible_ = false;
  std::string selected_id_;
  std::vector<std::string> open_path_;
  StateHook state_hook_;
  CommandStateHook command_state_hook_;
  ItemKindHook item_kind_hook_;
  ClickHook click_hook_;
  // Offset is in surface pixels; manual scrolling suspends selection follow.
  bool follow_selection_ = true;
  mutable std::int32_t scroll_offset_ = 0;
  mutable std::vector<MacMenuRowInfo> rows_;
  mutable Rect panel_rect_{};
  mutable Rect back_button_rect_{};
  mutable Rect cancel_button_rect_{};
};

} // namespace neo::mac
