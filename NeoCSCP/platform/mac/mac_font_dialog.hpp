#pragma once

#include "mac_events.hpp"
#include "mac_settings_dialog.hpp"

#include <algorithm>
#include <array>
#include <istream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace neo::mac {

inline constexpr char kMacFontDialogCommand[] = "font_dialog";

struct MacFontChoice {
  std::string id, family, path;
};

// Built by mac_app_bundle.py from the digest-matched TEM-0363 measurements
// and the same catalog used to package and validate the font binaries.
inline std::vector<MacFontChoice> mac_font_choices(std::istream& in,
                                                  const std::string& locale) {
  std::string line;
  if (!std::getline(in, line) || line != "neocscp-mac-font-choices/1") return {};
  std::vector<MacFontChoice> rows;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    MacFontChoice choice;
    std::string languages;
    if (!std::getline(fields, choice.id, '\t') || !std::getline(fields, choice.family, '\t') ||
        !std::getline(fields, choice.path, '\t') || !std::getline(fields, languages) ||
        choice.id.empty() || choice.family.empty() || choice.path.rfind("font/", 0) != 0 ||
        choice.path.find("..") != std::string::npos) return {};
    if ((" " + languages + " ").find(" " + locale + " ") != std::string::npos)
      rows.push_back(std::move(choice));
  }
  return rows;
}

class MacFontDialog {
 public:
  enum class Result { None, Commit, Cancel };
  struct Row { int index; Rect box; };
  struct Layout {
    Rect panel{}, title{}, legend{}, error{};
    std::array<Rect, 2> buttons{};
    std::vector<Row> rows;
  };

  void open(std::vector<MacFontChoice> choices, const std::string& current) {
    choices_ = std::move(choices);
    current_ = current;
    first_ = draft_ = focus_ = 0;
    for (int i = 0; i < count(); ++i)
      if (choices_[i].path == current) { draft_ = focus_ = i; break; }
    reveal();
    error_ = false;
    open_ = true;
  }
  void close() { open_ = false; error_ = false; }
  bool is_open() const { return open_; }
  bool failed() const { return error_; }
  void show_error() { error_ = true; }
  int focus() const { return focus_; }
  int selected() const { return draft_; }
  int count() const { return static_cast<int>(choices_.size()); }
  const auto& choices() const { return choices_; }
  const std::string& current_path() const { return current_; }
  const MacFontChoice* choice() const {
    return count() ? &choices_[draft_] : nullptr;
  }

  Layout layout(const Rect& v) const {
    Layout l;
    if (v.width < 60 || v.height < 56) return l;
    const int w = v.width * 4 / 5;
    const int h = v.height * 9 / 10;
    const int x = v.x + (v.width - w) / 2;
    const int y = v.y + (v.height - h) / 2;
    const int p = std::max(2, w / 35);
    const int title_h = std::max(1, h / 10);
    const int button_h = std::max(1, h / 12);
    const int by = y + h - button_h - std::max(2, h / 28);
    l.panel = {x,y,w,h};
    l.title = {x+p,y+title_h/4,w-2*p,title_h};
    l.buttons = mac_settings_buttons<2>({x+p,by,w-2*p,button_h},p);
    l.legend = {x+p,by-2*button_h,w-2*p,button_h};
    l.error = {x+p,by-button_h,w-2*p,button_h};
    const int top = y + title_h * 3 / 2;
    const int rh = std::max(1, (l.legend.y - top) / kRows);
    for (int i = first_; i < count() && i < first_ + kRows; ++i)
      l.rows.push_back({i,{x+p,top+(i-first_)*rh,w-2*p,rh}});
    return l;
  }

  Result key(const MacHostKeyEvent& e) {
    if (!open_ || e.phase != KeyPhase::Down) return Result::None;
    const int n = count();
    switch (e.native_code) {
      case 53: return Result::Cancel;
      case 48: if (!e.repeat && n) focus_ = mac_settings_switch(focus_, n, draft_); break;
      case 125:
        if (focus_ < n) pick(focus_ + 1);
        else focus_ = n + 1;
        break;
      case 126:
        if (focus_ == n + 1) focus_ = n;
        else if (n) pick(focus_ == n ? n - 1 : std::max(0, focus_ - 1));
        break;
      case 123: case 124:
        if (focus_ >= n) focus_ = n + (e.native_code == 124 ? 1 : 0);
        break;
      case 36: case 76:
        if (!e.repeat) {
          if (focus_ == n + 1) return Result::Cancel;
          if (focus_ == n && n) return Result::Commit;
          if (focus_ < n) focus_ = n;
        }
        break;
      default: break;
    }
    return Result::None;
  }
  Result pointer(const MacPointerEvent& e, const Rect& viewport) {
    if (!open_ || e.phase != MacPointerPhase::Down || !e.primary_down()) return Result::None;
    const auto l = layout(viewport);
    const auto hit = [&](const Rect& r) {
      return e.x >= r.x && e.y >= r.y && e.x < r.x + r.width && e.y < r.y + r.height;
    };
    if (hit(l.buttons[1])) return Result::Cancel;
    if (count() && hit(l.buttons[0])) return Result::Commit;
    for (const auto& row : l.rows)
      if (hit(row.box)) { pick(row.index); break; }
    return Result::None;
  }
  void scroll(int dy) {
    if (!open_ || !count() || !dy) return;
    pick(std::clamp(draft_ - std::clamp(dy, -3, 3), 0, count()-1));
  }

 private:
  static constexpr int kRows = 6;
  void reveal() { first_ = std::clamp(first_, std::max(0, draft_-kRows+1), draft_); }
  void pick(int i) {
    focus_ = i;
    if (i < count()) { draft_ = i; reveal(); }
  }
  std::vector<MacFontChoice> choices_;
  std::string current_;
  int first_ = 0, draft_ = 0, focus_ = 0;
  bool open_ = false, error_ = false;
};

} // namespace neo::mac
