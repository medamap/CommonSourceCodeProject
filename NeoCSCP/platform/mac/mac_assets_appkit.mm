#include "platform/mac/mac_assets_appkit.hpp"

#include "platform/mac/mac_home_assets.hpp"
#include "platform/mac/mac_strings.hpp"

#include <cstdio>
#include <cstdarg>
#include <cstdlib>

#import <AppKit/AppKit.h>

namespace neo::mac {
namespace {

// The helper of the stashed download path below (TEM-0240): the path is not
// compiled in, so the helper is unused in the build.
[[maybe_unused]] NSString* ns_string(const std::string& value) {
  return [NSString stringWithUTF8String:value.c_str()];
}

std::string fill_token(std::string text, const std::string& token,
                       const std::string& value) {
  if (const std::size_t at = text.find(token); at != std::string::npos) {
    text.replace(at, token.size(), value);
  }
  return text;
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

}  // namespace

std::string mac_bundle_resource_path(const std::string& relative_path) {
  // TEM-0242: the bundle carries the assets of the app (the icons of the
  // overlay, the font of the menu).  A relative path is looked up in the
  // resources of the running bundle, so the app needs no file of the
  // checkout.
  if (relative_path.empty()) return relative_path;
  if (relative_path[0] == '/') return relative_path;
  NSString* resources = [[NSBundle mainBundle] resourcePath];
  if (resources == nil) return relative_path;
  const std::string candidate =
      std::string([resources UTF8String]) + "/" + relative_path;
  if ([[NSFileManager defaultManager] fileExistsAtPath:ns_string(candidate)]) {
    return candidate;
  }
  return relative_path;
}

MacAssetsCheck mac_assets_check(const std::string& home,
                                 const std::string& machine,
                                 const std::string& locale) {
  MacAssetsCheck result;
  const char* scripted_env = std::getenv("NEOCSCP_ASSETS_CHOICE");
  const std::string scripted = scripted_env != nullptr ? scripted_env : "";
  if (scripted == "skip") {
    result.ok = true;
    return result;
  }
  if (!scripted.empty() && scripted != "decline") {
    // "download" used to select the compatible ROM/FONT download.  That path
    // is disabled (TEM-0240), so only "decline" and "skip" are left.
    result.error = "the compatible ROM/FONT download is disabled "
                   "(NEOCSCP_ASSETS_CHOICE=" + scripted + ")";
    return result;
  }
  if (!mac_assets_machine_needs_rom(machine)) {
    result.ok = true;
    return result;
  }

  const std::vector<std::string> required = mac_assets_required_files(machine);
  const std::vector<std::string> missing = mac_assets_missing_files(home, machine);
  const bool known = !required.empty();
  result.known = known;
  if (known && missing.empty()) {
    result.ok = true;
    return result;
  }
  // TEM-0245: a machine whose derived required set is empty misses nothing
  // the app knows of: there is no file name to guide with, so there is no
  // guidance that could stop the startup.  The machine starts, and how the
  // core treats the files it cannot read is the core's own business.
  if (!known) {
    result.ok = true;
    return result;
  }

  // The guidance is drawn by the home folder wizard of the app's own GUI
  // (TEM-0241): the user places the ROM/FONT files they dumped from the
  // machine they own into the home folder.
  result.missing_files = missing;
  result.guidance = fill_token(mac_ui_string("wizard.missing.info", locale),
                               "{machine}", machine);
  result.error = "the required ROM/FONT files are missing";
  return result;
}

}  // namespace neo::mac

// TEM-0347: only cmu800.cpp is compiled with create_local_path renamed to
// this resolver. Keep the imported synthesizer unchanged and its fixed WAVs
// inside the app; do not fall back to a working directory or machine home.
const char* neo_mac_cmu800_path(const char* format, ...) {
  static thread_local std::string paths[8];
  static thread_local unsigned next = 0;
  char name[256];
  va_list args;
  va_start(args, format);
  vsnprintf(name, sizeof(name), format, args);
  va_end(args);
  auto& path = paths[next++ & 7];
  path = neo::mac::mac_bundle_resource_path(std::string("cmu800/") + name);
  if (path.empty() || path.front() != '/') path.clear();
  return path.c_str();
}
