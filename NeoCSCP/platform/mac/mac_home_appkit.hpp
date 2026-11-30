#pragma once

#include <string>

namespace neo::mac {

// The user's home directory. The environment variable
// NEO_CSCP_HOME_ROOT overrides it (verification seam).
std::string mac_user_home_directory();

// The path of the running application bundle ("" when unknown).
std::string mac_main_bundle_path();

// Runs the first-run home-folder wizard with native dialogs
// (TEM-0155). On a choice, the folder tree is created, the choice
// is recorded in the ini, a completion notice naming the folder
// (with an Open in Finder button) is shown, and the function
// returns true with `home_out` set. When the user cancels the
// folder selection, an alert explains a home folder is required
// and the function returns false; the caller must exit.
//
// Verification seam: when the environment variable
// NEO_CSCP_HOME_CHOICE is set, no dialogs are shown and the
// wizard follows it: "documents", "appsupport", "custom:<path>",
// or "cancel".
// The dialog texts come from the UI string table (TEM-0156) in the
// given locale ("en" or "ja"); the wizard runs before the shell, so
// the caller resolves the locale from the system language.
bool mac_home_run_wizard(const std::string& ini_path, const std::string& machine,
                         const std::string& bundle_path, const std::string& user_home,
                         const std::string& locale, std::string* home_out,
                         std::string* error);

// Opens a folder in Finder (NSWorkspace). Mac shell only; no
// common-layer code knows about this.
void mac_open_folder_in_finder(const std::string& path);

}  // namespace neo::mac
