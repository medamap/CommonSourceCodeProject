#include "neo/input.hpp"
#include <cassert>
#include <set>
#include <thread>

using namespace neo;
static HostKey key(unsigned code) { return {"thread-fixture", code, 0, KeyLocation::Standard}; }
struct ReentrantSink final : LegacySink {
  LegacyKeyBridge& bridge; std::set<int> held; bool reentered=false;
  explicit ReentrantSink(LegacyKeyBridge& value) : bridge(value) {}
  void key_down(int value, bool) override { held.insert(value); reentered=(bridge.queued()==0 && !bridge.diagnostics().empty()); }
  void key_up(int value) override { held.erase(value); }
};
int main() {
  ImmutableKeyProfile profile({{key(1), {"One"}, 1, 1}, {key(2), {"Two"}, 2, 1}, {key(3), {"Three"}, 3, 1}});
  LegacyKeyBridge bridge(8); ReentrantSink sink(bridge);
  assert(bridge.submit(profile, {key(1), KeyPhase::Down, false, 0, 1}, false).ok());
  assert(bridge.submit(profile, {key(1), KeyPhase::Down, false, 0, 1}, false).ok());
  assert(bridge.drain(sink).ok());
  assert(sink.reentered && sink.held.count(1));
  bool wrong_input=false, wrong_drain=false;
  std::thread producer([&] { wrong_input=!bridge.submit(profile, {key(2), KeyPhase::Down, false, 0, 2}, false).ok(); });
  producer.join();
  std::thread consumer([&] { wrong_drain=!bridge.drain(sink).ok(); });
  consumer.join();
  assert(wrong_input && wrong_drain);
  assert(bridge.focus_lost().ok()); assert(bridge.drain(sink).ok()); assert(sink.held.empty());

  LegacyKeyBridge full(1); ReentrantSink full_sink(full);
  assert(full.submit(profile, {key(1), KeyPhase::Down, false, 0, 10}, false).ok());
  assert(full.drain(full_sink).ok()); assert(full_sink.held.count(1));
  assert(full.submit(profile, {key(2), KeyPhase::Down, false, 0, 11}, false).ok());
  assert(!full.submit(profile, {key(3), KeyPhase::Down, false, 0, 12}, false).ok());
  assert(full.drain(full_sink).ok()); assert(full_sink.held.empty() && full.queued()==0);
}
