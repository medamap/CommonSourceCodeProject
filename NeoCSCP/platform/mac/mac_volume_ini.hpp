#pragma once

#include "mac_config_rotation.hpp"
#include "mac_vm.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unistd.h>

namespace neo::mac {

inline bool mac_volume_ini_matches(const std::string& text,
                                   const std::vector<MacSoundDeviceVolume>& values) {
  auto normalize = [](std::string s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string::npos) return std::string{};
    s = s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  };
  std::istringstream stream(text);
  std::map<std::string, std::string> keys;
  bool sound = false;
  for (std::string line; std::getline(stream, line);) {
    line = normalize(std::move(line));
    if (line.empty() || line.front() == ';' || line.front() == '#') continue;
    if (line.front() == '[') {
      sound = line == "[sound]";
    } else if (sound) {
      const auto at = line.find('=');
      if (at != std::string::npos)
        keys.emplace(normalize(line.substr(0, at)), normalize(line.substr(at + 1)));
    }
  }
  for (std::size_t i = 0; i < values.size(); ++i) {
    const auto n = std::to_string(i + 1);
    if (keys["volumeleft" + n] != std::to_string(values[i].left_db) ||
        keys["volumeright" + n] != std::to_string(values[i].right_db)) return false;
  }
  return true;
}

// The generated writer cannot reliably report a partial I/O failure. Let it
// update a sibling copy, verify every mixer key, then publish by atomic rename.
inline Status mac_save_volume_ini(const IMacVmConfig& config, const std::string& path,
                                  const std::vector<MacSoundDeviceVolume>& values) {
  if (path.empty()) return {Status::Unavailable, "No machine INI path"};
  std::error_code ec;
  const auto original_type = std::filesystem::symlink_status(path, ec).type();
  if (original_type != std::filesystem::file_type::not_found &&
      original_type != std::filesystem::file_type::regular)
    return {Status::Unavailable, "Machine INI is not a regular file"};
  std::string before;
  const bool existing = original_type == std::filesystem::file_type::regular;
  if (existing && !read_config_file(path, &before))
    return {Status::Unavailable, "Could not read machine INI"};
  std::string scratch = path + ".volume.XXXXXX";
  const int fd = ::mkstemp(scratch.data());
  if (fd < 0) return {Status::Unavailable, "Could not open a temporary INI for saving"};
  struct Temp {
    std::string path;
    ~Temp() { if (!path.empty()) detail::remove_config_file_if_present(path); }
  } temp{scratch};
  if (::close(fd) != 0) return {Status::Unavailable, "Could not close temporary INI"};
  if (existing && !std::filesystem::copy_file(
          path, scratch, std::filesystem::copy_options::overwrite_existing, ec))
    return {Status::Unavailable, "Could not stage a copy of machine INI"};
  const Status saved = config.save_core_config(scratch);
  if (!saved.ok()) return saved;
  std::string after;
  if (!read_config_file(scratch, &after) || !mac_volume_ini_matches(after, values))
    return {Status::Unavailable, "Could not verify the saved sound volumes"};
  if (existing && before == after) return {};
  if (::rename(scratch.c_str(), path.c_str()) != 0)
    return {Status::Unavailable, "Could not replace machine INI"};
  temp.path.clear();
  // Undo history is best-effort after the verified INI has been published.
  if (existing) (void)rotate_config_backups(path, before);
  return {};
}

} // namespace neo::mac
