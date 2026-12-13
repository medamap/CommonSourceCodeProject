// Standalone font/menu fixture. Never creates an NSApplication or window.
#include "mac_menu_view.hpp"
#include "mac_dialog_layout.hpp"
#include <cmath>
#include "mac_screen_margin_dialog.hpp"
#include "mac_strings.hpp"
#include <iostream>
#include <stdexcept>
using namespace neo;
using namespace neo::mac;
void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
  std::cout << "PASS: " << message << '\n';
}
int main() {
  try {
    auto created = MacMenuController::create(
      "persistent/font/dotgothic16/DotGothic16-Regular.ttf", "ja", 16,
      "x1turbo");
    require(created.status.ok() && created.value.has_value(), "production controller and real font created without app/window");
    auto& menu = **created.value;
    MacMenuConfig config;
    MacScreenMarginDialog dialog;
    int calls = 0;
    menu.set_click_hook([&](const std::string& command) {
      require(command == "screen_margin_dialog", "activation invokes Mac-local command");
      ++calls; dialog.open(config);
    });
    menu.open_root();
    const Rect viewport{0,0,960,640};
    const auto draw = [&]() {
      const auto rendered = menu.draw(1, TextureKey{1,1}, viewport);
      if (!rendered.status.ok()) std::cerr << rendered.status.detail << std::endl;
      require(rendered.status.ok(), "production menu draws with font atlas");
    };
    const auto enter = [&](const std::string& label) {
      draw();
      for (const auto& row : menu.rows()) if (row.label == label) {
        const auto id = row.id;
        menu.select(id); menu.activate_item(id); return;
      }
      throw std::runtime_error("menu row absent: " + label);
    };
    enter("Host"); enter("Screen"); draw();
    int margins = 0;
    std::string id;
    for (const auto& row : menu.rows()) {
      require(row.label != "Screen Top Margin" && row.label != "Screen Bottom Margin" &&
              row.label != "Screen Left Margin" && row.label != "Screen Right Margin",
              "visible controller rows omit legacy margin popups");
      if (row.label == "Screen Margin") { ++margins; id = row.id; }
    }
    require(margins == 1, "visible Host > Screen has one Screen Margin");
    const auto breadcrumb = menu.breadcrumb();
    menu.select(id); menu.activate_selected();
    require(calls == 1 && dialog.is_open(), "decide opens dialog");
    require(menu.visible() && menu.breadcrumb() == breadcrumb, "dialog activation preserves menu destination");
    dialog.close(); draw();
    menu.set_label_overrides(mac_menu_label_overrides("ja")); draw();
    bool localized = false;
    for (const auto& row : menu.rows()) if (row.id == id) localized = row.label == "画面マージン";
    require(localized, "Screen Margin Japanese menu resource is applied");
    for (const auto& locale : {"en", "ja"}) {
      const auto legend = mac_ui_string("settings.legend", locale);
      // Every locale's new labels/legend is included in the menu atlas charset.
      require(!legend.empty(), "settings legend localized");
      for (const auto viewport : {Rect{0,0,480,320}, Rect{0,0,640,960},
                                  Rect{0,0,960,640}, Rect{0,0,1920,320}}) {
        const auto layout = MacScreenMarginDialog::layout(viewport);
        int lines = 1, width = 0;
        const double scale = mac_dialog_content_scale(viewport);
        for (std::size_t i = 0; i < legend.size();) {
          const auto lead = static_cast<unsigned char>(legend[i++]);
          unsigned cp = lead;
          int rest = 0;
          if (lead >= 0xf0) { cp = lead & 7; rest = 3; }
          else if (lead >= 0xe0) { cp = lead & 15; rest = 2; }
          else if (lead >= 0xc0) { cp = lead & 31; rest = 1; }
          while (rest-- > 0 && i < legend.size()) cp = (cp << 6) | (legend[i++] & 63);
          const auto& glyph = menu.atlas().glyph(cp);
          const int advance = static_cast<int>(std::lround((glyph.advance > 0 ? glyph.advance : 8) * scale));
          if (width + advance > layout.footer.width) { ++lines; width = 0; }
          width += advance;
        }
        require(lines <= 2 && layout.footer.height / 2 >= 16 * scale,
                "new legend fits reserved footer at actual font metrics");
      }
    }
    std::cout << "RESULT: PASS TEM-0285 production menu fixture\n";
  } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
