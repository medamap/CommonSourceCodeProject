#pragma once

// The event handler of the Mac version and the software window system it
// feeds.
//
// The Mac version uses no native Mac GUI: the surface of the render chain is
// the whole picture and every control of the emulator is a drawing object of
// the software window system.  The events of the machine are therefore
// captured and consumed by the objects themselves: first by the hierarchy of
// the objects, then by their rectangles.
//
// The layer is portable and knows nothing about Cocoa.  The thin AppKit
// layer (mac_events_appkit.mm) translates the native events of the window
// into the neutral events below and hands them to the router.  The router
// owns the hit test, the capture and the consumption.

#include "neo/input.hpp"
#include "neo/render.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

// ---------------------------------------------------------------------------
// The neutral events of the host
// ---------------------------------------------------------------------------

// The phase of a pointer event.
enum class MacPointerPhase { Down, Move, Up, Cancel };

// A pointer event in surface pixels.  The origin is the top left corner of
// the surface, the same origin the rectangles of the drawing objects use.
struct MacPointerEvent {
  std::uint64_t pointer_id = 0;
  std::int32_t x = 0, y = 0;
  // Relative host mouse delta when available from the native event (TEM-0232).
  std::int32_t dx = 0, dy = 0;
  bool has_delta = false;
  MacPointerPhase phase = MacPointerPhase::Move;
  // The buttons that are held, in the bit order of the core's mouse buffer
  // (bit0 left, bit1 right, bit2 middle).
  std::uint32_t buttons = 0;
  // Optional monotonic timestamp in milliseconds (0 = use steady_clock).
  std::uint64_t timestamp_ms = 0;
  // AppKit's click sequence on mouse-down (0 when unavailable).
  std::uint64_t native_click_count = 0;
  bool primary_down() const { return (buttons & 1u) != 0; }
};

// A key event of the host.  The native code is the macOS virtual key code;
// the router routes a key and never interprets the code itself.
struct MacHostKeyEvent {
  std::uint32_t native_code = 0;
  neo::KeyPhase phase = neo::KeyPhase::Down;
  bool repeat = false;
  std::uint32_t modifiers = 0;
  std::uint64_t source_id = 0;
  // UTF-8 text produced by a key-down event after the active macOS keyboard
  // layout and modifiers are applied. GUI text fields consume this while the
  // VM continues to use native_code through the existing input route.
  std::string text;
};

// The scroll intent: the one scroll vocabulary of the port.
//
// A mouse wheel and a swipe are normalized into the same intent, so the
// objects below the router cannot tell a wheel from a swipe.  The unit is
// the scroll line; positive is up and to the right.
struct MacScrollIntent {
  std::int32_t dx = 0, dy = 0;
  enum class Source { Wheel, Swipe } source = Source::Wheel;
  std::uint64_t pointer_id = 0;
};

// ---------------------------------------------------------------------------
// The software window system
// ---------------------------------------------------------------------------

// A hit region of an object: a rectangle inside the rectangle of the object.
struct WsHitRegion {
  std::string id;
  neo::Rect rect;
};

// The handler of an object of the software window system.
//
// The router calls the handler and the handler answers whether it consumed
// the event.  A handler that does not consume lets the event fall through to
// the object below, so the topmost object that consumes an event prevents
// the delivery to every object below it.
class IWsObjectHandler {
 public:
  virtual ~IWsObjectHandler() = default;

  // A pointer event.  `region` is the id of the hit region that was hit, or
  // the empty string when the point is inside the object but outside every
  // region of the object.
  virtual bool pointer(const MacPointerEvent& event, const std::string& object_id,
                       const std::string& region) {
    (void)event; (void)object_id; (void)region;
    return false;
  }

  // A scroll intent.  The intent is already normalized: the objects see the
  // same intent for a wheel and for a swipe.
  virtual bool scroll(const MacScrollIntent& intent, const std::string& object_id) {
    (void)intent; (void)object_id;
    return false;
  }

  // A key event.
  virtual bool key(const MacHostKeyEvent& event, const std::string& object_id) {
    (void)event; (void)object_id;
    return false;
  }

  // The object got the keyboard focus, or lost it.
  virtual void focus(const std::string& object_id, bool focused) {
    (void)object_id; (void)focused;
  }
};

// An object of the software window system.
//
// The object owns its rectangle, its children and its hit regions.  The
// children are in paint order: the last child is the topmost one.  The same
// holds for the hit regions of the object.
class WsObject {
 public:
  WsObject(std::string id, neo::Rect bounds, IWsObjectHandler* handler = nullptr);
  WsObject(const WsObject&) = delete;
  WsObject& operator=(const WsObject&) = delete;

  const std::string& id() const { return id_; }
  const neo::Rect& bounds() const { return bounds_; }
  void set_bounds(const neo::Rect& bounds) { bounds_ = bounds; }

  IWsObjectHandler* handler() const { return handler_; }
  void set_handler(IWsObjectHandler* handler) { handler_ = handler; }

  // Keeps the handler of the object alive.  The tree of the objects shares
  // one handler between the objects it builds, and the tree owns it.
  void own_handler(std::shared_ptr<IWsObjectHandler> handler) {
    owner_ = std::move(handler);
    handler_ = owner_.get();
  }

  // The children in paint order.  The last child is the topmost one.
  WsObject* add_child(std::unique_ptr<WsObject> child);
  // Replaces the child with the given id in place (preserving paint order),
  // or appends it when no child with `id` exists yet.
  WsObject* replace_child(const std::string& id, std::unique_ptr<WsObject> replacement);
  const std::vector<std::unique_ptr<WsObject>>& children() const { return children_; }

  // The child with the given id, or null.
  WsObject* child(const std::string& id) const;

  // The hit regions in paint order.  The last region is the topmost one.
  void add_hit_region(std::string id, neo::Rect rect);
  const std::vector<WsHitRegion>& hit_regions() const { return regions_; }

  // The id of the topmost region of the object that contains the point, or
  // the empty string when no region contains it.
  std::string region_at(std::int32_t x, std::int32_t y) const;

  // True when the object takes pointer and scroll events.
  bool interactive() const { return interactive_; }
  void set_interactive(bool interactive) { interactive_ = interactive; }

  // True when the object can own the keyboard focus.
  bool focusable() const { return focusable_; }
  void set_focusable(bool focusable) { focusable_ = focusable; }

  // True when the object takes key events.
  bool key_enabled() const { return key_enabled_; }
  void set_key_enabled(bool key_enabled) { key_enabled_ = key_enabled; }

  // True when the point is inside the rectangle of the object.
  bool contains(std::int32_t x, std::int32_t y) const;

 private:
  std::string id_;
  neo::Rect bounds_{};
  IWsObjectHandler* handler_ = nullptr;
  std::shared_ptr<IWsObjectHandler> owner_;
  std::vector<std::unique_ptr<WsObject>> children_;
  std::vector<WsHitRegion> regions_;
  bool interactive_ = true;
  bool focusable_ = false;
  bool key_enabled_ = false;
};

// The configuration of the router.
struct MacEventRouterConfig {
  // The number of surface pixels that make one scroll line.
  std::int32_t pixels_per_line = 8;
  // The number of scroll lines a swipe has to reach before it is a scroll.
  std::int32_t swipe_threshold_lines = 3;
};

// The router: the event handler of the software window system.
//
// The router owns the hit test.  A pointer event is tested against the
// hierarchy of the objects first: the objects are visited in the reverse
// paint order, so the topmost object of the hierarchy is visited first.  The
// rectangle of the object is tested second, and the hit regions of the
// object are tested last.  The first object whose handler consumes the event
// stops the delivery: no object below it sees the event.
class MacEventRouter {
 public:
  explicit MacEventRouter(MacEventRouterConfig config = MacEventRouterConfig());
  ~MacEventRouter();
  MacEventRouter(const MacEventRouter&) = delete;
  MacEventRouter& operator=(const MacEventRouter&) = delete;

  // The root of the object tree.  The router does not own the tree.
  void set_root(WsObject* root) { root_ = root; }
  WsObject* root() const { return root_; }

  const MacEventRouterConfig& config() const { return config_; }
  // Read the current Mac config at delivery; dialog drafts never reach it.
  void set_wheel_sensitivity_reader(std::function<int()> reader) {
    wheel_sensitivity_reader_ = std::move(reader);
  }

  // Installs a modal input layer. While active, events are delivered here
  // before the object tree and consumed regardless of the callback result.
  void set_modal_handlers(std::function<bool()> active,
                          std::function<bool(const MacHostKeyEvent&)> key,
                          std::function<bool(const MacPointerEvent&)> pointer,
                          std::function<bool(const MacScrollIntent&)> scroll);

  // A pointer event of the host.
  //
  // A down that is consumed captures the pointer: the move and the up of the
  // pointer are delivered to the captured object even when the pointer left
  // the rectangle of the object.  A drag with a button held is a swipe: it
  // is normalized into a scroll intent and is routed like a wheel.
  Status pointer(const MacPointerEvent& event);

  // A mouse wheel.  The delta is in scroll lines, or in surface pixels when
  // the mouse reports a precise scrolling; the router normalizes both into
  // the scroll intent.
  Status wheel(std::int32_t delta_x, std::int32_t delta_y, bool precise);

  // A key event of the host.  The key goes to the focused object; without a
  // focused object it goes to the topmost object under the pointer.
  Status key(const MacHostKeyEvent& event);

  // The window of the host got or lost the keyboard focus.  A focus loss
  // cancels every capture and every held key.
  Status focus(bool focused);

  // Cancels the captures and the focus without a focus event.
  Status cancel();

  // The object that captured the pointer, or null.
  WsObject* captured() const { return captured_; }

  // The object that owns the keyboard focus, or null.
  WsObject* focused_object() const { return focused_; }

  // The last position of the pointer.
  const MacPointerEvent& pointer_position() const { return pointer_; }

  // True when the window of the host owns the keyboard focus.
  bool has_focus() const { return has_focus_; }

  // True when the pointer is dragged with a button held.
  bool dragging() const { return dragging_; }

  // The number of events the router delivered to a handler.
  std::uint64_t delivered_events() const { return delivered_; }

  // The number of events a handler consumed.
  std::uint64_t consumed_events() const { return consumed_; }

  // The number of scroll intents the router produced.
  std::uint64_t scroll_intents() const { return scroll_intents_; }

  // The trace of the deliveries, in order.  It is the evidence of the hit
  // test and it is read by the verification fixture.
  const std::vector<std::string>& trace() const { return trace_; }

  void clear_trace() { trace_.clear(); }

 private:
  std::vector<WsObject*> paint_order() const;
  std::vector<WsObject*> candidates(std::int32_t x, std::int32_t y) const;
  bool deliver_pointer(const MacPointerEvent& event, WsObject* first, WsObject** consumer);
  bool deliver_scroll(const MacScrollIntent& intent, WsObject* first, WsObject** consumer);
  bool deliver_key(const MacHostKeyEvent& event, WsObject** consumer);
  Status emit_scroll(std::int32_t dx, std::int32_t dy, MacScrollIntent::Source source,
                      std::uint64_t pointer_id);
  bool modal_active() const;
  void cancel_modal_inputs();

  MacEventRouterConfig config_{};
  std::function<int()> wheel_sensitivity_reader_;
  int wheel_sensitivity_ = 5;
  std::int64_t wheel_remainder_x_ = 0, wheel_remainder_y_ = 0;
  WsObject* root_ = nullptr;
  WsObject* captured_ = nullptr;
  WsObject* focused_ = nullptr;
  MacPointerEvent pointer_{};
  std::int32_t swipe_x_ = 0, swipe_y_ = 0;
  bool dragging_ = false;
  bool has_focus_ = false;
  std::uint64_t delivered_ = 0;
  std::uint64_t consumed_ = 0;
  std::uint64_t scroll_intents_ = 0;
  std::vector<std::string> trace_;
  std::function<bool()> modal_active_;
  std::function<bool(const MacHostKeyEvent&)> modal_key_;
  std::function<bool(const MacPointerEvent&)> modal_pointer_;
  std::function<bool(const MacScrollIntent&)> modal_scroll_;
  std::set<std::pair<std::uint32_t, std::uint64_t>> modal_keys_down_;
  std::set<std::uint64_t> modal_pointers_down_;
};

}  // namespace neo::mac
