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
// the file names each machine's own core reads.  TEM-0245: a machine whose
// derived set is empty misses nothing the app knows of, so the check is
// `ok` for it and the startup continues (no guidance can stop it).
//
// TEM-0245: the check never ends the application.  The guidance it answers
// with is drawn by the home folder wizard (the stage `MissingRom`), and that
// stage has a "Continue" row: the user closes the guidance and the startup
// continues.  How the core treats the files it cannot read is the core's
// own behaviour.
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
  // skipped by the seam, or when the derived set of the machine is empty).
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

// Resolves an asset path against the resources of the bundle (TEM-0242).
//
// The bundle is self-contained: the icons of the overlay and the font of the
// menu are inside it.  A relative path is therefore looked up in
// `Contents/Resources` of the running bundle, and the absolute path of the
// file is returned.  An absolute path is returned as it is, and a relative
// path that the bundle does not carry is returned unchanged (the caller then
// fails with its own message).
std::string mac_bundle_resource_path(const std::string& relative_path);

}  // namespace neo::mac
