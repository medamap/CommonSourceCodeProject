#include "mac_layout.hpp"
#include <iostream>
using namespace neo;
using namespace neo::mac;
bool intersects(Rect a, Rect b) {
  return a.width>0 && a.height>0 && b.width>0 && b.height>0 &&
    a.x < b.x+b.width && b.x < a.x+a.width &&
    a.y < b.y+b.height && b.y < a.y+a.height;
}
int main() {
  int failures=0, cases=0;
  for (auto size : {Rect{0,0,1920,1280}, Rect{0,0,1400,1000}, Rect{0,0,720,1500}, Rect{0,0,320,640}, Rect{0,0,800,800}})
  for (unsigned band : {12u,19u,26u,33u,40u,47u,54u,61u})
  for (unsigned scale : {1u,2u})
  for (unsigned count : {4u,16u,32u})
  for (bool maximized : {false,true}) {
    auto policy=make_default_layout_policy();
    policy.horizontal_media_icon=policy.horizontal_system_icon=band;
    policy.vertical_media_icon=policy.vertical_system_icon=band;
    policy.digest.clear();
    MacSurfacePolicy surface; surface.retina_scale=scale;
    surface.maximized=maximized;
    surface.safe_inset_left=30; surface.safe_inset_right=60;
    auto result=calculate_mac_layout_px(size.width,size.height,640,400,policy,surface,count,11);
    if (!result.status.ok() || !result.value) { ++failures; continue; }
    const auto& s=*result.value;
    ++cases;
    // The composite occupies the entire interior AFTER the four outer margins.
    if (s.viewport_rect.x!=30 || s.viewport_rect.y!=90 ||
        s.viewport_rect.width!=size.width-90 || s.viewport_rect.height!=size.height-150) ++failures;
    for (auto mode : {FullscreenStretch::Fill, FullscreenStretch::Stretch, FullscreenStretch::DotByDot}) {
      const Rect vm=compute_stretched_vm_rect(s.screen_area_rect,640,400,640,480,mode);
      if (vm.x<s.screen_area_rect.x || vm.y<s.screen_area_rect.y ||
          vm.x+vm.width>s.screen_area_rect.x+s.screen_area_rect.width ||
          vm.y+vm.height>s.screen_area_rect.y+s.screen_area_rect.height) ++failures;
      if (intersects(vm,s.progress_bar_rect)) ++failures;
      for (const auto& icon:s.icons) if(intersects(vm,icon.rect)) ++failures;
      if(mode==FullscreenStretch::Fill && (vm.width!=s.screen_area_rect.width || vm.height!=s.screen_area_rect.height)) ++failures;
      if(mode==FullscreenStretch::Stretch && std::abs(vm.width*400-vm.height*640)>640) ++failures;
      if(mode==FullscreenStretch::DotByDot && s.screen_area_rect.width>=640 && s.screen_area_rect.height>=400 &&
         (vm.width%640 || vm.height%400 || vm.width/640!=vm.height/400)) ++failures;
    }
  }
  std::cout << "reserved layout cases="<<cases<<" modes=3 failures="<<failures<<"\n";
  return failures?1:0;
}
