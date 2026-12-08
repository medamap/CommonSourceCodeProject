#include "mac_vm.hpp"

namespace neo::mac {
namespace {

// The registered VM backend of the shell.
MacVmFactory& registry() {
  static MacVmFactory factory;
  return factory;
}

std::string& startup_config_path_storage() {
  static std::string path;
  return path;
}

MacSoundFactory& sound_factory_registry() {
  static MacSoundFactory factory;
  return factory;
}

MacAudioDeviceFactory& audio_device_factory_registry() {
  static MacAudioDeviceFactory factory;
  return factory;
}

} // namespace

void set_mac_vm_startup_config_path(const std::string& path) {
  startup_config_path_storage() = path;
}

const std::string& mac_vm_startup_config_path() {
  return startup_config_path_storage();
}

void register_mac_sound_factory(MacSoundFactory factory) {
  sound_factory_registry() = std::move(factory);
}

void clear_mac_sound_factory() { sound_factory_registry() = nullptr; }

bool mac_sound_factory_registered() {
  return static_cast<bool>(sound_factory_registry());
}

std::unique_ptr<IMacSound> create_mac_sound() {
  if (!mac_sound_factory_registered()) return nullptr;
  return sound_factory_registry()();
}

void register_mac_audio_device_factory(MacAudioDeviceFactory factory) {
  audio_device_factory_registry() = std::move(factory);
}

void clear_mac_audio_device_factory() { audio_device_factory_registry() = nullptr; }

bool mac_audio_device_factory_registered() {
  return static_cast<bool>(audio_device_factory_registry());
}

std::unique_ptr<IAudioDevice> create_mac_audio_device() {
  if (!mac_audio_device_factory_registered()) return nullptr;
  return audio_device_factory_registry()();
}

void register_mac_vm_factory(MacVmFactory factory) { registry() = std::move(factory); }

void clear_mac_vm_factory() { registry() = nullptr; }

bool mac_vm_factory_registered() { return static_cast<bool>(registry()); }

Result<std::unique_ptr<IMacVm>> create_mac_vm() {
  if (!mac_vm_factory_registered()) {
    return {Status{Status::Unsupported,
                   "no VM backend is registered for the Mac shell"},
            std::nullopt};
  }
  return registry()();
}

} // namespace neo::mac
