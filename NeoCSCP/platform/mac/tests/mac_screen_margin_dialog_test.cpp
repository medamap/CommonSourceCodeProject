#include "mac_screen_margin_dialog.hpp"
#include "mac_screen_margin_menu.hpp"
#include "mac_menu_data_per_machine.hpp"
#include "mac_layout.hpp"
#include "mac_strings.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
using namespace neo;
using namespace neo::mac;
void check(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
  std::cout << "PASS: " << message << '\n';
}
std::string bytes(const std::string& path) {
  std::ifstream f(path); return {std::istreambuf_iterator<char>(f), {}};
}
MacHostKeyEvent key(unsigned code, KeyPhase phase = KeyPhase::Down) {
  MacHostKeyEvent e; e.native_code = code; e.phase = phase; return e;
}
int main(int argc, char** argv) {
  try {
    check(argc == 2, "fixture path supplied");
    const std::string path = argv[1];
    MacMenuConfig config;
    config.screen_top_margin_set = config.screen_bottom_margin_set = true;
    check(write_mac_menu_config(path, config).ok(), "initial ini saved");
    const auto original = bytes(path);
    MacScreenMarginDialog dialog;
    dialog.open(config);
    check(dialog.values() == MacScreenMarginDialog::current(config), "open initializes current values");
    dialog.key(key(124)); dialog.key(key(125)); dialog.key(key(123));
    check(bytes(path) == original && config.screen_top_margin == 90,
          "slider edits preserve ini and live config before OK");
    check(dialog.key(key(53)) == MacScreenMarginDialog::Result::Cancel, "Escape requests Cancel");
    dialog.close();
    check(bytes(path) == original && !std::filesystem::exists(path + ".0"),
          "Cancel preserves ini bytes and backup history");
    dialog.open(config);
    for (int i = 0; i < 20; ++i) dialog.key(key(124));
    check(dialog.values()[0] == 270, "right clamps at 270");
    for (int i = 0; i < 20; ++i) dialog.key(key(123));
    check(dialog.values()[0] == 0, "left clamps at 0");
    dialog.key(key(124, KeyPhase::Up));
    check(dialog.values()[0] == 0, "key release does not edit");
    const Rect viewport{0,0,960,640};
    const auto layout = MacScreenMarginDialog::layout(viewport);
    MacPointerEvent e; e.buttons = 1; e.phase = MacPointerPhase::Down;
    for (int i = 0; i < 4; ++i) {
      e.x = layout.tracks[i].x; e.y = layout.tracks[i].y;
      dialog.pointer(e, viewport);
      e.phase = MacPointerPhase::Move;
      e.x = layout.tracks[i].x + layout.tracks[i].width * (i + 1) / 9;
      dialog.pointer(e, viewport);
      e.phase = MacPointerPhase::Up; dialog.pointer(e, viewport);
      e.phase = MacPointerPhase::Down;
    }
    check(dialog.values() == MacScreenMarginDialog::Values{30,60,90,120}, "four drag tracks snap to 30-pixel steps");
    // Native/synthetic move events can lack the global pressed-button mask.
    e.x = layout.tracks[3].x; e.y = layout.tracks[3].y;
    e.pointer_id = 7; e.buttons = 1; e.phase = MacPointerPhase::Down;
    dialog.pointer(e, viewport);
    e.buttons = 0; e.phase = MacPointerPhase::Move;
    e.x += layout.tracks[3].width / 3;
    dialog.pointer(e, viewport);
    check(dialog.values()[3] == 90, "captured drag follows move without global button mask");
    e.pointer_id = 8; e.x = layout.tracks[3].x;
    dialog.pointer(e, viewport);
    check(dialog.values()[3] == 90, "another pointer cannot change captured slider");
    e.pointer_id = 7; e.phase = MacPointerPhase::Up;
    e.x = layout.tracks[3].x + layout.tracks[3].width * 4 / 9;
    dialog.pointer(e, viewport);
    check(dialog.values()[3] == 120, "release applies final drag position before ending capture");
    e.phase = MacPointerPhase::Move; e.x = layout.tracks[3].x;
    dialog.pointer(e, viewport);
    check(dialog.values()[3] == 120, "hover after release cannot change slider");
    e.buttons = 1; e.phase = MacPointerPhase::Down;
    dialog.key(key(125));
    check(dialog.selected() == 4, "Down from final slider reaches OK");
    dialog.key(key(48)); check(dialog.selected() == 3, "HTAB returns to remembered slider");
    dialog.key(key(48)); check(dialog.selected() == 4, "HTAB switches to button group");
    dialog.key(key(124));
    check(dialog.key(key(36)) == MacScreenMarginDialog::Result::Cancel, "keyboard selects Cancel");
    dialog.key(key(123));
    check(dialog.key(key(36)) == MacScreenMarginDialog::Result::Commit, "keyboard selects OK");
    int saves = 0, applies = 0;
    MacScreenMarginDialog::Values live = MacScreenMarginDialog::current(config);
    Rect live_rect{};
    check(dialog.commit(config, [&]() {
      ++applies; live = MacScreenMarginDialog::current(config);
      auto policy = make_layout_policy_from_menu_config(config);
      if (!policy.status.ok()) return policy.status;
      MacSurfacePolicy surface{};
      surface.safe_inset_left = config.screen_left_margin;
      surface.safe_inset_right = config.screen_right_margin;
      surface.maximized = true;
      auto computed = calculate_mac_layout_px(960,640,640,400,*policy.value,surface,4,11,1);
      if (computed.value) live_rect = computed.value->viewport_rect;
      return computed.status;
    }, [&]() { ++saves; return write_mac_menu_frontend_config(path, config); }).ok(), "OK commits through existing frontend writer");
    check(!dialog.is_open() && saves == 1 && applies == 1, "OK applies all four with one save and closes");
    MacMenuConfig loaded; check(read_mac_menu_config(path, &loaded).ok(), "read saved ini");
    check(MacScreenMarginDialog::current(loaded) == live && live == dialog.values(), "all four ini keys equal applied layout values");
    check(live_rect.x >= 90 && live_rect.y >= 30 &&
          live_rect.x + live_rect.width <= 960 - 120 &&
          live_rect.y + live_rect.height <= 640 - 60, "OK applies four margins to production maximized layout");
    check(bytes(path + ".0") == original, "rotating writer retains whole previous ini");
    const auto accepted = bytes(path);
    dialog.open(config); dialog.key(key(124));
    check(!dialog.commit(config, []() {return Status{};}, []() {
      return Status{Status::Unavailable,"fixture save failure"};
    }).ok() && dialog.is_open(), "failed commit stays open with error");
    check(MacScreenMarginDialog::current(config) == live && bytes(path) == accepted,
          "failed save restores configuration");
    dialog.close(); dialog.open(config);
    dialog.scroll(-3); check(dialog.selected() == 3, "wheel moves through slider group");
    dialog.scroll(-1); check(dialog.selected() == 4, "wheel reaches fixed button row");
    e.x = layout.buttons[1].x + 1; e.y = layout.buttons[1].y + 1;
    check(dialog.pointer(e,viewport) == MacScreenMarginDialog::Result::Cancel, "single click activates Cancel");
    e.x = layout.buttons[0].x + 1; e.native_click_count = 2;
    check(dialog.pointer(e,viewport) == MacScreenMarginDialog::Result::Commit, "double click activates OK");
    for (const auto v : {Rect{0,0,480,320}, Rect{0,0,640,960}, Rect{0,0,1920,1280}, Rect{0,0,960,360}, Rect{0,0,1920,320}}) {
      const auto l = MacScreenMarginDialog::layout(v);
      check(l.buttons[0].y > l.rows[3].y + l.rows[3].height &&
            l.buttons[1].y + l.buttons[1].height <= l.panel.y + l.panel.height &&
            l.panel.x >= v.x && l.panel.y >= v.y &&
            l.panel.x + l.panel.width <= v.width && l.panel.y + l.panel.height <= v.height,
            "proportional portrait/landscape/short layout keeps fixed buttons inside panel");
    }
    check(mac_ui_string("settings.legend", "en") ==
      "[HTAB] Switch [↑] [↓] Choose [Enter] Decide [Esc] Cancel", "unified English legend resource");
    check(mac_ui_string("settings.legend", "ja").find("切替") != std::string::npos,
          "unified Japanese legend resource");
    auto machines = mac_menu_per_machine_machines();
    if (std::find(machines.begin(), machines.end(), "x1turbo") == machines.end())
      machines.push_back("x1turbo");
    for (const std::string& machine : machines) {
      auto nodes = mac_menu_nodes_per_machine(machine);
      const bool has_margin_menu = std::any_of(nodes.begin(), nodes.end(), [](const auto& n) {
        return n.label == "Screen Top Margin";
      });
      mac_project_screen_margin_menu(nodes);
      const auto roots = mac_menu_root_indices_per_machine(machine);
      int margin = 0, old = 0;
      const auto walk = [&](const auto& self, int index) -> void {
        const auto& node = nodes[index];
        if (node.command == "screen_margin_dialog") ++margin;
        if (node.label == "Screen Top Margin" || node.label == "Screen Bottom Margin" ||
            node.label == "Screen Left Margin" || node.label == "Screen Right Margin") ++old;
        for (std::size_t j = 0; j < nodes.size(); ++j)
          if (nodes[j].parent == index) self(self, static_cast<int>(j));
      };
      for (int root : roots) walk(walk,root);
      std::cout << "MENU " << machine << " margin=" << margin << " old=" << old << std::endl;
      check(margin == (has_margin_menu ? 1 : 0) && old == 0, "projected production menu has one Screen Margin and no legacy popups");
    }
    std::cout << "RESULT: PASS TEM-0285 unit and persistence/menu fixtures\n";
  } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
