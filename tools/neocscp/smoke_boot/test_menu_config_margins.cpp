// TEM-0182 unit checks: margin persistence (read/write_mac_menu_config,
// MacMenuConfigPort) and the explicit Set markers.
#include "platform/mac/mac_menu_config.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using neo::mac::MacMenuConfig;
using neo::mac::MacMenuConfigPort;
using neo::mac::read_mac_menu_config;
using neo::mac::write_mac_menu_config;

static int failures = 0;
static int case_failures = 0;
static MacMenuConfig case1_config;
static MacMenuConfig case3_config;
static void check(bool ok, const std::string& name) {
  std::cout << (ok ? "PASS " : "FAIL ") << name << "\n";
  if (!ok) { ++failures; ++case_failures; }
}
static void case_done(const std::string& name) {
  if (case_failures == 0) std::cout << "case " << name << ": PASS\n";
  else std::cout << "case " << name << ": FAIL (" << case_failures << " failed checks)\n";
  case_failures = 0;
}
static void write_file(const fs::path& p, const std::string& text) {
  std::ofstream out(p, std::ios::trunc);
  out << text;
}
static std::string read_file(const fs::path& p) {
  std::ifstream in(p);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
static bool contains(const std::string& hay, const std::string& needle) {
  return hay.find(needle) != std::string::npos;
}

int main(int argc, char** argv) {
  if (argc < 2) { std::cerr << "usage: test_menu_config_margins <workdir>\n"; return 2; }
  const fs::path base = argv[1];
  fs::remove_all(base);
  fs::create_directories(base);
  std::string error;

  // Case 1: legacy-zero (no Set markers, zero values) -> defaults (90/60), both flags false.
  {
    const fs::path dir = base / "case1";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    write_file(ini, "[Screen]\nScreenTopMargin=0\nScreenBottomMargin=0\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case1 load ok");
    check(config.screen_top_margin == 90, "case1 top==90");
    check(config.screen_bottom_margin == 60, "case1 bottom==60");
    check(!config.screen_top_margin_set, "case1 top set flag false");
    check(!config.screen_bottom_margin_set, "case1 bottom set flag false");
    case1_config = config;
    case_done("1 legacy-zero");
  }

  // Case 2: fresh (no margin keys) -> defaults (90/60).
  {
    const fs::path dir = base / "case2";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    write_file(ini, "[Screen]\nScreenVerticalSystemIconSize=6\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case2 load ok");
    check(config.screen_top_margin == 90, "case2 top==90");
    check(config.screen_bottom_margin == 60, "case2 bottom==60");
    case_done("2 fresh");
  }

  // Case 3: explicit-zero (both Set markers = 1, values 0/0) -> 0/0, both flags true.
  {
    const fs::path dir = base / "case3";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    write_file(ini, "[Screen]\nScreenTopMarginSet=1\nScreenBottomMarginSet=1\n"
                    "ScreenTopMargin=0\nScreenBottomMargin=0\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case3 load ok");
    check(config.screen_top_margin == 0, "case3 top==0");
    check(config.screen_bottom_margin == 0, "case3 bottom==0");
    check(config.screen_top_margin_set, "case3 top set flag true");
    check(config.screen_bottom_margin_set, "case3 bottom set flag true");
    case3_config = config;
    case_done("3 explicit-zero");
  }

  // Case 4: legacy-nonzero (no markers, values 120/30) -> 120/30, both flags true.
  {
    const fs::path dir = base / "case4";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    write_file(ini, "[Screen]\nScreenTopMargin=120\nScreenBottomMargin=30\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case4 load ok");
    check(config.screen_top_margin == 120, "case4 top==120");
    check(config.screen_bottom_margin == 30, "case4 bottom==30");
    check(config.screen_top_margin_set, "case4 top set flag true");
    check(config.screen_bottom_margin_set, "case4 bottom set flag true");
    case_done("4 legacy-nonzero");
  }

  // Case 5: user-write via MacMenuConfigPort.
  {
    MacMenuConfig config;
    MacMenuConfigPort user_port(&config);
    check(user_port.write("screen_top_margin", 0), "case5 user top write ok");
    check(config.screen_top_margin == 0, "case5 top==0");
    check(config.screen_top_margin_set, "case5 top set flag true");
    MacMenuConfigPort loading_port(&config);
    loading_port.set_loading(true);
    check(loading_port.write("screen_bottom_margin", 0), "case5 loading bottom write ok");
    check(config.screen_bottom_margin == 0, "case5 bottom==0");
    check(!config.screen_bottom_margin_set, "case5 bottom set flag stays false");
    case_done("5 user-write");
  }

  // Case 6: round-trip via write_mac_menu_config.
  {
    const fs::path dir = base / "case6";
    fs::create_directories(dir);
    // Case 3 config (from case 3): 0/0 with both set markers true.
    const fs::path ini3 = dir / "case3.ini";
    const auto st3 = write_mac_menu_config(ini3.string(), case3_config);
    check(st3.ok(), "case6 case3 write ok");
    const std::string saved3 = read_file(ini3);
    check(contains(saved3, "ScreenTopMarginSet=1"), "case6 file carries ScreenTopMarginSet=1");
    MacMenuConfig back3;
    const auto st3r = read_mac_menu_config(ini3.string(), &back3);
    check(st3r.ok() && back3.screen_top_margin == 0 && back3.screen_top_margin_set,
          "case6 reload: top==0 with flag true");
    // Case 1 config (from case 1): 90/60, both set markers false.
    const fs::path ini1 = dir / "case1.ini";
    const auto st1 = write_mac_menu_config(ini1.string(), case1_config);
    check(st1.ok(), "case6 case1 write ok");
    const std::string saved1 = read_file(ini1);
    check(contains(saved1, "ScreenTopMargin=90"), "case6 file writes ScreenTopMargin=90");
    check(contains(saved1, "ScreenTopMarginSet=0"), "case6 marker 0 written");
    case_done("6 round-trip");
  }

  fs::remove_all(base);
  std::cout << (failures == 0 ? "ALL PASS\n" : "FAILURES\n");
  return failures == 0 ? 0 : 1;
}
