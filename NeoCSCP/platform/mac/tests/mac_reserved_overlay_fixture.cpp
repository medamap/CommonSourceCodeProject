// Production objects, no NSApplication, VM execution, or window creation.
#include "mac_icons_wallpaper.hpp"
#include "mac_media.hpp"
#include "mac_config.hpp"
#include "mac_menu_view.hpp"
#include "mac_strings.hpp"
#include <iostream>
#include <stdexcept>
using namespace neo;
using namespace neo::mac;
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
bool same(Rect a,Rect b) { return a.x==b.x && a.y==b.y && a.width==b.width && a.height==b.height; }
struct TapePort:media::IMediaPort,IMacTapeTransportPort {
  bool occupied=false,playing=false; int position=0;
  Status insert(media::MediaKind,unsigned,const std::string&,unsigned) override { occupied=true;return {}; }
  Status eject(media::MediaKind,unsigned) override { occupied=false;return {}; }
  Result<media::MediaSlotState> query(media::MediaKind,unsigned) const override {
    media::MediaSlotState state; state.occupied=occupied; return {Status{},state};
  }
  Status push_tape_transport(MacTapeTransport,unsigned) override {return {};}
  bool tape_playing(unsigned) const override {return playing;}
  int tape_position(unsigned) const override {return position;}
};
int main() { try {
  MacIconsWallpaperLayer layer;
  gui::MachineIconCapabilities caps; caps.has_mouse=caps.has_joystick=true;
  caps.media_slots={{gui::MediaIconKind::Tape,0},{gui::MediaIconKind::Floppy,0}};
  require(layer.configure_machine(caps).ok(),"configure icons");
  for(auto size:{Rect{0,0,1920,1280},Rect{0,0,720,1500},Rect{0,0,320,640}}) {
    auto result=layer.update_layout(size.width,size.height,640,400);
    require(result.status.ok() && result.value,"production layout");
    auto lay=*result.value;
    auto canonical=calculate_mac_layout_px(size.width,size.height,640,400,layer.controller().policy(),MacSurfacePolicy{},
      layer.controller().media_icons().size(),layer.controller().system_icons().size());
    require(canonical.status.ok() && canonical.value,"canonical layout");
    require(same(lay->vm_screen_rect,canonical.value->screen_area_rect),"VM geometry matches canonical");
    require(same(lay->progress_bar_rect,canonical.value->progress_bar_rect),"progress matches canonical");
    require(lay->media_band.icon_width_px==canonical.value->file_band.icon_width_px &&
      lay->media_band.icon_height_px==canonical.value->file_band.icon_height_px,"media icon aspect matches Android geometry");
    require(lay->system_band.icon_width_px==canonical.value->system_band.icon_width_px &&
      lay->system_band.icon_height_px==canonical.value->system_band.icon_height_px,"system icon aspect matches Android geometry");
    require(lay->icons.size()==canonical.value->icons.size(),"all icons preserved");
    for(size_t i=0;i<lay->icons.size();++i) {
      const auto& icon=lay->icons[i];
      require(same(icon.rect,canonical.value->icons[i].rect),"icon geometry matches canonical");
      if(icon.visible) {
        auto hit=layer.hit_test(lay->generation,icon.clipped_rect.x,icon.clipped_rect.y);
        require(hit.status.ok() && hit.value && hit.value->has_value(),"shared geometry is hittable");
      }
    }
    layer.set_progress(true,47);
    gui::IconsWallpaperController::DrawInputs inputs;
    inputs.surface_generation=1; inputs.vm_texture={11,1}; inputs.icon_atlas_texture={12,1};
    inputs.vm_source_width=640; inputs.vm_source_height=400;
    inputs.vm_sampling=Sampling::Bilinear;
    auto draw=layer.controller().build_draw_list(inputs);
    require(draw.status.ok() && draw.value,"progress draw list");
    bool green=false;
    for(const auto& cmd:draw.value->commands) if(cmd.kind==DrawKind::FillRect && cmd.destination.y==lay->progress_bar_rect.y &&
       cmd.destination.height==lay->progress_bar_rect.height) green=true;
    require(green,"visible progress has a real draw command");
    size_t glyph_runs=0;
    for(const auto& cmd:draw.value->commands) if(cmd.kind==DrawKind::GlyphRun) {
      ++glyph_runs;
      require(cmd.sampling==Sampling::Bilinear,"icon glyph uses configured bilinear sampling");
      require(cmd.glyphs.size()==1,"one glyph per icon draw command");
      if(!cmd.glyphs.empty()) {
        const auto& glyph=cmd.glyphs.front();
        bool shared_rect=false;
        for(const auto& icon:lay->icons) if(icon.visible && same(icon.clipped_rect,glyph.destination)) shared_rect=true;
        require(shared_rect,"drawn icon and hit-test icon share the same clipped rectangle");
      }
    }
    require(glyph_runs>0,"visible icon glyphs are drawn");
  }
  for(auto raw:{"stretch","stretch_aspect","aspect_stretch","fill","stretch_full","dot_by_dot"}) {
    std::string canonical; require(normalize_mac_stretch_mode(raw,&canonical),"legacy INI accepted");
    require(canonical==(std::string(raw)=="fill" || std::string(raw)=="stretch_full"?"stretch_full":std::string(raw)=="dot_by_dot"?"dot_by_dot":"aspect_stretch"),"INI migration meaning");
    std::string again; require(normalize_mac_stretch_mode(canonical,&again) && again==canonical,"migration idempotent");
  }
  require(MacShellConfig{}.stretch_mode=="aspect_stretch","default is aspect stretch");
  TapePort port;
  media::MediaMachineProfile profile; profile.machine_id="x1turbo"; profile.slots={{media::MediaKind::Tape,1}};
  auto made=MacMediaController::create(profile,&port,&layer);
  require(made.status.ok() && made.value,"tape controller"); auto& media=**made.value;
  require(!media.tape_progress().visible,"empty tape hidden");
  require(media.open_media(media::MediaKind::Tape,0,"fixture.wav").ok(),"mount tape through production manager");
  require(!media.tape_progress().visible,"stopped tape hidden");
  port.playing=true; port.position=47;
  require(media.tape_progress().visible && media.tape_progress().percent==47,"live transport drives percent");
  port.position=200; require(media.tape_progress().percent==100,"percent clamped high");
  port.position=-4; require(media.tape_progress().percent==0,"percent clamped low");
  port.playing=false; require(!media.tape_progress().visible,"stop hides progress");
  auto created=MacMenuController::create("persistent/font/dotgothic16/DotGothic16-Regular.ttf","ja",16,"x1turbo");
  require(created.status.ok() && created.value,"production menu"); auto& menu=**created.value;
  menu.open_root();
  const auto enter=[&](std::string name) {
    require(menu.draw(1,TextureKey{1,1},Rect{0,0,960,640}).status.ok(),"draw menu");
    for(const auto& row:menu.rows()) if(row.label==name) { auto id=row.id; menu.select(id);menu.activate_item(id);return; }
    throw std::runtime_error("missing menu row "+name);
  };
  enter("Mac");enter("Display");enter("Stretch Mode");
  require(menu.draw(1,TextureKey{1,1},Rect{0,0,960,640}).status.ok(),"draw stretch menu");
  int modes=0;for(const auto& row:menu.rows()) if(row.label=="Stretch" || row.label=="Aspect Stretch" || row.label=="Dot by Dot") ++modes;
  require(modes==3,"exactly three stretch choices");
  for(const auto& row:menu.rows()) require(row.label!="Fill","obsolete Fill absent");
  menu.set_label_overrides(mac_menu_label_overrides("ja"));
  require(menu.draw(1,TextureKey{1,1},Rect{0,0,960,640}).status.ok(),"Japanese menu");
  int ja=0;for(const auto& row:menu.rows()) if(row.label=="ストレッチ" || row.label=="アスペクトストレッチ" || row.label=="ドットバイドット") ++ja;
  require(ja==3,"three Japanese labels");
  std::cout<<"RESULT: PASS canonical overlay, hit-test, progress transport/draw, INI migration, three localized menu modes\n";
} catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; } }
