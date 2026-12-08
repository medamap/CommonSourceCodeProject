#pragma once

#include <string>
#include <vector>

namespace neo::mac {

// Required asset files of a home folder (TEM-0173).
//
// The core reads its ROMs and fonts from the machine home itself
// (TEM-0246), on the same level as the media folders (DISK/, CART/, ...).
// When a required file is absent (or empty), the machine cannot start in
// a useful way, so the shell checks before the host is created and guides
// the user to the files they dumped from the machine they own.
//
// The set is per machine (TEM-0240): it comes from the generated
// table of mac_home_assets_roms.hpp, which the derivation tool
// (tools/neocscp/home_assets/derive_required_roms.py) builds from the
// file names each machine's own core reads.  A machine whose set the
// derivation could not establish keeps an empty list: the guidance
// then names the machine only and never another machine's file names.

// Every file a home must hold for `machine`, by file name.  Empty
// means the derivation could not establish the machine's own set.
std::vector<std::string> mac_assets_required_files(
    const std::string& machine);

// Whether `machine` needs a ROM at all (its core reads ROM files).
bool mac_assets_machine_needs_rom(const std::string& machine);

// Whether the home holds any ROM/FONT file at all.  Used for the
// machines whose own file names the derivation could not establish:
// the app cannot check them one by one, but it can tell that the user
// put nothing in the folder yet.
bool mac_assets_home_has_rom_file(const std::string& home);

// The required files missing from `home` (absent or zero bytes),
// in required order.  Empty means the home is complete.
std::vector<std::string> mac_assets_missing_files(
    const std::string& home, const std::string& machine);

}  // namespace neo::mac
