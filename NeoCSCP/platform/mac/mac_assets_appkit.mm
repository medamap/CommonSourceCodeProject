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

// TEM-0246: the ROM/FONT files of the machine are placed in the machine
// home itself, on the same level as the media folders (DISK/, CART/, ...).
// The CommonSourceCodeProject folder is neither needed nor created.
std::string assets_folder(const std::string& home) {
  return home;
}

// TEM-0240: the compatible ROM/FONT download is not public any more.
// The offer, the tool lookup and the tool run are kept below exactly
// as they were, but they are not compiled in: the app only guides the
// user to the ROM/FONT files they dump from the machine they own.
// The tool itself stays in the tree (tools/neocscp/home_assets) and
// is no longer bundled into the .app either.
#if 0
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
#endif  // TEM-0240: the compatible ROM/FONT download is not compiled in.

void show_required_alert(const std::string& message,
                         const std::string& locale) {
  NSAlert* alert = [[NSAlert alloc] init];
  alert.messageText = ns_string(mac_ui_string("assets.need.title", locale));
  alert.informativeText = ns_string(message);
  [alert addButtonWithTitle:ns_string(mac_ui_string("assets.need.ok", locale))];
  [alert runModal];
}

// The guidance for a machine whose own file names the derivation could
// not establish: the machine is named, no file name is shown, so no
// other machine's names leak into it.
std::string generic_guidance(const std::string& home,
                             const std::string& machine,
                             const std::string& locale) {
  std::string info = mac_ui_string("assets.need.generic", locale);
  info = fill_token(info, "{machine}", machine);
  info = fill_token(info, "{folder}", assets_folder(home));
  return info;
}

// The guidance for a machine whose own set is known: the files the
// core reads and the folder they belong in.
std::string files_guidance(const std::string& home,
                           const std::vector<std::string>& missing,
                           const std::string& locale) {
  std::string info = mac_ui_string("assets.need.info", locale);
  info = fill_token(info, "{folder}", assets_folder(home));
  info = fill_token(info, "{files}", join_names(missing));
  return info;
}

}  // namespace

bool mac_assets_ensure(const std::string& home, const std::string& machine,
                       const std::string& locale, std::string* error) {
  const char* scripted_env = std::getenv("NEOCSCP_ASSETS_CHOICE");
  const std::string scripted =
      scripted_env != nullptr ? scripted_env : "";
  if (scripted == "skip") return true;
  if (!scripted.empty() && scripted != "decline") {
    // "download" used to select the compatible ROM/FONT download.  That
    // path is disabled (TEM-0240), so only "decline" and "skip" are
    // left.
    if (error != nullptr) {
      *error = "the compatible ROM/FONT download is disabled "
               "(NEOCSCP_ASSETS_CHOICE=" + scripted + ")";
    }
    return false;
  }
  if (!mac_assets_machine_needs_rom(machine)) return true;

  const std::vector<std::string> required =
      mac_assets_required_files(machine);
  const std::vector<std::string> missing =
      mac_assets_missing_files(home, machine);
  const bool known = !required.empty();
  if (known && missing.empty()) return true;
  if (!known && mac_assets_home_has_rom_file(home)) return true;

  const std::string guidance =
      known ? files_guidance(home, missing, locale)
            : generic_guidance(home, machine, locale);
  std::fprintf(stderr, "mac_assets: %s: %s\n", machine.c_str(),
               guidance.c_str());
  if (scripted.empty() && [NSApplication sharedApplication] != nil) {
    show_required_alert(guidance, locale);
  }
  if (error != nullptr) *error = "the required ROM/FONT files are missing";
  return false;
}

}  // namespace neo::mac
