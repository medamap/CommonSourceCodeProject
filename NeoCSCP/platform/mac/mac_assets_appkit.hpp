#pragma once

#include <string>

namespace neo::mac {

// The missing-assets flow of the Mac shell (TEM-0173), run after the
// home folder is resolved and before the host is created.
//
// When every required file is present, returns true at once and
// shows nothing.  Otherwise a native dialog offers to download the
// compatible ROM and fonts (the bundled home-assets tool of
// TEM-0172 runs as a child process, with a progress window):
//
//   - download succeeds and the set is complete: returns true;
//   - the user declines: an alert names the required files and the
//     folder they belong in, and the function returns false;
//   - the download fails or files are still missing: the same
//     required-files alert is shown and false is returned.
//
// Returning false means the caller must quit without starting the
// machine.  `error` receives a short reason for the log either way.
//
// Verification seam: when the environment variable
// NEOCSCP_ASSETS_CHOICE is set, no dialogs are shown and the flow
// follows it: "download", "decline", or "skip" (no check at all).
// The tool script is looked up in the bundle's Resources first; the
// environment variable NEOCSCP_ASSETS_SCRIPT overrides the path.
// Dialog texts come from the UI string table (TEM-0156).
bool mac_assets_ensure(const std::string& home, const std::string& machine,
                       const std::string& locale, std::string* error);

}  // namespace neo::mac
