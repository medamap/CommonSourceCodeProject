#pragma once

// The contract of the menu modules of the GUI.
//
// The modules of the GUI (NeoCSCP/gui/menu_view.cpp and NeoCSCP/gui/paint.cpp)
// keep their own definitions of the types below, and they are the ones the
// modules of the GUI compile against.  This header is the contract the
// modules of the ports bind to: it declares the same types, with the same
// layout, and the same two functions.
//
// The types are the staging types of the M4 menu work: they are not a public
// ABI of the product yet, and the menu contract and its product semantics
// are not approved.  The header therefore repeats the definitions of the two
// modules instead of moving them, so that the modules of the GUI are not
// changed by the ports that bind to them.  The verification of the ports
// compares the layout of the types of both sides, so a change of one side
// that is not mirrored here is caught by the reproducer.

#include "neo/render.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace neo::gui {

enum class MenuNodeKind { Popup, Command, Separator };
struct MenuNode {
  std::string id, label;
  MenuNodeKind kind = MenuNodeKind::Command;
  std::optional<CommandKey> command;
  std::vector<MenuNode> children;
};
struct MenuTree { std::vector<MenuNode> roots; };
struct CommandState {
  bool enabled = false, checked = false, radio = false;
  std::optional<std::string> dynamic_label;
};
struct MenuStateEntry { std::string node_id; CommandState state; };
struct CommandStateSnapshot {
  Generation generation = 0;
  std::vector<MenuStateEntry> entries;
};
struct TextGlyph { Rect source, destination; };
struct TextRun { std::string node_id; std::vector<TextGlyph> glyphs; };
struct MenuPaintPolicy {
  Generation generation = 0;
  Rect viewport;
  std::int32_t row_height = 0, popup_gap = 0, mark_width = 0;
  TextureKey atlas;
  std::vector<TextRun> shaped_labels;
  PackedRgba8 background, selected, foreground, disabled, mark, separator;
  Rect clip;
};
struct GuiMenuRow {
  std::string id, label;
  MenuNodeKind kind = MenuNodeKind::Command;
  Rect rect;
  CommandState state;
  std::uint32_t depth = 0;
};
struct GuiMenuModel {
  Generation generation = 0;
  std::vector<GuiMenuRow> rows;
  std::optional<std::string> selected_id;
};

// Converts the immutable tree and the copied command snapshot into the
// visible rows.  The builder performs no command query and has no reference
// to the VM.
Result<GuiMenuModel> build_menu_view(const MenuTree& tree,
                                     const CommandStateSnapshot& snapshot,
                                     const MenuPaintPolicy& policy,
                                     const std::vector<std::string>& popup_path = {},
                                     const std::optional<std::string>& selected = std::nullopt);

// Paints the rows of the model into the backend neutral draw list.  The
// shaping of the labels is an input of the function.
Result<DrawList> paint_menu(const GuiMenuModel& model, const MenuPaintPolicy& policy);

} // namespace neo::gui
