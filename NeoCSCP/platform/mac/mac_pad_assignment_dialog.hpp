#pragma once

#include "mac_host_pads.hpp"
#include "mac_events.hpp"
#include "mac_settings_dialog.hpp"

#include <algorithm>
#include <array>

namespace neo::mac {

class MacPadAssignmentDialog {
 public:
  enum class Result { None, Commit, Cancel };
  struct Layout {
    Rect panel{}, title{}, legend{}, error{};
    std::vector<Rect> rows;
    std::array<Rect,2> buttons{};
  };
  void open(std::vector<std::string> saved) {
    draft_ = std::move(saved);
    selected_ = last_ = 0;
    failed_ = false;
    open_ = true;
  }
  void close() { open_ = false; }
  bool is_open() const { return open_; }
  const auto& draft() const { return draft_; }
  int count() const { return static_cast<int>(draft_.size()); }
  int selected() const { return selected_; }
  bool failed() const { return failed_; }
  void fail() { failed_ = true; }

  Layout layout(const Rect& v) const {
    Layout l;
    if (v.width < 60 || v.height < 56) return l;
    const int w = v.width*4/5, h = v.height*9/10;
    const int x = v.x+(v.width-w)/2, y = v.y+(v.height-h)/2;
    const int p = std::max(2,w/35), bh = std::max(1,h/11);
    const int by = y+h-bh-std::max(2,h/25);
    l.panel = {x,y,w,h};
    l.title = {x+p,y+bh/4,w-2*p,bh};
    l.buttons = mac_settings_buttons<2>({x+p,by,w-2*p,bh},p);
    l.legend = {x+p,by-2*bh,w-2*p,bh};
    l.error = {x+p,by-bh,w-2*p,bh};
    const int rh = std::max(1,(l.legend.y-(y+2*bh))/static_cast<int>(kMacHostPadLimit));
    for (int i=0; i<count(); ++i) l.rows.push_back({x+p,y+2*bh+i*rh,w-2*p,rh});
    return l;
  }

  void scroll(int lines) { if (open_) select(selected_ - std::clamp(lines, -3, 3)); }

  Result key(const MacHostKeyEvent& e,const std::vector<MacHostPad>& pads) {
    if (!open_ || e.phase!=KeyPhase::Down) return Result::None;
    const int n=count();
    switch (e.native_code) {
      case 53: return Result::Cancel;
      case 48:
        if (!e.repeat) selected_ = mac_settings_switch(selected_, n, last_);
        break;
      case 125: if (selected_<n) select(selected_+1); break;
      case 126: select(selected_>=n ? n-1 : selected_-1); break;
      case 123: case 124: {
        const int d=e.native_code==123 ? -1 : 1;
        if (selected_<n) cycle(d,pads);
        else selected_=std::clamp(selected_+d,n,n+1);
        break;
      }
      case 36: case 76:
        if (!e.repeat) {
          if (selected_==n) return Result::Commit;
          if (selected_==n+1) return Result::Cancel;
          cycle(1,pads);
        }
        break;
      default: break;
    }
    return Result::None;
  }
  Result pointer(const MacPointerEvent& e,const Rect& v,const std::vector<MacHostPad>& pads) {
    if (!open_ || e.phase!=MacPointerPhase::Down || !e.primary_down()) return Result::None;
    const auto l=layout(v);
    const auto hit=[&](const Rect& r) {
      return e.x>=r.x && e.y>=r.y && e.x<r.x+r.width && e.y<r.y+r.height;
    };
    if (hit(l.buttons[0])) return Result::Commit;
    if (hit(l.buttons[1])) return Result::Cancel;
    for (int i=0; i<static_cast<int>(l.rows.size()); ++i) if (hit(l.rows[i])) {
      select(i); cycle(1,pads); break;
    }
    return Result::None;
  }
 private:
  void select(int i) {
    selected_=std::clamp(i,0,count()+1);
    if (selected_<count()) last_=selected_;
  }
  void cycle(int direction,const std::vector<MacHostPad>& pads) {
    std::vector<std::string> choices{"auto","off"};
    for (const auto& pad : pads) {
      const auto used=std::find(draft_.begin(),draft_.end(),pad.id);
      if (used==draft_.end() || used-draft_.begin()==selected_) choices.push_back(pad.id);
    }
    const auto found=std::find(choices.begin(),choices.end(),draft_[selected_]);
    const int sz=static_cast<int>(choices.size());
    const int index=found==choices.end() ? (direction>0 ? -1 : 0) : static_cast<int>(found-choices.begin());
    draft_[selected_]=choices[(sz+index+direction)%sz];
  }
  std::vector<std::string> draft_;
  int selected_=0,last_=0;
  bool open_=false,failed_=false;
};

} // namespace neo::mac
