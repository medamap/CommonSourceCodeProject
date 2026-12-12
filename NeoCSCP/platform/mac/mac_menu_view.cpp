#include "mac_screen_margin_menu.hpp"
#include "mac_mouse_settings_menu.hpp"
#include "mac_volume_menu.hpp"
#include "mac_font_dialog.hpp"
#include "mac_host_pads.hpp"
// The menu of the Mac version.
//
// The model of the menu is built by the builder of the GUI
// (neo::gui::build_menu_view) from the tree of the persistent menu data, and
// the drawing is done here: the screen of the Mac version is the whole
// picture, so the menu is a panel of the surface and its items are the
// drawing objects of the software window system.

#include "mac_menu_view.hpp"

#include "gui/menu_view.hpp"
#include "mac_menu_data.hpp"
#include "mac_menu_data_per_machine.hpp"
#include "mac_ui_scale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace neo::mac {
namespace {

Status invalid(const char* detail) { return Status{Status::InvalidArgument, detail}; }

bool rect_contains(const Rect& r, std::int32_t x, std::int32_t y) {
  if (r.width <= 0 || r.height <= 0) return false;
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

std::int32_t scale_pixels(double pixels, double scale) {
  return static_cast<std::int32_t>(std::lround(pixels * scale));
}

MacMenuMetrics menu_metrics(const Rect& viewport) {
  // The default 960x640 surface draws the 16px atlas at 32px.  The scale is
  // derived from the viewport by the scale of the Mac port
  // (mac_ui_scale.hpp), so that the rows, the glyphs and the rectangles of
  // the hit test of the menu have the same size on the same surface.
  MacMenuMetrics metrics;
  metrics.glyph_scale = neo::mac::mac_ui_scale_for_viewport(viewport);
  const auto dimension = [&](std::int32_t base) {
    return std::max(1, scale_pixels(base, metrics.glyph_scale));
  };
  metrics.row_height = dimension(metrics.row_height);
  metrics.breadcrumb_height = dimension(metrics.breadcrumb_height);
  metrics.footer_height = dimension(metrics.footer_height);
  metrics.footer_hint_height = dimension(metrics.footer_hint_height);
  metrics.mark_width = dimension(metrics.mark_width);
  metrics.scrollbar_width = dimension(metrics.scrollbar_width);
  metrics.footer_padding = dimension(metrics.footer_padding);
  metrics.button_text_inset = dimension(metrics.button_text_inset);
  return metrics;
}

// The number of the codepoints of a UTF-8 text.
std::vector<std::uint32_t> decode(const std::string& text) {
  std::vector<std::uint32_t> out;
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t codepoint = 0;
    std::size_t length = 0;
    if (lead < 0x80) {
      codepoint = lead;
      length = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      codepoint = lead & 0x1Fu;
      length = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      codepoint = lead & 0x0Fu;
      length = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      codepoint = lead & 0x07u;
      length = 4;
    } else {
      ++index;
      continue;
    }
    if (index + length > text.size()) break;
    bool valid = true;
    for (std::size_t offset = 1; offset < length; ++offset) {
      const auto next = static_cast<unsigned char>(text[index + offset]);
      if ((next & 0xC0) != 0x80) {
        valid = false;
        break;
      }
      codepoint = (codepoint << 6) | (next & 0x3Fu);
    }
    if (!valid) {
      ++index;
      continue;
    }
    out.push_back(codepoint);
    index += length;
  }
  return out;
}

} // namespace

Rect MacMenuController::panel_rect(const MacMenuMetrics& metrics, const Rect& viewport) {
  if (viewport.width <= 0) return Rect{viewport.x, viewport.y, 0, viewport.height};
  const auto preferred_width = static_cast<std::int64_t>(viewport.width) *
                               metrics.panel_width_numerator /
                               std::max(metrics.panel_width_denominator, 1);
  const auto width = std::clamp<std::int64_t>(preferred_width, 1, viewport.width);
  const std::int32_t panel_width = static_cast<std::int32_t>(width);
  // The panel is centered in the viewport, in the same way as the panel of
  // the media picker: the frame of the machine stays visible on both sides
  // of it.  The height of the panel is the height of the viewport, so the
  // panel starts at the top of the viewport.
  const std::int32_t x = viewport.x + (viewport.width - panel_width) / 2;
  return Rect{x, viewport.y, panel_width, viewport.height};
}

// The state of the menu that the builder of the GUI needs.
struct MacMenuController::Impl {
  neo::gui::MenuTree tree;
  // The command state of every command of the tree.
  std::unordered_map<std::string, bool> enabled;
  // The children of every node of the tree, in the display order.
  std::unordered_map<std::string, std::vector<std::string>> children;
  // The label of every node of the tree.
  std::unordered_map<std::string, std::string> labels;
  // The base label of every node (as built), and the label overrides
  // in force (TEM-0156), keyed by base label.
  std::unordered_map<std::string, std::string> base_labels;
  std::map<std::string, std::string> label_overrides;
  // The kind of every node of the tree.
  std::unordered_map<std::string, neo::gui::MenuNodeKind> kinds;
  // The command key of every node of the tree.
  std::unordered_map<std::string, std::string> commands;
  // The index of the node of the tree that is the level that is open.
  std::vector<std::string> level_ids;
};

MacMenuController::MacMenuController() : impl_(new Impl()) {}

MacMenuController::~MacMenuController() = default;

Result<std::unique_ptr<MacMenuController>> MacMenuController::create(
    const std::string& font_path, const std::string& locale, std::int32_t pixel_size,
    const std::string& machine) {
  auto atlas = MacFontAtlas::build(font_path,
      locale.empty() ? mac_shared_menu_charset() : mac_menu_locale_charset(locale), pixel_size);
  if (!atlas.status.ok()) return Result<std::unique_ptr<MacMenuController>>{atlas.status, std::nullopt};
  if (!atlas.value.has_value()) {
    return Result<std::unique_ptr<MacMenuController>>{
        Status{Status::Unavailable, "the atlas of the menu font is empty"}, std::nullopt};
  }

  auto controller = std::unique_ptr<MacMenuController>(new MacMenuController());
  controller->atlas_ = *atlas.value;

  // The tree of the persistent menu data.  A machine that has its own
  // registered menu gets the menu of that data; every other machine (the
  // x1turbo included) gets the menu of the shared dataset.
  std::vector<MacMenuNodeData> nodes = mac_menu_nodes_per_machine(machine);
  const auto& roots = mac_menu_root_indices_per_machine(machine);

  // TEM-0352: project the generated four-mode data to the three product modes.
  // Detach the obsolete row to preserve generated parent indices.
  for (auto& node:nodes) {
    if (node.command=="stretch_mode_fill") node.parent=-2;
    if (node.command=="stretch_mode_stretch_aspect") node.label="Aspect Stretch";
  }
  mac_project_screen_margin_menu(nodes);
  mac_project_mouse_settings_menu(nodes);
  mac_project_volume_menu(nodes);
  const auto input = std::find_if(nodes.begin(),nodes.end(),[&](const auto& n) {
    return n.label=="Input" && n.kind==MacMenuNodeKind::Popup && n.parent>=0 &&
           static_cast<std::size_t>(n.parent)<nodes.size() && nodes[n.parent].label=="Host";
  });
  if (input!=nodes.end()) {
    const int parent=static_cast<int>(input-nodes.begin());
    nodes.push_back({"mac-menu-node:host-pad-assignment","Host Gamepads",
                     MacMenuNodeKind::Command,kMacHostPadCommand,parent,99,true});
  }
  // Keep the generated tree and the existing English/Japanese nodes intact.
  const auto language = std::find_if(nodes.begin(), nodes.end(), [](const auto& node) {
    return node.id == "mac-menu-node:platform-language";
  });
  if (language != nodes.end()) {
    const int parent = static_cast<int>(language - nodes.begin());
    nodes.push_back({"mac-menu-node:ui-locale-zh", "Chinese", MacMenuNodeKind::Command,
                     "ui_locale_zh", parent, 3, true});
    nodes.push_back({"mac-menu-node:ui-locale-ko", "Korean", MacMenuNodeKind::Command,
                     "ui_locale_ko", parent, 4, true});
    nodes.push_back({"mac-menu-node:ui-locale-fr", "French", MacMenuNodeKind::Command,
                     "ui_locale_fr", parent, 5, true});
    nodes.push_back({"mac-menu-node:ui-locale-es", "Spanish", MacMenuNodeKind::Command,
                     "ui_locale_es", parent, 6, true});
    nodes.push_back({"mac-menu-node:font-dialog", "UI Font", MacMenuNodeKind::Command,
                     kMacFontDialogCommand, parent, 7, true});
  }
  // Detached generated margin subtrees must also be absent from the state
  // snapshot: the GUI builder rejects states for nodes outside its tree.
  std::vector<bool> reachable(nodes.size(), false);
  std::function<void(int)> visit = [&](int parent) {
    reachable[static_cast<std::size_t>(parent)] = true;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      if (nodes[i].parent == parent) visit(static_cast<int>(i));
    }
  };
  for (const int root : roots) visit(root);
  std::vector<neo::gui::MenuNode> built(nodes.size());
  for (std::size_t index = 0; index < nodes.size(); ++index) {
    if (!reachable[index]) continue;
    const MacMenuNodeData& node = nodes[index];
    built[index].id = node.id;
    built[index].label = node.label;
    if (node.kind == MacMenuNodeKind::Popup) {
      built[index].kind = neo::gui::MenuNodeKind::Popup;
    } else if (node.kind == MacMenuNodeKind::Separator) {
      built[index].kind = neo::gui::MenuNodeKind::Separator;
    } else {
      built[index].kind = neo::gui::MenuNodeKind::Command;
      built[index].command = neo::CommandKey{node.command};
    }
    controller->impl_->enabled[node.id] = node.enabled;
    controller->impl_->labels[node.id] = node.label;
    controller->impl_->base_labels[node.id] = node.label;
    controller->impl_->kinds[node.id] = built[index].kind;
    controller->impl_->commands[node.id] = node.command;
  }
  for (std::size_t index = 0; index < nodes.size(); ++index) {
    if (!reachable[index]) continue;
    const MacMenuNodeData& node = nodes[index];
    if (node.parent < 0) continue;
    controller->impl_->children[nodes[static_cast<std::size_t>(node.parent)].id].push_back(node.id);
  }
  // The children are appended in the order of the table, and the table is in
  // the ordinal order of the proposal.
  // The tree is built with the children of every node, so the recursion
  // below walks the table from the leaves to the roots.
  std::function<neo::gui::MenuNode(const std::string&)> make = [&](const std::string& id) {
      neo::gui::MenuNode node;
      const auto found = std::find_if(nodes.begin(), nodes.end(),
                                       [&](const MacMenuNodeData& item) { return item.id == id; });
      if (found == nodes.end()) return node;
      node.id = found->id;
      node.label = found->label;
      if (found->kind == MacMenuNodeKind::Popup) {
        node.kind = neo::gui::MenuNodeKind::Popup;
      } else if (found->kind == MacMenuNodeKind::Separator) {
        node.kind = neo::gui::MenuNodeKind::Separator;
      } else {
        node.kind = neo::gui::MenuNodeKind::Command;
        node.command = neo::CommandKey{found->command};
      }
      const auto children = controller->impl_->children.find(id);
      if (children != controller->impl_->children.end()) {
        for (const auto& child : children->second) node.children.push_back(make(child));
      }
      return node;
  };
  for (const auto root : roots) {
    if (root < 0 || static_cast<std::size_t>(root) >= nodes.size()) continue;
    controller->impl_->tree.roots.push_back(make(nodes[static_cast<std::size_t>(root)].id));
  }

  return Result<std::unique_ptr<MacMenuController>>{Status{}, std::move(controller)};
}

std::vector<std::pair<std::string, std::string>> MacMenuController::items() const {
  std::vector<std::pair<std::string, std::string>> out;
  std::function<void(const neo::gui::MenuNode&)> walk = [&](const neo::gui::MenuNode& node) {
    out.emplace_back(node.label, node.command.has_value() ? node.command->value : std::string());
    for (const auto& child : node.children) walk(child);
  };
  for (const auto& root : impl_->tree.roots) walk(root);
  return out;
}

void MacMenuController::select(const std::string& id) {
  if (id.empty()) return;
  if (impl_->labels.find(id) == impl_->labels.end()) return;
  selected_id_ = id;
  follow_selection_ = true;
}

std::vector<std::string> MacMenuController::current_level_ids() const {
  std::vector<std::string> ids;
  if (open_path_.empty()) {
    for (const auto& root : impl_->tree.roots) ids.push_back(root.id);
    return ids;
  }
  const auto children = impl_->children.find(open_path_.back());
  if (children == impl_->children.end()) return ids;
  ids = children->second;
  return ids;
}

void MacMenuController::move_selection(std::int32_t delta) {
  if (delta == 0) return;
  const std::vector<std::string> level = current_level_ids();
  if (level.empty()) return;
  const auto is_separator = [&](const std::string& id) {
    const auto kind = impl_->kinds.find(id);
    return kind != impl_->kinds.end() && kind->second == neo::gui::MenuNodeKind::Separator;
  };
  // The index of the selection in the level: the level has no selection when
  // the index is the size of the level.
  std::size_t index = level.size();
  for (std::size_t i = 0; i < level.size(); ++i) {
    if (level[i] == selected_id_) {
      index = i;
      break;
    }
  }
  const std::size_t count = level.size();
  // The direction of the movement: the movement to the top of the level goes
  // to the first row when there is no selection.
  const bool upwards = delta < 0;
  if (index == count) {
    index = upwards ? count : 0;
  } else {
    const std::int64_t moved = static_cast<std::int64_t>(index) + delta;
    if (moved < 0) {
      index = 0;
    } else if (static_cast<std::size_t>(moved) >= count) {
      index = count - 1u;
    } else {
      index = static_cast<std::size_t>(moved);
    }
  }
  // The movement skips the separators.
  for (std::size_t step = 0; step < count; ++step) {
    if (!is_separator(level[index])) {
      selected_id_ = level[index];
      follow_selection_ = true;
      return;
    }
    if (upwards) {
      index = (index == 0) ? count - 1u : index - 1u;
    } else {
      index = (index + 1u >= count) ? 0u : index + 1u;
    }
  }
}

MacMenuItemKind MacMenuController::item_kind_of(const std::string& id) const {
  const std::string command = command_of(id);
  if (command.empty()) return MacMenuItemKind::kCommand;
  MacMenuItemKind kind = MacMenuItemKind::kCommand;
  if (item_kind_hook_ && item_kind_hook_(command, &kind)) return kind;
  // Without the hook of the kinds, the radio flag of the state hook is the
  // only kind the menu knows.
  if (state_hook_) {
    bool radio = false;
    (void)state_hook_(command, &radio);
    if (radio) return MacMenuItemKind::kRadio;
  }
  return MacMenuItemKind::kCommand;
}

bool MacMenuController::item_is_stateful(const std::string& id) const {
  const MacMenuItemKind kind = item_kind_of(id);
  return kind == MacMenuItemKind::kCheck || kind == MacMenuItemKind::kRadio ||
         kind == MacMenuItemKind::kSelect;
}

bool MacMenuController::open_popup(const std::string& id) {
  const auto kind = impl_->kinds.find(id);
  if (kind == impl_->kinds.end()) return false;
  if (kind->second != neo::gui::MenuNodeKind::Popup) return false;
  // The path of the open submenus is a chain: the new submenu is opened
  // under the one that is open, that is, under the deepest open popup.
  // (The chain was once required to contain the new submenu under every
  // open popup at once, which made any third level unopenable: a submenu
  // is a child of its own parent only.  TEM-0161 corrects this so the
  // platform menu's Display > Filter level, and the existing third
  // levels such as Host > Screen > icon sizes, can open.)
  if (!open_path_.empty()) {
    const auto children = impl_->children.find(open_path_.back());
    if (children == impl_->children.end()) return false;
    if (std::find(children->second.begin(), children->second.end(), id) ==
        children->second.end()) {
      return false;
    }
  }
  std::vector<std::string> path = open_path_;
  path.push_back(id);
  open_path_ = path;
  scroll_offset_ = 0;
  follow_selection_ = true;
  return true;
}

std::string MacMenuController::command_of(const std::string& id) const {
  const auto found = impl_->commands.find(id);
  if (found == impl_->commands.end()) return std::string();
  return found->second;
}

std::string MacMenuController::node_id_for_command(const std::string& command) const {
  if (command.empty()) return std::string();
  for (const auto& entry : impl_->commands) {
    if (entry.second == command) return entry.first;
  }
  return std::string();
}

std::string MacMenuController::popup_id_by_label(const std::string& label) const {
  for (const auto& root : impl_->tree.roots) {
    if (root.kind == neo::gui::MenuNodeKind::Popup && root.label == label) {
      return root.id;
    }
  }
  return std::string();
}

std::string MacMenuController::root_popup_id_for_command(
    const std::string& command) const {
  if (command.empty()) return std::string();
  // The command of a node of the tree.  A command that appears in several
  // nodes (the same command in two popups) belongs to the first popup that
  // carries it, the one that is the first in the display order.
  std::function<bool(const neo::gui::MenuNode&)> has_command =
      [&](const neo::gui::MenuNode& node) {
        if (node.command.has_value() && node.command->value == command) return true;
        for (const auto& child : node.children) {
          if (has_command(child)) return true;
        }
        return false;
      };
  for (const auto& root : impl_->tree.roots) {
    if (root.kind != neo::gui::MenuNodeKind::Popup) continue;
    if (has_command(root)) return root.id;
  }
  return std::string();
}

std::vector<std::pair<std::string, std::string>> MacMenuController::current_level_items()
    const {
  std::vector<std::pair<std::string, std::string>> items;
  for (const std::string& id : current_level_ids()) {
    const auto label = impl_->labels.find(id);
    const auto command = impl_->commands.find(id);
    items.emplace_back(label != impl_->labels.end() ? label->second : id,
                        command != impl_->commands.end() ? command->second
                                                        : std::string());
  }
  return items;
}

void MacMenuController::activate(const std::string& id) {
  if (!click_hook_) return;
  const std::string command = command_of(id);
  if (command.empty()) return;
  if (command_state_hook_) {
    bool enabled = true;
    bool checked = false;
    bool radio = false;
    std::optional<std::string> dyn;
    if (command_state_hook_(command, &enabled, &checked, &radio, &dyn) && !enabled) {
      return;
    }
  }
  click_hook_(command);
}

bool MacMenuController::activate_item(const std::string& id) {
  if (id.empty()) return false;
  // An item that opens a submenu opens it: the menu stays open and shows the
  // items of the submenu.
  if (open_popup(id)) return true;
  if (!is_row_enabled(id)) return false;
  activate(id);
  // An item that carries a state changes the state of the configuration and
  // the menu stays open, so that the new state is seen in place.  A command
  // is performed and the menu is closed, as before.
  const auto command = command_of(id);
  if (item_is_stateful(id) || command == "screen_margin_dialog" ||
      command == "mouse_settings_dialog" || command == kMacVolumeDialogCommand ||
      command == kMacFontDialogCommand || command == kMacHostPadCommand) return true;
  cancel();
  return false;
}

bool MacMenuController::activate_selected() {
  if (selected_id_.empty()) return false;
  return activate_item(selected_id_);
}

std::uint64_t MacMenuController::state_fingerprint() const {
  // The fingerprint is the state of every command of the tree: the checked
  // flag and the radio flag of every item.
  std::uint64_t hash = 14695981039346656037ull;
  auto mix_u64 = [&hash](std::uint64_t value) {
    hash ^= value;
    hash *= 1099511628211ull;
  };
  auto mix_str = [&mix_u64](const std::string& text) {
    mix_u64(static_cast<std::uint64_t>(text.size()));
    for (const char c : text) mix_u64(static_cast<std::uint64_t>(static_cast<unsigned char>(c)));
  };
  for (const auto& entry : impl_->commands) {
    const std::string& command = entry.second;
    if (command.empty()) continue;
    bool enabled = true;
    bool checked = false;
    bool radio = false;
    std::optional<std::string> dyn;
    // The fingerprint must see the same state the drawing sees.  The drawing
    // (the snapshot in draw()) asks the command state hook first and falls
    // back to the state hook when the hook does not answer the command; the
    // hook of the shell answers only the media, state and drive/monitor type
    // commands, so without the same fallback here the states of the other
    // commands (the Control family) never entered the fingerprint, and a
    // flip of their state did not repaint the menu until the selection moved.
    bool overridden = false;
    if (command_state_hook_) {
      overridden = command_state_hook_(command, &enabled, &checked, &radio, &dyn);
    }
    if (!overridden && state_hook_) {
      checked = state_hook_(command, &radio);
    }
    mix_str(command);
    mix_u64(enabled ? 1u : 0u);
    mix_u64(checked ? 1u : 0u);
    mix_u64(radio ? 1u : 0u);
    if (dyn.has_value()) mix_str(*dyn);
  }
  for (const auto& pair : impl_->label_overrides) {
    mix_str(pair.first);
    mix_str(pair.second);
  }
  return hash;
}

void MacMenuController::set_label_overrides(
    const std::map<std::string, std::string>& overrides) {
  impl_->label_overrides = overrides;
  std::function<void(neo::gui::MenuNode&)> apply =
      [&](neo::gui::MenuNode& node) {
        const auto base = impl_->base_labels.find(node.id);
        if (base != impl_->base_labels.end()) {
          const auto hit = overrides.find(base->second);
          node.label = hit != overrides.end() ? hit->second : base->second;
          impl_->labels[node.id] = node.label;
        }
        for (auto& child : node.children) apply(child);
      };
  for (auto& root : impl_->tree.roots) apply(root);
}

void MacMenuController::open_root() {
  open_path_.clear();
  selected_id_.clear();
  scroll_offset_ = 0;
  follow_selection_ = true;
  visible_ = true;
}

void MacMenuController::go_back() {
  if (!open_path_.empty()) {
    close_popup();
    selected_id_.clear();
  } else {
    cancel();
  }
}

void MacMenuController::cancel() {
  open_path_.clear();
  selected_id_.clear();
  scroll_offset_ = 0;
  follow_selection_ = true;
  visible_ = false;
}

void MacMenuController::close_popup() {
  if (open_path_.empty()) return;
  open_path_.pop_back();
  scroll_offset_ = 0;
  follow_selection_ = true;
}

void MacMenuController::scroll(std::int32_t lines) {
  if (lines == 0) return;
  // Scroll intents are in rows, whereas the menu's drawing offset is in
  // surface pixels. Use the current scaled row height, like the picker
  // when it lays out an offset expressed in rows.
  const std::int64_t next = static_cast<std::int64_t>(scroll_offset_) +
                            static_cast<std::int64_t>(lines) * metrics_.row_height;
  scroll_offset_ = static_cast<std::int32_t>(std::clamp<std::int64_t>(
      next, 0, std::numeric_limits<std::int32_t>::max()));
  // Manual scrolling must not be pulled back to the selected row.
  follow_selection_ = false;
}

std::string MacMenuController::breadcrumb() const {
  std::string text = "Root";
  for (const auto& id : open_path_) {
    const auto label = impl_->labels.find(id);
    if (label == impl_->labels.end()) continue;
    text += " > ";
    text += label->second;
  }
  return text;
}

std::string MacMenuController::row_at(std::int32_t x, std::int32_t y) const {
  for (const auto& row : rows_) {
    if (x < row.rect.x || x >= row.rect.x + row.rect.width) continue;
    if (y < row.rect.y || y >= row.rect.y + row.rect.height) continue;
    return row.id;
  }
  return std::string();
}

bool MacMenuController::is_row_enabled(const std::string& id) const {
  for (const auto& row : rows_) {
    if (row.id == id) return row.enabled;
  }
  const auto found = impl_->enabled.find(id);
  if (found != impl_->enabled.end()) return found->second;
  return false;
}

MacMenuHitResult MacMenuController::hit_test(std::int32_t x, std::int32_t y) const {
  MacMenuHitResult res;
  if (!visible_) return res;
  if (rect_contains(back_button_rect_, x, y)) {
    res.kind = MacMenuHitKind::BackButton;
    return res;
  }
  if (rect_contains(cancel_button_rect_, x, y)) {
    res.kind = MacMenuHitKind::CancelButton;
    return res;
  }
  const std::string row = row_at(x, y);
  if (!row.empty()) {
    res.kind = MacMenuHitKind::Row;
    res.row_id = row;
    return res;
  }
  if (!rect_contains(panel_rect_, x, y)) {
    res.kind = MacMenuHitKind::OutsidePanel;
    return res;
  }
  res.kind = MacMenuHitKind::None;
  return res;
}

Result<std::shared_ptr<const DrawList>> MacMenuController::draw(Generation generation,
                                                                const TextureKey& atlas,
                                                                const Rect& viewport) const {
  if (generation == 0) {
    return Result<std::shared_ptr<const DrawList>>{
        invalid("the generation of the menu is zero"), std::nullopt};
  }
  if (atlas.slot == 0 || atlas.generation != generation) {
    return Result<std::shared_ptr<const DrawList>>{
        invalid("the atlas of the menu does not match the surface"), std::nullopt};
  }
  if (viewport.width <= 0 || viewport.height <= 0) {
    return Result<std::shared_ptr<const DrawList>>{
        invalid("the viewport of the menu is empty"), std::nullopt};
  }
  if (!visible_) {
    rows_.clear();
    panel_rect_ = Rect{};
    back_button_rect_ = Rect{};
    cancel_button_rect_ = Rect{};
    auto empty = std::make_shared<DrawList>();
    empty->layout_generation = generation;
    return Result<std::shared_ptr<const DrawList>>{Status{}, empty};
  }

  const std::int32_t previous_row_height = metrics_.row_height;
  metrics_ = menu_metrics(viewport);
  const Rect panel = panel_rect(metrics_, viewport);
  const std::int32_t width = panel.width;
  const std::int32_t footer_h = metrics_.footer_height;
  const std::int32_t hint_h = metrics_.footer_hint_height;
  const Rect crumb{panel.x, panel.y, width, metrics_.breadcrumb_height};
  const Rect footer{panel.x, panel.y + panel.height - footer_h - hint_h, width,
                    footer_h};
  const Rect hint{panel.x, footer.y + footer_h, width, hint_h};
  const Rect items{panel.x, panel.y + metrics_.breadcrumb_height, width,
                   panel.height - metrics_.breadcrumb_height - footer_h - hint_h};
  if (items.height <= 0) {
    return Result<std::shared_ptr<const DrawList>>{
        invalid("the panel of the menu has no room for the items"), std::nullopt};
  }
  panel_rect_ = panel;
  const std::int32_t pad = std::min({metrics_.footer_padding, (footer_h - 1) / 2,
                                     std::max(0, (width - 2) / 3)});
  const std::int32_t btn_h = footer_h - pad * 2;
  const std::int32_t half_w = (width - pad * 3) / 2;
  back_button_rect_ = Rect{footer.x + pad, footer.y + pad, half_w, btn_h};
  cancel_button_rect_ = Rect{footer.x + pad * 2 + half_w, footer.y + pad,
                             width - pad * 3 - half_w, btn_h};

  // The snapshot of the command state: every command of the tree has an
  // entry, as the builder of the GUI requires.
  neo::gui::CommandStateSnapshot snapshot;
  snapshot.generation = generation;
  for (const auto& entry : impl_->enabled) {
    neo::gui::MenuStateEntry state;
    state.node_id = entry.first;
    state.state.enabled = entry.second;
    const std::string command = command_of(entry.first);
    bool overridden = false;
    if (command_state_hook_ && !command.empty()) {
      overridden = command_state_hook_(command, &state.state.enabled, &state.state.checked,
                                       &state.state.radio, &state.state.dynamic_label);
    }
    if (!overridden && state_hook_ && !command.empty()) {
      bool radio = false;
      state.state.checked = state_hook_(command, &radio);
      state.state.radio = radio;
    }
    snapshot.entries.push_back(state);
  }

  // The builder of the GUI needs a viewport that holds every row of the
  // model: the roots and the rows of the open submenus.
  std::int64_t model_rows = static_cast<std::int64_t>(impl_->tree.roots.size());
  for (const auto& id : open_path_) {
    const auto children = impl_->children.find(id);
    if (children == impl_->children.end()) continue;
    model_rows += static_cast<std::int64_t>(children->second.size());
  }
  const std::int32_t model_height =
      static_cast<std::int32_t>(std::min<std::int64_t>(
          model_rows * metrics_.row_height + static_cast<std::int64_t>(open_path_.size()) * metrics_.row_height,
          1 << 20));

  neo::gui::MenuPaintPolicy policy;
  policy.generation = generation;
  policy.viewport = Rect{viewport.x, viewport.y, width, model_height};
  policy.row_height = metrics_.row_height;
  policy.popup_gap = 0;
  policy.mark_width = metrics_.mark_width;
  policy.atlas = atlas;
  policy.background = colors_.panel;
  policy.selected = colors_.selected;
  policy.foreground = colors_.foreground;
  policy.disabled = colors_.disabled;
  policy.mark = colors_.hierarchy;
  policy.separator = colors_.separator;
  policy.clip = panel;

  // The selection is only passed to the builder when the item is in the
  // model: the builder rejects a selection that is not visible.
  std::optional<std::string> selected;
  if (!selected_id_.empty() && impl_->labels.find(selected_id_) != impl_->labels.end()) {
    bool visible = false;
    for (const auto& root : impl_->tree.roots) {
      if (root.id == selected_id_) visible = true;
    }
    for (const auto& open : open_path_) {
      const auto children = impl_->children.find(open);
      if (children == impl_->children.end()) continue;
      for (const auto& child : children->second) {
        if (child == selected_id_) visible = true;
      }
    }
    if (visible) selected = selected_id_;
  }
  const auto model = neo::gui::build_menu_view(impl_->tree, snapshot, policy, open_path_, selected);
  if (!model.status.ok() || !model.value.has_value()) {
    return Result<std::shared_ptr<const DrawList>>{
        model.status.ok() ? Status{Status::Unavailable, "the model of the menu is empty"}
                           : model.status,
        std::nullopt};
  }
  const neo::gui::GuiMenuModel& gui = *model.value;

  // The level that is open: the rows of the depth of the open path.
  const auto depth = static_cast<std::uint32_t>(open_path_.size());
  std::vector<const neo::gui::GuiMenuRow*> level;
  for (const auto& row : gui.rows) {
    if (row.depth == depth) level.push_back(&row);
  }

  // The scroll of the panel: the offset is clamped to the content.
  const std::int64_t content = static_cast<std::int64_t>(level.size()) * metrics_.row_height;
  const std::int32_t max_offset =
      content > items.height ? static_cast<std::int32_t>(content - items.height) : 0;
  // Keep the same place in the list when the height of a row changes.
  const std::int64_t resized_offset =
      static_cast<std::int64_t>(scroll_offset_) * metrics_.row_height / previous_row_height;
  std::int32_t offset =
      static_cast<std::int32_t>(std::min<std::int64_t>(resized_offset, max_offset));
  // A new selection resumes following after the user scrolls away from it.
  if (follow_selection_ && !selected_id_.empty()) {
    for (std::size_t index = 0; index < level.size(); ++index) {
      if (level[index]->id != selected_id_) continue;
      const std::int64_t top = static_cast<std::int64_t>(index) * metrics_.row_height;
      const std::int64_t bottom = top + metrics_.row_height;
      if (top < offset) {
        offset = static_cast<std::int32_t>(top);
      } else if (bottom > static_cast<std::int64_t>(offset) + items.height) {
        offset = static_cast<std::int32_t>(bottom - items.height);
      }
      break;
    }
  }
  offset = std::clamp<std::int32_t>(offset, 0, max_offset);
  scroll_offset_ = offset;

  // The draw list.
  auto list = std::make_shared<DrawList>();
  list->layout_generation = generation;
  list->commands.push_back({DrawKind::FillRect, panel, {}, {}, Sampling::Nearest, colors_.panel, {}});
  list->commands.push_back({DrawKind::PushClip, panel, {}, {}, Sampling::Nearest, {}, {}});
  list->commands.push_back(
      {DrawKind::FillRect, crumb, {}, {}, Sampling::Nearest, colors_.breadcrumb, {}});

  const auto scaled = [&](double pixels) { return scale_pixels(pixels, metrics_.glyph_scale); };
  const std::int32_t line_height = scaled(atlas_->line_height());

  // The text of one run: the glyphs of the atlas, placed on the pen.
  const auto text_run = [&](const std::string& text, const Rect& box, std::int32_t inset,
                            PackedRgba8 tint) {
    DrawCommand run{DrawKind::GlyphRun, {}, {}, {}, Sampling::Nearest, tint, {}};
    const std::int32_t x = box.x + inset;
    const std::int32_t y = box.y + (box.height - line_height) / 2;
    std::int32_t pen = 0;
    for (const auto codepoint : decode(text)) {
      const MacFontGlyph& glyph = atlas_->glyph(codepoint);
      if (glyph.source.width > 0 && glyph.source.height > 0) {
        const std::int32_t left = pen + glyph.offset_left;
        const std::int32_t top = atlas_->ascent() - glyph.offset_up;
        const Rect destination{x + scaled(left), y + scaled(top),
                               std::max(1, scaled(left + glyph.source.width) - scaled(left)),
                               std::max(1, scaled(top + glyph.source.height) - scaled(top))};
        run.glyphs.push_back({atlas, glyph.source, destination, tint});
      }
      pen += glyph.advance > 0 ? glyph.advance : 8;
    }
    list->commands.push_back(std::move(run));
  };

  // A text run that shrinks to fit its box when the text is wider than the
  // box (the key-hint line of the footer is longer than the panel at the
  // menu's glyph scale).  The shrink factor is derived from the measured
  // advances, so the line stays whole at any glyph scale.
  const auto text_run_fit = [&](const std::string& text, const Rect& box, std::int32_t inset,
                                PackedRgba8 tint) {
    const auto codepoints = decode(text);
    std::int32_t pen_total = 0;
    for (const auto codepoint : codepoints) {
      const MacFontGlyph& glyph = atlas_->glyph(codepoint);
      pen_total += glyph.advance > 0 ? glyph.advance : 8;
    }
    const std::int32_t available = box.width - inset;
    double fit_scale = metrics_.glyph_scale;
    if (pen_total > 0 && available > 0 && scaled(pen_total) > available) {
      fit_scale = metrics_.glyph_scale * static_cast<double>(available) / scaled(pen_total);
    }
    const auto scaled_fit = [&](double pixels) { return scale_pixels(pixels, fit_scale); };
    const std::int32_t fit_line_height = scaled_fit(atlas_->line_height());
    DrawCommand run{DrawKind::GlyphRun, {}, {}, {}, Sampling::Nearest, tint, {}};
    const std::int32_t x = box.x + inset;
    const std::int32_t y = box.y + (box.height - fit_line_height) / 2;
    std::int32_t pen = 0;
    for (const auto codepoint : codepoints) {
      const MacFontGlyph& glyph = atlas_->glyph(codepoint);
      if (glyph.source.width > 0 && glyph.source.height > 0) {
        const std::int32_t left = pen + glyph.offset_left;
        const std::int32_t top = atlas_->ascent() - glyph.offset_up;
        const Rect destination{x + scaled_fit(left), y + scaled_fit(top),
                               std::max(1, scaled_fit(left + glyph.source.width) - scaled_fit(left)),
                               std::max(1, scaled_fit(top + glyph.source.height) - scaled_fit(top))};
        run.glyphs.push_back({atlas, glyph.source, destination, tint});
      }
      pen += glyph.advance > 0 ? glyph.advance : 8;
    }
    list->commands.push_back(std::move(run));
  };

  // The breadcrumb: the path that is open, in the colour of the hierarchy.
  text_run(breadcrumb(), crumb, metrics_.mark_width, colors_.hierarchy);

  // The items of the level that is open (clipped to the scrollable items region).
  const std::int32_t scrollbar_width = std::min(metrics_.scrollbar_width, items.width - 1);
  const Rect row_clip{items.x, items.y, items.width - scrollbar_width, items.height};
  list->commands.push_back({DrawKind::PushClip, row_clip, {}, {}, Sampling::Nearest, {}, {}});
  rows_.clear();
  for (std::size_t index = 0; index < level.size(); ++index) {
    const neo::gui::GuiMenuRow& row = *level[index];
    const std::int32_t top = items.y + static_cast<std::int32_t>(index) * metrics_.row_height - offset;
    if (top + metrics_.row_height <= items.y) continue;
    if (top >= items.y + items.height) break;

    const bool hierarchy = row.kind == neo::gui::MenuNodeKind::Popup;
    const bool enabled = row.kind != neo::gui::MenuNodeKind::Command || row.state.enabled;
    const bool selected = gui.selected_id.has_value() && *gui.selected_id == row.id;
    const Rect rect{items.x, top, row_clip.width, metrics_.row_height};

    // The state of the item: the mark of the row is drawn from the state
    // hook of the menu.  The kind of the item decides which mark is drawn:
    // a radio item shows a bullet, a check item shows a tick and a select
    // item shows the arrow of a selector.
    const MacMenuItemKind item_kind = item_kind_of(row.id);
    const bool checked = row.state.checked;
    const bool radio = row.state.radio || item_kind == MacMenuItemKind::kRadio;

    MacMenuRowInfo info;
    info.id = row.id;
    info.label = row.label;
    info.hierarchy = hierarchy;
    info.enabled = enabled;
    info.depth = row.depth;
    info.checked = checked;
    info.radio = radio;
    info.item_kind = item_kind;
    const auto visible_top = std::max(top, items.y);
    const auto visible_bottom = std::min(top + rect.height, items.y + items.height);
    info.rect = Rect{rect.x, visible_top, rect.width, visible_bottom - visible_top};
    rows_.push_back(info);

    list->commands.push_back(
        {DrawKind::FillRect, rect, {}, {}, Sampling::Nearest,
         selected ? colors_.selected : colors_.panel, {}});
    if (row.kind == neo::gui::MenuNodeKind::Separator) {
      const Rect line{rect.x, rect.y + rect.height / 2, rect.width, 1};
      list->commands.push_back(
          {DrawKind::FillRect, line, {}, {}, Sampling::Nearest, colors_.separator, {}});
      continue;
    }
    // The mark of the item in the mark column.
    //
    // The marks follow the origin of the Windows reference: a radio group
    // shows a bullet on its member that is selected, and a check item shows
    // a tick when it is checked.  A select item shows the arrow of a
    // selector, because its value cycles.
    {
      const std::int32_t mark_x = rect.x + std::max(1, metrics_.mark_width / 8);
      const std::int32_t mark_w = metrics_.mark_width;
      const std::int32_t mark_h = metrics_.row_height;
      if (item_kind == MacMenuItemKind::kRadio && checked) {
        const std::int32_t dot = std::max(2, mark_w / 4);
        const Rect bullet{mark_x + (mark_w - dot) / 2, rect.y + (mark_h - dot) / 2, dot, dot};
        list->commands.push_back(
            {DrawKind::FillRect, bullet, {}, {}, Sampling::Nearest, colors_.hierarchy, {}});
      } else if (item_kind == MacMenuItemKind::kCheck && checked) {
        // The tick of a check item: the squares of the two arms of the tick.
        const std::int32_t unit = std::max(2, mark_w / 8);
        const std::int32_t left = mark_x + std::max(0, (mark_w - unit * 5) / 2);
        const std::int32_t top = rect.y + (mark_h - unit * 4) / 2;
        const std::int32_t steps[5][2] = {{0, 2}, {1, 3}, {2, 2}, {3, 1}, {4, 0}};
        for (const auto& step : steps) {
          list->commands.push_back(
              {DrawKind::FillRect, Rect{left + step[0] * unit, top + step[1] * unit, unit, unit},
               {}, {}, Sampling::Nearest, colors_.foreground, {}});
        }
      } else if (item_kind == MacMenuItemKind::kSelect) {
        // The arrow of a selector: the rows grow to the right.
        const std::int32_t unit = std::max(1, mark_w / 8);
        for (std::int32_t step = 0; step < 4; ++step) {
          list->commands.push_back(
              {DrawKind::FillRect,
               Rect{mark_x, rect.y + mark_h / 2 - unit * 2 + step * unit, unit * (step + 1), unit},
               {}, {}, Sampling::Nearest, colors_.foreground, {}});
        }
      }
    }
    // The colour of the label: the selection wins, then the grey of an item
    // that is not available, then the yellow of the hierarchy.
    PackedRgba8 tint = colors_.foreground;
    if (!selected) {
      if (!enabled) tint = colors_.disabled;
      else if (hierarchy) tint = colors_.hierarchy;
    }
    const std::string label = hierarchy ? "> " + row.label : row.label;
    text_run(label, rect, metrics_.mark_width, tint);
  }
  list->commands.push_back({DrawKind::PopClip, {}, {}, {}, Sampling::Nearest, {}, {}});

  // The scroll bar: it is drawn when the items do not fit in the panel.
  if (max_offset > 0 && scrollbar_width > 0) {
    const Rect track{items.x + row_clip.width, items.y, scrollbar_width, items.height};
    list->commands.push_back(
        {DrawKind::FillRect, track, {}, {}, Sampling::Nearest, colors_.scrollbar_track, {}});
    const auto thumb = static_cast<std::int32_t>(
        std::max<std::int64_t>(1, static_cast<std::int64_t>(items.height) * items.height / content));
    const std::int32_t travel = items.height - thumb;
    const std::int32_t position =
        static_cast<std::int32_t>(static_cast<std::int64_t>(travel) * offset / max_offset);
    const Rect thumb_rect{track.x, track.y + position, track.width, thumb};
    list->commands.push_back(
        {DrawKind::FillRect, thumb_rect, {}, {}, Sampling::Nearest, colors_.scrollbar_thumb, {}});
  }

  // Fixed [BACK] / [CANCEL] footer bar at the bottom of the panel
  // (Android custom_dialog_layout.xml backButton / cancelButton parity).
  list->commands.push_back(
      {DrawKind::FillRect, footer, {}, {}, Sampling::Nearest, colors_.footer, {}});
  const Rect divider{footer.x, footer.y, footer.width, 1};
  list->commands.push_back(
      {DrawKind::FillRect, divider, {}, {}, Sampling::Nearest, colors_.separator, {}});
  list->commands.push_back(
      {DrawKind::FillRect, back_button_rect_, {}, {}, Sampling::Nearest, colors_.button, {}});
  list->commands.push_back(
      {DrawKind::FillRect, cancel_button_rect_, {}, {}, Sampling::Nearest, colors_.button, {}});
  const PackedRgba8 back_tint = open_path_.empty() ? colors_.foreground : colors_.hierarchy;
  text_run("[BACK]", back_button_rect_, metrics_.button_text_inset, back_tint);
  text_run("[CANCEL]", cancel_button_rect_, metrics_.button_text_inset, colors_.foreground);

  // The key-hint line under the buttons (TEM-0160, the text is the one the
  // boss wrote).  The fixed footer strings live here in the drawing; when
  // the locale string table of TEM-0156 arrives, this line moves there with
  // [BACK] / [CANCEL].
  list->commands.push_back(
      {DrawKind::FillRect, hint, {}, {}, Sampling::Nearest, colors_.footer, {}});
  text_run_fit("[\u2191] UP [\u2193] DOWN [Enter] SELECT [BS] BACK", hint,
               metrics_.button_text_inset, colors_.disabled);

  list->commands.push_back({DrawKind::PopClip, {}, {}, {}, Sampling::Nearest, {}, {}});
  return Result<std::shared_ptr<const DrawList>>{Status{}, list};
}

} // namespace neo::mac
