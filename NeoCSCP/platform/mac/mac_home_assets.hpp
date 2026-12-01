#pragma once

#include <string>
#include <vector>

namespace neo::mac {

// Required asset files of a home folder (TEM-0173).
//
// The core reads its ROMs and fonts from the CommonSourceCodeProject
// folder inside the home.  When any of the required files is absent
// (or empty), the machine cannot start in a useful way, so the shell
// checks before the host is created and offers to fetch the
// compatible ROM and fonts (TEM-0172's home-assets tool) instead of
// booting into a black screen.
//
// CGROM.X1 and PCG0808.X1 are not required: the core never reads
// them.  The tool still installs them for other tools' sake.

// The IPL ROM file the machine loads: IPLROM.X1 for x1,
// IPLROM.X1T for the turbo family.
std::string mac_assets_ipl_file(const std::string& machine);

// Every file a home must hold for `machine`, by file name.
std::vector<std::string> mac_assets_required_files(
    const std::string& machine);

// The required files missing from `home` (absent or zero bytes),
// in required order.  Empty means the home is complete.
std::vector<std::string> mac_assets_missing_files(
    const std::string& home, const std::string& machine);

}  // namespace neo::mac
