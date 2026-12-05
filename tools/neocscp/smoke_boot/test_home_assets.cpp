// Unit checks for the required-assets logic (TEM-0173, TEM-0240).
// Pure logic only: no AppKit, no dialogs.
#include "platform/mac/mac_home_assets.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++failures;
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
  for (const std::string& e : v) {
    if (e == s) return true;
  }
  return false;
}

bool has_x1_name(const std::vector<std::string>& v) {
  for (const std::string& e : v) {
    if (e.find(".X1") != std::string::npos) return true;
  }
  return false;
}

void write_file(const std::filesystem::path& p, std::size_t bytes) {
  std::filesystem::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << std::string(bytes, 'x');
}

}  // namespace

int main() {
  using namespace neo::mac;

  // The x1 family keeps its own set (TEM-0240).
  const std::vector<std::string> required =
      mac_assets_required_files("x1turbo");
  expect(required.size() == 4, "four required files");
  expect(contains(required, "IPLROM.X1T"), "requires the turbo ipl");
  expect(contains(required, "FNT0808.X1"), "requires FNT0808");
  expect(contains(required, "FNT0816.X1"), "requires FNT0816");
  expect(contains(required, "FNT1616.X1"), "requires FNT1616");
  expect(!contains(required, "CGROM.X1"), "CGROM not required");
  expect(!contains(required, "PCG0808.X1"), "PCG not required");

  const std::vector<std::string> required_x1 =
      mac_assets_required_files("x1");
  expect(required_x1.size() == 4, "four required files for x1");
  expect(contains(required_x1, "IPLROM.X1"), "x1 requires the plain ipl");
  expect(!contains(required_x1, "IPLROM.X1T"), "x1 does not want the turbo ipl");

  // Every other machine has its own set: never the X1 one.
  const std::vector<std::string> required_pc88 =
      mac_assets_required_files("pc8801ma");
  expect(required_pc88.size() == 4, "four required files for pc8801ma");
  expect(contains(required_pc88, "N88.ROM"), "pc8801ma requires N88.ROM");
  expect(contains(required_pc88, "DISK.ROM"), "pc8801ma requires DISK.ROM");
  expect(contains(required_pc88, "KANJI1.ROM"), "pc8801ma requires KANJI1.ROM");
  expect(contains(required_pc88, "KANJI2.ROM"), "pc8801ma requires KANJI2.ROM");
  expect(!has_x1_name(required_pc88), "pc8801ma never asks for X1 files");

  // A machine whose set the derivation could not establish: the
  // guidance names the machine only.
  expect(mac_assets_required_files("colecovision").empty(),
         "unknown machine has no file list");
  expect(mac_assets_machine_needs_rom("colecovision"),
         "unknown machine still needs a rom");
  expect(mac_assets_machine_needs_rom("x1turbo"),
         "x1turbo needs a rom");
  expect(mac_assets_machine_needs_rom("pc8801ma"),
         "pc8801ma needs a rom");

  const std::filesystem::path home =
      std::filesystem::temp_directory_path() / "t240-unit-home";
  std::filesystem::remove_all(home);
  std::filesystem::create_directories(home);

  std::vector<std::string> missing = mac_assets_missing_files(
      home.string(), "x1turbo");
  expect(missing.size() == 4, "empty home misses everything");

  // TEM-0246: the ROM/FONT files sit directly in the home itself.
  const std::filesystem::path cscp = home;
  write_file(cscp / "IPLROM.X1T", 2042);
  write_file(cscp / "FNT0808.X1", 0);  // zero bytes counts as missing
  missing = mac_assets_missing_files(home.string(), "x1turbo");
  expect(missing.size() == 3, "partial home misses three");
  expect(!contains(missing, "IPLROM.X1T"), "placed ipl not missing");
  expect(contains(missing, "FNT0808.X1"), "zero-byte font is missing");

  write_file(cscp / "FNT0808.X1", 2048);
  write_file(cscp / "FNT0816.X1", 4096);
  write_file(cscp / "FNT1616.X1", 306176);
  missing = mac_assets_missing_files(home.string(), "x1turbo");
  expect(missing.empty(), "complete home misses nothing");

  // x1 wants the non-turbo IPL name.
  missing = mac_assets_missing_files(home.string(), "x1");
  expect(missing.size() == 1 && missing[0] == "IPLROM.X1",
         "x1 misses only IPLROM.X1");

  // The PC-8801MA home is checked against its own files.
  missing = mac_assets_missing_files(home.string(), "pc8801ma");
  expect(missing.size() == 4, "empty home misses the four pc88 files");
  expect(!has_x1_name(missing), "pc8801ma never asks for X1 files");
  write_file(cscp / "N88.ROM", 32768);
  write_file(cscp / "DISK.ROM", 2048);
  write_file(cscp / "KANJI1.ROM", 131072);
  write_file(cscp / "KANJI2.ROM", 131072);
  missing = mac_assets_missing_files(home.string(), "pc8801ma");
  expect(missing.empty(), "complete pc88 home misses nothing");

  // The rom file probe of the unknown-set machines.
  expect(mac_assets_home_has_rom_file(home.string()),
         "the home holds rom files");
  std::filesystem::remove_all(home);
  std::filesystem::create_directories(home);
  expect(!mac_assets_home_has_rom_file(home.string()),
         "an empty home holds no rom file");

  std::filesystem::remove_all(home);
  std::printf("RESULT: %s (%d failures)\n", failures == 0 ? "PASS" : "FAIL",
              failures);
  return failures == 0 ? 0 : 1;
}
