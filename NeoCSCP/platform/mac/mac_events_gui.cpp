#include "mac_events_gui.hpp"

#include <memory>
#include <unordered_map>

namespace neo::mac {
namespace {

// The handler of the objects of a layout snapshot.
//
// The capture of a placement produces the command and the virtual key of the
// placement, exactly like the GUI input layer does.  A placement without a
// binding consumes nothing, so the event falls through to the object below.
class WsLayoutHandler final : public IWsObjectHandler {
 public:
  WsLayoutHandler(const neo::LayoutSnapshot& snapshot, IWsActionSink* sink)
      : sink_(sink), generation_(snapshot.generation) {
    for (const auto& placement : snapshot.placements) {
      placements_.emplace(placement.id, placement);
    }
  }

  bool pointer(const MacPointerEvent& event, const std::string& object_id,
               const std::string& region) override {
    (void)region;
    const auto found = placements_.find(object_id);
    if (found == placements_.end()) return false;
    const neo::Placement& placement = found->second;
    if (event.phase == MacPointerPhase::Down) {
      bool consumed = false;
      if (placement.command) {
        if (sink_ != nullptr) sink_->command(*placement.command, event.pointer_id);
        consumed = true;
      }
      if (placement.held_key) {
        neo::VirtualKeyAction action;
        action.key = *placement.held_key;
        action.phase = neo::KeyPhase::Down;
        action.repeat = false;
        action.source_id = event.pointer_id;
        action.binding_generation = generation_;
        action.sequence = ++sequence_;
        if (sink_ != nullptr) sink_->virtual_key(action);
        consumed = true;
      }
      return consumed;
    }
    if (event.phase == MacPointerPhase::Up || event.phase == MacPointerPhase::Cancel) {
      if (!placement.held_key) return false;
      neo::VirtualKeyAction action;
      action.key = *placement.held_key;
      action.phase = event.phase == MacPointerPhase::Up ? neo::KeyPhase::Up
                                                        : neo::KeyPhase::Cancel;
      action.repeat = false;
      action.source_id = event.pointer_id;
      action.binding_generation = generation_;
      action.sequence = ++sequence_;
      if (sink_ != nullptr) sink_->virtual_key(action);
      return true;
    }
    return false;
  }

 private:
  std::unordered_map<std::string, neo::Placement> placements_;
  IWsActionSink* sink_ = nullptr;
  neo::Generation generation_ = 0;
  std::uint64_t sequence_ = 0;
};

}  // namespace

std::unique_ptr<WsObject> make_layout_objects(const neo::LayoutSnapshot& snapshot,
                                               IWsActionSink* sink) {
  auto root = std::unique_ptr<WsObject>(new WsObject(
      "layout", neo::Rect{0, 0, static_cast<std::int32_t>(snapshot.surface.width_px),
                          static_cast<std::int32_t>(snapshot.surface.height_px)},
      nullptr));
  root->set_interactive(false);
  auto handler = std::make_shared<WsLayoutHandler>(snapshot, sink);
  for (const auto& placement : snapshot.placements) {
    auto object = std::unique_ptr<WsObject>(new WsObject(placement.id, placement.destination,
                                                          handler.get()));
    object->set_interactive(placement.enabled);
    object->add_hit_region(placement.id, placement.destination);
    root->add_child(std::move(object));
  }
  root->own_handler(std::move(handler));
  return root;
}

}  // namespace neo::mac
