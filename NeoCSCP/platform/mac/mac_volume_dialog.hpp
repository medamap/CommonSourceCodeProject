#pragma once

#include "mac_events.hpp"
#include "mac_vm.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace neo::mac {

class MacVolumeDialog {
 public:
  enum class Result { None, Commit, Cancel };
  static constexpr int kVisibleDevices = 6;
  static constexpr int kMinDb = -40;
  struct Row {
    int device = 0;
    Rect name{};
    std::array<Rect, 2> controls{}, tracks{};
  };
  struct Layout {
    Rect panel{}, title{}, footer{};
    std::vector<Row> rows;
    std::array<Rect, 3> buttons{};  // OK, Cancel, Reset
  };

  Status open(const IMacVmSound& sound) {
    if (open_) return {};
    auto names = sound.sound_device_names();
    if (names.empty()) return {Status::Unsupported, "No sound devices"};
    std::vector<MacSoundDeviceVolume> draft;
    for (std::size_t i = 0; i < names.size(); ++i) {
      auto value = sound.sound_device_volume(i);
      if (!value.status.ok()) return value.status;
      if (!value.value) return {Status::Unavailable, "Device volume unavailable"};
      draft.push_back({std::clamp(value.value->left_db, kMinDb, 0),
                       std::clamp(value.value->right_db, kMinDb, 0)});
    }
    names_ = std::move(names);
    draft_ = std::move(draft);
    first_ = selected_ = last_slider_ = 0;
    drag_ = -1;
    error_.clear();
    open_ = true;
    return {};
  }

  bool is_open() const { return open_; }
  void close() { open_ = false; drag_ = -1; }
  const auto& names() const { return names_; }
  const auto& values() const { return draft_; }
  const std::string& error() const { return error_; }
  int selected() const { return selected_; }
  int first_visible() const { return first_; }
  int slider_count() const { return static_cast<int>(draft_.size()) * 2; }

  Layout layout(const Rect& v) const {
    Layout l;
    if (v.width < 60 || v.height < 56) return l;
    l.panel = {v.x + v.width / 20, v.y + v.height / 20,
               v.width * 9 / 10, v.height * 9 / 10};
    const auto& p = l.panel;
    const int pad = std::max(1, p.width / 40);
    const int h = std::max(1, p.height / 10);
    const int x = p.x + pad;
    const int w = p.width - 2 * pad;
    l.title = {x, p.y + h / 3, w, h};
    const int button_y = p.y + p.height - h - std::max(1, h / 4);
    const int bw = (w - 2 * pad) / 3;
    for (int i = 0; i < 3; ++i)
      l.buttons[i] = {x + i * (bw + pad), button_y, bw, h};
    l.footer = {x, button_y - h * 3 / 2, w, h * 3 / 2};
    const int row_y = p.y + h * 3 / 2;
    const int rh = std::max(1, (l.footer.y - row_y) / kVisibleDevices);
    const int nw = w * 3 / 10;
    const int cw = (w - nw) / 2;
    for (int i = first_; i < static_cast<int>(names_.size()) &&
                         i < first_ + kVisibleDevices; ++i) {
      const int y = row_y + (i - first_) * rh;
      Row row;
      row.device = i;
      row.name = {x, y, nw, rh};
      for (int lr = 0; lr < 2; ++lr) {
        const int sx = x + nw + lr * cw;
        row.controls[lr] = {sx, y, cw, rh};
        row.tracks[lr] = {sx + cw / 2, y + rh / 2,
                          std::max(1, cw / 2 - pad), std::max(1, rh / 12)};
      }
      l.rows.push_back(row);
    }
    return l;
  }

  void scroll(int lines) {
    if (!open_ || lines == 0 || drag_ >= 0) return;
    pick(std::clamp(last_slider_ - 2 * std::clamp(lines, -3, 3),
                    0, slider_count() - 1));
  }

  Result key(const MacHostKeyEvent& e) {
    if (!open_ || e.phase != KeyPhase::Down) return Result::None;
    const int n = slider_count();
    switch (e.native_code) {
      case 53: return Result::Cancel;
      case 48: if (!e.repeat) pick(selected_ < n ? n : last_slider_); break;
      case 125: if (selected_ < n) pick(selected_ + 1); break;
      case 126: pick(selected_ >= n ? n - 1 : selected_ - 1); break;
      case 123: case 124: {
        const int d = e.native_code == 123 ? -1 : 1;
        if (selected_ < n) {
          auto& db = channel(selected_);
          db = std::clamp(db + d, kMinDb, 0);
        } else {
          pick(std::clamp(selected_ + d, n, n + 2));
        }
        break;
      }
      case 36: case 76:
        if (e.repeat) break;
        if (selected_ >= n) return activate(selected_ - n);
        pick(selected_ + 1); break;
      default: break;
    }
    return Result::None;
  }

  Result pointer(const MacPointerEvent& e, const Rect& viewport) {
    if (!open_) return Result::None;
    if (e.phase == MacPointerPhase::Cancel) { drag_ = -1; return Result::None; }
    const auto l = layout(viewport);
    if (e.phase == MacPointerPhase::Down && e.primary_down()) {
      drag_ = -1;
      for (int i = 0; i < 3; ++i) {
        if (contains(l.buttons[i], e)) {
          pick(slider_count() + i);
          return activate(i);
        }
      }
      for (const auto& row : l.rows) for (int lr = 0; lr < 2; ++lr) {
        if (!contains(row.controls[lr], e)) continue;
        pick(2 * row.device + lr);
        if (e.x >= row.tracks[lr].x) { drag_ = selected_; drag_pointer_ = e.pointer_id; }
      }
    }
    if (drag_ >= 0 && e.pointer_id == drag_pointer_) {
      for (const auto& row : l.rows) if (row.device == drag_ / 2) {
        const auto& t = row.tracks[drag_ % 2];
        const auto x = std::clamp(e.x - t.x, 0, t.width);
        channel(drag_) = kMinDb + static_cast<int>(
            (40LL * x + t.width / 2) / t.width);
        break;
      }
      if (e.phase == MacPointerPhase::Up) drag_ = -1;
    }
    return Result::None;
  }

  // Only OK enters this transaction. Read live values first so rollback
  // restores the VM/config state immediately preceding this attempt.
  template <class Save>
  Status commit(IMacVmSound& sound, Save save) {
    if (!open_) return {Status::Unavailable, "Volume dialog is closed"};
    if (sound.sound_device_names() != names_)
      return fail({Status::Unavailable, "Sound devices changed; reopen Volume"});
    std::vector<MacSoundDeviceVolume> before;
    for (std::size_t i = 0; i < draft_.size(); ++i) {
      auto value = sound.sound_device_volume(i);
      if (!value.status.ok()) return fail(value.status);
      if (!value.value) return fail({Status::Unavailable, "Device volume unavailable"});
      before.push_back(*value.value);
    }
    Status status{};
    std::size_t attempted = 0;
    while (attempted < draft_.size()) {
      const auto i = attempted++;
      status = sound.set_sound_device_volume(i, draft_[i]);
      if (!status.ok()) break;
    }
    if (status.ok()) status = save(draft_);
    if (!status.ok()) {
      bool restored = true;
      while (attempted > 0) {
        --attempted;
        if (!sound.set_sound_device_volume(attempted, before[attempted]).ok()) restored = false;
      }
      if (!restored) status.detail += "; sound state rollback failed";
      return fail(status);
    }
    close();
    return {};
  }

 private:
  static bool contains(const Rect& r, const MacPointerEvent& e) {
    return e.x >= r.x && e.y >= r.y && e.x < r.x + r.width && e.y < r.y + r.height;
  }
  int& channel(int at) {
    auto& v = draft_[at / 2];
    return at % 2 == 0 ? v.left_db : v.right_db;
  }
  void pick(int item) {
    selected_ = std::clamp(item, 0, slider_count() + 2);
    if (selected_ >= slider_count()) return;
    last_slider_ = selected_;
    const int device = selected_ / 2;
    first_ = std::clamp(first_, std::max(0, device - kVisibleDevices + 1), device);
  }
  Result activate(int button) {
    if (button == 0) return Result::Commit;
    if (button == 1) return Result::Cancel;
    std::fill(draft_.begin(), draft_.end(), MacSoundDeviceVolume{});
    return Result::None;
  }
  Status fail(Status status) {
    error_ = status.detail.empty() ? "Volume could not be saved" : status.detail;
    return status;
  }
  std::vector<std::string> names_;
  std::vector<MacSoundDeviceVolume> draft_;
  bool open_ = false;
  int first_ = 0, selected_ = 0, last_slider_ = 0, drag_ = -1;
  std::uint64_t drag_pointer_ = 0;
  std::string error_;
};

} // namespace neo::mac
