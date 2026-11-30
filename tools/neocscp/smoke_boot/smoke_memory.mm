// Smoke test: memory state scenario for SHARP X1turbo (TEM-0106).
//
// Boots the machine by stepping (the memory reads below must run
// before any reset: a hard reset advances the VM device catalog
// generation and semantic reads would be rejected as stale), then
// reads VM memory through the control plane and compares it with
// expectations:
//   * the IPL zero page matches the disk IPL ROM byte for byte,
//   * the linear memory bus view of the same bytes agrees,
//   * RAM at 0x8000 and graphics VRAM plane 0 hold the known
//     all-zero pattern the IPL leaves behind,
//   * a repeat read shows the idle state is stable,
//   * out-of-range reads are rejected.
// It then issues the boot reset and confirms the screen settles, as
// in TEM-0104. Evidence goes to argv[1].
#include "mac_cp_base.hpp"
#include "mac_cp_control.hpp"
#include "mac_cp_device_catalog.hpp"
#include "mac_cp_observe.hpp"
#include "mac_shell.hpp"
#include "mac_step.hpp"
#include "mac_vm_x1.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& label, const std::string& detail = "") {
  if (cond) {
    ++g_pass;
    std::cout << "PASS " << label << "\n";
  } else {
    ++g_fail;
    std::cout << "FAIL " << label;
    if (!detail.empty()) std::cout << " (" << detail << ")";
    std::cout << "\n";
  }
}

class ManualClock final : public neo::mac::IMacClock {
 public:
  std::uint64_t now_ms() const override { return now_; }
  void advance(std::uint64_t delta) { now_ += delta; }

 private:
  std::uint64_t now_ = 0;
};

// Carries the MacControlController alongside the shell's own step hooks
// (the TEM-0097 §2.3 boundary: the control controller is attached by the
// host, not wired into MacShell itself).
class ShellControlHookAdapter final : public neo::mac::IMacStepHooks {
 public:
  neo::mac::MacControlController* control = nullptr;

  void on_frame_begin(const neo::mac::MacStepFrame& frame,
                      neo::mac::MacMessageQueue* inbox) override {
    if (control != nullptr) control->on_frame_begin(frame, inbox);
    if (inbox != nullptr) {
      neo::mac::MacControlMessage msg;
      while (inbox->pop(&msg)) {
      }
    }
  }

  void on_frame_end(const neo::mac::MacStepFrame& frame,
                    neo::mac::MacMessageQueue* outbox) override {
    if (control != nullptr) control->on_frame_end(frame, outbox);
  }
};

bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

std::string join_path(const std::string& dir, const std::string& leaf) {
  if (dir.empty()) return leaf;
  std::string out = dir;
  if (out.back() != '/') out.push_back('/');
  out += leaf;
  return out;
}

neo::Status::Code infer_status_from_reply_json(const std::string& json) {
  if (contains(json, "\"status\":\"ok\"")) return neo::Status::Ok;
  if (contains(json, "StaleGeneration") || contains(json, "stale_generation")) {
    return neo::Status::StaleGeneration;
  }
  if (contains(json, "Unsupported")) return neo::Status::Unsupported;
  return neo::Status::InvalidArgument;
}

// Forwarding handlers so the external spool client can invoke observe.*
// and control.* through the unified control-plane contract (same wiring
// as the TEM-0035 integration fixture).
void register_gate_handlers(neo::mac::MacControlPlane* cp,
                            neo::mac::MacObserveController* obs,
                            neo::mac::MacControlController* ctrl) {
  if (cp == nullptr) return;
  auto inject_request_id = [](const neo::mac::MacControlContext& ctx,
                              const std::string& payload) {
    std::string out = payload;
    if (!contains(out, "request_id") && !ctx.request.request_id.empty()) {
      if (!out.empty() && out.front() != '{') {
        out = "request_id=" + ctx.request.request_id + " " + out;
      } else if (out.empty()) {
        out = "request_id=" + ctx.request.request_id;
      }
    }
    return out;
  };
  if (obs != nullptr) {
    for (const char* cmd : {"observe.memory", "observe.screenshot", "observe.targets"}) {
      const std::string topic = cmd;
      (void)cp->register_handler(
          topic, [obs, topic, inject_request_id](const neo::mac::MacControlContext& ctx) {
            neo::mac::MacControlMessage msg{topic,
                                            inject_request_id(ctx, ctx.request.payload)};
            const neo::mac::MacControlMessage res =
                obs->dispatch_message(msg, ctx.frame.index);
            neo::mac::MacControlEnvelope reply;
            reply.command = topic;
            reply.status_code = infer_status_from_reply_json(res.payload);
            reply.payload = res.payload;
            return reply;
          });
    }
  }
  if (ctrl != nullptr) {
    for (const char* cmd : {"control.key", "control.reset"}) {
      const std::string topic = cmd;
      (void)cp->register_handler(
          topic, [ctrl, topic, inject_request_id](const neo::mac::MacControlContext& ctx) {
            neo::mac::MacControlMessage msg{topic,
                                            inject_request_id(ctx, ctx.request.payload)};
            const neo::mac::MacControlMessage res =
                ctrl->dispatch_message(msg, ctx.frame.index, /*defer_tap_release=*/true);
            neo::mac::MacControlEnvelope reply;
            reply.command = topic;
            reply.status_code = infer_status_from_reply_json(res.payload);
            reply.payload = res.payload;
            return reply;
          });
    }
  }
}

std::string extract_json_string(const std::string& json, const std::string& key) {
  const std::string needle = "\"" + key + "\":\"";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) return "";
  const auto begin = pos + needle.size();
  const auto end = json.find('"', begin);
  if (end == std::string::npos) return "";
  return json.substr(begin, end - begin);
}

}  // namespace

int main(int argc, char** argv) {
  const std::string evidence_dir = (argc >= 2 && argv[1] != nullptr) ? argv[1] : ".";
  const char* rom_home_env = std::getenv("NEO_CSCP_X1_ROM_HOME");
  if (rom_home_env == nullptr || rom_home_env[0] == '\0') {
    std::cerr << "SETUP ERROR: NEO_CSCP_X1_ROM_HOME is not set\n";
    return 2;
  }
  const std::string rom_home = rom_home_env;

  std::cout << "=== Smoke memory: SHARP X1turbo ===\n";
  std::cout << "INFO evidence_dir=" << evidence_dir << " rom_home=" << rom_home << "\n";

  neo::mac::MacX1VmOptions vm_opts;
  vm_opts.rom_home = rom_home;
  neo::mac::register_mac_vm_x1_backend(vm_opts);

  ManualClock clock;
  ShellControlHookAdapter user_hooks;

  neo::mac::MacShellOptions shell_opts;
  shell_opts.machine = "x1turbo";
  shell_opts.machine_config_dir = evidence_dir;
  shell_opts.fullscreen = false;
  shell_opts.default_width = 640;
  shell_opts.default_height = 400;
  shell_opts.clock = &clock;
  shell_opts.hooks = &user_hooks;

  auto shell_res = neo::mac::MacShell::create(shell_opts);
  check(shell_res.status.ok() && shell_res.value.has_value(), "shell_created");
  if (!shell_res.value.has_value()) {
    std::cout << "SMOKE BOOT RESULT: FAIL\n";
    return 1;
  }
  auto shell = std::move(*shell_res.value);
  const neo::Status init_st = shell->initialize();
  check(init_st.ok() && shell->initialized(), "shell_initialized", init_st.detail);
  check(shell->control_plane() != nullptr && shell->observe() != nullptr,
        "control_plane_and_observe_wired");

  auto* vm_ctrl = dynamic_cast<neo::mac::IMacVmControl*>(shell->vm());
  auto ctrl_res = neo::mac::MacControlController::create(vm_ctrl, shell->vm_memory());
  check(ctrl_res.status.ok() && ctrl_res.value.has_value(), "control_controller_created");
  if (!ctrl_res.value.has_value()) {
    std::cout << "SMOKE BOOT RESULT: FAIL\n";
    return 1;
  }
  auto ctrl = std::move(*ctrl_res.value);
  user_hooks.control = ctrl.get();

  shell->control_plane()->set_artifact_dir(evidence_dir);
  shell->observe()->set_artifact_dir(evidence_dir);
  if (shell->device_catalog() != nullptr) {
    shell->device_catalog()->set_artifact_dir(evidence_dir);
  }
  register_gate_handlers(shell->control_plane(), shell->observe(), ctrl.get());

  const std::string inbox_path = join_path(evidence_dir, "smoke_inbox.jsonl");
  const std::string outbox_path = join_path(evidence_dir, "smoke_outbox.jsonl");
  std::remove(inbox_path.c_str());
  std::remove(outbox_path.c_str());
  neo::mac::MacFileSpoolControlTransport spool(inbox_path, outbox_path);
  shell->control_plane()->set_transport(&spool);

  auto step_frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      clock.advance(17);
      if (!shell->step().ok()) return false;
      neo::mac::MacControlMessage m;
      while (shell->outbox()->pop(&m)) {
      }
    }
    return true;
  };

  std::map<std::string, neo::mac::MacControlEnvelope> replies;
  auto collect_replies = [&]() {
    auto res = spool.read_client_replies();
    if (res.status.ok() && res.value.has_value()) {
      for (auto& r : *res.value) replies[r.request_id] = r;
    }
  };
  std::uint64_t generation = 0;
  auto send = [&](const std::string& id, const std::string& command,
                  const std::string& payload) {
    neo::mac::MacControlEnvelope env;
    env.request_id = id;
    env.command = command;
    env.payload = payload;
    return spool.append_client_command(env).ok();
  };

  // Settle on the boot screen by stepping alone (no reset yet).
  std::vector<std::string> hash_sequence;
  bool screen_alive = false;
  bool screen_stable = false;
  int polls = 0;
  for (int block = 0; block < 60 && !screen_stable; ++block) {
    const std::string id = "shot-" + std::to_string(block);
    if (!send(id, "observe.screenshot", "scale=1.0 stem=boot_" + std::to_string(block))) {
      break;
    }
    if (!step_frames(15)) break;
    collect_replies();
    const auto it = replies.find(id);
    if (it == replies.end() || it->second.status_code != neo::Status::Ok) continue;
    const std::string hash = extract_json_string(it->second.payload, "sha256");
    if (hash.empty()) continue;
    ++polls;
    if (!hash_sequence.empty() && hash != hash_sequence.back()) screen_alive = true;
    if (!hash_sequence.empty() && hash == hash_sequence.back() && screen_alive) {
      screen_stable = true;
    }
    hash_sequence.push_back(hash);
  }
  check(polls >= 3, "screenshot_polls_answered", "polls=" + std::to_string(polls));
  check(screen_alive, "screen_came_alive");
  check(screen_stable, "boot_screen_settled");

  // Memory reads through the control plane (semantic path). All of
  // them run before the boot reset at the end: a hard reset advances
  // the VM device catalog generation, which would make these reads
  // fail as stale against the shell's init-time catalog.
  auto mem_read = [&](const char* id, const std::string& payload) -> const neo::mac::MacControlEnvelope* {
    if (!send(id, "observe.memory", payload)) return nullptr;
    if (!step_frames(3)) return nullptr;
    collect_replies();
    const auto it = replies.find(id);
    return (it == replies.end()) ? nullptr : &it->second;
  };
  auto zero_sha = [](std::size_t n) {
    const std::vector<std::uint8_t> zeros(n, 0);
    return neo::mac::sha256_hex(neo::Bytes{zeros.data(), zeros.size()});
  };

  // (1) The IPL zero page, all 256 bytes, equals the disk ROM.
  std::string disk_ipl256_sha;
  {
    const std::string ipl_path =
        join_path(join_path(rom_home, "CommonSourceCodeProject"), "IPLROM.X1T");
    std::FILE* fp = std::fopen(ipl_path.c_str(), "rb");
    if (fp != nullptr) {
      std::uint8_t buf[256];
      const std::size_t rd = std::fread(buf, 1, sizeof(buf), fp);
      std::fclose(fp);
      if (rd == sizeof(buf)) {
        disk_ipl256_sha = neo::mac::sha256_hex(neo::Bytes{buf, sizeof(buf)});
      }
    }
  }
  const auto* ipl256 = mem_read("mem-ipl256",
      "device=z80_0 target=ipl.page0 offset=0 length=256 stem=mem_ipl256");
  check(ipl256 != nullptr && ipl256->status_code == neo::Status::Ok &&
            contains(ipl256->payload, "\"byte_count\":256"),
        "ipl_page_readable");
  const std::string live_ipl256_sha =
      (ipl256 != nullptr) ? extract_json_string(ipl256->payload, "sha256") : "";
  check(!disk_ipl256_sha.empty() && live_ipl256_sha == disk_ipl256_sha,
        "ipl_page_matches_disk_rom",
        "live=" + live_ipl256_sha.substr(0, 12) + " disk=" + disk_ipl256_sha.substr(0, 12));

  // (2) The linear bus view of the same addresses agrees.
  const auto* bus0 = mem_read("mem-bus0",
      "device=z80_0 target=memory.bus offset=0 length=256 stem=mem_bus0");
  check(bus0 != nullptr && bus0->status_code == neo::Status::Ok &&
            extract_json_string(bus0->payload, "sha256") == live_ipl256_sha,
        "memory_bus_agrees_with_ipl_page");

  // (3) Known patterns the IPL leaves behind: cleared RAM and VRAM.
  const auto* ram = mem_read("mem-ram8000",
      "device=z80_0 target=memory.bus offset=32768 length=256 stem=mem_ram8000");
  check(ram != nullptr && ram->status_code == neo::Status::Ok &&
            extract_json_string(ram->payload, "sha256") == zero_sha(256),
        "ram_8000_is_cleared");
  const auto* vram = mem_read("mem-vram0",
      "device=vram0 target=vram.planes offset=0 length=16384 stem=mem_vram0");
  check(vram != nullptr && vram->status_code == neo::Status::Ok &&
            contains(vram->payload, "\"byte_count\":16384") &&
            extract_json_string(vram->payload, "sha256") == zero_sha(16384),
        "vram_plane0_is_cleared");

  // (4) The idle state is stable: the same read 30 frames later
  // returns the same bytes.
  check(step_frames(30), "stability_frames_stepped");
  const auto* ram2 = mem_read("mem-ram8000-b",
      "device=z80_0 target=memory.bus offset=32768 length=256 stem=mem_ram8000_b");
  check(ram2 != nullptr && ram2->status_code == neo::Status::Ok &&
            extract_json_string(ram2->payload, "sha256") == zero_sha(256),
        "ram_8000_stable_while_idle");

  // (5) Range discipline: reads past the region end are rejected.
  const auto* too_long = mem_read("mem-ipl512",
      "device=z80_0 target=ipl.page0 offset=0 length=512 stem=mem_ipl512");
  check(too_long != nullptr && too_long->status_code != neo::Status::Ok,
        "oversized_read_rejected");
  const auto* past_end = mem_read("mem-iploff",
      "device=z80_0 target=ipl.page0 offset=256 length=16 stem=mem_iploff");
  check(past_end != nullptr && past_end->status_code != neo::Status::Ok,
        "past_end_read_rejected");

  // Finally, the boot command: reset and settle again.
  check(send("boot-reset", "control.reset", ""), "boot_command_sent");
  check(step_frames(5), "boot_frames_stepped");
  collect_replies();
  const auto reset_it = replies.find("boot-reset");
  check(reset_it != replies.end() && reset_it->second.status_code == neo::Status::Ok,
        "boot_command_accepted");
  if (reset_it != replies.end()) {
    const auto pos = reset_it->second.payload.find("\"memory_generation\":");
    if (pos != std::string::npos) {
      generation = std::strtoull(reset_it->second.payload.c_str() + pos + 20, nullptr, 10);
    }
  }
  bool resettled = false;
  const std::string settled_hash = hash_sequence.empty() ? "" : hash_sequence.back();
  for (int block = 0; block < 60 && !resettled; ++block) {
    const std::string id = "reshot-" + std::to_string(block);
    if (!send(id, "observe.screenshot", "scale=1.0 stem=reboot_" + std::to_string(block))) {
      break;
    }
    if (!step_frames(15)) break;
    collect_replies();
    const auto it = replies.find(id);
    if (it == replies.end() || it->second.status_code != neo::Status::Ok) continue;
    if (extract_json_string(it->second.payload, "sha256") == settled_hash) {
      resettled = true;
    }
  }
  check(resettled, "screen_settled_after_reset");

  const std::uint64_t frames = shell->frame_count();
  check(frames >= 30, "frames_advanced", "frames=" + std::to_string(frames));

  // 4. Evidence summary.
  {
    std::ofstream out(join_path(evidence_dir, "smoke-memory-result.json"));
    out << "{\n  \"machine\": \"x1turbo\",\n  \"frames_stepped\": " << frames
        << ",\n  \"screenshot_polls\": " << polls << ",\n  \"screenshot_sha256\": [";
    for (std::size_t i = 0; i < hash_sequence.size(); ++i) {
      if (i != 0) out << ", ";
      out << "\"" << hash_sequence[i] << "\"";
    }
    out << "],\n  \"memory_generation_after_reset\": " << generation
        << ",\n  \"screen_came_alive\": " << (screen_alive ? "true" : "false")
        << ",\n  \"boot_screen_settled\": " << (screen_stable ? "true" : "false")
        << ",\n  \"checks_passed\": " << g_pass << ",\n  \"checks_failed\": " << g_fail
        << "\n}\n";
  }

  std::cout << "SUMMARY: " << g_pass << "/" << (g_pass + g_fail) << " checks passed\n";
  std::cout << "SMOKE MEMORY RESULT: " << (g_fail == 0 ? "PASS" : "FAIL") << "\n";
  return g_fail == 0 ? 0 : 1;
}
