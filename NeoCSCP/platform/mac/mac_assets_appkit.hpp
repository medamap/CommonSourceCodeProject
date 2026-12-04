#pragma once

#include <string>

namespace neo::mac {

// The missing-assets flow of the Mac shell (TEM-0173), run after the
// home folder is resolved and before the host is created.
//
// When every required file is present, returns true at once and
// shows nothing.  Otherwise an alert names the files the machine
// needs and the folder they belong in, so the user can put the ROM
// and FONT files they dumped from the machine they own into it, and
// the function returns false.
//
// TEM-0240: the compatible ROM/FONT download is not public any more.
// The app no longer offers it and no longer runs the home-assets
// tool; the tool and the download path are kept in the tree but are
// not part of the app any more.
//
// The required set is per machine: the file names come from the
// generated table of mac_home_assets_roms.hpp, which the derivation
// tool builds from the file names each machine's own core reads.  A
// machine whose set the derivation could not establish is named in
// the guidance without any file name.
//
// Returning false means the caller must quit without starting the
// machine.  `error` receives a short reason for the log either way.
//
// Verification seam: when the environment variable
// NEOCSCP_ASSETS_CHOICE is set, no dialogs are shown and the flow
// follows it: "decline" (the same decision, without the dialog) or
// "skip" (no check at all).  "download" is refused: the download
// path is disabled.
bool mac_assets_ensure(const std::string& home, const std::string& machine,
                       const std::string& locale, std::string* error);

}  // namespace neo::mac
