// TEM-0155 unit checks for the home-resolution rules (mac_home.cpp).
#include "platform/mac/mac_home.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

static int g_fail = 0;
static void check(bool ok, const char* name) {
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
  if (!ok) ++g_fail;
}

int main() {
  using namespace neo::mac;
  const std::string uh = "/Users/tester";
  check(mac_home_ini_path("/Applications/NeoCSCP/x1turbo.app", uh, "x1turbo") ==
            "/Users/tester/Library/Application Support/NeoCSCP/x1turbo.ini",
        "ini under /Applications goes to Application Support");
  check(mac_home_ini_path("/Volumes/x/apps/x1turbo.app", uh, "x1turbo") ==
            "/Volumes/x/apps/x1turbo.ini",
        "ini elsewhere sits next to the app");
  check(mac_home_documents_default(uh, "x1turbo") ==
            "/Users/tester/Documents/NeoCSCP/x1turboROM",
        "documents default");
  check(mac_home_appsupport_default(uh, "x1turbo") ==
            "/Users/tester/Library/Application Support/NeoCSCP/x1turboROM",
        "appsupport default");

  const std::string base =
      (std::filesystem::temp_directory_path() / "t155_unit").string();
  std::filesystem::remove_all(base);
  const std::string ini = base + "/sub/x1turbo.ini";
  const std::string home = base + "/home";
  std::string err;
  check(mac_home_write_recorded(ini, home, &err), "write ini");
  std::string read_back;
  check(mac_home_read_recorded(ini, &read_back) && read_back == home,
        "read ini roundtrip");
  check(!mac_home_resolve(ini, &read_back), "resolve fails while home missing");
  check(mac_home_ensure_tree(home, &err), "ensure tree");
  check(mac_home_resolve(ini, &read_back) && read_back == home,
        "resolve succeeds once home exists");
  // TEM-0246: the ROM/FONT files live in the home itself, so only the
  // media folders are created.
  for (const char* sub : {"DISK", "CART", "TAPE", "CD"}) {
    check(std::filesystem::is_directory(home + "/" + sub), sub);
  }
  check(!std::filesystem::exists(home + "/CommonSourceCodeProject"),
        "no CommonSourceCodeProject folder is created");
  check(!mac_home_read_recorded(base + "/nope.ini", &read_back),
        "missing ini reads as first run");

  // TEM-0242: the ini of the machine is ONE file (the settings of the
  // emulator, the settings of the shell and the home record).  Writing the
  // home record must keep the other sections and change only the folder.
  {
    const std::string uni = base + "/uni/x1turbo.ini";
    std::filesystem::create_directories(base + "/uni");
    std::ofstream out(uni);
    out << "[mac]\n"
        << "machine = x1turbo\n"
        << "menu_font_path = font/DotGothic16-Regular.ttf\n"
        << "\n"
        << "[home]\n"
        << "folder = \n"
        << "\n"
        << "[Control]\n"
        << "DriveType = 0\n";
    out.close();
    check(mac_home_write_recorded(uni, home, &err), "write the unified ini");
    std::string text;
    {
      std::ifstream in(uni);
      text.assign((std::istreambuf_iterator<char>(in)),
                  std::istreambuf_iterator<char>());
    }
    check(text.find("[mac]") != std::string::npos,
          "the unified ini keeps the [mac] section");
    check(text.find("[Control]") != std::string::npos,
          "the unified ini keeps the sections of the emulator");
    check(text.find("folder = " + home) != std::string::npos,
          "the unified ini records the home");
  }

  std::filesystem::remove_all(base);
  std::printf("UNIT RESULT: %s\n", g_fail == 0 ? "PASS" : "FAIL");
  return g_fail == 0 ? 0 : 1;
}
