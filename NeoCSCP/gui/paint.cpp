#include "../include/neo/render.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace neo::gui {

enum class MenuNodeKind { Popup, Command, Separator };
struct CommandState { bool enabled = false, checked = false, radio = false; std::optional<std::string> dynamic_label; };
struct GuiMenuRow { std::string id, label; MenuNodeKind kind = MenuNodeKind::Command; Rect rect; CommandState state; std::uint32_t depth = 0; };
struct GuiMenuModel { Generation generation = 0; std::vector<GuiMenuRow> rows; std::optional<std::string> selected_id; };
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

namespace {
bool positive(const Rect& r) {
  if (r.width <= 0 || r.height <= 0) return false;
  return static_cast<std::int64_t>(r.x) + r.width <= std::numeric_limits<std::int32_t>::max() + 1LL &&
         static_cast<std::int64_t>(r.y) + r.height <= std::numeric_limits<std::int32_t>::max() + 1LL;
}
bool premultiplied(PackedRgba8 c) { return c.is_premultiplied(); }
Status invalid(const char* detail) { return {Status::InvalidArgument, detail}; }

bool translated(const Rect& source, const Rect& offset, Rect* result) {
  const auto x = static_cast<std::int64_t>(source.x) + offset.x;
  const auto y = static_cast<std::int64_t>(source.y) + offset.y;
  if (x < std::numeric_limits<std::int32_t>::min() || x > std::numeric_limits<std::int32_t>::max() ||
      y < std::numeric_limits<std::int32_t>::min() || y > std::numeric_limits<std::int32_t>::max()) return false;
  *result = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), source.width, source.height};
  return positive(*result);
}
}

// Paints GUI-owned rows into the backend-neutral DrawList.  Shaping is an
// input: this function never asks an OS or backend for font metrics.
Result<DrawList> paint_menu(const GuiMenuModel& model, const MenuPaintPolicy& policy) {
  if (model.generation == 0 || policy.generation == 0 || model.generation != policy.generation)
    return {{Status::StaleGeneration, "menu model and paint policy generations differ"}, std::nullopt};
  if (!positive(policy.clip) || policy.mark_width <= 0 || policy.atlas.slot == 0 ||
      policy.atlas.generation != policy.generation)
    return {invalid("menu atlas or clip is invalid"), std::nullopt};
  if (!premultiplied(policy.background) || !premultiplied(policy.selected) ||
      !premultiplied(policy.foreground) || !premultiplied(policy.disabled) ||
      !premultiplied(policy.mark) || !premultiplied(policy.separator))
    return {invalid("menu paint colors must be premultiplied"), std::nullopt};

  std::unordered_set<std::string> runs;
  for (const auto& run : policy.shaped_labels) {
    if (run.node_id.empty() || !runs.insert(run.node_id).second)
      return {invalid("duplicate shaped text run"), std::nullopt};
    for (const auto& glyph : run.glyphs)
      if (!positive(glyph.source) || !positive(glyph.destination))
        return {invalid("font atlas glyph geometry is invalid"), std::nullopt};
  }
  std::unordered_set<std::string> model_ids;
  for (const auto& row : model.rows) {
    if (!model_ids.insert(row.id).second)
      return {invalid("menu model contains duplicate row IDs"), std::nullopt};
  }
  for (const auto& run : policy.shaped_labels)
    if (model_ids.find(run.node_id) == model_ids.end())
      return {invalid("shaped text run is not present in the menu model"), std::nullopt};
  if (model.selected_id && model_ids.find(*model.selected_id) == model_ids.end())
    return {invalid("selected menu ID is not present in the menu model"), std::nullopt};
  DrawList out; out.layout_generation = model.generation;
  out.commands.push_back({DrawKind::FillRect, policy.clip, {}, {}, Sampling::Nearest, policy.background, {}});
  out.commands.push_back({DrawKind::PushClip, policy.clip, {}, {}, Sampling::Nearest, {}, {}});
  for (const auto& row : model.rows) {
    if (!positive(row.rect)) return {invalid("menu row geometry is invalid"), std::nullopt};
    const bool enabled = row.kind != MenuNodeKind::Command || row.state.enabled;
    const auto color = model.selected_id && *model.selected_id == row.id
        ? policy.selected : (enabled ? policy.background : policy.disabled);
    out.commands.push_back({DrawKind::FillRect, row.rect, {}, {}, Sampling::Nearest, color, {}});
    if (row.kind == MenuNodeKind::Separator) {
      Rect line{row.rect.x, row.rect.y + row.rect.height / 2, row.rect.width, 1};
      out.commands.push_back({DrawKind::FillRect, line, {}, {}, Sampling::Nearest, policy.separator, {}});
      continue;
    }
    if (row.kind == MenuNodeKind::Command && (row.state.checked || row.state.radio)) {
      if (policy.mark_width > row.rect.width)
        return {invalid("menu mark width exceeds row width"), std::nullopt};
      Rect mark{row.rect.x, row.rect.y, policy.mark_width, row.rect.height};
      out.commands.push_back({DrawKind::FillRect, mark, {}, {}, Sampling::Nearest, policy.mark, {}});
    }
    auto run = std::find_if(policy.shaped_labels.begin(), policy.shaped_labels.end(),
                            [&](const TextRun& item) { return item.node_id == row.id; });
    if (run == policy.shaped_labels.end())
      return {invalid("missing GUI-shaped label run"), std::nullopt};
    DrawCommand glyphs{DrawKind::GlyphRun, {}, {}, {}, Sampling::Nearest,
                       enabled ? policy.foreground : policy.disabled, {}};
    for (const auto& glyph : run->glyphs) {
      Rect destination = glyph.destination;
      if (!translated(glyph.destination, row.rect, &destination))
        return {invalid("glyph destination translation overflow"), std::nullopt};
      glyphs.glyphs.push_back({policy.atlas, glyph.source, destination,
                               enabled ? policy.foreground : policy.disabled});
    }
    out.commands.push_back(std::move(glyphs));
  }
  out.commands.push_back({DrawKind::PopClip, {}, {}, {}, Sampling::Nearest, {}, {}});
  return {{}, std::move(out)};
}

} // namespace neo::gui
