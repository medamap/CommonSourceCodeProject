#include "neo/input.hpp"
#include "generated-android-key-table.hpp"
#include <cassert>
#include <set>
using namespace neo;
struct Sink final: LegacySink { std::set<int> held; void key_down(int k,bool)override{held.insert(k);} void key_up(int k)override{held.erase(k);} };
static HostKey k(unsigned c){return {"android",c,0,KeyLocation::Standard};}
int main(){
 auto normal=std::make_shared<ImmutableKeyProfile>(generated_android::make_profile(false,false)); auto mz=std::make_shared<ImmutableKeyProfile>(generated_android::make_profile(true,true)); ProfileKeyMapper mapper(normal,1); Sink sink; LegacyKeyBridge bridge(512);
 auto a=mapper.map({k(59),KeyPhase::Down,false,0,1}); assert(a.status.ok()&&a.value&&a.value->key.name=="Keyboard.Legacy.VK_LSHIFT");
 assert(normal->map(k(0))==std::nullopt); assert(normal->map(k(7))->legacy_vk==0x30); assert(mz->map(k(111))->legacy_vk==8); assert(normal->map(k(111))->legacy_vk==0x1b);
 bridge.submit(*normal,{k(59),KeyPhase::Down,false,0,11},false); bridge.submit(*normal,{k(60),KeyPhase::Down,false,0,12},false); bridge.drain(sink); assert(sink.held.count(0xa0)&&sink.held.count(0xa1));
 bridge.submit(*normal,{k(59),KeyPhase::Up,false,0,11},false); bridge.submit(*normal,{k(60),KeyPhase::Up,false,0,12},false); bridge.drain(sink); assert(sink.held.empty());
 bridge.submit(*mz,{k(111),KeyPhase::Down,false,0,13},false); bridge.submit(*mz,{k(111),KeyPhase::Up,false,0,13},false); bridge.drain(sink); assert(sink.held.empty());
}
