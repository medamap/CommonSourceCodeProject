#include "platform/mac/mac_home_appkit.hpp"

#include "platform/mac/mac_home.hpp"

#include <cstdlib>

#import <AppKit/AppKit.h>

namespace neo::mac {
namespace {

NSString* ns_string(const std::string& value) {
  return [NSString stringWithUTF8String:value.c_str()];
}

}  // namespace

std::string mac_user_home_directory() {
  const char* override = std::getenv("NEO_CSCP_HOME_ROOT");
  if (override != nullptr && override[0] != '\0') return override;
  NSString* home = NSHomeDirectory();
  return home != nil ? std::string([home UTF8String]) : std::string();
}

std::string mac_main_bundle_path() {
  NSString* path = [[NSBundle mainBundle] bundlePath];
  return path != nil ? std::string([path UTF8String]) : std::string();
}

void mac_open_folder_in_finder(const std::string& path) {
  if (path.empty()) return;
  [[NSWorkspace sharedWorkspace] openURL:
      [NSURL fileURLWithPath:ns_string(path) isDirectory:YES]];
}

}  // namespace neo::mac
