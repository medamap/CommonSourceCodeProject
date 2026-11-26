#include "mac_events_board.hpp"

#include <memory>
#include <optional>
#include <unordered_map>

namespace neo::mac {
namespace {

// The binding of one hit region of a board.
struct BoardBinding {
  std::optional<neo::VirtualKey> virtual_key;
  std::optional<neo::CommandKey> command;
};

// The handler of the objects of a board.
//
// The capture of a hit region produces the virtual key of the region, or the
// held key of its layer, or the command of its layer.  The board document
// names no binding generation, so the action carries zero.
class WsBoardHandler final : public IWsObjectHandler {
 public:
  WsBoardHandler(const neo::gui::BoardDocument& document, IWsActionSink* sink)
      : sink_(sink) {
    for (const auto& region : document.hit_regions) {
      BoardBinding binding;
      if (region.virtual_key) binding.virtual_key = neo::VirtualKey{*region.virtual_key};
      for (const auto& layer : document.layers) {
        if (layer.id != region.placement_id) continue;
        if (!binding.virtual_key && layer.held_virtual_key) {
          binding.virtual_key = neo::VirtualKey{*layer.held_virtual_key};
        }
        if (layer.command) binding.command = neo::CommandKey{*layer.command};
        break;
      }
      bindings_.emplace(region.id, binding);
    }
  }

  bool pointer(const MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override {
    (void)region;
    const auto found = bindings_.find(object_id);
    if (found == bindings_.end()) return false;
    const BoardBinding& binding = found->second;
    if (event.phase == MacPointerPhase::Down) {
      bool consumed = false;
      if (binding.command) {
        if (sink_ != nullptr) sink_->command(*binding.command, event.pointer_id);
        consumed = true;
      }
      if (binding.virtual_key) {
        neo::VirtualKeyAction action;
        action.key = *binding.virtual_key;
        action.phase = neo::KeyPhase::Down;
        action.repeat = false;
        action.source_id = event.pointer_id;
        action.binding_generation = 0;
        action.sequence = ++sequence_;
        if (sink_ != nullptr) sink_->virtual_key(action);
        consumed = true;
      }
      return consumed;
    }
    if (event.phase == MacPointerPhase::Up || event.phase == MacPointerPhase::Cancel) {
      if (!binding.virtual_key) return false;
      neo::VirtualKeyAction action;
      action.key = *binding.virtual_key;
      action.phase = event.phase == MacPointerPhase::Up ? neo::KeyPhase::Up
                                                        : neo::KeyPhase::Cancel;
      action.repeat = false;
      action.source_id = event.pointer_id;
      action.binding_generation = 0;
      action.sequence = ++sequence_;
      if (sink_ != nullptr) sink_->virtual_key(action);
      return true;
    }
    return false;
  }

 private:
  std::unordered_map<std::string, BoardBinding> bindings_;
  IWsActionSink* sink_ = nullptr;
  std::uint64_t sequence_ = 0;
};

}  // namespace

std::unique_ptr<WsObject> make_board_object(const neo::gui::BoardDocument& document,
                                             const neo::gui::BoardTransform& transform,
                                             IWsActionSink* sink) {
  auto root = std::unique_ptr<WsObject>(new WsObject("board", transform.viewport, nullptr));
  root->set_interactive(false);
  auto handler = std::make_shared<WsBoardHandler>(document, sink);
  for (const auto& region : document.hit_regions) {
    const neo::gui::BoardLayer* layer = nullptr;
    for (const auto& candidate : document.layers) {
      if (candidate.id == region.placement_id) {
        layer = &candidate;
        break;
      }
    }
    if (layer == nullptr) continue;
    neo::Rect surface_rect{};
    if (!neo::gui::map_board_rect_to_surface(transform, layer->destination, &surface_rect)) {
      continue;
    }
    auto object = std::unique_ptr<WsObject>(
        new WsObject(region.id, surface_rect, handler.get()));
    object->set_interactive(layer->enabled);
    object->add_hit_region(region.id, surface_rect);
    root->add_child(std::move(object));
  }
  root->own_handler(std::move(handler));
  return root;
}

}  // namespace neo::mac
