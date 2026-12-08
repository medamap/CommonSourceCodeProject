#pragma once

#include <string>

namespace neo::mac {

// The user's home directory. The environment variable
// NEO_CSCP_HOME_ROOT overrides it (verification seam).
std::string mac_user_home_directory();

// The path of the running application bundle ("" when unknown).
std::string mac_main_bundle_path();

// TEM-0241: the first-run home-folder wizard is the app's own GUI now (the
// overlay of the canvas, drawn by the shell of the Mac version).  There is no
// native panel and no native modal dialog in the path of the wizard any more.

// Opens a folder in Finder (NSWorkspace). Mac shell only; no
// common-layer code knows about this.
void mac_open_folder_in_finder(const std::string& path);

}  // namespace neo::mac
