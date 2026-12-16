// The entry point of the Windows port (TEM-0420 slice 5).
//
// The same shape as the mac `--headless` (`mac_main.mm`): initialization is
// shared, and `--headless` (which requires `--mailbox-dir`) only skips
// `open_window()` and enters the mailbox tick rotation instead.  Mailbox use
// alone still opens the window.  A real-time launch paces itself (1ms
// granularity); the default is full-speed free-run, like the mac mailbox.
//
// Supported commands on the mailbox in slice 5: `device.catalog` (plus the
// `catalog.devices` / `catalog.list` aliases), `device.dump` (plus
// `catalog.dump` / `catalog.decode`), `media.insert` (the shared
// `MailboxOpsDispatcher` media family: `media.mount` / `media.open` /
// `media.insert` / `media.eject` / `media.status` / `media.list` and aliases),
// `control.reset` (plus `vm.reset`), `observe.memory` (plus `memory.read`),
// `observe.targets` (plus `observe.list`), `control.key` (plus `key.send` /
// `control.key_send`), `control.text_send` / `control.text_stop` /
// `control.text_status`, `observe.sound` (plus `sound.stats`),
// `observe.input` (plus `input.state`), and `control.quit` (a Windows
// addition; the mac control plane has no quit command and the process is
// killed externally there).  Underscore spellings (`media_insert`,
// `control_reset`, `observe_memory`, `device_catalog`, `device_dump`,
// `control_key`, `key_send`, `control_key_send`, `control_text_send`,
// `control_text_stop`, `control_text_status`, `observe_targets`,
// `observe_list`, `observe_sound`, `sound_stats`, `observe_input`,
// `input_state`) are accepted and normalized to the dotted form.  Anything
// else gets an `InvalidArgument` reply.
//
// Window input (slice 5): real key events join the same `WinKeyController`
// bridge as the mailbox (the `"physical"` owner domain); focus loss
// releases the physical holds; mouse motion is latched per frame into the
// OSD buffer the guest reads.
//
// The entry stays a console `main` (see the slice report for why): the
// headless SSH path needs stdio, and the windowed path opens its window
// from the console process.  No `.rc`, no `WinMain`.
//
// Neutral translation unit (through `win_core_bridge.hpp`): the window is
// opened through the opaque `win_os_api.hpp` backend.
//
// Slice 7 adds the gRPC control plane (`--grpc-port`): the same command
// surface as the spool, served through the shared `dispatch_command`.
// Every RPC runs at a frame boundary (the server threads only enqueue;
// the poll step drains). Without `--grpc-port` the behavior is exactly
// the slice 6 one: no socket, no extra thread, no log line changes.

#include "win_core_bridge.hpp"
#include "win_grpc_queue.hpp"
#include "win_grpc_server.hpp"
#include "win_mailbox.hpp"
#include "win_os_api.hpp"
#include "win_vm.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct WinOptions {
  bool headless = false;
  std::string mailbox_dir;
  bool realtime = false;  // --speed 1x; default is no-wait (full speed)
  std::string home;
  std::string config_path;
  // Slice 7: 0 means the gRPC plane is off (the exact slice 6 behavior).
  std::uint16_t grpc_port = 0;
  std::string grpc_bind = "127.0.0.1";
  std::string grpc_token;
};

int usage(const char* prog) {
  std::fprintf(stderr,
               "usage: %s [--headless --mailbox-dir <dir>] [--speed 1x|no-wait]\n"
               "       [--home <dir>] [--config <path>]\n"
               "       [--grpc-port <n> [--grpc-bind <addr>] [--grpc-token <t>]]\n"
               "  --headless requires --mailbox-dir and opens no window.\n"
               "  --grpc-bind defaults to 127.0.0.1; 0.0.0.0 is not accepted;\n"
               "  a non-loopback bind requires --grpc-token.\n",
               prog);
  return 2;
}

struct WinHost {
  std::unique_ptr<neo::win::WinVm> vm;
  std::unique_ptr<neo::win::FileSpool> spool;
  bool quit_requested = false;
  std::uint64_t commands_served = 0;
  std::uint64_t next_sequence = 1;
  // Slice 7: the in-memory gRPC queue (thread-free on its own) and the
  // separate gRPC command count reported on the exit line.
  neo::win::GrpcQueue grpc_queue;
  std::uint64_t grpc_commands = 0;
};

neo::win::MailEnvelope make_reply(const neo::win::MailEnvelope& request,
                                  const WinHost& host) {
  neo::win::MailEnvelope reply;
  reply.request_id = request.request_id;
  reply.command = request.command;
  reply.sequence = host.next_sequence;
  reply.frame_index =
      host.vm != nullptr ? host.vm->frame_count() : 0;
  reply.virtual_time_us = host.vm != nullptr ? host.vm->virtual_us() : 0;
  reply.generation = host.vm != nullptr ? host.vm->generation() : 1;
  reply.is_reply = true;
  return reply;
}

std::string normalize_command(const std::string& command) {
  // Already dotted: the Mac wire-format canonical (e.g. "control.text_send").
  // Return as-is so the blanket `_` -> `.` map below never mangles the
  // underscore that is part of the canonical second label (TEM-0420 4b:
  // "control.text_send" used to become "control.text.send" and miss dispatch).
  if (command.find('.') != std::string::npos) return command;
  // Multi-underscore spellings whose canonical dotted form keeps an
  // underscore (a blanket `_` -> `.` map would mangle them).
  if (command == "control_key_send") return "control.key_send";
  if (command == "control_text_send") return "control.text_send";
  if (command == "control_text_stop") return "control.text_stop";
  if (command == "control_text_status") return "control.text_status";
  std::string out = command;
  for (char& ch : out) {
    if (ch == '_') ch = '.';
  }
  return out;
}

// Slice 7: the single command surface. Both the file spool (`dispatch_one`)
// and the gRPC plane (`poll_grpc`) execute commands through this function,
// so the `WinVm::handle_*` handlers are never duplicated or branched.
// Returns the envelope status name (e.g. "ok") and the reply payload JSON.
// Must run on the emulation thread at a frame boundary.
std::pair<std::string, std::string> dispatch_command(
    WinHost& host, const std::string& command, const std::string& payload_json,
    const std::string& request_id) {
  const std::string dotted = normalize_command(command);
  const std::uint64_t frame_index =
      host.vm != nullptr ? host.vm->frame_count() : 0;
  const char* ok = neo::win::mail_status_name(neo::win::MailStatus::Ok);
  if (dotted == "device.catalog" ||
      dotted == "catalog.devices" ||
      dotted == "catalog.list") {
    return {ok, host.vm != nullptr ? host.vm->catalog_json() : "{}"};
  } else if (dotted == "device.dump" || dotted == "catalog.dump" ||
             dotted == "catalog.decode") {
    return {ok, host.vm != nullptr
                      ? host.vm->handle_device_dump(payload_json, request_id)
                      : "{}"};
  } else if (dotted == "control.reset" || dotted == "vm.reset") {
    return {ok, host.vm != nullptr
                      ? host.vm->handle_reset(payload_json, frame_index,
                                              request_id)
                      : "{}"};
  } else if (dotted == "observe.memory" || dotted == "memory.read") {
    return {ok, host.vm != nullptr
                      ? host.vm->handle_observe_memory(payload_json, request_id)
                      : "{}"};
  } else if (dotted == "observe.targets" || dotted == "observe.list") {
    return {ok,
            host.vm != nullptr ? host.vm->handle_observe_targets() : "{}"};
  } else if (dotted == "observe.sound" || dotted == "sound.stats") {
    return {ok,
            host.vm != nullptr ? host.vm->handle_observe_sound() : "{}"};
  } else if (dotted == "observe.input" || dotted == "input.state") {
    return {ok,
            host.vm != nullptr ? host.vm->handle_observe_input() : "{}"};
  } else if (dotted == "control.key" || dotted == "key.send" ||
             dotted == "control.key_send") {
    return {ok, host.vm != nullptr
                      ? host.vm->handle_key(dotted, payload_json, frame_index)
                      : "{}"};
  } else if (dotted == "control.text_send") {
    return {ok, host.vm != nullptr ? host.vm->handle_text_send(payload_json)
                                   : "{}"};
  } else if (dotted == "control.text_stop") {
    return {ok, host.vm != nullptr ? host.vm->handle_text_stop(payload_json)
                                   : "{}"};
  } else if (dotted == "control.text_status") {
    return {ok, host.vm != nullptr ? host.vm->handle_text_status(payload_json)
                                   : "{}"};
  } else if (neo::mailbox::MailboxOpsDispatcher::is_media_topic(dotted)) {
    return {ok, host.vm != nullptr
                      ? host.vm->handle_media(dotted, payload_json, frame_index)
                      : "{}"};
  } else if (dotted == "control.quit") {
    host.quit_requested = true;
    return {ok, "{\"status\":\"ok\",\"command\":\"control.quit\"}"};
  }
  const char* invalid = neo::win::mail_status_name(
      neo::win::MailStatus::InvalidArgument);
  return {invalid, "{\"status\":\"error\",\"command\":\"" +
                       neo::win::json_escape(command) + "\"}"};
}

void dispatch_one(WinHost& host, const neo::win::MailEnvelope& request) {
  neo::win::MailEnvelope reply = make_reply(request, host);
  ++host.next_sequence;
  const std::pair<std::string, std::string> result = dispatch_command(
      host, request.command, request.payload, request.request_id);
  reply.status = neo::win::mail_status_from_name(result.first);
  if (reply.status != neo::win::MailStatus::Ok) {
    reply.status_detail = "unknown command: " + request.command;
  }
  reply.payload = result.second;
  std::string error;
  if (host.spool != nullptr && !host.spool->send(reply, &error)) {
    std::fprintf(stderr, "win_main: outbox send failed: %s\n", error.c_str());
  }
  ++host.commands_served;
}

bool poll_mailbox(WinHost& host) {
  if (host.spool == nullptr) return true;
  std::vector<neo::win::MailEnvelope> messages;
  std::string error;
  if (!host.spool->poll(&messages, /*max_messages=*/32, &error)) {
    std::fprintf(stderr, "win_main: inbox poll failed: %s\n", error.c_str());
    return false;
  }
  for (const auto& message : messages) {
    if (message.is_reply) continue;
    dispatch_one(host, message);
    if (host.quit_requested) break;
  }
  return true;
}

// Slice 7: drains the in-memory gRPC queue through the same
// `dispatch_command` the spool uses, then hands each reply back to its
// waiting RPC. Without `--grpc-port` the queue is always empty and this
// is a silent no-op.
void poll_grpc(WinHost& host) {
  std::vector<std::shared_ptr<neo::win::GrpcPending>> batch;
  host.grpc_queue.drain(&batch);
  for (const auto& pending : batch) {
    if (pending == nullptr) continue;
    const std::pair<std::string, std::string> result = dispatch_command(
        host, pending->command, pending->payload_json, pending->request_id);
    pending->fulfill(result.first, result.second);
    ++host.grpc_commands;
  }
}

bool is_loopback_bind(const std::string& address) {
  return address == "127.0.0.1" || address == "::1" ||
         address == "localhost";
}

bool is_wildcard_bind(const std::string& address) {
  return address == "0.0.0.0" || address == "::";
}

void on_key_down(void* user, int code, bool extended, bool repeat) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host == nullptr || host->vm == nullptr) return;
  host->vm->physical_key_down(code, extended, repeat);
}

void on_key_up(void* user, int code, bool extended) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host == nullptr || host->vm == nullptr) return;
  host->vm->physical_key_up(code, extended);
}

void on_focus_lost(void* user) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host == nullptr || host->vm == nullptr) return;
  if (host->vm->osd() != nullptr) host->vm->osd()->key_lost_focus();
  const std::uint64_t released = host->vm->release_physical_keys();
  if (released > 0) {
    std::printf("win_main: focus lost, released %llu physical holds\n",
                static_cast<unsigned long long>(released));
    std::fflush(stdout);
  }
}

void on_mouse_move(void* user, int dx, int dy) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host == nullptr || host->vm == nullptr) return;
  host->vm->add_mouse_motion(dx, dy);
}

void on_mouse_buttons(void* user, unsigned buttons) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host == nullptr || host->vm == nullptr) return;
  host->vm->set_mouse_buttons(buttons);
}

void on_closed(void* user) {
  WinHost* host = static_cast<WinHost*>(user);
  if (host != nullptr) host->quit_requested = true;
}

int run_headless(WinHost& host, const WinOptions& options) {
  std::printf("win_main: headless mailbox at %s (speed=%s)\n",
              options.mailbox_dir.c_str(),
              options.realtime ? "1x" : "no-wait");
  std::fflush(stdout);
  while (!host.quit_requested) {
    if (!poll_mailbox(host)) return 1;
    poll_grpc(host);
    if (host.quit_requested) break;
    if (host.vm != nullptr && !host.vm->run_frame()) {
      std::fprintf(stderr, "win_main: the core frame failed\n");
      return 1;
    }
    // A real-time mailbox launch has no display link to pace it.
    if (options.realtime) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  return 0;
}

int run_windowed(WinHost& host, const WinOptions& options) {
  (void)options;
  std::uint32_t width = host.vm->window_width();
  std::uint32_t height = host.vm->window_height();
  if (width == 0 || height == 0) {
    width = host.vm->screen_width();
    height = host.vm->screen_height();
  }
  if (width == 0 || height == 0) {
    std::fprintf(stderr, "win_main: the core reports no window size\n");
    return 1;
  }
  neo::win::WinWindowCallbacks callbacks;
  callbacks.user = &host;
  callbacks.key_down = on_key_down;
  callbacks.key_up = on_key_up;
  callbacks.focus_lost = on_focus_lost;
  callbacks.mouse_move = on_mouse_move;
  callbacks.mouse_buttons = on_mouse_buttons;
  callbacks.closed = on_closed;
  neo::win::WinWindow* window =
      neo::win::window_open(static_cast<int>(width), static_cast<int>(height),
                            DEVICE_NAME, &callbacks);
  if (window == nullptr) {
    std::fprintf(stderr,
                 "win_main: the window could not be opened (no GUI session?)\n");
    return 1;
  }
  std::printf("win_main: window %ux%u\n", width, height);
  std::fflush(stdout);
  // Slice 2 pacing: one frame per ~1/60s tick.  Display sync arrives later.
  auto deadline = std::chrono::steady_clock::now();
  while (!host.quit_requested) {
    if (!neo::win::window_poll(window)) break;
    if (!poll_mailbox(host)) {
      neo::win::window_close(window);
      return 1;
    }
    poll_grpc(host);
    if (host.quit_requested) break;
    if (!host.vm->run_frame()) {
      std::fprintf(stderr, "win_main: the core frame failed\n");
      neo::win::window_close(window);
      return 1;
    }
    if (host.vm->screen_pixels() != nullptr &&
        host.vm->screen_width() == width &&
        host.vm->screen_height() == height) {
      neo::win::window_present(window, host.vm->screen_pixels(),
                               static_cast<int>(width),
                               static_cast<int>(height));
    }
    deadline += std::chrono::microseconds(16667);
    const auto now = std::chrono::steady_clock::now();
    if (deadline > now) {
      std::this_thread::sleep_until(deadline);
    } else {
      deadline = now;
    }
  }
  neo::win::window_close(window);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  WinOptions options;
  const char* prog = argc > 0 ? argv[0] : "neowin";
  for (int i = 1; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--headless") {
      options.headless = true;
      continue;
    }
    if (arg == "--mailbox-dir") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --mailbox-dir requires a path\n");
        return 2;
      }
      options.mailbox_dir = argv[i];
      continue;
    }
    if (arg == "--speed") {
      if (++i >= argc ||
          (std::string(argv[i]) != "1x" && std::string(argv[i]) != "no-wait")) {
        std::fprintf(stderr, "win_main: --speed requires 1x or no-wait\n");
        return 2;
      }
      options.realtime = std::string(argv[i]) == "1x";
      continue;
    }
    if (arg == "--drive-mode") {
      if (++i >= argc) {
        std::fprintf(stderr, "win_main: --drive-mode requires a mode\n");
        return 2;
      }
      if (std::string(argv[i]) != "free-run") {
        std::fprintf(stderr,
                     "win_main: --drive-mode %s is not supported in slice 5 "
                     "(free-run only)\n",
                     argv[i]);
        return 2;
      }
      continue;
    }
    if (arg == "--dialog-threshold") {
      std::fprintf(stderr,
                   "win_main: --dialog-threshold is not supported in slice 5\n");
      return 2;
    }
    if (arg == "--home") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --home requires a path\n");
        return 2;
      }
      options.home = argv[i];
      continue;
    }
    if (arg == "--config") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --config requires a path\n");
        return 2;
      }
      options.config_path = argv[i];
      continue;
    }
    if (arg == "--grpc-port") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --grpc-port requires a port\n");
        return 2;
      }
      char* end = nullptr;
      const long port = std::strtol(argv[i], &end, 10);
      if (end == nullptr || *end != '\0' || port < 1 || port > 65535) {
        std::fprintf(stderr,
                     "win_main: --grpc-port requires a port in [1, 65535]\n");
        return 2;
      }
      options.grpc_port = static_cast<std::uint16_t>(port);
      continue;
    }
    if (arg == "--grpc-bind") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --grpc-bind requires an address\n");
        return 2;
      }
      options.grpc_bind = argv[i];
      continue;
    }
    if (arg == "--grpc-token") {
      if (++i >= argc || argv[i][0] == '\0') {
        std::fprintf(stderr, "win_main: --grpc-token requires a token\n");
        return 2;
      }
      options.grpc_token = argv[i];
      continue;
    }
    std::fprintf(stderr, "win_main: unknown argument: %s\n", arg.c_str());
    return usage(prog);
  }
  if (options.headless && options.mailbox_dir.empty()) {
    std::fprintf(stderr, "win_main: --headless requires --mailbox-dir\n");
    return 2;
  }
  // A token or bind without a port leaves the plane off (the exact
  // slice 6 behavior); only the validation below runs when enabled.
  if (options.grpc_port != 0) {
    if (is_wildcard_bind(options.grpc_bind)) {
      std::fprintf(stderr,
                   "win_main: --grpc-bind %s is not accepted (wildcard binds "
                   "are disabled)\n",
                   options.grpc_bind.c_str());
      return 2;
    }
    if (!is_loopback_bind(options.grpc_bind) && options.grpc_token.empty()) {
      std::fprintf(stderr,
                   "win_main: --grpc-bind %s requires --grpc-token "
                   "(non-loopback binds need a token)\n",
                   options.grpc_bind.c_str());
      return 2;
    }
  }

  // Shared initialization path (headless and windowed alike).
  neo::win::WinVmOptions vm_options;
  vm_options.home = options.home;
  vm_options.config_path = options.config_path;
  std::string error;
  std::unique_ptr<neo::win::WinVm> vm =
      neo::win::WinVm::create(vm_options, &error);
  if (vm == nullptr) {
    std::fprintf(stderr, "win_main: the initialization path failed: %s\n",
                 error.c_str());
    return 1;
  }
  std::printf("win_main: machine=%s home=%s\n", CONFIG_NAME,
              options.home.empty() ? "." : options.home.c_str());
  std::printf("win_main: %s\n", vm->sound_status_line().c_str());
  std::fflush(stdout);

  WinHost host;
  host.vm = std::move(vm);
  if (!options.mailbox_dir.empty()) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path mailbox(options.mailbox_dir);
    fs::create_directories(mailbox / "inbox", ec);
    if (ec) {
      std::fprintf(stderr, "win_main: failed to create mailbox inbox: %s\n",
                   ec.message().c_str());
      return 1;
    }
    fs::create_directories(mailbox / "outbox", ec);
    if (ec) {
      std::fprintf(stderr, "win_main: failed to create mailbox outbox: %s\n",
                   ec.message().c_str());
      return 1;
    }
    // Created for layout parity with the mac mailbox; not gated in slice 2.
    fs::create_directories(mailbox / "alert", ec);
    if (ec) {
      std::fprintf(stderr, "win_main: failed to create mailbox alert: %s\n",
                   ec.message().c_str());
      return 1;
    }
    const fs::path inbox_spool = mailbox / "inbox" / "commands.jsonl";
    const fs::path outbox_spool = mailbox / "outbox" / "replies.jsonl";
    { std::ofstream(inbox_spool, std::ios::app).close(); }
    { std::ofstream(outbox_spool, std::ios::app).close(); }
    host.spool.reset(new neo::win::FileSpool(inbox_spool.string(),
                                             outbox_spool.string()));
  }

  std::unique_ptr<neo::win::GrpcServer> grpc_server;
  if (options.grpc_port != 0) {
    neo::win::GrpcServerOptions grpc_options;
    grpc_options.bind_address = options.grpc_bind;
    grpc_options.port = options.grpc_port;
    grpc_options.token = options.grpc_token;
    std::string grpc_error;
    grpc_server = neo::win::GrpcServer::create(grpc_options, &host.grpc_queue,
                                               &grpc_error);
    if (grpc_server == nullptr) {
      std::fprintf(stderr, "win_main: %s\n", grpc_error.c_str());
      return 1;
    }
    std::printf("win_main: grpc listening on %s:%u (auth=%s)\n",
                options.grpc_bind.c_str(), options.grpc_port,
                options.grpc_token.empty() ? "none" : "token");
    std::fflush(stdout);
  }

  int rc = 0;
  if (options.headless) {
    rc = run_headless(host, options);
  } else {
    rc = run_windowed(host, options);
  }
  if (grpc_server != nullptr) grpc_server->shutdown();
  if (options.grpc_port != 0) {
    std::printf("win_main: exit frames=%llu commands=%llu grpc_commands=%llu rc=%d\n",
                static_cast<unsigned long long>(host.vm->frame_count()),
                static_cast<unsigned long long>(host.commands_served),
                static_cast<unsigned long long>(host.grpc_commands), rc);
  } else {
    std::printf("win_main: exit frames=%llu commands=%llu rc=%d\n",
                static_cast<unsigned long long>(host.vm->frame_count()),
                static_cast<unsigned long long>(host.commands_served), rc);
  }
  std::fflush(stdout);
  host.vm.reset();
  return rc;
}
