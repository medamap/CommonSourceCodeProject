#include "board_input.hpp"

namespace neo::gui {
namespace {
bool contains(const Rect& r, std::int32_t x, std::int32_t y) {
  return r.width > 0 && r.height > 0 && x >= r.x && y >= r.y &&
      static_cast<std::int64_t>(x) < static_cast<std::int64_t>(r.x) + r.width &&
      static_cast<std::int64_t>(y) < static_cast<std::int64_t>(r.y) + r.height;
}
}

BoardInputController::BoardInputController(const BoardDocument& document,
                                           const BoardTransform& transform,
                                           Generation binding_generation)
    : document_(document), transform_(transform), binding_generation_(binding_generation) {}

const BoardInputController::Binding* BoardInputController::hit(
    std::int32_t board_x, std::int32_t board_y) const {
  static thread_local Binding binding;
  for (auto region = document_.hit_regions.rbegin(); region != document_.hit_regions.rend(); ++region) {
    const BoardLayer* layer = nullptr;
    for (const BoardLayer& candidate : document_.layers) {
      if (candidate.id == region->placement_id) { layer = &candidate; break; }
    }
    if (layer == nullptr || !layer->enabled || !contains(layer->destination, board_x, board_y)) continue;
    binding = {};
    if (region->virtual_key) binding.held_key = VirtualKey{*region->virtual_key};
    else if (layer->held_virtual_key) binding.held_key = VirtualKey{*layer->held_virtual_key};
    if (!binding.held_key && layer->command) binding.command = CommandKey{*layer->command};
    if (binding.held_key || binding.command) return &binding;
  }
  return nullptr;
}

Result<BoardInputOutcome> BoardInputController::pointer(const BoardPointerEvent& event) {
  BoardInputOutcome out;
  if (event.pointer_id == 0) return {{Status::InvalidArgument, "pointer id must be nonzero"}, std::nullopt};
  if (event.phase == BoardPointerPhase::Down) {
    if (captures_.find(event.pointer_id) != captures_.end())
      return {{Status::InvalidArgument, "pointer is already captured"}, std::nullopt};
    std::int32_t board_x = 0, board_y = 0;
    if (!map_surface_point_to_board(transform_, event.surface_x, event.surface_y, &board_x, &board_y))
      return {{}, out};
    const Binding* binding = hit(board_x, board_y);
    if (binding == nullptr) return {{}, out};
    captures_.emplace(event.pointer_id, Capture{*binding});
    out.consumed = true;
    if (binding->held_key)
      out.virtual_keys.push_back({*binding->held_key, KeyPhase::Down, false,
                                  event.pointer_id, binding_generation_});
    if (binding->command) out.commands.push_back({*binding->command, event.pointer_id});
    return {{}, std::move(out)};
  }
  if (event.phase == BoardPointerPhase::Move) {
    out.consumed = captures_.find(event.pointer_id) != captures_.end();
    return {{}, std::move(out)};
  }
  return release(event.pointer_id, event.phase == BoardPointerPhase::Up ? KeyPhase::Up : KeyPhase::Cancel);
}

Result<BoardInputOutcome> BoardInputController::release(std::uint64_t pointer_id, KeyPhase phase) {
  BoardInputOutcome out;
  auto found = captures_.find(pointer_id);
  if (found == captures_.end()) return {{}, std::move(out)};
  out.consumed = true;
  if (found->second.binding.held_key)
    out.virtual_keys.push_back({*found->second.binding.held_key, phase, false,
                                pointer_id, binding_generation_});
  captures_.erase(found);
  return {{}, std::move(out)};
}

void BoardInputController::release_all(BoardInputOutcome* out) {
  for (const auto& item : captures_) {
    out->consumed = true;
    if (item.second.binding.held_key)
      out->virtual_keys.push_back({*item.second.binding.held_key, KeyPhase::Cancel, false,
                                   item.first, binding_generation_});
  }
  captures_.clear();
}

Result<BoardInputOutcome> BoardInputController::focus_lost() {
  BoardInputOutcome out; release_all(&out); return {{}, std::move(out)};
}
Result<BoardInputOutcome> BoardInputController::layout_destroyed() {
  BoardInputOutcome out; release_all(&out); return {{}, std::move(out)};
}

}  // namespace neo::gui
