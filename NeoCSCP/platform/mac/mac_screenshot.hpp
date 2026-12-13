#pragma once

// Naming and placement for the user-facing screenshot (TEM-0154).
// The Screenshot icon used to have no handler at all — pressing it
// did nothing — so the shell now captures the VM frame as a PNG
// through MacShell::take_screenshot and reports it with a toast.
// These helpers are the pure part of that path: the file name, the
// folder, and the collision numbering.
//
// TEM-0298 (the ruling of the boss, 2026-12-08, on the inventory item
// INV-16 of TEM-0251) fixes both:
//
//   * the folder: the "SCREENSHOT" folder directly under the home folder
//     of the machine (the home the [home] folder of the ini of the
//     machine records), and
//   * the file name: "{machine}-yyyymmdd-hhmmss.png", the name of the
//     machine and the local time.
//
// The only exception is the second screenshot of the same second: it
// keeps the "-2" suffix of the collision numbering, so no capture is
// ever destroyed (the suffix is the only deviation from the format).

#include <cstdio>
#include <ctime>
#include <string>

namespace neo::mac {

// "<machine>-YYYYMMDD-HHMMSS.png" in local time.
inline std::string screenshot_file_name(const std::string& machine_name,
                                        const std::tm& local) {
  char stamp[32] = {};
  std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d",
                local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                local.tm_hour, local.tm_min, local.tm_sec);
  return machine_name + "-" + stamp + ".png";
}

// The screenshot folder: the "SCREENSHOT" folder directly under the home
// folder of the machine (TEM-0298).
inline std::string screenshot_directory_for_home(const std::string& home) {
  if (home.empty()) return "SCREENSHOT";
  if (home.back() == '/') return home + "SCREENSHOT";
  return home + "/SCREENSHOT";
}

// The folder that holds the state files of the machine (the application
// path of the port).  It is the base of the screenshot folder when the
// home folder of the machine is not resolved (a run without the ini of
// the machine): the screenshots then stay beside the state files.
inline std::string screenshot_base_directory_for_state_path(
    const std::string& state_path) {
  const std::string::size_type slash = state_path.find_last_of('/');
  if (slash == std::string::npos) return "";
  if (slash == 0) return "/";
  std::string base = state_path.substr(0, slash);
  while (base.size() > 1 && base.back() == '/') base.pop_back();
  return base;
}

// The name of the machine in the name of the file of a screenshot: the
// machine of the launch (the "--machine" of the launcher), else the leaf
// of the ini of the machine ("{machine}.ini"), else the config name of
// the core.
inline std::string screenshot_machine_name(const std::string& machine_option,
                                           const std::string& ini_path,
                                           const std::string& config_name) {
  if (!machine_option.empty()) return machine_option;
  const std::string::size_type slash = ini_path.find_last_of('/');
  std::string leaf = slash == std::string::npos ? ini_path : ini_path.substr(slash + 1);
  if (leaf.size() > 4 && leaf.compare(leaf.size() - 4, 4, ".ini") == 0) {
    leaf = leaf.substr(0, leaf.size() - 4);
  }
  if (!leaf.empty()) return leaf;
  return config_name;
}

// The path of the file of a screenshot as the toast shows it: the path
// relative to the home folder of the machine ("SCREENSHOT/{name}.png"), so
// the user sees where the file went.  The name of the file alone is the
// fallback when the file is not below the home folder.
inline std::string screenshot_display_path(const std::string& home,
                                           const std::string& path) {
  const std::string::size_type slash = path.find_last_of('/');
  const std::string leaf = slash == std::string::npos ? path : path.substr(slash + 1);
  if (home.empty()) return leaf;
  const std::string prefix = home.back() == '/' ? home : home + "/";
  if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0) {
    return path.substr(prefix.size());
  }
  return leaf;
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
