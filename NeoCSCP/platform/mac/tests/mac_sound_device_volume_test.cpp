// TEM-0359: real Mac adapter, generated config and selected core VM.
#include "mac_vm_x1.hpp"
#include "mac_core_bridge.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>

namespace {
void require(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
}

int main(int argc, char** argv) {
  require(argc == 2, "expected an isolated machine home");
  const std::string home = argv[1];
  const std::string missing = home + "/missing.ini";
  const std::string saved = home + "/roundtrip.ini";
  std::ofstream(missing) << "[Sound]\n";
  neo::mac::MacX1VmOptions options;
  options.rom_home = home;
  options.config_path = missing;
  auto result = neo::mac::MacX1Vm::create(options);
  require(result.status.ok() && result.value.has_value(), "could not build real Mac VM");
  auto vm = std::move(*result.value);
  auto* sound = dynamic_cast<neo::mac::IMacVmSound*>(vm.get());
  auto* ini = dynamic_cast<neo::mac::IMacVmConfig*>(vm.get());
  require(sound != nullptr && ini != nullptr, "required adapter capability missing");
  require(ini->uses_generated_config(), "test must use the generated machine INI code");

  const auto names = sound->sound_device_names();
  const auto caption_count = sizeof(sound_device_caption) / sizeof(sound_device_caption[0]);
  require(names.size() == std::min<std::size_t>(USE_SOUND_VOLUME, caption_count) &&
              !names.empty(), "core channel count mismatch");
  for (std::size_t i = 0; i < names.size(); ++i) {
    require(!names[i].empty() && names[i] == sound_device_caption[i], "core caption/order mismatch");
    std::cout << i << '=' << names[i] << '\n';
  }
  const auto expect_volume = [&](std::size_t i, int l, int r) {
    const auto got = sound->sound_device_volume(i);
    require(got.status.ok() && got.value && got.value->left_db == l &&
            got.value->right_db == r, "unexpected L/R pair for channel " + std::to_string(i));
  };
  const auto left = [](std::size_t i) { return i == 0 ? -40 : -1 - static_cast<int>(i % 20); };
  const auto right = [](std::size_t i) { return i == 0 ? 0 : -39 + static_cast<int>(i % 20); };
  for (std::size_t i = 0; i < names.size(); ++i) {
    expect_volume(i, 0, 0);
    require(sound->set_sound_device_volume(i, {i == 0 ? -60 : left(i),
                                               i == 0 ? 20 : right(i)}).ok(), "set failed");
    expect_volume(i, left(i), right(i));
  }
  require(!sound->set_sound_device_volume(names.size(), {0, 0}).ok(), "invalid index accepted");
  require(!sound->sound_device_volume(names.size()).status.ok(), "invalid index returned volume");
  require(ini->save_core_config(saved).ok(), "save failed");
  std::ifstream disk(saved);
  const std::string contents((std::istreambuf_iterator<char>(disk)), {});
  require(contents.find("[Sound]") != std::string::npos, "Sound section missing");
  for (std::size_t i = 0; i < names.size(); ++i) {
    const auto suffix = std::to_string(i + 1);
    require(contents.find("VolumeLeft" + suffix + "=" + std::to_string(left(i))) !=
            std::string::npos, "existing left INI key missing");
    require(contents.find("VolumeRight" + suffix + "=" + std::to_string(right(i))) !=
            std::string::npos, "existing right INI key missing");
  }
  require(ini->load_core_config(missing).ok(), "missing-key reload failed");
  for (std::size_t i = 0; i < names.size(); ++i) expect_volume(i, 0, 0);
  require(ini->load_core_config(saved).ok(), "saved INI reload failed");
  for (std::size_t i = 0; i < names.size(); ++i) expect_volume(i, left(i), right(i));
  std::cout << "PASS " << ini->config_name() << ": " << names.size()
            << " channels, asymmetric INI round trip, defaults, clamp and bounds\n";
}
