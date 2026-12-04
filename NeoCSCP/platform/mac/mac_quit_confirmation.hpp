#pragma once

#include "mac_events.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <set>
#include <utility>

namespace neo::mac {

// Portable state machine for an in-canvas quit confirmation. Rendering is
// intentionally left to the caller; layout() supplies the four hit/draw rects.
class MacQuitConfirmation {
 public:
  enum class Result { None, Cancelled, Confirmed };
  enum class Choice : std::uint8_t { Cancel = 0, Confirm = 1 };

  struct Layout {
    neo::Rect panel{};
    neo::Rect title{};
    neo::Rect cancel_button{};
    neo::Rect confirm_button{};
    neo::Rect footer{};
  };

  bool open() {
    if (open_) return false;
    open_ = true;
    result_ = Result::None;
    selected_ = Choice::Cancel;
    last_tap_choice_ = Choice::Cancel;
    last_tap_time_ = 0;
    has_last_tap_ = false;
    return true;
  }
  void close() { open_ = false; }
  bool is_open() const { return open_; }
  Choice selected() const { return selected_; }
  Result result() const { return result_; }
  bool owns_key(const MacHostKeyEvent& event) const {
    return held_keys_.count({event.native_code, event.source_id}) != 0;
  }

  static Layout layout(const neo::Rect& viewport) {
    const std::int32_t width = std::min<std::int32_t>(368, std::max(0, viewport.width - 32));
    const std::int32_t footer_y = viewport.y + std::max(0, viewport.height - 40);
    const std::int32_t height = std::min<std::int32_t>(184,
        std::max(0, footer_y - viewport.y - 8));
    const std::int32_t x = viewport.x + (viewport.width - width) / 2;
    const std::int32_t y = viewport.y + (viewport.height - height) / 2;
    const std::int32_t pad = std::min<std::int32_t>(20, std::max(0, (width - 12) / 2));
    const std::int32_t gap = std::min<std::int32_t>(12, std::max(0, width - 2 * pad));
    const std::int32_t button_h = std::min<std::int32_t>(40, std::max(0, height - 92));
    const std::int32_t button_w = (width - 2 * pad - gap) / 2;
    Layout out;
    out.panel = {x, y, width, height};
    out.title = {x + pad, y + 16, width - 2 * pad, 32};
    out.cancel_button = {x + pad, y + 76, button_w, button_h};
    out.confirm_button = {x + pad + button_w + gap, y + 76, button_w, button_h};
    out.footer = {viewport.x + std::min<std::int32_t>(8, std::max(0, viewport.width / 2)),
                  footer_y, std::max(0, viewport.width - 16),
                  std::min<std::int32_t>(32, std::max(0, viewport.height - 8))};
    return out;
  }

  Result key(const MacHostKeyEvent& event) {
    // Always retire key-downs, including after a key closed the dialog, so a
    // later key-up cannot leak into the application's normal key handling.
    if (event.phase == neo::KeyPhase::Up || event.phase == neo::KeyPhase::Cancel) {
      held_keys_.erase({event.native_code, event.source_id});
      return Result::None;
    }
    if (!open_) return Result::None;
    if (event.repeat || !held_keys_.insert({event.native_code, event.source_id}).second)
      return Result::None;
    switch (event.native_code) {
      case kEscape: return finish(Result::Cancelled);
      case kReturn: case kKeypadEnter: return finish(selected_ == Choice::Confirm
                                                          ? Result::Confirmed : Result::Cancelled);
      case kLeft: case kUp: case kRight: case kDown:
        selected_ = selected_ == Choice::Cancel ? Choice::Confirm : Choice::Cancel;
        break;
      default: break;
    }
    return Result::None;
  }

  Result pointer(const MacPointerEvent& event, const neo::Rect& viewport) {
    if (!open_ || event.phase != MacPointerPhase::Down || !event.primary_down())
      return Result::None;
    const Layout r = layout(viewport);
    Choice choice;
    if (contains(r.cancel_button, event.x, event.y)) choice = Choice::Cancel;
    else if (contains(r.confirm_button, event.x, event.y)) choice = Choice::Confirm;
    else return Result::None;
    selected_ = choice;
    const auto steady_now = std::chrono::steady_clock::now().time_since_epoch();
    const auto steady_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(steady_now).count());
    const std::uint64_t now = event.timestamp_ms != 0 ? event.timestamp_ms : steady_ms;
    const bool double_tap = event.native_click_count >= 2 ||
        (has_last_tap_ && last_tap_choice_ == choice && now >= last_tap_time_ &&
         now - last_tap_time_ <= 500);
    has_last_tap_ = true;
    last_tap_choice_ = choice;
    last_tap_time_ = now;
    return double_tap ? finish(choice == Choice::Confirm ? Result::Confirmed
                                                         : Result::Cancelled)
                      : Result::None;
  }

 private:
  static constexpr std::uint32_t kLeft = 123, kRight = 124, kDown = 125, kUp = 126;
  static constexpr std::uint32_t kReturn = 36, kKeypadEnter = 76, kEscape = 53;
  static bool contains(const neo::Rect& r, std::int32_t x, std::int32_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }
  Result finish(Result result) {
    if (!open_ || result_ != Result::None) return Result::None;
    result_ = result;
    open_ = false;
    return result_;
  }

  bool open_ = false;
  Choice selected_ = Choice::Cancel;
  Result result_ = Result::None;
  std::set<std::pair<std::uint32_t, std::uint64_t>> held_keys_;
  Choice last_tap_choice_ = Choice::Cancel;
  std::uint64_t last_tap_time_ = 0;
  bool has_last_tap_ = false;
};

}  // namespace neo::mac
