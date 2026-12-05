#include "platform/mac/mac_home_assets.hpp"

#include "platform/mac/mac_home_assets_roms.hpp"

#include <cctype>
#include <filesystem>

namespace neo::mac {
namespace {

const MacAssetsRomEntry* find_entry(const std::string& machine) {
  for (const MacAssetsRomEntry& entry : mac_assets_rom_table()) {
    if (machine == entry.machine) return &entry;
  }
  return nullptr;
}

bool rom_like(const std::string& name) {
  const std::size_t dot = name.rfind('.');
  if (dot == std::string::npos) return false;
  std::string extension = name.substr(dot + 1);
  for (char& character : extension) {
    character = static_cast<char>(
        std::tolower(static_cast<unsigned char>(character)));
  }
  return extension == "rom" || extension == "fnt" || extension == "x1" ||
         extension == "x1t";
}

}  // namespace

std::vector<std::string> mac_assets_required_files(
    const std::string& machine) {
  const MacAssetsRomEntry* entry = find_entry(machine);
  if (entry == nullptr) return {};
  return entry->files;
}

bool mac_assets_machine_needs_rom(const std::string& machine) {
  const MacAssetsRomEntry* entry = find_entry(machine);
  if (entry == nullptr) return false;
  return entry->needs_rom;
}

bool mac_assets_home_has_rom_file(const std::string& home) {
  // TEM-0246: the ROM/FONT files of the machine sit directly in the
  // machine home, on the same level as the media folders.
  const std::filesystem::path dir = std::filesystem::path(home);
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) return false;
  for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    if (!item.is_regular_file(ec)) continue;
    if (rom_like(item.path().filename().string())) return true;
  }
  return false;
}

std::vector<std::string> mac_assets_missing_files(
    const std::string& home, const std::string& machine) {
  std::vector<std::string> missing;
  // TEM-0246: the ROM/FONT files of the machine sit directly in the
  // machine home, on the same level as the media folders.
  const std::filesystem::path dir = std::filesystem::path(home);
  for (const std::string& name : mac_assets_required_files(machine)) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(dir / name, ec);
    if (ec || size == 0) missing.push_back(name);
  }
  return missing;
}

}  // namespace neo::mac
