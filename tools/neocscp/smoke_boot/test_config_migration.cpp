// TEM-0170 unit checks: shell settings live in {machine}.ini [mac];
// legacy mac_shell.ini is migrated on load and removed on save.
#include "platform/mac/mac_config.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using neo::mac::MacShellConfig;
using neo::mac::load_mac_shell_config;
using neo::mac::save_mac_shell_config;

static int failures = 0;
static void check(bool ok, const std::string& name) {
  std::cout << (ok ? "PASS " : "FAIL ") << name << "\n";
  if (!ok) ++failures;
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

int main() {
  const fs::path base = fs::temp_directory_path() / "t170_config_migration";
  fs::remove_all(base);
  fs::create_directories(base);
  std::string error;

  // Case 1: legacy mac_shell.ini only (machine ini has core sections, no [mac]).
  {
    const fs::path dir = base / "case1";
    fs::create_directories(dir);
    const fs::path machine_ini = dir / "x1turbo.ini";
    const fs::path legacy = dir / "mac_shell.ini";
    write_file(machine_ini, "[Screen]\nScreenTopMargin=90\n[Sound]\nVolume=3\n");
    write_file(legacy,
               "[mac]\nmachine = x1turbo\nwindow_width = 800\nwindow_height = 600\n"
               "render_backend = coregraphics\nui_locale = ja\n");
    MacShellConfig config;
    const auto st = load_mac_shell_config(machine_ini.string(), &config, &error);
    check(st.ok(), "case1 load ok");
    check(config.window_width == 800 && config.window_height == 600,
          "case1 window size migrated");
    check(config.render_backend == "coregraphics", "case1 backend migrated");
    check(config.ui_locale == "ja", "case1 locale migrated");
    const auto sv = save_mac_shell_config(machine_ini.string(), config, &error);
    check(sv.ok(), "case1 save ok");
    const std::string saved = read_file(machine_ini);
    check(contains(saved, "[mac]"), "case1 [mac] written to machine ini");
    check(contains(saved, "render_backend = coregraphics"),
          "case1 backend in machine ini");
    check(contains(saved, "[Screen]") && contains(saved, "ScreenTopMargin=90"),
          "case1 core sections preserved");
    check(contains(saved, "[Sound]") && contains(saved, "Volume=3"),
          "case1 sound section preserved");
    check(!fs::exists(legacy), "case1 legacy file removed after save");
    MacShellConfig again;
    const auto st2 = load_mac_shell_config(machine_ini.string(), &again, &error);
    check(st2.ok() && again.render_backend == "coregraphics" &&
              again.ui_locale == "ja",
          "case1 reload reads machine ini");
  }

  // Case 2: machine ini [mac] wins over a stale legacy file.
  {
    const fs::path dir = base / "case2";
    fs::create_directories(dir);
    const fs::path machine_ini = dir / "x1turbo.ini";
    const fs::path legacy = dir / "mac_shell.ini";
    write_file(machine_ini, "[mac]\nrender_backend = metal\n");
    write_file(legacy, "[mac]\nrender_backend = direct\n");
    MacShellConfig config;
    const auto st = load_mac_shell_config(machine_ini.string(), &config, &error);
    check(st.ok() && config.render_backend == "metal",
          "case2 machine ini wins over legacy");
    const auto sv = save_mac_shell_config(machine_ini.string(), config, &error);
    check(sv.ok() && !fs::exists(legacy), "case2 legacy removed on save");
  }

  // Case 3: the target is the legacy file itself (unit-test compatibility):
  // load/save work and the file is NOT removed.
  {
    const fs::path dir = base / "case3";
    fs::create_directories(dir);
    const fs::path legacy = dir / "mac_shell.ini";
    write_file(legacy, "[mac]\nrender_backend = direct\n");
    MacShellConfig config;
    const auto st = load_mac_shell_config(legacy.string(), &config, &error);
    check(st.ok() && config.render_backend == "direct", "case3 legacy direct load");
    const auto sv = save_mac_shell_config(legacy.string(), config, &error);
    check(sv.ok() && fs::exists(legacy), "case3 legacy file kept when it is the target");
  }

  // Case 4: no files at all -> error, as before.
  {
    const fs::path dir = base / "case4";
    fs::create_directories(dir);
    MacShellConfig config;
    const auto st =
        load_mac_shell_config((dir / "x1turbo.ini").string(), &config, &error);
    check(!st.ok(), "case4 missing file is an error");
  }

  // Case 5: machine ini without [mac] and without legacy -> defaults, ok.
  {
    const fs::path dir = base / "case5";
    fs::create_directories(dir);
    const fs::path machine_ini = dir / "x1turbo.ini";
    write_file(machine_ini, "[Screen]\nScreenTopMargin=90\n");
    MacShellConfig config;
    const auto st = load_mac_shell_config(machine_ini.string(), &config, &error);
    check(st.ok() && config.render_backend == "auto",
          "case5 defaults when no [mac] anywhere");
  }

  fs::remove_all(base);
  std::cout << (failures == 0 ? "ALL PASS\n" : "FAILURES\n");
  return failures == 0 ? 0 : 1;
}
