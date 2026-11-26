#pragma once

#include "neo/types.hpp"

#include <cstdint>
#include <string>

namespace neo::mac {

// The configuration of the Mac shell.
//
// The values are the settings of the shell itself: the machine the shell
// runs and the size of the window it opens. The configuration of the
// emulator is loaded by the config module of the core and is not read here.
//
// The file is an ini file: "[section]" lines and "key = value" lines. The
// keys of the section "mac" are read, the other sections are ignored.
struct MacShellConfig {
  // The machine the shell runs.
  std::string machine;
  // The size of the window in points. Zero means the size of the screen.
  std::uint32_t window_width = 0;
  std::uint32_t window_height = 0;
  // True when the window covers the whole screen.
  bool fullscreen = true;
};

// Reads the configuration of the shell from `path`.
//
// An empty path is not an error: the defaults are kept. A path that names a
// file that cannot be read or that cannot be parsed is an error.
Status load_mac_shell_config(const std::string& path, MacShellConfig* config,
                              std::string* error);

} // namespace neo::mac
