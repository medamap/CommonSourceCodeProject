// Smoke test: screen confirmation scenario for SHARP X1turbo
// (TEM-0107).
//
// Boots the machine through the control plane (the TEM-0104 flow),
// captures a 0.25-scale screenshot, and compares it pixel by pixel
// with the committed reference image of the settled IPL screen
// (tools/neocscp/smoke_boot/reference/x1turbo_ipl_scale025.png).
// Comparison method: both PNGs are decoded with the product's own
// decoder; a pixel counts as different when any channel differs by
// more than 16; the capture passes when at most 0.5% of pixels
// differ. A comparator self-check (reference against its own
// inverse must differ almost everywhere) guards against a
// comparison that would pass anything. Evidence goes to argv[1];
// the reference path can be overridden with argv[2].
#include "mac_cp_base.hpp"
#include "mac_cp_control.hpp"
#include "mac_cp_device_catalog.hpp"
#include "mac_cp_observe.hpp"
#include "mac_shell.hpp"
#include "mac_step.hpp"
#include "mac_vm_x1.hpp"
#include "gui/board_view.hpp"
#include <dirent.h>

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

  std::cout << "=== Smoke screen: SHARP X1turbo ===\n";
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

  // 3. Screen confirmation: capture at 0.25 scale and compare
  // pixel by pixel with the reference image.
  const std::string reference_path =
      (argc > 2) ? argv[2]
                 : join_path(join_path(join_path(rom_home, ".."), ".."),
                             "tools/neocscp/smoke_boot/reference/x1turbo_ipl_scale025.png");
  check(send("screen-cmp", "observe.screenshot", "scale=0.25 stem=screen_cmp"),
        "capture_sent");
  check(step_frames(3), "capture_frames");
  collect_replies();
  const auto cap = replies.find("screen-cmp");
  check(cap != replies.end() && cap->second.status_code == neo::Status::Ok &&
            contains(cap->second.payload, "\"width\":160") &&
            contains(cap->second.payload, "\"height\":100") &&
            contains(cap->second.payload, "\"scale\":\"0.25\""),
        "capture_metadata_025");

  // Locate the captured PNG artifact in the evidence directory.
  std::string captured_path;
  {
    DIR* dir = ::opendir(evidence_dir.c_str());
    if (dir != nullptr) {
      while (auto* ent = ::readdir(dir)) {
        const std::string name = ent->d_name;
        if (name.find("screen-cmp") != std::string::npos &&
            name.size() > 4 && name.substr(name.size() - 4) == ".png") {
          captured_path = join_path(evidence_dir, name);
        }
      }
      ::closedir(dir);
    }
  }
  check(!captured_path.empty(), "capture_artifact_found", captured_path);

  auto compare_images = [](const neo::gui::DecodedAsset& a,
                           const neo::gui::DecodedAsset& b,
                           long* diff_pixels, int* max_delta) {
    *diff_pixels = -1;
    *max_delta = 0;
    if (a.width != b.width || a.height != b.height || a.rgba.size() != b.rgba.size()) {
      return false;
    }
    long diff = 0;
    for (std::size_t i = 0; i + 3 < a.rgba.size(); i += 4) {
      int worst = 0;
      for (int c = 0; c < 4; ++c) {
        const int d = std::abs(static_cast<int>(a.rgba[i + c]) -
                               static_cast<int>(b.rgba[i + c]));
        if (d > worst) worst = d;
      }
      if (worst > *max_delta) *max_delta = worst;
      if (worst > 16) ++diff;
    }
    *diff_pixels = diff;
    return true;
  };

  long diff_pixels = -1;
  int max_delta = 0;
  bool compared = false;
  long total_pixels = 0;
  if (!captured_path.empty()) {
    const auto cap_img = neo::gui::decode_png_file(captured_path);
    const auto ref_img = neo::gui::decode_png_file(reference_path);
    check(cap_img.status.ok() && cap_img.value.has_value(), "capture_decodable");
    check(ref_img.status.ok() && ref_img.value.has_value(), "reference_decodable",
          reference_path);
    if (cap_img.value.has_value() && ref_img.value.has_value()) {
      total_pixels = static_cast<long>(ref_img.value->width) *
                     static_cast<long>(ref_img.value->height);
      compared = compare_images(*cap_img.value, *ref_img.value, &diff_pixels, &max_delta);
      // Comparator self-check: the reference against its own inverse
      // must differ almost everywhere, or the comparison is vacuous.
      neo::gui::DecodedAsset inv = *ref_img.value;
      for (auto& byte : inv.rgba) byte = static_cast<std::uint8_t>(255 - byte);
      long inv_diff = -1;
      int inv_max = 0;
      const bool inv_ok = compare_images(*ref_img.value, inv, &inv_diff, &inv_max);
      check(inv_ok && total_pixels > 0 && inv_diff > total_pixels * 9 / 10,
            "comparator_discriminates", "inverse_diff=" + std::to_string(inv_diff));
    }
  }
  check(compared, "dimensions_match_reference");
  check(compared && total_pixels > 0 && diff_pixels <= total_pixels / 200,
        "screen_matches_reference",
        "diff_pixels=" + std::to_string(diff_pixels) + "/" +
            std::to_string(total_pixels) +
            " max_delta=" + std::to_string(max_delta));
  {
    std::ofstream cmp(join_path(evidence_dir, "screen-compare.json"));
    cmp << "{\n  \"reference\": \"" << reference_path << "\",\n  \"captured\": \""
        << captured_path << "\",\n  \"total_pixels\": " << total_pixels
        << ",\n  \"diff_pixels\": " << diff_pixels
        << ",\n  \"max_channel_delta\": " << max_delta
        << ",\n  \"tolerance\": \"channel delta > 16 counts as different; "
           "pass when diff_pixels <= total/200\"\n}\n";
  }

  const std::uint64_t frames = shell->frame_count();
  check(frames >= 30, "frames_advanced", "frames=" + std::to_string(frames));

  // 4. Evidence summary.
  {
    std::ofstream out(join_path(evidence_dir, "smoke-screen-result.json"));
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
  std::cout << "SMOKE SCREEN RESULT: " << (g_fail == 0 ? "PASS" : "FAIL") << "\n";
  return g_fail == 0 ? 0 : 1;
}
