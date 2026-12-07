// TEM-0182 unit checks: margin persistence (read/write_mac_menu_config,
// MacMenuConfigPort) and the explicit-set judgement.
//
// TEM-0262: the [Screen] *MarginSet marker keys of the earlier Mac-only
// schema are gone.  The presence of the value key says that the margin was
// set, 0 included; the marker keys are read once (the migration of the files
// the earlier builds wrote) and dropped when the file is written again.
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

  // Case 1: the legacy-zero migration is abolished (TEM-0262).
  // A file with a value key and no marker key means "set", and 0 is honored:
  // the bare-0-is-unset heuristic would break the explicit-0 round trip of the
  // new build, so the two cannot coexist.
  {
    const fs::path dir = base / "case1";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    write_file(ini, "[Screen]\nScreenTopMargin=0\nScreenBottomMargin=0\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case1 load ok");
    check(config.screen_top_margin == 0, "case1 top==0 (bare zero honored)");
    check(config.screen_bottom_margin == 0, "case1 bottom==0 (bare zero honored)");
    check(config.screen_top_margin_set, "case1 top set flag true");
    check(config.screen_bottom_margin_set, "case1 bottom set flag true");
    case1_config = config;
    case_done("1 legacy-zero migration abolished");
  }

  // Case 2: fresh (no margin keys) -> defaults (90/60), both flags false.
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
    check(!config.screen_top_margin_set, "case2 top set flag false");
    check(!config.screen_bottom_margin_set, "case2 bottom set flag false");
    case_done("2 fresh");
  }

  // Case 3: the explicit-zero round trip in the new form: the value key only,
  // no marker key.  The value survives the save and the load, and the file
  // carries no *MarginSet key.
  {
    const fs::path dir = base / "case3";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    MacMenuConfig config;
    config.screen_top_margin = 0;
    config.screen_top_margin_set = true;
    config.screen_bottom_margin = 0;
    config.screen_bottom_margin_set = true;
    const auto st = write_mac_menu_config(ini.string(), config);
    check(st.ok(), "case3 write ok");
    const std::string saved = read_file(ini);
    check(contains(saved, "ScreenTopMargin=0"), "case3 file carries ScreenTopMargin=0");
    check(contains(saved, "ScreenBottomMargin=0"), "case3 file carries ScreenBottomMargin=0");
    check(!contains(saved, "MarginSet"), "case3 file carries no *MarginSet key");
    MacMenuConfig back;
    const auto st2 = read_mac_menu_config(ini.string(), &back);
    check(st2.ok() && back.screen_top_margin == 0 && back.screen_top_margin_set,
          "case3 reload: top==0 and set");
    check(st2.ok() && back.screen_bottom_margin == 0 && back.screen_bottom_margin_set,
          "case3 reload: bottom==0 and set");
    case3_config = back;
    case_done("3 explicit-zero round trip (value key only)");
  }

  // Case 4: legacy-nonzero (no marker, values 120/30) -> values, both flags
  // true: the value key is there, so the margin was set.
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

  // Case 6: the saved file carries no *MarginSet key.
  {
    const fs::path dir = base / "case6";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    MacMenuConfig config;
    config.screen_top_margin = 0;
    config.screen_top_margin_set = true;
    config.screen_bottom_margin = 120;
    config.screen_bottom_margin_set = true;
    const auto st = write_mac_menu_config(ini.string(), config);
    check(st.ok(), "case6 write ok");
    const std::string saved = read_file(ini);
    check(!contains(saved, "MarginSet"), "case6 file carries no *MarginSet key");
    check(contains(saved, "ScreenTopMargin=0"), "case6 file carries the set top margin");
    check(contains(saved, "ScreenBottomMargin=120"), "case6 file carries the set bottom margin");
    case_done("6 no *MarginSet key in the saved file");
  }

  // Case 7: the migration of the files the earlier builds wrote.  The marker
  // is the authority, once: 0 means unset even when a value key is there, 1
  // means set even when the value is 0.  A save drops the markers and writes
  // the value keys under the new rule.
  {
    const fs::path dir = base / "case7";
    fs::create_directories(dir);
    const fs::path ini = dir / "x1turbo.ini";
    // A file of the earlier builds: the markers are there, the top margin
    // has a value key (the default), the bottom margin is explicitly 0.
    write_file(ini, "[Screen]\nScreenTopMargin=90\nScreenBottomMargin=0\n"
                    "ScreenTopMarginSet=0\nScreenBottomMarginSet=1\n");
    MacMenuConfig config;
    const auto st = read_mac_menu_config(ini.string(), &config);
    check(st.ok(), "case7 load ok");
    check(!config.screen_top_margin_set, "case7 marker=0 means unset");
    check(config.screen_top_margin == 90, "case7 marker=0 falls back to the default");
    check(config.screen_bottom_margin_set, "case7 marker=1 means set");
    check(config.screen_bottom_margin == 0, "case7 marker=1 keeps the value 0");
    const auto st2 = write_mac_menu_config(ini.string(), config);
    check(st2.ok(), "case7 write ok");
    const std::string saved = read_file(ini);
    check(!contains(saved, "MarginSet"), "case7 save drops the marker keys");
    check(!contains(saved, "ScreenTopMargin="), "case7 save drops the value key of an unset margin");
    check(contains(saved, "ScreenBottomMargin=0"), "case7 save keeps the value key of a set margin");
    // The file the new build wrote reads back the same way.
    MacMenuConfig back;
    const auto st3 = read_mac_menu_config(ini.string(), &back);
    check(st3.ok() && !back.screen_top_margin_set && back.screen_top_margin == 90,
          "case7 reload: unset top margin is the default");
    check(st3.ok() && back.screen_bottom_margin_set && back.screen_bottom_margin == 0,
          "case7 reload: set bottom margin keeps its value");
    case_done("7 migration of the files the earlier builds wrote");
  }

  fs::remove_all(base);
  std::cout << (failures == 0 ? "ALL PASS\n" : "FAILURES\n");
  return failures == 0 ? 0 : 1;
}
