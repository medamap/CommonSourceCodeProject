#pragma once

#include "mac_dialog_layout.hpp"
#include "mac_events.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <set>
#include <utility>

namespace neo::mac {

// Portable state machine for an in-canvas quit confirmation. Rendering is
// intentionally left to the caller; layout() supplies the hit/draw rects.
//
// TEM-0253: the panel and the text follow the size of the window, and the
// legend of the keys is a band inside the panel, at its bottom (it used to
// sit at the bottom edge of the window, outside the panel).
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
    // The factor of the atlas of the title and of the content, and the
    // effective height of their text (TEM-0253).
    double title_scale = 1.0;
    double content_scale = 1.0;
    std::int32_t title_height = 16;
    std::int32_t content_height = 16;
    // The padding of the panel and the margin of the text inside it
    // (TEM-0253: no text touches the edge of the panel).
    std::int32_t pad = 0;
    std::int32_t margin = 0;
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
    // The row of the buttons is a row of the panel: the band of the
    // legend has its own room below it.
    const DialogMetrics metrics = mac_dialog_metrics(
        viewport, kDialogQuitPanelWidthEm, /*visible_rows=*/1,
        /*message_lines=*/0, /*with_field=*/false);
    Layout out;
    out.title_scale = metrics.title_scale;
    out.content_scale = metrics.content_scale;
    out.title_height = metrics.title_height;
    out.content_height = metrics.content_height;
    out.pad = metrics.pad;
    out.margin = metrics.margin;
    out.panel = mac_dialog_panel_rect(viewport, metrics);
    const std::int32_t x = out.panel.x;
    const std::int32_t y = out.panel.y;
    const std::int32_t inner = std::max(0, out.panel.width - 2 * metrics.pad);
    out.title = mac_dialog_text_rect(out.panel, metrics, y + metrics.pad,
                                      metrics.title_box);
    const std::int32_t button_y = out.title.y + metrics.title_box + metrics.gap;
    const std::int32_t button_h = metrics.row_height;
    const std::int32_t button_w = std::max(0, (inner - metrics.gap) / 2);
    out.cancel_button = {x + metrics.pad, button_y, button_w, button_h};
    out.confirm_button = {x + metrics.pad + button_w + metrics.gap, button_y,
                          button_w, button_h};
    out.footer = mac_dialog_footer_rect(out.panel, metrics);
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
