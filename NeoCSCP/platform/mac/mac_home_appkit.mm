#include "platform/mac/mac_home_appkit.hpp"

#include "platform/mac/mac_home.hpp"
#include "platform/mac/mac_strings.hpp"

#include <cstdlib>

#import <AppKit/AppKit.h>

namespace neo::mac {
namespace {

NSString* ns_string(const std::string& value) {
  return [NSString stringWithUTF8String:value.c_str()];
}

std::string fill_token(std::string text, const std::string& token,
                       const std::string& value) {
  if (const std::size_t at = text.find(token); at != std::string::npos) {
    text.replace(at, token.size(), value);
  }
  return text;
}

bool finish_choice(const std::string& ini_path, const std::string& home,
                   bool show_notice, const std::string& locale,
                   std::string* home_out, std::string* error) {
  if (!mac_home_ensure_tree(home, error)) return false;
  if (!mac_home_write_recorded(ini_path, home, error)) return false;
  if (show_notice) {
    NSAlert* done = [[NSAlert alloc] init];
    done.messageText = ns_string(mac_ui_string("wizard.done.title", locale));
    done.informativeText = ns_string(fill_token(
        mac_ui_string("wizard.done.info", locale), "{home}", home));
    [done addButtonWithTitle:ns_string(mac_ui_string("wizard.done.open", locale))];
    [done addButtonWithTitle:ns_string(mac_ui_string("wizard.done.ok", locale))];
    if ([done runModal] == NSAlertFirstButtonReturn) {
      mac_open_folder_in_finder(home);
    }
  }
  if (home_out != nullptr) *home_out = home;
  return true;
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

bool mac_home_run_wizard(const std::string& ini_path, const std::string& machine,
                         const std::string& bundle_path, const std::string& user_home,
                         const std::string& locale, std::string* home_out,
                         std::string* error) {
  // Headless verification seam: follow the scripted choice.
  if (const char* scripted = std::getenv("NEO_CSCP_HOME_CHOICE");
      scripted != nullptr && scripted[0] != '\0') {
    const std::string choice = scripted;
    if (choice == "cancel") return false;
    if (choice == "documents") {
      return finish_choice(ini_path, mac_home_documents_default(user_home, machine),
                           false, locale, home_out, error);
    }
    if (choice == "appsupport") {
      return finish_choice(ini_path, mac_home_appsupport_default(user_home, machine),
                           false, locale, home_out, error);
    }
    if (choice.rfind("custom:", 0) == 0 && choice.size() > 7) {
      return finish_choice(ini_path, choice.substr(7), false, locale,
                           home_out, error);
    }
    if (error != nullptr) *error = "unknown NEO_CSCP_HOME_CHOICE: " + choice;
    return false;
  }

  if ([NSApplication sharedApplication] == nil) return false;
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  [NSApp activateIgnoringOtherApps:YES];

  NSAlert* ask = [[NSAlert alloc] init];
  ask.messageText = ns_string(fill_token(
      mac_ui_string("wizard.ask.title", locale), "{machine}", machine));
  ask.informativeText = ns_string(mac_ui_string("wizard.ask.info", locale));
  [ask addButtonWithTitle:ns_string(mac_ui_string("wizard.ask.documents", locale))];
  [ask addButtonWithTitle:ns_string(mac_ui_string("wizard.ask.app_support", locale))];
  [ask addButtonWithTitle:ns_string(mac_ui_string("wizard.ask.choose", locale))];
  const NSModalResponse answer = [ask runModal];
  if (answer == NSAlertFirstButtonReturn) {
    return finish_choice(ini_path, mac_home_documents_default(user_home, machine),
                         true, locale, home_out, error);
  }
  if (answer == NSAlertSecondButtonReturn) {
    return finish_choice(ini_path, mac_home_appsupport_default(user_home, machine),
                         true, locale, home_out, error);
  }

  // Choose a folder. Start next to the application, except under
  // /Applications where that place is usually not writable; start
  // in the user's home there instead.
  NSOpenPanel* panel = [NSOpenPanel openPanel];
  panel.canChooseDirectories = YES;
  panel.canChooseFiles = NO;
  panel.canCreateDirectories = YES;
  panel.allowsMultipleSelection = NO;
  panel.prompt = ns_string(mac_ui_string("wizard.panel.prompt", locale));
  const bool under_applications =
      bundle_path.rfind("/Applications/", 0) == 0;
  const std::string start = under_applications ? user_home : bundle_path;
  if (!start.empty()) {
    panel.directoryURL = [NSURL fileURLWithPath:ns_string(start) isDirectory:YES];
  }
  if ([panel runModal] == NSModalResponseOK && panel.URL != nil) {
    return finish_choice(ini_path, std::string([[panel.URL path] UTF8String]),
                         true, locale, home_out, error);
  }

  NSAlert* must = [[NSAlert alloc] init];
  must.messageText = ns_string(mac_ui_string("wizard.must.title", locale));
  must.informativeText = ns_string(mac_ui_string("wizard.must.info", locale));
  [must addButtonWithTitle:ns_string(mac_ui_string("wizard.must.ok", locale))];
  [must runModal];
  return false;
}

}  // namespace neo::mac
