#include "neo/input.hpp"
#include <cassert>
#include <thread>
using namespace neo;
struct Text final : ITextInputConsumer { unsigned calls=0; void consume(const TextInputEvent&) override { ++calls; } };
struct Gui final : IGuiInputConsumer { unsigned keys=0,texts=0,focuses=0; GuiKeyOutcome key(const KeyEvent&) override { ++keys; return {}; } void text(const TextInputEvent&) override { ++texts; } void focus(const FocusEvent&) override { ++focuses; } };
static HostKey h() { return {"owner",1,0,KeyLocation::Standard}; }
int main(){auto p=std::make_shared<ImmutableKeyProfile>(std::vector<Mapping>{{h(),{"Key"},65,1}});auto m=std::make_shared<ProfileKeyMapper>(p,1);LegacyKeyBridge b(8);Text t;Gui g;InputRouter r(p,m,b,t,g);assert(r.host({h(),KeyPhase::Down,false,0,1}).ok());bool host=false,gui=false,text=false,focus=false,pause=false,ime=false;std::thread wrong([&]{host=!r.host({h(),KeyPhase::Up,false,0,1}).ok();gui=!r.gui({{"Key"},KeyPhase::Down,false,2,1}).ok();text=!r.text({TextInputEvent::Phase::Commit,"x"}).ok();focus=!r.focus({false}).ok();pause=!r.pause().ok();ime=!r.ime_cancel().ok();});wrong.join();assert(host&&gui&&text&&focus&&pause&&ime);assert(t.calls==0&&g.texts==0&&g.focuses==0&&g.keys==1);}
