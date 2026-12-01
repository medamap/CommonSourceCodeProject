// Unit checks for the required-assets logic (TEM-0173).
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

void write_file(const std::filesystem::path& p, std::size_t bytes) {
  std::filesystem::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << std::string(bytes, 'x');
}

}  // namespace

int main() {
  using namespace neo::mac;

  expect(mac_assets_ipl_file("x1") == "IPLROM.X1", "ipl for x1");
  expect(mac_assets_ipl_file("x1turbo") == "IPLROM.X1T", "ipl for x1turbo");
  expect(mac_assets_ipl_file("x1turboz") == "IPLROM.X1T", "ipl for x1turboz");

  const std::vector<std::string> required =
      mac_assets_required_files("x1turbo");
  expect(required.size() == 4, "four required files");
  expect(required[0] == "IPLROM.X1T", "ipl first");
  expect(contains(required, "FNT0808.X1"), "requires FNT0808");
  expect(contains(required, "FNT0816.X1"), "requires FNT0816");
  expect(contains(required, "FNT1616.X1"), "requires FNT1616");
  expect(!contains(required, "CGROM.X1"), "CGROM not required");
  expect(!contains(required, "PCG0808.X1"), "PCG not required");

  const std::filesystem::path home =
      std::filesystem::temp_directory_path() / "t173-unit-home";
  std::filesystem::remove_all(home);
  std::filesystem::create_directories(home);

  std::vector<std::string> missing = mac_assets_missing_files(
      home.string(), "x1turbo");
  expect(missing.size() == 4, "empty home misses everything");

  const std::filesystem::path cscp = home / "CommonSourceCodeProject";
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

  std::filesystem::remove_all(home);
  std::printf("RESULT: %s (%d failures)\n", failures == 0 ? "PASS" : "FAIL",
              failures);
  return failures == 0 ? 0 : 1;
}
