#include "mac_font_dialog.hpp"

#include <cassert>
#include <sstream>

using namespace neo::mac;

int main() {
  std::istringstream table("neocscp-mac-font-choices/1\na\tA\tfont/a.ttf\ten ja\n"
                           "b\tB\tfont/b.ttf\tja\nc\tC\tfont/c.ttf\tko\n");
  auto ja = mac_font_choices(table, "ja");
  assert(ja.size() == 2 && ja[0].id == "a" && ja[1].id == "b");
  std::istringstream malformed("neocscp-mac-font-choices/1\nx\tX\tfont/../x\ten\n");
  assert(mac_font_choices(malformed, "en").empty());
  auto choices = ja;
  for (int i = 0; i < 8; ++i) choices.push_back({"another", "Another", "font/another.ttf"});
  MacFontDialog d;
  d.open(choices, "font/b.ttf");
  assert(d.choice()->id == "b");
  auto key = [&](unsigned code) {
    MacHostKeyEvent e;
    e.native_code = code;
    return d.key(e);
  };
  using Result = MacFontDialog::Result;
  const neo::Rect vp{0,0,960,640};
  const auto initial = d.layout(vp);
  assert(initial.rows.size() == 6 && initial.rows.back().box.y < initial.legend.y);
  for (int i = 0; i < 8; ++i) assert(key(125) == Result::None);
  assert(d.focus() == d.count()-1 && d.layout(vp).rows.back().index == d.count()-1);
  const auto after = d.layout(vp);
  assert(after.buttons[0].y == initial.buttons[0].y && after.buttons[1].y == initial.buttons[1].y);
  assert(key(125) == Result::None && d.focus() == d.count());
  assert(key(48) == Result::None && d.focus() == d.count()-1);
  assert(key(48) == Result::None && d.focus() == d.count());
  assert(key(36) == Result::Commit);
  assert(key(124) == Result::None && key(36) == Result::Cancel);
  MacPointerEvent e;
  e.phase = MacPointerPhase::Down;
  e.buttons = 1;
  e.x = after.buttons[0].x + 1;
  e.y = after.buttons[0].y + 1;
  assert(d.pointer(e, vp) == Result::Commit);
  d.show_error();
  assert(d.is_open() && d.failed() && key(53) == Result::Cancel);
  d.close();
  d.open({}, "font/a.ttf");
  assert(!d.choice() && !d.failed() && d.pointer(e, vp) == Result::None);
  e.x = after.buttons[1].x + 1;
  assert(d.pointer(e, vp) == Result::Cancel);
}
