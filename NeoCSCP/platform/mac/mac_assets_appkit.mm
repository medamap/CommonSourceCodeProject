#include "platform/mac/mac_assets_appkit.hpp"

#include "platform/mac/mac_home_assets.hpp"
#include "platform/mac/mac_strings.hpp"

#include <cstdio>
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

std::string join_names(const std::vector<std::string>& names) {
  std::string out;
  for (const std::string& name : names) {
    if (!out.empty()) out += "\n";
    out += name;
  }
  return out;
}

std::string assets_folder(const std::string& home) {
  return home + "/CommonSourceCodeProject";
}

std::string script_path() {
  if (const char* override = std::getenv("NEOCSCP_ASSETS_SCRIPT");
      override != nullptr && override[0] != '\0') {
    return override;
  }
  NSString* resources = [[NSBundle mainBundle] resourcePath];
  if (resources == nil) return std::string();
  return std::string([resources UTF8String]) + "/neocscp_home_assets.py";
}

// The interpreter for the tool: the first python3 that can import
// the modules font generation needs (Pillow and fontTools).  On a
// machine without them the last resort still runs the tool, whose
// downloads succeed and whose generation then fails into the
// required-files alert -- a graceful degradation, never a crash.
std::string python3_path() {
  static std::string cached;
  static bool probed = false;
  if (probed) return cached;
  probed = true;
  const char* candidates[] = {"/opt/homebrew/bin/python3",
                              "/usr/local/bin/python3",
                              "/usr/bin/python3"};
  for (const char* candidate : candidates) {
    if (![[NSFileManager defaultManager]
            fileExistsAtPath:ns_string(candidate)]) {
      continue;
    }
    NSTask* probe = [[NSTask alloc] init];
    probe.launchPath = ns_string(candidate);
    probe.arguments = @[ @"-c", @"import PIL, fontTools" ];
    probe.standardOutput = [NSFileHandle fileHandleWithNullDevice];
    probe.standardError = [NSFileHandle fileHandleWithNullDevice];
    @try {
      [probe launch];
      [probe waitUntilExit];
      if ([probe terminationStatus] == 0) {
        cached = candidate;
        return cached;
      }
    } @catch (NSException* e) {
    }
  }
  cached = "/usr/bin/python3";
  return cached;
}

// Runs the home-assets tool for `home`.  Returns the process exit
// status, or -1 when the tool could not be started at all.
int run_tool(const std::string& home, bool with_progress,
             const std::string& locale) {
  const std::string script = script_path();
  if (script.empty() ||
      ![[NSFileManager defaultManager] fileExistsAtPath:ns_string(script)]) {
    std::fprintf(stderr, "mac_assets: tool script not found: %s\n",
                 script.c_str());
    return -1;
  }
  NSTask* task = [[NSTask alloc] init];
  task.launchPath = ns_string(python3_path());
  task.arguments = @[ ns_string(script), @"--target-dir", ns_string(home) ];
  NSPipe* pipe = [NSPipe pipe];
  task.standardOutput = pipe;
  task.standardError = pipe;
  NSFileHandle* output = [pipe fileHandleForReading];

  __block int status = -1;
  void (^work)(void) = ^{
    @try {
      [task launch];
      [task waitUntilExit];
      status = [task terminationStatus];
    } @catch (NSException* e) {
      std::fprintf(stderr, "mac_assets: tool launch failed: %s\n",
                   [[e reason] UTF8String]);
      status = -1;
    }
    NSData* data = [output readDataToEndOfFile];
    if ([data length] > 0) {
      std::fprintf(stderr, "mac_assets: tool output:\n%s\n",
                   [[[NSString alloc] initWithData:data
                                           encoding:NSUTF8StringEncoding]
                       UTF8String]);
    }
  };

  if (!with_progress) {
    work();
    return status;
  }

  // Show a small modal progress window while the tool runs.
  NSWindow* window = [[NSWindow alloc]
      initWithContentRect:NSMakeRect(0, 0, 360, 110)
                styleMask:NSWindowStyleMaskTitled
                  backing:NSBackingStoreBuffered
                    defer:NO];
  [window setTitle:ns_string(mac_ui_string("assets.progress.title", locale))];
  NSTextField* label = [NSTextField
      labelWithString:ns_string(mac_ui_string("assets.progress.info", locale))];
  [label setFrame:NSMakeRect(60, 48, 280, 20)];
  NSProgressIndicator* spinner = [[NSProgressIndicator alloc]
      initWithFrame:NSMakeRect(20, 42, 28, 28)];
  [spinner setStyle:NSProgressIndicatorStyleSpinning];
  [spinner startAnimation:nil];
  [[window contentView] addSubview:label];
  [[window contentView] addSubview:spinner];
  [window center];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    work();
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp stopModal];
    });
  });
  [NSApp runModalForWindow:window];
  [window close];
  return status;
}

void show_required_alert(const std::string& home,
                         const std::vector<std::string>& missing,
                         const std::string& locale) {
  NSAlert* alert = [[NSAlert alloc] init];
  alert.messageText = ns_string(mac_ui_string("assets.need.title", locale));
  std::string info = fill_token(
      mac_ui_string("assets.need.info", locale), "{folder}",
      assets_folder(home));
  info = fill_token(info, "{files}", join_names(missing));
  alert.informativeText = ns_string(info);
  [alert addButtonWithTitle:ns_string(mac_ui_string("assets.need.ok", locale))];
  [alert runModal];
}

// The shared tail of the flow once the missing set is known: ask (or
// follow the scripted choice), maybe download, then decide.
bool ensure_with_choice(const std::string& home, const std::string& machine,
                        const std::string& locale,
                        const std::vector<std::string>& missing,
                        const std::string& scripted, std::string* error) {
  bool download = false;
  if (!scripted.empty()) {
    download = scripted == "download";
  } else {
    if ([NSApplication sharedApplication] == nil) {
      if (error != nullptr) *error = "no application for the dialog";
      return false;
    }
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp activateIgnoringOtherApps:YES];
    NSAlert* ask = [[NSAlert alloc] init];
    ask.messageText = ns_string(mac_ui_string("assets.ask.title", locale));
    std::string info = fill_token(
        mac_ui_string("assets.ask.info", locale), "{folder}",
        assets_folder(home));
    info = fill_token(info, "{files}", join_names(missing));
    ask.informativeText = ns_string(info);
    [ask addButtonWithTitle:ns_string(
        mac_ui_string("assets.ask.download", locale))];
    [ask addButtonWithTitle:ns_string(
        mac_ui_string("assets.ask.cancel", locale))];
    download = [ask runModal] == NSAlertFirstButtonReturn;
  }

  if (!download) {
    if (scripted.empty()) show_required_alert(home, missing, locale);
    if (error != nullptr) *error = "the user declined the download";
    std::fprintf(stderr, "mac_assets: required files: %s\n",
                 join_names(missing).c_str());
    return false;
  }

  const int status = run_tool(home, scripted.empty(), locale);
  const std::vector<std::string> still =
      mac_assets_missing_files(home, machine);
  // The launch contract is the required set alone: the tool's exit
  // status also covers the optional OS disks, so a disk failure must
  // not stop the machine from starting.
  if (still.empty()) return true;
  if (error != nullptr) {
    *error = "the download did not complete the set (tool status " +
             std::to_string(status) + ")";
  }
  std::fprintf(stderr, "mac_assets: still missing: %s\n",
               join_names(still).c_str());
  if (scripted.empty()) show_required_alert(home, still, locale);
  return false;
}

}  // namespace

bool mac_assets_ensure(const std::string& home, const std::string& machine,
                       const std::string& locale, std::string* error) {
  const char* scripted_env = std::getenv("NEOCSCP_ASSETS_CHOICE");
  const std::string scripted =
      scripted_env != nullptr ? scripted_env : "";
  if (scripted == "skip") return true;
  if (!scripted.empty() && scripted != "download" && scripted != "decline") {
    if (error != nullptr) {
      *error = "unknown NEOCSCP_ASSETS_CHOICE: " + scripted;
    }
    return false;
  }
  const std::vector<std::string> missing =
      mac_assets_missing_files(home, machine);
  if (missing.empty()) return true;
  return ensure_with_choice(home, machine, locale, missing, scripted, error);
}

}  // namespace neo::mac
