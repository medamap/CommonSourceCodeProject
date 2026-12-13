#include "mac_menu_view.hpp"
#include "mac_strings.hpp"
#include "mac_vm_x1.hpp"
#include "mac_volume_dialog.hpp"
#include "mac_volume_ini.hpp"
#include "mac_volume_menu.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace neo;
using namespace neo::mac;

namespace {
void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
  std::cout << "PASS " << message << '\n';
}
MacHostKeyEvent key(int code) {
  MacHostKeyEvent e{};
  e.native_code = code; e.phase = KeyPhase::Down;
  return e;
}
MacPointerEvent down(int x, int y) {
  MacPointerEvent e{};
  e.x = x; e.y = y; e.buttons = 1; e.phase = MacPointerPhase::Down; e.pointer_id = 1;
  return e;
}
std::string bytes(const std::string& path) {
  std::string out;
  if (!read_config_file(path, &out)) throw std::runtime_error("missing INI");
  return out;
}

class ObservedSound final : public IMacVmSound {
 public:
  explicit ObservedSound(IMacVmSound& real) : real_(real) {
    for (std::size_t i = 0; i < real_.sound_device_names().size(); ++i)
      last_applied.push_back(*real_.sound_device_volume(i).value);
  }
  ISoundSource* sound_source() override { return real_.sound_source(); }
  std::uint32_t sound_sample_rate() const override { return real_.sound_sample_rate(); }
  std::uint32_t sound_chunk_frames() const override { return real_.sound_chunk_frames(); }
  void attach_sound_sink(IMacSound* s) override { real_.attach_sound_sink(s); }
  std::vector<std::string> sound_device_names() const override { return real_.sound_device_names(); }
  Result<MacSoundDeviceVolume> sound_device_volume(std::size_t i) const override {
    return real_.sound_device_volume(i);
  }
  Status set_sound_device_volume(std::size_t i, MacSoundDeviceVolume v) override {
    ++calls;
    const auto status = real_.set_sound_device_volume(i, v);
    if (status.ok()) last_applied.at(i) = v;
    return status;
  }
  int calls = 0;
  std::vector<MacSoundDeviceVolume> last_applied;
 private:
  IMacVmSound& real_;
};

void menu_test(const std::string& font, const std::string& machine, ObservedSound& sound) {
  auto created = MacMenuController::create(font, "ja", 16, machine);
  require(created.status.ok() && created.value.has_value(), "real menu and font load headlessly");
  auto& menu = **created.value;
  const Rect viewport{0, 0, 960, 640};
  MacVolumeDialog dialog;
  int calls = 0;
  menu.set_click_hook([&](const std::string& command) {
    require(command == kMacVolumeDialogCommand, "Volume invokes Mac-local command");
    require(dialog.open(sound).ok(), "menu activation opens draft");
    ++calls;
  });
  menu.open_root();
  auto item = [&](const std::string& label) {
    require(menu.draw(1, TextureKey{1, 1}, viewport).status.ok(), "production menu draws");
    const auto labels = menu.current_level_items();
    const auto ids = menu.current_level_ids();
    for (std::size_t i = 0; i < labels.size(); ++i)
      if (labels[i].first == label) return ids.at(i);
    throw std::runtime_error("menu row not found: " + label);
  };
  menu.activate_item(item("Host"));
  menu.activate_item(item("Sound"));
  int count = 0;
  for (const auto& row : menu.current_level_items())
    if (row.second == kMacVolumeDialogCommand) ++count;
  require(count == 1, "one projected Volume command under Host > Sound");
  const auto breadcrumb = menu.breadcrumb();
  menu.select(item("Volume"));
  require(menu.activate_selected() && calls == 1 && dialog.is_open(), "production Decide route opens Volume");
  require(menu.visible() && menu.breadcrumb() == breadcrumb, "modal preserves menu level");
}
}

int main(int argc, char** argv) {
 try {
  require(argc == 4, "fixture paths and machine supplied");
  const std::string home = argv[1], path = home + "/volume.ini";
  std::ofstream(path) << "[Sound]\nVolumeLeft1=-12\nVolumeRight1=-24\n[Unknown]\nKeep=42\n";
  const std::string original = bytes(path);
  MacX1VmOptions options;
  options.rom_home = home; options.config_path = path;
  auto created = MacX1Vm::create(options);
  require(created.status.ok() && created.value.has_value(), "real VM creates without an AppKit window");
  auto* backend = dynamic_cast<IMacVmSound*>(created.value->get());
  auto* config = dynamic_cast<IMacVmConfig*>(created.value->get());
  require(backend && config && config->uses_generated_config(), "TEM-0359 backend and real generated INI");
  ObservedSound sound(*backend);
  const auto n = static_cast<int>(sound.sound_device_names().size());
  require(n == (std::string(argv[3]) == "x1turbo" ? 7 : 15), "real variant channel count");
  MacVolumeDialog d;
  const Rect view{0, 0, 960, 640};
  require(d.open(sound).ok() && d.values()[0].left_db == -12 && d.values()[0].right_db == -24,
          "open initializes separate L/R from live config");
  d.key(key(123)); d.key(key(125)); d.key(key(124));
  require(d.values()[0].left_db == -13 && d.values()[0].right_db == -23,
          "LTR keyboard edits independent one dB steps");
  const auto buttons = d.layout(view).buttons;
  d.pointer(down(buttons[2].x + 1, buttons[2].y + 1), view);
  require(d.values()[0].left_db == 0 && d.values()[0].right_db == 0 &&
          sound.calls == 0 && bytes(path) == original, "Reset changes display only");
  require(d.key(key(53)) == MacVolumeDialog::Result::Cancel, "Escape requests Cancel");
  d.close();
  require(sound.calls == 0 && bytes(path) == original &&
          sound.sound_device_volume(0).value->left_db == -12, "Cancel preserves VM and disk");
  require(d.open(sound).ok(), "reopen uses the original VM values");
  auto t = d.layout(view).rows.front().tracks[0];
  auto pointer = down(t.x, t.y);
  d.pointer(pointer, view);
  require(d.values()[0].left_db == -40, "pointer reaches lower bound");
  pointer.phase = MacPointerPhase::Up;
  pointer.buttons = 0;
  pointer.x = t.x + t.width / 2;
  d.pointer(pointer, view);
  require(d.values()[0].left_db == -20 && sound.calls == 0, "drag edits draft without live gain");
  for (int i = 0; i < n * 2; ++i) d.key(key(125));
  require(d.selected() == n * 2 && d.first_visible() == n - MacVolumeDialog::kVisibleDevices,
          "Down reaches bottom OK and scrolling reveals the last device");
  d.key(key(48));
  require(d.selected() == n * 2 - 1, "HTAB returns to last slider");
  d.key(key(48));
  require(d.selected() == n * 2, "HTAB returns to OK group");
  for (const Rect size : {Rect{0,0,480,320}, Rect{0,0,640,960}, Rect{0,0,1920,320}}) {
    const auto l = d.layout(size);
    require(l.rows.size() == MacVolumeDialog::kVisibleDevices &&
            l.rows.back().device == n - 1 &&
            l.rows.back().name.y + l.rows.back().name.height <= l.footer.y &&
            l.footer.y + l.footer.height <= l.buttons[0].y &&
            l.buttons[0].y + l.buttons[0].height <= l.panel.y + l.panel.height,
            "scroll area cannot overlap fixed footer and buttons");
    require(d.pointer(down(l.buttons[1].x + 1, l.buttons[1].y + 1), size) ==
            MacVolumeDialog::Result::Cancel, "Cancel remains clickable at resized viewport");
  }
  require(d.pointer(down(buttons[0].x + 1, buttons[0].y + 1), view) ==
          MacVolumeDialog::Result::Commit, "fixed OK clickable after scrolling");
  auto blocked = [&](const auto& values) {
    return mac_save_volume_ini(*config, home + "/missing-parent/volume.ini", values);
  };
  require(!d.commit(sound, blocked).ok() && d.is_open() && !d.error().empty(),
          "real INI save failure leaves dialog open with error");
  require(sound.calls == 2 * n && sound.last_applied[0].left_db == -12 &&
          sound.sound_device_volume(0).value->left_db == -12 &&
          d.values()[0].left_db == -20 && bytes(path) == original,
          "save failure restores live VM and config, preserves disk and draft");
  require(d.commit(sound, [&](const auto& values) {
    return mac_save_volume_ini(*config, path, values);
  }).ok() && !d.is_open() && sound.calls == 3 * n && sound.last_applied[0].left_db == -20,
          "retry applies every source and closes");
  require(bytes(path).find("Keep=42") != std::string::npos && bytes(path + ".0") == original,
          "atomic save preserves unrelated key and records undo");
  require(config->load_core_config(path).ok() &&
          sound.sound_device_volume(0).value->left_db == -20 &&
          sound.sound_device_volume(0).value->right_db == -24, "generated INI round trips OK values");
  require(!mac_volume_ini_matches("[Sound]\nVolumeLeft1=-20\n", {{-20,-24}}),
          "incomplete staged INI is rejected");
  menu_test(argv[2], argv[3], sound);
  std::cout << "RESULT PASS " << argv[3] << " (" << n << " devices)\n";
 } catch (const std::exception& error) {
  std::cerr << "FAIL: " << error.what() << '\n';
  return 1;
 }
}
