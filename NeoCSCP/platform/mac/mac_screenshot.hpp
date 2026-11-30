#pragma once

// Naming and placement for the user-facing screenshot (TEM-0154).
// The Screenshot icon used to have no handler at all — pressing it
// did nothing — so the shell now captures the VM frame as a PNG
// through MacShell::take_screenshot and reports it with a toast.
// These helpers are the pure part of that path: the file name, the
// folder, and the collision numbering.

#include <cstdio>
#include <ctime>
#include <string>

namespace neo::mac {

// "<config>-YYYYMMDD-HHMMSS.png" in local time.
inline std::string screenshot_file_name(const std::string& config_name,
                                        const std::tm& local) {
  char stamp[32] = {};
  std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d",
                local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                local.tm_hour, local.tm_min, local.tm_sec);
  return config_name + "-" + stamp + ".png";
}

// The snapshot folder: a "snapshot" directory beside the state files
// (the .sta<slot> path of the active machine), so screenshots follow
// the state files wherever the home folder rule puts them.
inline std::string screenshot_directory_for_state_path(const std::string& state_path) {
  const std::string::size_type slash = state_path.find_last_of('/');
  if (slash == std::string::npos) return "snapshot";
  if (slash == 0) return "/snapshot";
  return state_path.substr(0, slash) + "/snapshot";
}

// The name for the n-th attempt (n >= 1): the plain name first, then
// "-2", "-3", ... inserted before the ".png" suffix.
inline std::string screenshot_numbered_name(const std::string& name, int n) {
  if (n <= 1) return name;
  const std::string suffix = ".png";
  if (name.size() > suffix.size() &&
      name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
    return name.substr(0, name.size() - suffix.size()) + "-" + std::to_string(n) +
           suffix;
  }
  return name + "-" + std::to_string(n);
}

}  // namespace neo::mac
