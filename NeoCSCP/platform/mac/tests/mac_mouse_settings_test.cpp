// TEM-0287: production state machine, ini and event router, no app/window.
#include "mac_mouse_settings_dialog.hpp"
#include "mac_mouse_settings_menu.hpp"
#include "mac_menu_data_per_machine.hpp"
#include "mac_strings.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace neo;
using namespace neo::mac;
void check(bool v, const char* msg) { if (!v) throw std::runtime_error(msg); std::cout << "PASS: " << msg << '\n'; }
MacHostKeyEvent key(unsigned c) { MacHostKeyEvent e; e.native_code=c; e.phase=KeyPhase::Down; return e; }
std::string bytes(const std::string& p) { std::ifstream f(p); return {std::istreambuf_iterator<char>(f), {}}; }
struct Sink : IWsObjectHandler {
  int x=0,y=0,swipes=0;
  bool scroll(const MacScrollIntent& i, const std::string&) override {
    x+=i.dx; y+=i.dy; if(i.source==MacScrollIntent::Source::Swipe) ++swipes; return true;
  }
};
int main(int argc, char** argv) {
 try {
  check(argc==2,"fixture directory supplied"); const std::string path=std::string(argv[1])+"/mouse.ini";
  { std::ofstream f(path); f << "[Mouse]\nMouseSensitivity=3\n[Unknown]\nKeep=42\n"; }
  MacMenuConfig c; check(read_mac_menu_config(path,&c).ok() && c.mouse_sensitivity==3 && c.wheel_sensitivity==5,"old ini mouse unchanged, absent wheel defaults to 5");
  const auto original=bytes(path); MacMouseSettingsDialog d; d.open(c);
  d.key(key(124)); d.key(key(125)); d.key(key(123));
  check(d.values()==MacMouseSettingsDialog::Values{4,4} && c.mouse_sensitivity==3 && c.wheel_sensitivity==5 && bytes(path)==original,"both draft sliders leave live config and ini unchanged");
  check(d.key(key(53))==MacMouseSettingsDialog::Result::Cancel,"Esc requests Cancel"); d.close();
  check(bytes(path)==original && !std::filesystem::exists(path+".0"),"Cancel leaves ini and history unchanged");
  d.open(c); d.key(key(124)); d.key(key(125)); d.key(key(124));
  check(d.selected()==1,"Down selects wheel"); d.key(key(125)); check(d.selected()==2,"Down from last slider enters fixed OK");
  d.key(key(48)); check(d.selected()==1,"HTAB returns to last setting"); d.key(key(48)); check(d.selected()==2,"HTAB enters buttons");
  d.key(key(124)); check(d.key(key(36))==MacMouseSettingsDialog::Result::Cancel,"Right then Enter selects Cancel");
  d.key(key(123)); check(d.key(key(36))==MacMouseSettingsDialog::Result::Commit,"Left then Enter selects OK");
  int saves=0,applied=0;
  const auto apply=[&](){++applied; return Status{};};
  check(!d.commit(c,apply,[&](){++saves; return Status{Status::Unavailable,"injected save failure"};}).ok(),"save failure returned");
  check(d.is_open() && d.error()=="injected save failure" && c.mouse_sensitivity==3 && c.wheel_sensitivity==5 && applied==2 && saves==1,"save failure rolls memory back, reapplies previous, keeps error dialog open");
  check(d.commit(c,apply,[&](){++saves; return write_mac_menu_frontend_config(path,c);}).ok(),"retry persists both values together");
  check(!d.is_open() && c.mouse_sensitivity==4 && c.wheel_sensitivity==6 && saves==2,"OK closes and commits both");
  MacMenuConfig loaded; check(read_mac_menu_config(path,&loaded).ok() && loaded.mouse_sensitivity==4 && loaded.wheel_sensitivity==6 && bytes(path).find("Keep=42")!=std::string::npos,"ini round trip preserves unrelated key");
  d.open(c); d.key(key(124)); int save_after_apply_failure=0;
  check(!d.commit(c,[](){return Status{Status::Unavailable,"apply failure"};},[&](){++save_after_apply_failure; return Status{};}).ok() && save_after_apply_failure==0 && c.mouse_sensitivity==4 && d.is_open(),"apply failure never saves and restores memory"); d.close();
  for(const Rect v : {Rect{0,0,480,320},Rect{0,0,960,640},Rect{0,0,640,960},Rect{0,0,1920,320}}) {
    d.open(c); auto l=MacMouseSettingsDialog::layout(v);
    check(l.buttons[0].y+l.buttons[0].height<=l.panel.y+l.panel.height && l.buttons[0].y>=l.footer.y+l.footer.height,"buttons fixed inside bottom band below footer");
    MacPointerEvent p; p.pointer_id=1; p.buttons=1; p.phase=MacPointerPhase::Down; p.x=l.tracks[0].x; p.y=l.tracks[0].y; d.pointer(p,v);
    p.phase=MacPointerPhase::Move; p.buttons=0; p.x=l.tracks[0].x+l.tracks[0].width; d.pointer(p,v);
    check(d.values()[0]==10 && c.mouse_sensitivity==4,"captured drag reaches 10 without live change");
    p.phase=MacPointerPhase::Up; d.pointer(p,v); p.buttons=1; p.phase=MacPointerPhase::Down; p.x=l.buttons[1].x+1;p.y=l.buttons[1].y+1;
    check(d.pointer(p,v)==MacMouseSettingsDialog::Result::Cancel,"fixed Cancel is clickable"); d.close();
  }
  auto nodes=mac_menu_nodes_per_machine("x1turbo"); int mouse=-1,legacy=0; for(size_t i=0;i<nodes.size();++i) if(nodes[i].label=="Mouse")mouse=i;
  for(const auto& n:nodes) if(n.parent==mouse) { ++legacy; std::cout<<"BEFORE Host > Mouse: "<<n.label<<'\n'; }
  check(legacy==11,"measured generated x1turbo Mouse has eleven sensitivity values"); mac_project_mouse_settings_menu(nodes); int count=0;
  for(const auto& n:nodes) if(n.parent==mouse) {++count;check(n.command=="mouse_settings_dialog","Mouse child is local settings command");}
  check(count==1,"projected Host > Mouse has exactly one settings child");
  check(mac_ui_string("settings.legend","en")=="[HTAB] Switch [↑] [↓] Choose [Enter] Decide [Esc] Cancel" && mac_ui_string("settings.legend","ja").find("切替")!=std::string::npos,"English/Japanese TEM-0346 legend");
  for(int index : {0,1,5,10}) {
    Sink sink; WsObject tree("root",{0,0,1000,1000},&sink); MacEventRouter router;router.set_root(&tree); router.set_wheel_sensitivity_reader([&](){return index;});
    router.wheel(0,5,false); check(sink.y==index,"wheel index/5 exact multiplier"); sink.x=sink.y=0;
    for(int i=0;i<5;++i) router.wheel(1,-1,false);
    std::cout<<"MEASURE wheel index="<<index<<" five (1,-1) => ("<<sink.x<<','<<sink.y<<")\n";
    check(sink.x==index && sink.y==-index,"positive/negative fractional deltas accumulate across five events");
    MacPointerEvent p;p.pointer_id=1;p.phase=MacPointerPhase::Down;p.buttons=1;p.x=100;p.y=100;router.pointer(p);
    p.phase=MacPointerPhase::Move;p.x=124;p.y=76;router.pointer(p);
    check(sink.swipes==1 && sink.x==index+3 && sink.y==-index+3,"swipe output is (3,3) at every wheel index");
  }
  { int index=1; Sink sink; WsObject tree("root",{0,0,100,100},&sink);MacEventRouter router;router.set_root(&tree);router.set_wheel_sensitivity_reader([&](){return index;});
    router.wheel(0,1,false);index=0;router.wheel(0,100,false);index=5;router.wheel(0,1,false);check(sink.y==1,"setting change clears remainder, zero disables without carry leak");
    router.wheel(16,-24,true);check(sink.x==2 && sink.y==-2,"index 5 preserves original precise pixel-to-line normalization");
  }
  std::cout<<"RESULT: PASS TEM-0287 production state/config/router tests\n";
 } catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1;}
}
