#include "mac_events.hpp"

#include <algorithm>
#include <cstdlib>

namespace neo::mac {
namespace {

bool rect_contains(const neo::Rect& rect, std::int32_t x, std::int32_t y) {
  if (rect.width <= 0 || rect.height <= 0) return false;
  return x >= rect.x && y >= rect.y &&
         static_cast<std::int64_t>(x) < static_cast<std::int64_t>(rect.x) + rect.width &&
         static_cast<std::int64_t>(y) < static_cast<std::int64_t>(rect.y) + rect.height;
}

const char* pointer_phase_name(MacPointerPhase phase) {
  switch (phase) {
    case MacPointerPhase::Down: return "down";
    case MacPointerPhase::Move: return "move";
    case MacPointerPhase::Up: return "up";
    case MacPointerPhase::Cancel: return "cancel";
  }
  return "move";
}

const char* key_phase_name(neo::KeyPhase phase) {
  switch (phase) {
    case neo::KeyPhase::Down: return "down";
    case neo::KeyPhase::Up: return "up";
    case neo::KeyPhase::Cancel: return "cancel";
  }
  return "down";
}

const char* scroll_source_name(MacScrollIntent::Source source) {
  switch (source) {
    case MacScrollIntent::Source::Wheel: return "wheel";
    case MacScrollIntent::Source::Swipe: return "swipe";
  }
  return "wheel";
}

std::string pointer_trace(const MacPointerEvent& event, const std::string& object_id,
                          const std::string& region) {
  std::string text = "pointer:";
  text += pointer_phase_name(event.phase);
  text += "(" + std::to_string(event.x) + "," + std::to_string(event.y) + ")";
  text += "->" + object_id;
  if (!region.empty()) text += "#" + region;
  return text;
}

std::string scroll_trace(const MacScrollIntent& intent, const std::string& object_id) {
  std::string text = "scroll:";
  text += scroll_source_name(intent.source);
  text += "(" + std::to_string(intent.dx) + "," + std::to_string(intent.dy) + ")";
  text += "->" + object_id;
  return text;
}

std::string key_trace(const MacHostKeyEvent& event, const std::string& object_id) {
  std::string text = "key:";
  text += key_phase_name(event.phase);
  text += "(0x" + std::to_string(event.native_code) + ")";
  text += "->" + object_id;
  return text;
}

}  // namespace

WsObject::WsObject(std::string id, neo::Rect bounds, IWsObjectHandler* handler)
    : id_(std::move(id)), bounds_(bounds), handler_(handler) {}

WsObject* WsObject::add_child(std::unique_ptr<WsObject> child) {
  if (child == nullptr) return nullptr;
  WsObject* raw = child.get();
  children_.push_back(std::move(child));
  return raw;
}

WsObject* WsObject::replace_child(const std::string& id,
                                  std::unique_ptr<WsObject> replacement) {
  if (replacement == nullptr) return nullptr;
  WsObject* raw = replacement.get();
  for (auto& existing : children_) {
    if (existing != nullptr && existing->id() == id) {
      existing = std::move(replacement);
      return raw;
    }
  }
  children_.push_back(std::move(replacement));
  return raw;
}

WsObject* WsObject::child(const std::string& id) const {
  for (const auto& candidate : children_) {
    if (candidate->id() == id) return candidate.get();
  }
  return nullptr;
}

void WsObject::add_hit_region(std::string id, neo::Rect rect) {
  regions_.push_back(WsHitRegion{std::move(id), rect});
}

std::string WsObject::region_at(std::int32_t x, std::int32_t y) const {
  for (auto region = regions_.rbegin(); region != regions_.rend(); ++region) {
    if (rect_contains(region->rect, x, y)) return region->id;
  }
  return std::string();
}

bool WsObject::contains(std::int32_t x, std::int32_t y) const {
  return rect_contains(bounds_, x, y);
}

MacEventRouter::MacEventRouter(MacEventRouterConfig config) : config_(config) {}

MacEventRouter::~MacEventRouter() = default;

bool MacEventRouter::modal_active() const {
  return modal_active_ && modal_active_();
}

void MacEventRouter::set_modal_handlers(
    std::function<bool()> active,
    std::function<bool(const MacHostKeyEvent&)> key,
    std::function<bool(const MacPointerEvent&)> pointer,
    std::function<bool(const MacScrollIntent&)> scroll) {
  cancel_modal_inputs();
  modal_active_ = std::move(active);
  modal_key_ = std::move(key);
  modal_pointer_ = std::move(pointer);
  modal_scroll_ = std::move(scroll);
}

void MacEventRouter::cancel_modal_inputs() {
  if (modal_key_) {
    for (const auto& held : modal_keys_down_) {
      MacHostKeyEvent event;
      event.native_code = held.first;
      event.source_id = held.second;
      event.phase = neo::KeyPhase::Cancel;
      modal_key_(event);
    }
  }
  if (modal_pointer_) {
    for (std::uint64_t id : modal_pointers_down_) {
      MacPointerEvent event = pointer_;
      event.pointer_id = id;
      event.phase = MacPointerPhase::Cancel;
      event.buttons = 0;
      modal_pointer_(event);
    }
  }
  modal_keys_down_.clear();
  modal_pointers_down_.clear();
}

std::vector<WsObject*> MacEventRouter::paint_order() const {
  std::vector<WsObject*> order;
  if (root_ == nullptr) return order;
  // The paint order is the pre-order walk of the tree: a parent paints
  // before its children and the children paint in the order they were
  // added.  The reverse of that order is the topmost first order.
  std::vector<WsObject*> stack{root_};
  while (!stack.empty()) {
    WsObject* node = stack.back();
    stack.pop_back();
    order.push_back(node);
    for (auto child = node->children().rbegin(); child != node->children().rend(); ++child) {
      stack.push_back(child->get());
    }
  }
  return order;
}

std::vector<WsObject*> MacEventRouter::candidates(std::int32_t x, std::int32_t y) const {
  std::vector<WsObject*> order = paint_order();
  std::vector<WsObject*> hits;
  for (auto node = order.rbegin(); node != order.rend(); ++node) {
    if (!(*node)->contains(x, y)) continue;
    hits.push_back(*node);
  }
  return hits;
}

bool MacEventRouter::deliver_pointer(const MacPointerEvent& event, WsObject* first,
                                     WsObject** consumer) {
  if (consumer != nullptr) *consumer = nullptr;
  if (first != nullptr && first->handler() != nullptr) {
    const std::string region = first->region_at(event.x, event.y);
    ++delivered_;
    trace_.push_back(pointer_trace(event, first->id(), region));
    if (first->handler()->pointer(event, first->id(), region)) {
      ++consumed_;
      if (consumer != nullptr) *consumer = first;
      return true;
    }
  }
  for (WsObject* node : candidates(event.x, event.y)) {
    if (node == first) continue;
    if (!node->interactive() || node->handler() == nullptr) continue;
    const std::string region = node->region_at(event.x, event.y);
    ++delivered_;
    trace_.push_back(pointer_trace(event, node->id(), region));
    if (node->handler()->pointer(event, node->id(), region)) {
      ++consumed_;
      if (consumer != nullptr) *consumer = node;
      return true;
    }
  }
  return false;
}

bool MacEventRouter::deliver_scroll(const MacScrollIntent& intent, WsObject* first,
                                     WsObject** consumer) {
  if (consumer != nullptr) *consumer = nullptr;
  if (first != nullptr && first->handler() != nullptr) {
    ++delivered_;
    trace_.push_back(scroll_trace(intent, first->id()));
    if (first->handler()->scroll(intent, first->id())) {
      ++consumed_;
      if (consumer != nullptr) *consumer = first;
      return true;
    }
  }
  for (WsObject* node : candidates(pointer_.x, pointer_.y)) {
    if (node == first) continue;
    if (!node->interactive() || node->handler() == nullptr) continue;
    ++delivered_;
    trace_.push_back(scroll_trace(intent, node->id()));
    if (node->handler()->scroll(intent, node->id())) {
      ++consumed_;
      if (consumer != nullptr) *consumer = node;
      return true;
    }
  }
  return false;
}

bool MacEventRouter::deliver_key(const MacHostKeyEvent& event, WsObject** consumer) {
  if (consumer != nullptr) *consumer = nullptr;
  if (focused_ != nullptr && focused_->handler() != nullptr) {
    ++delivered_;
    trace_.push_back(key_trace(event, focused_->id()));
    if (focused_->handler()->key(event, focused_->id())) {
      ++consumed_;
      if (consumer != nullptr) *consumer = focused_;
      return true;
    }
  }
  const std::vector<WsObject*> hits = candidates(pointer_.x, pointer_.y);
  for (WsObject* node : hits) {
    if (node == focused_) continue;
    if (!node->key_enabled() || node->handler() == nullptr) continue;
    ++delivered_;
    trace_.push_back(key_trace(event, node->id()));
    if (node->handler()->key(event, node->id())) {
      ++consumed_;
      if (consumer != nullptr) *consumer = node;
      return true;
    }
  }
  // TEM-0325: Keyboard delivery must not vanish when the pointer rests outside
  // the surface bounds (e.g. after a drag or at a border pixel).  Fall back to
  // the full tree in topmost-first order, skipping nodes already tried above.
  const std::vector<WsObject*> order = paint_order();
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    WsObject* node = *it;
    if (node == focused_) continue;
    if (std::find(hits.begin(), hits.end(), node) != hits.end()) continue;
    if (!node->key_enabled() || node->handler() == nullptr) continue;
    ++delivered_;
    trace_.push_back(key_trace(event, node->id()));
    if (node->handler()->key(event, node->id())) {
      ++consumed_;
      if (consumer != nullptr) *consumer = node;
      return true;
    }
  }
  return false;
}

Status MacEventRouter::emit_scroll(std::int32_t dx, std::int32_t dy,
                                   MacScrollIntent::Source source, std::uint64_t pointer_id) {
  MacScrollIntent intent;
  intent.dx = dx;
  intent.dy = dy;
  intent.source = source;
  intent.pointer_id = pointer_id;
  ++scroll_intents_;
  if (modal_active() || modal_pointers_down_.count(pointer_id) != 0) {
    if (modal_scroll_) modal_scroll_(intent);
    return Status{};
  }
  deliver_scroll(intent, source == MacScrollIntent::Source::Swipe ? captured_ : nullptr,
                 nullptr);
  return Status{};
}

Status MacEventRouter::pointer(const MacPointerEvent& event) {
  if (event.pointer_id == 0) {
    return {Status::InvalidArgument, "the pointer id must be nonzero"};
  }
  const bool modal_held = modal_pointers_down_.count(event.pointer_id) != 0;
  if (modal_active() || modal_held) {
    const MacPointerEvent previous = pointer_;
    pointer_ = event;
    if (modal_pointer_) modal_pointer_(event);
    if (event.phase == MacPointerPhase::Down) modal_pointers_down_.insert(event.pointer_id);
    if (event.phase == MacPointerPhase::Move && event.primary_down()) {
      dragging_ = true;
      swipe_x_ += event.x - previous.x;
      swipe_y_ += previous.y - event.y;
      const std::int32_t threshold = config_.swipe_threshold_lines * config_.pixels_per_line;
      if (threshold > 0 && config_.pixels_per_line > 0 &&
          (std::abs(swipe_x_) >= threshold || std::abs(swipe_y_) >= threshold)) {
        const std::int32_t dx = swipe_x_ / config_.pixels_per_line;
        const std::int32_t dy = swipe_y_ / config_.pixels_per_line;
        swipe_x_ = swipe_y_ = 0;
        emit_scroll(dx, dy, MacScrollIntent::Source::Swipe, event.pointer_id);
      }
    }
    if (event.phase == MacPointerPhase::Up || event.phase == MacPointerPhase::Cancel) {
      modal_pointers_down_.erase(event.pointer_id);
      dragging_ = false;
      swipe_x_ = swipe_y_ = 0;
    }
    return Status{};
  }
  switch (event.phase) {
    case MacPointerPhase::Down: {
      pointer_ = event;
      captured_ = nullptr;
      dragging_ = false;
      swipe_x_ = 0;
      swipe_y_ = 0;
      WsObject* consumer = nullptr;
      deliver_pointer(event, nullptr, &consumer);
      captured_ = consumer;
      break;
    }
    case MacPointerPhase::Move: {
      const MacPointerEvent previous = pointer_;
      pointer_ = event;
      WsObject* consumer = nullptr;
      deliver_pointer(event, captured_, &consumer);
      if (event.primary_down()) {
        dragging_ = true;
        swipe_x_ += event.x - previous.x;
        swipe_y_ += previous.y - event.y;
        const std::int32_t threshold =
            config_.swipe_threshold_lines * config_.pixels_per_line;
        if (threshold > 0 && config_.pixels_per_line > 0 &&
            (std::abs(swipe_x_) >= threshold || std::abs(swipe_y_) >= threshold)) {
          const std::int32_t dx = swipe_x_ / config_.pixels_per_line;
          const std::int32_t dy = swipe_y_ / config_.pixels_per_line;
          swipe_x_ = 0;
          swipe_y_ = 0;
          emit_scroll(dx, dy, MacScrollIntent::Source::Swipe, event.pointer_id);
        }
      } else {
        dragging_ = false;
        swipe_x_ = 0;
        swipe_y_ = 0;
      }
      break;
    }
    case MacPointerPhase::Up:
    case MacPointerPhase::Cancel: {
      pointer_ = event;
      WsObject* consumer = nullptr;
      deliver_pointer(event, captured_, &consumer);
      captured_ = nullptr;
      dragging_ = false;
      swipe_x_ = 0;
      swipe_y_ = 0;
      break;
    }
  }
  return Status{};
}

Status MacEventRouter::wheel(std::int32_t delta_x, std::int32_t delta_y, bool precise) {
  std::int32_t dx = delta_x;
  std::int32_t dy = delta_y;
  if (precise && config_.pixels_per_line > 0) {
    // A precise mouse reports the scroll in pixels; the intent of the port
    // counts scroll lines, so the pixels are normalized here.
    dx /= config_.pixels_per_line;
    dy /= config_.pixels_per_line;
  }
  const int sensitivity = std::clamp(wheel_sensitivity_reader_ ? wheel_sensitivity_reader_() : 5, 0, 10);
  if (sensitivity != wheel_sensitivity_) {
    // A new setting starts a new accumulation; disabled wheel cannot leak
    // a remainder from an earlier setting. Swipe never touches these fields.
    wheel_sensitivity_ = sensitivity;
    wheel_remainder_x_ = wheel_remainder_y_ = 0;
  }
  const auto scale = [sensitivity](std::int32_t delta, std::int64_t& remainder) {
    const std::int64_t numerator = static_cast<std::int64_t>(delta) * sensitivity + remainder;
    remainder = numerator % 5; // signed remainder preserves negative deltas too
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(numerator / 5,
        INT32_MIN, INT32_MAX));
  };
  dx = scale(dx, wheel_remainder_x_);
  dy = scale(dy, wheel_remainder_y_);
  if (dx == 0 && dy == 0 && !modal_active()) return Status{};
  return emit_scroll(dx, dy, MacScrollIntent::Source::Wheel, pointer_.pointer_id);
}

Status MacEventRouter::key(const MacHostKeyEvent& event) {
  const auto held = std::make_pair(event.native_code, event.source_id);
  if (modal_active() || modal_keys_down_.count(held) != 0) {
    if (modal_key_) modal_key_(event);
    if (event.phase == neo::KeyPhase::Down) modal_keys_down_.insert(held);
    if (event.phase == neo::KeyPhase::Up || event.phase == neo::KeyPhase::Cancel) {
      modal_keys_down_.erase(held);
    }
    return Status{};
  }
  WsObject* consumer = nullptr;
  deliver_key(event, &consumer);
  if (consumer != nullptr && event.phase == neo::KeyPhase::Down && consumer->focusable()) {
    if (focused_ != consumer) {
      if (focused_ != nullptr && focused_->handler() != nullptr) {
        focused_->handler()->focus(focused_->id(), false);
      }
      focused_ = consumer;
      if (focused_->handler() != nullptr) focused_->handler()->focus(focused_->id(), true);
    }
  }
  return Status{};
}

Status MacEventRouter::focus(bool focused) {
  if (focused) {
    has_focus_ = true;
    return Status{};
  }
  has_focus_ = false;
  cancel_modal_inputs();
  if (captured_ != nullptr) {
    MacPointerEvent cancel = pointer_;
    cancel.phase = MacPointerPhase::Cancel;
    cancel.buttons = 0;
    WsObject* consumer = nullptr;
    deliver_pointer(cancel, captured_, &consumer);
    captured_ = nullptr;
  }
  if (focused_ != nullptr && focused_->handler() != nullptr) {
    focused_->handler()->focus(focused_->id(), false);
  }
  focused_ = nullptr;
  dragging_ = false;
  swipe_x_ = 0;
  swipe_y_ = 0;
  return Status{};
}

Status MacEventRouter::cancel() { return focus(false); }

}  // namespace neo::mac
