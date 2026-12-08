#include "neo/input.hpp"
#include <cassert>
#include <vector>
using namespace neo;
struct Sink final : LegacySink { std::vector<int> down, up; void key_down(int k, bool) override { down.push_back(k); } void key_up(int k) override { up.push_back(k); } };
static HostKey k(unsigned c, KeyLocation l = KeyLocation::Standard) { return {"android", c, 0, l}; }
int main() {
  ImmutableKeyProfile p({{k(59, KeyLocation::Left), {"Keyboard.Shift.Left"}, 0x10, 7}, {k(60, KeyLocation::Right), {"Keyboard.Shift.Right"}, 0x10, 7}, {k(111), {"Keyboard.Escape"}, 0x08, 7}, {k(7), {"Keyboard.Digit0"}, 0x60, 7}});
  assert(p.host_candidates({"Keyboard.Shift.Left"}).size() == 1 && !p.map(k(999)));
  auto profile=std::make_shared<ImmutableKeyProfile>(p); ProfileKeyMapper mapper(profile, 7); auto mapped=mapper.map({k(59, KeyLocation::Left),KeyPhase::Down,false,0,90}); assert(mapped.status.ok() && mapped.value && mapped.value->key.name == "Keyboard.Shift.Left");
  LegacyKeyBridge b(8); Sink s;
  b.submit(p, {k(59, KeyLocation::Left), KeyPhase::Down, false, 0, 1}, false);
  b.submit(p, {k(60, KeyLocation::Right), KeyPhase::Down, false, 0, 2}, false);
  b.submit(p, {k(59, KeyLocation::Left), KeyPhase::Up, false, 0, 1}, false); b.drain(s); assert(s.down.size() == 1 && s.up.empty());
  b.submit(p, {k(60, KeyLocation::Right), KeyPhase::Up, false, 0, 2}, false); b.drain(s); assert(s.up.size() == 1);
  b.submit(p, {k(111), KeyPhase::Down, false, 0, 3}, true); b.drain(s); assert(s.down.size() == 1);
  b.submit(p, {k(7), KeyPhase::Down, false, 0, 4}, false); b.focus_lost(); b.drain(s); assert(s.down.size() == 2 && s.up.size() == 2);
  b.submit(p, {k(7), KeyPhase::Up, false, 0, 77}, false); assert(!b.diagnostics().empty());
  ImmutableKeyProfile remapped({{k(7), {"Keyboard.Digit0"}, 0x61, 8}});
  b.submit(p, {k(7), KeyPhase::Down, false, 0, 5}, false); b.submit(remapped, {k(7), KeyPhase::Up, false, 0, 5}, false); b.drain(s); assert(s.down.back() == 0x60 && s.up.back() == 0x60);
  b.submit(p, {k(7), KeyPhase::Down, true, 0, 6}, false); b.submit(p, {k(7), KeyPhase::Down, true, 0, 6}, false); b.cancel_source(6, "IME reset"); b.drain(s); assert(s.down.back() == 0x60 && s.up.back() == 0x60);
  LegacyKeyBridge full(1); full.submit(p, {k(7), KeyPhase::Down, false, 0, 8}, false); full.submit(p, {k(111), KeyPhase::Down, false, 0, 9}, false); full.drain(s); assert(full.queued() == 0);
}
