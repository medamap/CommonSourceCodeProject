// TEM-0158 unit checks: the Draw Method group of the platform menu.
//
// Covers the menu data (Draw Method under Mac > Display, the six radio
// commands in order, the Auto row's dynamic label through the command
// state hook) and the render_backend configuration key (normalization,
// roundtrip).  The live behavior (runtime switching, the mailbox,
// persistence across a restart) is covered by smoke_draw.
//
// Usage: test_draw
// Exit code 0 = all checks pass.

#include "mac_config.hpp"
#include "mac_menu_data.hpp"
#include "mac_menu_view.hpp"

#include <cstdio>
#include <fstream>
#include <optional>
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

  // --- The menu tree -----------------------------------------------------
  const auto& nodes = mac_menu_nodes();
  int display = -1, filter = -1, draw = -1;
  std::vector<int> radios;
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    const MacMenuNodeData& n = nodes[i];
    if (n.id == "mac-menu-node:platform-display") display = static_cast<int>(i);
    if (n.id == "mac-menu-node:platform-display-filter") filter = static_cast<int>(i);
    if (n.id == "mac-menu-node:platform-display-draw-method") draw = static_cast<int>(i);
    if (n.id.rfind("mac-menu-node:draw-method-", 0) == 0) {
      radios.push_back(static_cast<int>(i));
    }
  }
  check(draw >= 0 && display >= 0 &&
            nodes[static_cast<std::size_t>(draw)].parent == display &&
            nodes[static_cast<std::size_t>(draw)].label == "Draw Method" &&
            nodes[static_cast<std::size_t>(draw)].kind == MacMenuNodeKind::Popup,
        "draw_group_under_display");
  check(filter >= 0 && draw >= 0 &&
            nodes[static_cast<std::size_t>(filter)].ordinal <
                nodes[static_cast<std::size_t>(draw)].ordinal,
        "draw_group_after_filter");
  const char* kLabels[] = {"Auto",       "Metal",     "OpenGLES30",
                           "OpenGLES20", "CoreGraphics", "Direct"};
  const char* kCommands[] = {"draw_method_auto",       "draw_method_metal",
                             "draw_method_opengles30", "draw_method_opengles20",
                             "draw_method_coregraphics", "draw_method_direct"};
  bool radios_ok = radios.size() == 6;
  for (std::size_t k = 0; k < radios.size() && k < 6; ++k) {
    const MacMenuNodeData& n = nodes[static_cast<std::size_t>(radios[k])];
    if (n.parent != draw || n.label != kLabels[k] ||
        n.command != kCommands[k] ||
        n.ordinal != static_cast<std::int32_t>(k)) {
      radios_ok = false;
    }
  }
  check(radios_ok, "draw_radios_in_order");

  // --- The rendered menu: the chain and the Auto dynamic label -----------
  auto controller = MacMenuController::create(
      "persistent/font/dotgothic16/DotGothic16-Regular.ttf", "en", 16);
  check(controller.status.ok() && controller.value.has_value(),
        "menu_controller_created");
  if (controller.value.has_value()) {
    MacMenuController& menu = **controller.value;
    // The state of the draw commands as the shell answers them on a
    // Metal machine with the Auto request in effect.
    menu.set_command_state_hook(
        [](const std::string& command, bool* enabled, bool* checked,
           bool* radio, std::optional<std::string>* dyn) {
          if (command.rfind("draw_method_", 0) != 0) return false;
          *radio = true;
          *enabled = command != "draw_method_opengles30" &&
                     command != "draw_method_opengles20";
          *checked = command == "draw_method_auto";
          if (dyn != nullptr && command == "draw_method_auto") {
            *dyn = "Auto (Metal)";
          }
          return true;
        });
    menu.open_root();
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    check(menu.open_popup("mac-menu-node:platform-root"), "platform_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    check(menu.open_popup("mac-menu-node:platform-display"),
          "display_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    bool saw_draw = false;
    for (const auto& row : menu.rows()) {
      if (row.id == "mac-menu-node:platform-display-draw-method") saw_draw = true;
    }
    check(saw_draw, "draw_row_visible");
    check(menu.open_popup("mac-menu-node:platform-display-draw-method"),
          "draw_popup_opens");
    (void)menu.draw(neo::Generation{1}, neo::TextureKey{1, 1},
                    neo::Rect{0, 0, 1280, 800});
    int seen = 0;
    bool auto_checked = false, gles_disabled = false;
    std::string auto_label;
    for (const auto& row : menu.rows()) {
      if (row.id.rfind("mac-menu-node:draw-method-", 0) == 0) {
        ++seen;
        if (row.id == "mac-menu-node:draw-method-auto") {
          auto_checked = row.checked;
          auto_label = row.label;
        }
        if (row.id == "mac-menu-node:draw-method-opengles30") {
          gles_disabled = !row.enabled;
        }
      }
    }
    check(seen == 6, "draw_radio_rows_visible");
    check(auto_checked, "auto_row_checked");
    check(auto_label == "Auto (Metal)", "auto_row_dynamic_label");
    check(gles_disabled, "gles_row_disabled");
  }

  // --- The render_backend configuration key ------------------------------
  std::string canonical;
  check(normalize_mac_render_backend("auto", &canonical) &&
            canonical == "auto",
        "normalize_auto");
  check(normalize_mac_render_backend("Metal", &canonical) &&
            canonical == "metal",
        "normalize_metal_case");
  check(normalize_mac_render_backend("coregraphics", &canonical) &&
            canonical == "coregraphics",
        "normalize_coregraphics");
  check(normalize_mac_render_backend("direct", &canonical) &&
            canonical == "direct",
        "normalize_direct");
  check(!normalize_mac_render_backend("opengles30", &canonical),
        "normalize_rejects_gles_name");

  const std::string dir = "/tmp/test_draw_cfg";
  const std::string path = dir + "/mac_shell.ini";
  (void)std::system(("mkdir -p " + dir).c_str());
  MacShellConfig cfg;
  cfg.machine = "x1turbo";
  cfg.render_backend = "coregraphics";
  std::string error;
  check(save_mac_shell_config(path, cfg, &error).ok(), "config_save_backend");
  check(read_file(path).find("render_backend = coregraphics") !=
            std::string::npos,
        "config_file_records_backend");
  MacShellConfig loaded;
  check(load_mac_shell_config(path, &loaded, &error).ok() &&
            loaded.render_backend == "coregraphics",
        "config_roundtrip_backend");

  std::printf("UNIT RESULT: %s (%d/%d)\n", g_fail == 0 ? "PASS" : "FAIL",
              g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
