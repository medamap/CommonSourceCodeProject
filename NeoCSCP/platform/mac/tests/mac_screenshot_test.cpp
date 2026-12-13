// The policy test of the placement and the name of the screenshot
// (TEM-0298).  The helpers of mac_screenshot.hpp are pure, so the test
// needs no window and no AppKit.
//
// The rules of the ruling of the boss (2026-12-08):
//   * the folder: the "SCREENSHOT" folder directly under the home folder
//     of the machine,
//   * the file name: "{machine}-yyyymmdd-hhmmss.png" (the name of the
//     machine and the local time),
//   * the only exception: the second screenshot of the same second keeps
//     the "-2" suffix of the collision numbering (no capture is lost).

#include "mac_screenshot.hpp"

#include <cstdint>
#include <iostream>
#include <string>

using neo::mac::screenshot_base_directory_for_state_path;
using neo::mac::screenshot_directory_for_home;
using neo::mac::screenshot_display_path;
using neo::mac::screenshot_file_name;
using neo::mac::screenshot_machine_name;
using neo::mac::screenshot_numbered_name;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& name) {
  std::cout << (ok ? "PASS  " : "FAIL  ") << name << "\n";
  if (!ok) ++g_failures;
}

std::tm local_time(int year, int month, int day, int hour, int minute, int second) {
  std::tm tm{};
  tm.tm_year = year - 1900;
  tm.tm_mon = month - 1;
  tm.tm_mday = day;
  tm.tm_hour = hour;
  tm.tm_min = minute;
  tm.tm_sec = second;
  return tm;
}

}  // namespace

int main() {
  // --- the file name --------------------------------------------------------
  check(screenshot_file_name("x1turbo", local_time(2026, 12, 9, 10, 11, 12)) ==
            "x1turbo-20261209-101112.png",
        "file name is {machine}-yyyymmdd-hhmmss.png");
  check(screenshot_file_name("pc8801ma", local_time(2026, 1, 2, 3, 4, 5)) ==
            "pc8801ma-20260102-030405.png",
        "file name of another machine");
  check(screenshot_file_name("x1turbo", local_time(2026, 12, 9, 0, 0, 0)) ==
            "x1turbo-20261209-000000.png",
        "file name at midnight");
  check(screenshot_file_name("x1turbo", local_time(2026, 12, 31, 23, 59, 59)) ==
            "x1turbo-20261231-235959.png",
        "file name at the end of the year");
  // The digits are the local time of the given std::tm (the caller passes
  // the local time of the capture).
  check(screenshot_file_name("m", local_time(1999, 9, 9, 9, 9, 9)) ==
            "m-19990909-090909.png",
        "file name uses the fields of the given local time");

  // --- the folder -----------------------------------------------------------
  check(screenshot_directory_for_home("/Users/x/Documents/NeoCSCP/x1turboROM") ==
            "/Users/x/Documents/NeoCSCP/x1turboROM/SCREENSHOT",
        "the folder is SCREENSHOT directly under the home of the machine");
  check(screenshot_directory_for_home("/Users/x/Documents/NeoCSCP/x1turboROM/") ==
            "/Users/x/Documents/NeoCSCP/x1turboROM/SCREENSHOT",
        "a trailing slash of the home does not double the separator");
  check(screenshot_directory_for_home("/") == "/SCREENSHOT",
        "the root of the file system");
  check(screenshot_directory_for_home("") == "SCREENSHOT",
        "without a home the folder is relative");
  check(screenshot_directory_for_home("relative/home") == "relative/home/SCREENSHOT",
        "a relative home");

  // --- the base of the folder when the launch resolved no home -------------
  check(screenshot_base_directory_for_state_path("/home/x1turbo.sta0") == "/home",
        "the base is the folder of the state files");
  check(screenshot_base_directory_for_state_path("x1turbo.sta0") == "",
        "a state file without a folder has no base");
  check(screenshot_base_directory_for_state_path("/x1turbo.sta0") == "/",
        "a state file in the root of the file system");
  check(screenshot_base_directory_for_state_path("/home//x1turbo.sta0") == "/home",
        "a doubled separator of the state path is normalized");
  check(screenshot_directory_for_home(
            screenshot_base_directory_for_state_path("/home//x1turbo.sta0")) ==
            "/home/SCREENSHOT",
        "the fallback base yields the SCREENSHOT folder of the state files");

  // --- the name of the machine ---------------------------------------------
  check(screenshot_machine_name("x1turbo", "/Applications/NeoCSCP/x1turbo.ini",
                                "x1turbo") == "x1turbo",
        "the machine of the launch wins");
  check(screenshot_machine_name("", "/Applications/NeoCSCP/pc8801ma.ini",
                                "pc8801ma") == "pc8801ma",
        "the leaf of the ini of the machine is the second choice");
  check(screenshot_machine_name("", "", "x1") == "x1",
        "the config name of the core is the last resort");
  check(screenshot_machine_name("", "", "") == "",
        "no name at all");

  // --- the collision numbering (the only exception to the format) ----------
  check(screenshot_numbered_name("x1turbo-20261209-101112.png", 1) ==
            "x1turbo-20261209-101112.png",
        "the first capture keeps the plain name");
  check(screenshot_numbered_name("x1turbo-20261209-101112.png", 2) ==
            "x1turbo-20261209-101112-2.png",
        "the second capture of the same second keeps the -2 suffix");
  check(screenshot_numbered_name("x1turbo-20261209-101112.png", 3) ==
            "x1turbo-20261209-101112-3.png",
        "the third capture of the same second keeps the -3 suffix");
  check(screenshot_numbered_name("plain", 2) == "plain-2",
        "a name without the .png suffix is numbered at its end");

  // --- the path the toast shows --------------------------------------------
  check(screenshot_display_path("/home/x1turboROM",
                                "/home/x1turboROM/SCREENSHOT/x1turbo-20261209-101112.png") ==
            "SCREENSHOT/x1turbo-20261209-101112.png",
        "the toast shows the path below the home of the machine");
  check(screenshot_display_path("/home/x1turboROM",
                                "/elsewhere/x1turbo-20261209-101112.png") ==
            "x1turbo-20261209-101112.png",
        "a file outside the home shows its name alone");
  check(screenshot_display_path("", "/home/x1turboROM/SCREENSHOT/a.png") == "a.png",
        "without a home the toast shows the name of the file");

  std::cout << (g_failures == 0 ? "RESULT: PASS" : "RESULT: FAIL") << "\n";
  return g_failures == 0 ? 0 : 1;
}
