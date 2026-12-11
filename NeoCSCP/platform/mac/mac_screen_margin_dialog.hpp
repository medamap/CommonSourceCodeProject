#pragma once

// TEM-0285: staged, in-canvas screen margins. No native UI or core changes.
#include "mac_events.hpp"
#include "mac_menu_config.hpp"
#include <algorithm>
#include <array>
#include <string>

namespace neo::mac {
class MacScreenMarginDialog {
 public:
  using Values = std::array<std::int32_t, 4>;
  enum class Result { None, Commit, Cancel };
  struct Layout {
    Rect panel{}, title{}, footer{};
    std::array<Rect, 4> rows{}, tracks{};
    std::array<Rect, 2> buttons{};
  };
  static Values current(const MacMenuConfig& c) {
    return {c.screen_top_margin, c.screen_bottom_margin,
            c.screen_left_margin, c.screen_right_margin};
  }
  void open(const MacMenuConfig& c) {
    if (open_) return;
    values_ = current(c); selected_ = 0; last_slider_ = 0; drag_ = -1; open_ = true;
    error_.clear();
  }
  bool is_open() const { return open_; }
  void close() { open_ = false; drag_ = -1; }
  const Values& values() const { return values_; }
  int selected() const { return selected_; } // 0..3 sliders, 4 OK, 5 Cancel
  const std::string& error() const { return error_; }
  void set_error(std::string error) { error_ = std::move(error); }
  static Layout layout(const Rect& v) {
    Layout l;
    l.panel = {v.x + v.width / 20, v.y + v.height / 10,
               v.width * 9 / 10, v.height * 8 / 10};
    const auto& p = l.panel;
    const int pad = std::max(1, p.width / 40);
    const int h = std::max(1, p.height / 10);
    l.title = {p.x + pad, p.y + h / 4, p.width - 2 * pad, h};
    for (int i = 0; i < 4; ++i) {
      l.rows[i] = {p.x + pad, p.y + h * (i + 2), p.width - 2 * pad, h};
      l.tracks[i] = {p.x + p.width / 3, l.rows[i].y + h / 2,
                     p.width * 3 / 5, std::max(1, h / 10)};
    }
    // Reserved footer and button bands never scroll with the settings.
    l.footer = {p.x + pad, p.y + h * 6, p.width - 2 * pad, h * 2};
    l.buttons[0] = {p.x + pad, p.y + p.height - h - std::max(1, p.height / 40), (p.width - 3 * pad) / 2, h};
    l.buttons[1] = {l.buttons[0].x + l.buttons[0].width + pad,
                    l.buttons[0].y, l.buttons[0].width, h};
    return l;
  }
  void move(int delta) {
    selected_ = std::clamp(selected_ + delta, 0, 5);
    if (selected_ < 4) last_slider_ = selected_;
  }
  void scroll(int lines) { if (open_) move(-std::clamp(lines, -5, 5)); }
  Result key(const MacHostKeyEvent& e) {
    if (!open_ || e.phase != KeyPhase::Down) return Result::None;
    switch (e.native_code) {
      case 53: return Result::Cancel;
      case 48: selected_ = selected_ < 4 ? 4 : last_slider_; break;
      case 125: move(1); break;
      case 126: move(-1); break;
      case 123: case 124:
        if (selected_ < 4) values_[selected_] = std::clamp(
            values_[selected_] + (e.native_code == 123 ? -30 : 30), 0, 270);
        else selected_ = e.native_code == 123 ? 4 : 5;
        break;
      case 36: case 76:
        if (e.repeat) break;
        if (selected_ == 4) return Result::Commit;
        if (selected_ == 5) return Result::Cancel;
        move(1); break;
      default: break;
    }
    return Result::None;
  }
  Result pointer(const MacPointerEvent& e, const Rect& viewport) {
    if (!open_) return Result::None;
    const auto l = layout(viewport);
    if (e.phase == MacPointerPhase::Cancel) {
      drag_ = -1; return Result::None;
    }
    if (e.phase == MacPointerPhase::Down && e.primary_down()) {
      for (int i = 0; i < 2; ++i) if (contains(l.buttons[i], e.x, e.y)) {
        selected_ = 4 + i; return i == 0 ? Result::Commit : Result::Cancel;
      }
      for (int i = 0; i < 4; ++i) if (contains(l.rows[i], e.x, e.y)) {
        selected_ = last_slider_ = i;
        // Clicking the label selects; clicking the track starts a drag.
        if (e.x >= l.tracks[i].x) {
          drag_ = i;
          drag_pointer_ = e.pointer_id;
        }
        break;
      }
    }
    // The down event owns the drag until Up/Cancel. AppKit/synthetic move
    // events may omit the global button snapshot; capture is authoritative.
    // Include the release position, which can be newer than the last move.
    if (drag_ >= 0 && e.pointer_id == drag_pointer_) {
      const auto& t = l.tracks[drag_];
      const auto x = std::clamp(e.x - t.x, 0, t.width);
      values_[drag_] = static_cast<int>((static_cast<long long>(x) * 9 + t.width / 2) /
                                       std::max(1, t.width)) * 30;
    }
    if (e.phase == MacPointerPhase::Up) drag_ = -1;
    return Result::None;
  }
  // Called only on OK. All four values are installed before a single save.
  // A rejected layout/save restores the previous in-memory configuration.
  template <class Apply, class Save>
  Status commit(MacMenuConfig& config, Apply apply, Save save) {
    const MacMenuConfig previous = config;
    config.screen_top_margin = values_[0]; config.screen_bottom_margin = values_[1];
    config.screen_left_margin = values_[2]; config.screen_right_margin = values_[3];
    config.screen_top_margin_set = config.screen_bottom_margin_set = true;
    Status status = apply();
    if (status.ok()) status = save();
    if (!status.ok()) {
      config = previous; (void)apply(); error_ = status.detail; return status;
    }
    close(); return status;
  }
 private:
  static bool contains(const Rect& r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
  }
  bool open_ = false;
  Values values_{};
  int selected_ = 0, last_slider_ = 0, drag_ = -1;
  std::uint64_t drag_pointer_ = 0;
  std::string error_;
};
} // namespace neo::mac
