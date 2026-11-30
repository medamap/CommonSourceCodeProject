// Smoke test: key input scenario for SHARP X1turbo (TEM-0105).
//
// Boots the machine through the control plane (the TEM-0104 flow),
// then sends key commands as an external client and verifies the
// reaction through the control plane itself:
//   * each named key resolves to its legacy VK code in the reply
//     and reports key_pressed on key-down,
//   * key-up releases it,
//   * an unknown key name is rejected (negative control),
//   * a held key is observed by the next control.reset, whose reply
//     counts it among the released keys, and the machine boots back
//     to the same settled IPL screen afterwards.
// Evidence (spool JSONL files, screenshot artifacts and the
// smoke-input-result.json summary) goes to argv[1].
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

  std::cout << "=== Smoke input: SHARP X1turbo ===\n";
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

  // IPL ROM readable through the control plane. This read runs
  // before the boot reset below: a hard reset advances the VM
  // device catalog generation, which would make the shell's
  // init-time semantic catalog look stale to later semantic reads.
  check(send("boot-ipl", "observe.memory",
             "device=z80_0 target=ipl.page0 offset=0 length=64 stem=boot_ipl64"),
        "ipl_read_sent");
  check(step_frames(3), "ipl_frames_stepped");
  collect_replies();
  const auto ipl_it = replies.find("boot-ipl");
  check(ipl_it != replies.end() && ipl_it->second.status_code == neo::Status::Ok &&
            contains(ipl_it->second.payload, "\"byte_count\":64"),
        "ipl_memory_readable");
  // The bytes the CPU booted from must be the IPL ROM on disk.
  {
    std::string disk_sha;
    const std::string ipl_path =
        join_path(join_path(rom_home, "CommonSourceCodeProject"), "IPLROM.X1T");
    std::FILE* fp = std::fopen(ipl_path.c_str(), "rb");
    if (fp != nullptr) {
      std::uint8_t buf[64];
      const std::size_t rd = std::fread(buf, 1, sizeof(buf), fp);
      std::fclose(fp);
      if (rd == sizeof(buf)) {
        disk_sha = neo::mac::sha256_hex(neo::Bytes{buf, sizeof(buf)});
      }
    }
    const std::string live_sha =
        (ipl_it != replies.end()) ? extract_json_string(ipl_it->second.payload, "sha256")
                                  : "";
    check(!disk_sha.empty() && live_sha == disk_sha, "ipl_matches_disk_rom",
          "live=" + live_sha.substr(0, 12) + " disk=" + disk_sha.substr(0, 12));
  }


  // 1. Boot command from outside.
  check(send("boot-reset", "control.reset", ""), "boot_command_sent");
  check(step_frames(5), "boot_frames_stepped");
  collect_replies();
  const auto reset_it = replies.find("boot-reset");
  check(reset_it != replies.end() && reset_it->second.status_code == neo::Status::Ok,
        "boot_command_accepted");
  // A reset advances the memory generation; the IPL read below is
  // stamped with it on the raw path.
  if (reset_it != replies.end()) {
    const auto pos = reset_it->second.payload.find("\"memory_generation\":");
    if (pos != std::string::npos) {
      generation = std::strtoull(reset_it->second.payload.c_str() + pos + 20, nullptr, 10);
    }
  }

  // 2. Poll the screen through the control plane until it settles.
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

  // 3. Key input through the control plane.
  const std::string settled_hash = hash_sequence.empty() ? "" : hash_sequence.back();
  struct KeyCase {
    const char* name;
    int legacy_vk;
  };
  const KeyCase key_cases[] = {{"A", 0x41}, {"Return", 0x0D}, {"Space", 0x20}, {"F1", 0x70}};
  for (const KeyCase& kc : key_cases) {
    const std::string base = std::string("key-") + kc.name;
    check(send(base + "-down", "control.key",
               std::string("action=down key=") + kc.name),
          "key_down_sent", kc.name);
    check(step_frames(6), "key_down_frames", kc.name);
    collect_replies();
    const auto dit = replies.find(base + "-down");
    check(dit != replies.end() && dit->second.status_code == neo::Status::Ok &&
              contains(dit->second.payload, "\"key_pressed\":true") &&
              contains(dit->second.payload,
                       "\"legacy_vk\":" + std::to_string(kc.legacy_vk)),
          "key_down_pressed", kc.name);
    check(send(base + "-up", "control.key", std::string("action=up key=") + kc.name),
          "key_up_sent", kc.name);
    check(step_frames(3), "key_up_frames", kc.name);
    collect_replies();
    const auto uit = replies.find(base + "-up");
    check(uit != replies.end() && uit->second.status_code == neo::Status::Ok,
          "key_up_released", kc.name);
  }

  // Negative control: an unknown key name must be rejected, or the
  // acceptance checks above would prove nothing.
  check(send("key-bogus-down", "control.key", "action=down key=NoSuchKey105"),
        "bogus_key_sent");
  check(step_frames(3), "bogus_key_frames");
  collect_replies();
  const auto bit = replies.find("key-bogus-down");
  check(bit != replies.end() && bit->second.status_code != neo::Status::Ok,
        "bogus_key_rejected");

  // A held key is part of the machine state: the next reset must
  // report releasing it, and the machine must boot back to the same
  // settled screen as before the input.
  check(send("hold-down", "control.key", "action=down key=A"), "hold_down_sent");
  check(step_frames(3), "hold_down_frames");
  check(send("hold-reset", "control.reset", ""), "hold_reset_sent");
  check(step_frames(5), "hold_reset_frames");
  collect_replies();
  const auto hrit = replies.find("hold-reset");
  long released = -1;
  if (hrit != replies.end()) {
    const auto pos = hrit->second.payload.find("\"released_keys\":");
    if (pos != std::string::npos) {
      released = std::strtol(hrit->second.payload.c_str() + pos + 16, nullptr, 10);
    }
  }
  check(hrit != replies.end() && hrit->second.status_code == neo::Status::Ok &&
            released >= 1,
        "reset_released_held_key", "released_keys=" + std::to_string(released));
  bool rebooted = false;
  for (int block = 0; block < 60 && !rebooted; ++block) {
    const std::string id = "reshot-" + std::to_string(block);
    if (!send(id, "observe.screenshot", "scale=1.0 stem=reboot_" + std::to_string(block))) {
      break;
    }
    if (!step_frames(15)) break;
    collect_replies();
    const auto it = replies.find(id);
    if (it == replies.end() || it->second.status_code != neo::Status::Ok) continue;
    if (extract_json_string(it->second.payload, "sha256") == settled_hash) {
      rebooted = true;
    }
  }
  check(rebooted, "screen_settled_after_key_input");

  const std::uint64_t frames = shell->frame_count();
  check(frames >= 30, "frames_advanced", "frames=" + std::to_string(frames));

  // 4. Evidence summary.
  {
    std::ofstream out(join_path(evidence_dir, "smoke-input-result.json"));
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
  std::cout << "SMOKE INPUT RESULT: " << (g_fail == 0 ? "PASS" : "FAIL") << "\n";
  return g_fail == 0 ? 0 : 1;
}
