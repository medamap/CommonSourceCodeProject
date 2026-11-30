// TEM-0161 unit checks: the platform top level of the menu and the
// display filter configuration.
//
// Covers the menu data (the "{platform}" placeholder resolved to "Mac",
// the root order, the Display > Filter subtree with its two radio
// commands) and the shell configuration (the display_filter key: default,
// roundtrip, validation).  The live behavior (negotiation, readback
// pixels, mailbox) is covered by smoke_filter.
//
// Usage: test_filter
// Exit code 0 = all checks pass.

#include "mac_config.hpp"
#include "mac_menu_data.hpp"
#include "mac_menu_view.hpp"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& label) {
  if (cond) {
    ++g_pass;
    std::printf("PASS %s\n", label.c_str());
  } else {
    ++g_fail;
    std::printf("FAIL %s\n", label.c_str());
  }
}

std::string read_file(const std::string& path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  using namespace neo::mac;

  // --- The platform name and the menu tree -------------------------------
  check(std::string(mac_platform_menu_name()) == "Mac", "platform_name_mac");

  const auto& nodes = mac_menu_nodes();
  int root = -1, display = -1, filter = -1;
  int bilinear = -1, nearest = -1;
  bool placeholder_left = false;
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    const MacMenuNodeData& n = nodes[i];
    if (n.label.find("{platform}") != std::string::npos) placeholder_left = true;
    if (n.id == "mac-menu-node:platform-root") root = static_cast<int>(i);
    if (n.id == "mac-menu-node:platform-display") display = static_cast<int>(i);
    if (n.id == "mac-menu-node:platform-display-filter") filter = static_cast<int>(i);
    if (n.id == "mac-menu-node:display-filter-bilinear") bilinear = static_cast<int>(i);
    if (n.id == "mac-menu-node:display-filter-nearest") nearest = static_cast<int>(i);
  }
  check(!placeholder_left, "placeholder_resolved_everywhere");
  check(root >= 0 && nodes[static_cast<std::size_t>(root)].label == "Mac" &&
            nodes[static_cast<std::size_t>(root)].parent == -1 &&
            nodes[static_cast<std::size_t>(root)].kind == MacMenuNodeKind::Popup,
        "platform_root_is_mac");
  const auto& roots = mac_menu_root_indices();
  check(!roots.empty() && roots.back() == root, "platform_root_is_last_root");
  check(display >= 0 && nodes[static_cast<std::size_t>(display)].parent == root &&
            nodes[static_cast<std::size_t>(display)].label == "Display",
        "display_group_under_platform");
  check(filter >= 0 && nodes[static_cast<std::size_t>(filter)].parent == display &&
            nodes[static_cast<std::size_t>(filter)].label == "Filter",
        "filter_group_under_display");
  check(bilinear >= 0 && nearest >= 0 &&
            nodes[static_cast<std::size_t>(bilinear)].parent == filter &&
            nodes[static_cast<std::size_t>(nearest)].parent == filter &&
            nodes[static_cast<std::size_t>(bilinear)].ordinal <
                nodes[static_cast<std::size_t>(nearest)].ordinal &&
            nodes[static_cast<std::size_t>(bilinear)].command ==
                "display_filter_bilinear" &&
            nodes[static_cast<std::size_t>(nearest)].command ==
                "display_filter_nearest",
        "filter_radios_in_order");

  // --- The rendered menu: the bar and the radio check --------------------
  auto controller = MacMenuController::create(
      "persistent/font/dotgothic16/DotGothic16-Regular.ttf", "en", 16);
  check(controller.status.ok() && controller.value.has_value(),
        "menu_controller_created");
  if (controller.value.has_value()) {
    MacMenuController& menu = **controller.value;
    // The state of the filter commands, as the shell answers them for a
    // bilinear-capable backend with bilinear in effect.
    menu.set_command_state_hook(
        [](const std::string& command, bool* enabled, bool* checked,
           bool* radio, std::optional<std::string>* dyn) {
          (void)dyn;
          if (command == "display_filter_bilinear") {
            *enabled = true; *checked = true; *radio = true; return true;
          }
          if (command == "display_filter_nearest") {
            *enabled = true; *checked = false; *radio = true; return true;
          }
          return false;
        });
    menu.open_root();
    const auto bar = menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                               neo::Rect{0, 0, 1280, 800});
    check(bar.status.ok() && bar.value.has_value(), "menu_bar_draws");
    // The rows of the bar are the direct evidence of the top level: the
    // last root row carries the platform name.
    std::string last_root_label;
    for (const auto& row : menu.rows()) last_root_label = row.label;
    check(last_root_label == "Mac", "menu_bar_last_root_is_mac");
    // Open the platform popup chain and read the rows at each level.
    check(menu.open_popup("mac-menu-node:platform-root"), "platform_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    bool saw_display = false, saw_filter = false;
    for (const auto& row : menu.rows()) {
      if (row.id == "mac-menu-node:platform-display") saw_display = true;
    }
    check(saw_display, "display_row_visible");
    check(menu.open_popup("mac-menu-node:platform-display"), "display_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    for (const auto& row : menu.rows()) {
      if (row.id == "mac-menu-node:platform-display-filter") saw_filter = true;
    }
    check(saw_filter, "filter_row_visible");
    check(menu.open_popup("mac-menu-node:platform-display-filter"),
          "filter_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    bool saw_bilinear = false, saw_nearest = false;
    bool bilinear_checked = false;
    for (const auto& row : menu.rows()) {
      if (row.id == "mac-menu-node:display-filter-bilinear") {
        saw_bilinear = true;
        bilinear_checked = row.checked;
      }
      if (row.id == "mac-menu-node:display-filter-nearest") saw_nearest = true;
    }
    check(saw_bilinear && saw_nearest, "filter_radio_rows_visible");
    check(bilinear_checked, "bilinear_row_checked");
  }

  // The chain correction also opens the existing third levels: Host >
  // Screen carries popups of its own (the icon sizes).
  {
    auto c2 = MacMenuController::create(
        "persistent/font/dotgothic16/DotGothic16-Regular.ttf", "en", 16);
    check(c2.status.ok() && c2.value.has_value(), "second_controller_created");
    if (c2.value.has_value()) {
      MacMenuController& m2 = **c2.value;
      m2.open_root();
      (void)m2.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
      std::string host_id, screen_id, deep_id;
      for (const auto& row : m2.rows()) {
        if (row.label == "Host") host_id = row.id;
      }
      check(m2.open_popup(host_id), "host_opens");
      (void)m2.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
      for (const auto& row : m2.rows()) {
        if (row.label == "Screen") screen_id = row.id;
      }
      check(m2.open_popup(screen_id), "screen_opens");
      (void)m2.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
      for (const auto& row : m2.rows()) {
        if (row.hierarchy) { deep_id = row.id; break; }
      }
      check(!deep_id.empty() && m2.open_popup(deep_id),
            "third_level_popup_opens");
    }
  }

  // --- The shell configuration -------------------------------------------
  std::string canonical;
  check(normalize_mac_display_filter("bilinear", &canonical) &&
            canonical == "bilinear",
        "normalize_bilinear");
  check(normalize_mac_display_filter("NEAREST", &canonical) &&
            canonical == "nearest",
        "normalize_nearest_case");
  check(!normalize_mac_display_filter("linear", &canonical),
        "normalize_rejects_other");

  const std::string dir = "/tmp/test_filter_cfg";
  const std::string path = dir + "/mac_shell.ini";
  std::string cmd = "mkdir -p " + dir;
  (void)std::system(cmd.c_str());

  MacShellConfig cfg;
  cfg.machine = "x1turbo";
  cfg.display_filter = "nearest";
  std::string error;
  check(save_mac_shell_config(path, cfg, &error).ok(), "config_save_nearest");
  check(read_file(path).find("display_filter = nearest") != std::string::npos,
        "config_file_records_nearest");
  MacShellConfig loaded;
  check(load_mac_shell_config(path, &loaded, &error).ok() &&
            loaded.display_filter == "nearest",
        "config_roundtrip_nearest");

  MacShellConfig def;
  def.machine = "x1turbo";
  check(save_mac_shell_config(path, def, &error).ok(), "config_save_default");
  check(read_file(path).find("display_filter") == std::string::npos,
        "config_default_omits_key");
  MacShellConfig loaded_def;
  check(load_mac_shell_config(path, &loaded_def, &error).ok() &&
            loaded_def.display_filter == "bilinear",
        "config_default_is_bilinear");

  {
    std::ofstream out(path, std::ios::trunc);
    out << "[mac]\nmachine = x1turbo\ndisplay_filter = bogus\n";
  }
  MacShellConfig bad;
  check(!load_mac_shell_config(path, &bad, &error).ok(),
        "config_invalid_value_rejected");

  std::printf("UNIT RESULT: %s (%d/%d)\n", g_fail == 0 ? "PASS" : "FAIL",
              g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
