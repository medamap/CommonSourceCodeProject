#include "neo/input.hpp"
#include "generated-android-key-table.hpp"
#include <algorithm>
#include <cassert>
#include <vector>

using namespace neo;

struct Sink final : LegacySink {
  std::vector<int> down, up;
  void key_down(int key, bool) override { down.push_back(key); }
  void key_up(int key) override { up.push_back(key); }
};
struct Text final : ITextInputConsumer {
  std::vector<TextInputEvent> events;
  void consume(const TextInputEvent& event) override { events.push_back(event); }
};
struct Gui final : IGuiInputConsumer {
  std::vector<KeyEvent> events;
  std::vector<TextInputEvent> texts;
  std::vector<FocusEvent> focuses;
  bool action_sent=false;
  GuiKeyOutcome key(const KeyEvent& event) override {
    events.push_back(event);
    if (event.key.name == "Keyboard.Legacy.VK_ESCAPE" && event.phase == KeyPhase::Down)
      return {true, {}};
    if (!action_sent && event.key.name == "Keyboard.Legacy.VK_0" && event.phase == KeyPhase::Down) {
      action_sent=true;
      return {true, {{{"Keyboard.Legacy.VK_ESCAPE"}, KeyPhase::Down, false, 900, 1}}};
    }
    return {};
  }
  void text(const TextInputEvent& event) override { texts.push_back(event); }
  void focus(const FocusEvent& event) override { focuses.push_back(event); }
};
static HostKey host(unsigned code) { return {"android", code, 0, KeyLocation::Standard}; }
static HostKeyEvent event(unsigned code, KeyPhase phase, std::uint64_t source) {
  return {host(code), phase, false, 0, source};
}
static bool has(const std::vector<int>& values, int value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

int main() {
  auto profile = std::make_shared<ImmutableKeyProfile>(
      generated_android::make_profile(false, false));
  auto mapper = std::make_shared<ProfileKeyMapper>(profile, 1);
  LegacyKeyBridge bridge(128); Sink sink; Text text; Gui gui;
  InputRouter router(profile, mapper, bridge, text, gui);

  assert(router.host(event(7, KeyPhase::Down, 1)).ok());
  assert(router.host(event(7, KeyPhase::Up, 1)).ok());
  bridge.drain(sink);
  assert(!has(sink.down, 0x30) && !has(sink.up, 0x30));
  // GUI action from the same host event reaches the bridge independently.
  assert(has(sink.down, 0x1b));
  assert(gui.events.size() >= 2 && gui.events[1].sequence > gui.events[0].sequence);

  // A consumed new press does not reach the VM.
  const auto before_consumed = sink.down.size();
  assert(router.host(event(111, KeyPhase::Down, 2)).ok());
  bridge.drain(sink); assert(sink.down.size() == before_consumed);

  // A release still reaches the bridge snapshot if the current mapper cannot map it.
  assert(router.host(event(7, KeyPhase::Down, 3)).ok()); bridge.drain(sink);
  assert(!router.host(event(999, KeyPhase::Up, 3)).ok()); bridge.drain(sink);
  assert(has(sink.up, 0x30));

  VirtualKeyAction action{{"Keyboard.Legacy.VK_0"}, KeyPhase::Down, false, 44, 1};
  assert(router.gui(action).ok());
  assert(!router.gui(action).ok()); // duplicate source cannot overwrite its snapshot
  action.phase = KeyPhase::Cancel; action.binding_generation = 0;
  assert(router.gui(action).ok()); bridge.drain(sink);
  assert(has(sink.up, 0x30));
  assert(!router.gui({{"Keyboard.Legacy.VK_0"}, KeyPhase::Down, false, 45, 2}).ok());
  assert(!router.gui({{"Keyboard.Legacy.NOT_PRESENT"}, KeyPhase::Down, false, 46, 1}).ok());

  router.text({TextInputEvent::Phase::CompositionUpdate, "a"});
  router.text({TextInputEvent::Phase::Commit, "a"});
  router.text({TextInputEvent::Phase::Cancel, ""});
  assert(text.events.size() == 3 && gui.texts.size() == 3);

  assert(router.host(event(7, KeyPhase::Down, 50)).ok()); bridge.drain(sink);
  router.focus({false}); bridge.drain(sink); assert(!gui.focuses.empty() && has(sink.up, 0x30));
  assert(router.host(event(7, KeyPhase::Down, 51)).ok()); bridge.drain(sink);
  router.pause(); bridge.drain(sink); assert(has(sink.up, 0x30));
  assert(router.host(event(7, KeyPhase::Down, 52)).ok()); bridge.drain(sink);
  router.ime_cancel(); bridge.drain(sink); assert(has(sink.up, 0x30));

  // A router retains the immutable profile after its caller drops its reference.
  auto retained = std::make_shared<ImmutableKeyProfile>(generated_android::make_profile(false, false));
  auto retained_mapper = std::make_shared<ProfileKeyMapper>(retained, 1);
  LegacyKeyBridge retained_bridge(8); Text retained_text; Gui retained_gui;
  InputRouter retained_router(retained, retained_mapper, retained_bridge, retained_text, retained_gui);
  retained.reset();
  assert(retained_router.host(event(7, KeyPhase::Down, 61)).ok());

  // Multiple hosts for one virtual key are valid only when they converge on one legacy key.
  auto same = std::make_shared<ImmutableKeyProfile>(std::vector<Mapping>{
      {host(1), {"Same"}, 10, 4}, {host(2), {"Same"}, 10, 4}});
  auto same_mapper = std::make_shared<ProfileKeyMapper>(same, 4);
  LegacyKeyBridge same_bridge(8); Text same_text; Gui same_gui;
  InputRouter same_router(same, same_mapper, same_bridge, same_text, same_gui);
  assert(same_router.gui({{"Same"}, KeyPhase::Down, false, 70, 4}).ok());
  auto different = std::make_shared<ImmutableKeyProfile>(std::vector<Mapping>{
      {host(3), {"Different"}, 11, 4}, {host(4), {"Different"}, 12, 4}});
  auto different_mapper = std::make_shared<ProfileKeyMapper>(different, 4);
  LegacyKeyBridge different_bridge(8); Text different_text; Gui different_gui;
  InputRouter different_router(different, different_mapper, different_bridge, different_text, different_gui);
  assert(!different_router.gui({{"Different"}, KeyPhase::Down, false, 71, 4}).ok());
}
