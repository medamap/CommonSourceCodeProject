#pragma once

#include <string>
#include <vector>

namespace neo::mac {

// The missing-assets check of the Mac shell (TEM-0173, TEM-0241).
//
// The check answers whether the machine finds the ROM/FONT files it needs
// in its home folder.  It shows nothing and opens no dialog: the guidance
// for the missing files is drawn by the home folder wizard of the app's own
// GUI (the overlay of the canvas), so the user can put the ROM and FONT
// files they dumped from the machine they own into the folder.
//
// The required set is per machine: the file names come from the generated
// table of mac_home_assets_roms.hpp, which the derivation tool builds from
// the file names each machine's own core reads.  A machine whose set the
// derivation could not establish is named in the guidance without any file
// name.
//
// TEM-0240: the compatible ROM/FONT download is not public any more.  The
// app no longer offers it and no longer runs the home-assets tool; the tool
// and the download path are kept in the tree but are not part of the app any
// more.
//
// Verification seam: when the environment variable NEOCSCP_ASSETS_CHOICE is
// set, the check follows it: "skip" (no check at all) or "decline" (the same
// decision as without the seam).  "download" is refused: the download path
// is disabled.
struct MacAssetsCheck {
  // True when the machine finds the files it needs (or when the check was
  // skipped by the seam).
  bool ok = false;
  // True when the file names of the machine are known.
  bool known = false;
  // The files that are missing (empty when the set of the machine is not
  // known: the guidance then names the machine only).
  std::vector<std::string> missing_files;
  // The guidance for the user (the text the wizard draws).
  std::string guidance;
  // A short reason for the log.
  std::string error;
};

MacAssetsCheck mac_assets_check(const std::string& home,
                                 const std::string& machine,
                                 const std::string& locale);

}  // namespace neo::mac
