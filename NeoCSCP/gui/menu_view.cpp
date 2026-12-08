#include "../include/neo/render.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace neo::gui {

// These are intentionally GUI-local staging types.  They do not become a
// public ABI until the menu contract and its product semantics are approved.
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

namespace {

Status invalid(const char* detail) { return {Status::InvalidArgument, detail}; }

bool positive(const Rect& r) {
  if (r.width <= 0 || r.height <= 0) return false;
  return static_cast<std::int64_t>(r.x) + r.width <= std::numeric_limits<std::int32_t>::max() + 1LL &&
         static_cast<std::int64_t>(r.y) + r.height <= std::numeric_limits<std::int32_t>::max() + 1LL;
}

bool add_checked(std::int32_t a, std::int32_t b, std::int32_t* out) {
  const auto value = static_cast<std::int64_t>(a) + b;
  if (value < std::numeric_limits<std::int32_t>::min() ||
      value > std::numeric_limits<std::int32_t>::max()) return false;
  *out = static_cast<std::int32_t>(value); return true;
}

bool collect(const std::vector<MenuNode>& nodes, std::uint32_t depth,
             std::unordered_set<std::string>& ids,
             std::unordered_map<std::string, const MenuNode*>& by_id) {
  if (depth > 1024U) return false;
  for (const auto& node : nodes) {
    if (node.id.empty() || !ids.insert(node.id).second) return false;
    if (node.kind == MenuNodeKind::Separator && (node.command || !node.children.empty())) return false;
    if (node.kind == MenuNodeKind::Command && (!node.children.empty() || !node.command || node.command->value.empty())) return false;
    if (node.kind == MenuNodeKind::Popup && node.command) return false;
    by_id.emplace(node.id, &node);
    if (!collect(node.children, depth + 1U, ids, by_id)) return false;
  }
  return true;
}

} // namespace

// Converts the immutable tree and copied command snapshot into stable visible
// rows.  It deliberately performs no command query and has no VM reference.
Result<GuiMenuModel> build_menu_view(const MenuTree& tree,
                                     const CommandStateSnapshot& snapshot,
                                     const MenuPaintPolicy& policy,
                                     const std::vector<std::string>& popup_path = {},
                                     const std::optional<std::string>& selected = std::nullopt) {
  if (policy.generation == 0 || snapshot.generation == 0 || policy.generation != snapshot.generation)
    return {Status{Status::StaleGeneration, "menu and paint generations differ"}, std::nullopt};
  if (!positive(policy.viewport) || policy.row_height <= 0 || policy.popup_gap < 0 || policy.mark_width < 0)
    return {invalid("menu paint policy is incomplete or invalid"), std::nullopt};

  std::unordered_set<std::string> ids;
  std::unordered_map<std::string, const MenuNode*> by_id;
  if (tree.roots.empty() || !collect(tree.roots, 0, ids, by_id))
    return {invalid("menu tree has duplicate, cyclic, or malformed nodes"), std::nullopt};
  std::unordered_map<std::string, CommandState> states;
  for (const auto& entry : snapshot.entries) {
    if (entry.node_id.empty() || !states.emplace(entry.node_id, entry.state).second ||
        by_id.find(entry.node_id) == by_id.end())
      return {invalid("command state contains an unknown or duplicate node"), std::nullopt};
  }
  for (const auto& item : by_id) {
    if (item.second->kind == MenuNodeKind::Command && states.find(item.first) == states.end())
      return {invalid("command state snapshot is missing a visible command"), std::nullopt};
  }
  const MenuNode* parent = nullptr;
  for (const auto& id : popup_path) {
    auto it = by_id.find(id);
    if (it == by_id.end() || it->second->kind != MenuNodeKind::Popup)
      return {invalid("popup path does not identify a popup"), std::nullopt};
    const auto& siblings = parent == nullptr ? tree.roots : parent->children;
    const auto found = std::find_if(siblings.begin(), siblings.end(),
                                    [&](const MenuNode& node) { return node.id == id; });
    if (found == siblings.end())
      return {invalid("popup path is not a root-to-child chain"), std::nullopt};
    parent = it->second;
  }
  if (selected && by_id.find(*selected) == by_id.end())
    return {invalid("selection does not identify a menu node"), std::nullopt};

  GuiMenuModel model;
  model.generation = snapshot.generation;
  std::int32_t y = policy.viewport.y;
  const auto append = [&](const std::vector<MenuNode>& nodes,
                          std::uint32_t depth, std::int32_t* cursor) -> bool {
    for (const auto& node : nodes) {
      std::int32_t bottom = 0;
      if (!add_checked(*cursor, policy.row_height, &bottom) ||
          static_cast<std::int64_t>(bottom) > static_cast<std::int64_t>(policy.viewport.y) + policy.viewport.height)
        return false;
      GuiMenuRow row;
      row.id = node.id; row.label = node.label; row.kind = node.kind;
      row.depth = depth; row.rect = {policy.viewport.x, *cursor, policy.viewport.width, policy.row_height};
      if (node.kind == MenuNodeKind::Command) row.state = states.at(node.id);
      if (row.state.dynamic_label) row.label = *row.state.dynamic_label;
      model.rows.push_back(std::move(row));
      *cursor = bottom;
    }
    return true;
  };
  // The first level is the visible root popup.  Nested popups are added in
  // source order only when their id is in the injected open path.
  if (!append(tree.roots, 0, &y))
    return {invalid("menu rows exceed the injected viewport"), std::nullopt};
  for (std::size_t path_index = 0; path_index < popup_path.size(); ++path_index) {
    const auto& popup_id = popup_path[path_index];
    const auto* popup = by_id.at(popup_id);
    if (policy.popup_gap > 0) {
      if (!add_checked(y, policy.popup_gap, &y)) return {invalid("popup position overflow"), std::nullopt};
    }
    if (!append(popup->children, static_cast<std::uint32_t>(path_index + 1U), &y))
      return {invalid("popup rows exceed the injected viewport"), std::nullopt};
  }
  if (selected) {
    const auto found = std::find_if(model.rows.begin(), model.rows.end(),
                                    [&](const GuiMenuRow& row) { return row.id == *selected; });
    if (found == model.rows.end())
      return {invalid("selection is not present in the visible menu model"), std::nullopt};
    model.selected_id = selected;
  }
  return {{}, std::move(model)};
}

} // namespace neo::gui
