#pragma once

#include <string>
#include <vector>

namespace neo::mac {

// Home folder resolution for the Mac shell (TEM-0155).
//
// The home folder holds the machine's ROMs and fonts and is the
// place media (DISK/ CART/ TAPE/ CD/) and generated files live.
// Which home is in use is recorded in a small ini file whose own
// location depends on where the application bundle sits:
//
//   - bundle under /Applications/: ~/Library/Application Support/
//     NeoCSCP/{machine}.ini (the .app's neighbour is usually not
//     writable there);
//   - anywhere else: {machine}.ini next to the .app.
//
// When the ini is missing, or the recorded home no longer exists,
// the launch is a first run and the wizard (mac_home_appkit) asks
// the user. Deleting the ini therefore makes the next launch a
// first run again.

// The path of the home-resolution ini for `machine`, given the
// application bundle path and the user's home directory.
std::string mac_home_ini_path(const std::string& bundle_path,
                              const std::string& user_home,
                              const std::string& machine);

// The two offered defaults for a first run.
std::string mac_home_documents_default(const std::string& user_home,
                                       const std::string& machine);
std::string mac_home_appsupport_default(const std::string& user_home,
                                        const std::string& machine);

// Reads the recorded home folder from the ini. False when the ini
// cannot be read or records nothing.
bool mac_home_read_recorded(const std::string& ini_path, std::string* home_out);

// Records the home folder in the ini, creating the ini's parent
// directories as needed.
bool mac_home_write_recorded(const std::string& ini_path, const std::string& home,
                             std::string* error);

// Resolves the home for this launch: the recorded folder, when the
// ini exists and the folder is still there. False means first run.
bool mac_home_resolve(const std::string& ini_path, std::string* home_out);

// Creates the home folder tree: the home itself plus the media
// folders DISK/ CART/ TAPE/ CD/.  The ROM/FONT files of the machine
// are placed in the home itself (TEM-0246), so no ROM folder is
// created.
bool mac_home_ensure_tree(const std::string& home, std::string* error);

bool mac_path_is_directory(const std::string& path);

// The names of the sub folders of `dir` that are not hidden.
//
// A folder whose name starts with a dot is a hidden folder of the file
// system (".Trash", ".codex", ".agents" and the like): it is never a
// candidate for the home folder of a machine, so it is not shown when
// the folders of a folder are listed (TEM-0253).  The names are sorted.
std::vector<std::string> mac_home_visible_subfolders(const std::string& dir);

}  // namespace neo::mac
