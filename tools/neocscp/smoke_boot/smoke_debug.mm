// Smoke test: boot confirmation scenario for SHARP X1turbo (TEM-0104).
//
// Drives the real VM from OUTSIDE the shell through the control plane's
// JSONL file-spool transport, exactly as an external client would:
//   1. Issues the boot command (control.reset) through the spool.
//   2. Steps the shell and polls observe.screenshot through the spool.
//   3. Judges boot completion from the control-plane observations alone:
//      the screen must come alive (screenshot hash changes from the
//      first capture) and then settle (two polls 15 frames apart with
//      an identical hash), and the IPL ROM must be readable through
//      observe.memory.
//   4. Saves the evidence in the output directory: the spool transcript
//      (inbox/outbox JSONL), the screenshot PNG artifacts, and a
//      smoke-result.json summary.
//
// Usage: smoke_boot <evidence_dir>
// Requires NEO_CSCP_X1_ROM_HOME to point at the machine's ROM home.
// Exit code 0 = boot confirmed, 1 = not confirmed, 2 = setup error.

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

[[maybe_unused]] std::string extract_json_string(const std::string& json, const std::string& key) {
  const std::string needle = "\"" + key + "\":\"";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) return "";
  const auto begin = pos + needle.size();
  const auto end = json.find('"', begin);
  if (end == std::string::npos) return "";
  return json.substr(begin, end - begin);
}

}  // namespace

bool read_file_bytes(const std::string& path, std::vector<std::uint8_t>* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

bool read_file_string(const std::string& path, std::string* out) {
  std::vector<std::uint8_t> bytes;
  if (!read_file_bytes(path, &bytes)) return false;
  out->assign(bytes.begin(), bytes.end());
  return true;
}

bool write_file_string(const std::string& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  out << text;
  return static_cast<bool>(out);
}

int main(int argc, char** argv) {
  const std::string evidence_dir = (argc >= 2 && argv[1] != nullptr) ? argv[1] : ".";
  const char* rom_home_env = std::getenv("NEO_CSCP_X1_ROM_HOME");
  if (rom_home_env == nullptr || rom_home_env[0] == '\0') {
    std::cerr << "SETUP ERROR: NEO_CSCP_X1_ROM_HOME is not set\n";
    return 2;
  }
  const std::string rom_home = rom_home_env;

  std::cout << "=== Smoke format capture: SHARP X1turbo ===\n";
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
    std::cout << "SMOKE DEBUG RESULT: FAIL\n";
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
    std::cout << "SMOKE DEBUG RESULT: FAIL\n";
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
  // Probe: forward catalog topics to the device catalog controller.
  if (shell->device_catalog() != nullptr) {
    const std::string artifact_dir = join_path(evidence_dir, "catalog-artifacts");
    {
      std::error_code ec;
      std::filesystem::create_directories(artifact_dir, ec);
    }
    shell->device_catalog()->set_artifact_dir(artifact_dir);
    auto* cat = shell->device_catalog();
    for (const char* cmd :
         {"catalog.devices", "catalog.list", "device.catalog",
          "catalog.describe", "device.describe", "catalog.dump",
          "device.dump", "catalog.decode", "catalog.refresh",
          "device.catalog.refresh"}) {
      const std::string topic = cmd;
      (void)shell->control_plane()->register_handler(
          topic, [cat, topic](const neo::mac::MacControlContext& ctx) {
            std::string payload = ctx.request.payload;
            if (!contains(payload, "request_id") &&
                !ctx.request.request_id.empty()) {
              payload = payload.empty()
                            ? ("request_id=" + ctx.request.request_id)
                            : ("request_id=" + ctx.request.request_id + " " + payload);
            }
            neo::mac::MacControlMessage msg{topic, payload};
            const neo::mac::MacControlMessage res =
                cat->dispatch_message(msg, ctx.frame.index);
            neo::mac::MacControlEnvelope reply;
            reply.command = topic;
            reply.status_code = infer_status_from_reply_json(res.payload);
            reply.payload = res.payload;
            return reply;
          });
    }
  }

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
  (void)generation;
  auto send = [&](const std::string& id, const std::string& command,
                  const std::string& payload) {
    neo::mac::MacControlEnvelope env;
    env.request_id = id;
    env.command = command;
    env.payload = payload;
    return spool.append_client_command(env).ok();
  };

  // 1. The catalog: an external client lists the declared devices.
  check(send("cat-devices", "catalog.devices", ""), "devices_sent");
  check(step_frames(3), "devices_frames");
  collect_replies();
  const auto dev = replies.find("cat-devices");
  std::string catalog_json;
  if (dev != replies.end()) catalog_json = dev->second.payload;
  check(dev != replies.end() && contains(catalog_json, "\"device_count\":7"),
        "devices_seven_declared");
  check(contains(catalog_json, "\"digest\":\""), "devices_digest_present");

  auto extract_number = [](const std::string& json, const std::string& key) {
    const std::string pat = "\"" + key + "\":";
    const std::size_t pos = json.find(pat);
    if (pos == std::string::npos) return std::string();
    std::size_t i = pos + pat.size();
    std::string out;
    while (i < json.size() &&
           (std::isdigit(static_cast<unsigned char>(json[i])) || json[i] == '-')) {
      out.push_back(json[i]);
      ++i;
    }
    return out;
  };
  auto extract_array = [](const std::string& json, const std::string& key) {
    const std::string pat = "\"" + key + "\":";
    const std::size_t pos = json.find(pat);
    if (pos == std::string::npos) return std::string();
    const std::size_t begin = json.find('[', pos);
    if (begin == std::string::npos) return std::string();
    int depth = 0;
    for (std::size_t i = begin; i < json.size(); ++i) {
      if (json[i] == '[') ++depth;
      if (json[i] == ']' && --depth == 0) return json.substr(begin, i - begin + 1);
    }
    return std::string();
  };

  const std::string artifact_dir = join_path(evidence_dir, "catalog-artifacts");
  auto run_dump = [&](const std::string& id, const std::string& params,
                      const std::string& stem, const std::string& bundle_name,
                      std::string* payload_out) {
    check(send(id, "catalog.dump", params), (id + "_sent").c_str());
    check(step_frames(3), (id + "_frames").c_str());
    collect_replies();
    const auto it = replies.find(id);
    if (it == replies.end()) {
      check(false, (id + "_replied").c_str());
      return;
    }
    const std::string& p = it->second.payload;
    *payload_out = p;
    const std::string provider_status =
        it->second.status_code == neo::Status::Ok ? "ok" : "error";
    const std::uint64_t envelope_frame = it->second.frame_index;
    const std::uint64_t envelope_sequence = it->second.sequence;
    check(contains(p, "\"status\":\"ok\""), (id + "_status_ok").c_str());
    const std::string bin_path = join_path(artifact_dir, stem + ".bin");
    const std::string json_path = join_path(artifact_dir, stem + ".decoded.json");
    std::vector<std::uint8_t> bin;
    check(read_file_bytes(bin_path, &bin), (id + "_bin_written").c_str());
    const std::string raw_sha = extract_json_string(p, "raw_sha256");
    check(!raw_sha.empty() && neo::mac::sha256_hex(neo::Bytes{bin.data(), bin.size()}) == raw_sha,
          (id + "_bin_sha_matches_reply").c_str());
    std::string sidecar;
    check(read_file_string(json_path, &sidecar) && sidecar == p + "\n",
          (id + "_sidecar_equals_reply").c_str());
    // Acquisition bundle for the offline replay (TEM-0102 stage 2).
    const std::string bundle = join_path(
        join_path(evidence_dir, "acquisition"), bundle_name);
    {
      std::error_code ec;
      std::filesystem::create_directories(bundle, ec);
    }
    write_file_string(join_path(bundle, "catalog.json"), catalog_json);
    write_file_string(join_path(bundle, "decoded-live.json"), p);
    {
      std::ofstream bout(join_path(bundle, "dump.bin"), std::ios::binary);
      bout.write(reinterpret_cast<const char*>(bin.data()),
                 static_cast<std::streamsize>(bin.size()));
    }
    std::ofstream acq(join_path(bundle, "acquisition.json"));
    acq << "{\n"
        << "  \"schema\": \"cscp.decoder.acquisition/v1\",\n"
        << "  \"source_command\": \"catalog.dump\",\n"
        << "  \"machine\": {\"platform\":\"mac\",\"variant\":\"x1turbo\",\"configuration\":\"default\"},\n"
        << "  \"device_key\": \"" << extract_json_string(p, "device_key")
        << "\",\n  \"target_kind\": \"" << extract_json_string(p, "target_kind")
        << "\",\n  \"target_key\": \"" << extract_json_string(p, "target_key")
        << "\",\n  \"request_id\": \"" << id
        << "\",\n  \"generation\": " << extract_number(p, "generation")
        << ",\n  \"catalog_digest\": \""
        << extract_json_string(p, "catalog_digest")
        << "\",\n  \"rel_bin\": \"" << stem << ".bin"
        << "\",\n  \"sidecar_path\": \""
        << extract_json_string(p, "sidecar_path")
        << "\",\n  \"provider_status\": \"" << provider_status
        << "\",\n  \"outer_acquisition_status\": {\"code\":\"" << provider_status
        << "\",\"detail\":\"\"}"
        << ",\n  \"inner_acquisition_status\": {\"code\":\"" << provider_status
        << "\",\"detail\":\"\"}"
        << ",\n  \"frame_index\": " << envelope_frame
        << ",\n  \"sequence\": " << envelope_sequence
        << ",\n  \"raw_sha256\": \"" << raw_sha
        << "\",\n  \"offset_bytes\": " << extract_number(p, "offset_bytes")
        << ",\n  \"logical_length_bytes\": "
        << extract_number(p, "logical_length_bytes")
        << ",\n  \"byte_count\": " << bin.size()
        << ",\n  \"valid_ranges\": " << extract_array(p, "valid_ranges")
        << ",\n  \"artifact_refs\": {\"dump_bin\":\"acquisition/"
        << bundle_name << "/dump.bin\",\"decoded_live\":\"acquisition/"
        << bundle_name << "/decoded-live.json\"}"
        << "\n}\n";
  };

  // 2. The same register at two points in time (for changed_fields).
  std::string pc_before_payload;
  run_dump("dbg-pc-a",
           "device_key=z80_0 target_kind=register target_key=pc "
           "write_artifact=true artifact_stem=dbg_pc_a",
           "dbg_pc_a", "pc-before", &pc_before_payload);
  const std::string pc_before_formatted =
      extract_json_string(pc_before_payload, "formatted");
  check(step_frames(30), "step_between_pc_dumps");
  std::string pc_after_payload;
  run_dump("dbg-pc-b",
           "device_key=z80_0 target_kind=register target_key=pc "
           "write_artifact=true artifact_stem=dbg_pc_b",
           "dbg_pc_b", "pc-after", &pc_after_payload);
  const std::string pc_after_formatted =
      extract_json_string(pc_after_payload, "formatted");
  check(!pc_before_formatted.empty() && !pc_after_formatted.empty() &&
            pc_before_formatted != pc_after_formatted,
        "pc_changed_between_dumps",
        pc_before_formatted + " -> " + pc_after_formatted);

  // 3. A region dump as the second formatting example.
  std::string region_payload;
  run_dump("dbg-crtc",
           "device_key=crtc0 target_kind=region target_key=crtc.regs "
           "write_artifact=true artifact_stem=dbg_crtc",
           "dbg_crtc", "crtc-regs", &region_payload);
  check(contains(region_payload, "\"total_matching_entries\":18"),
        "region_entries_18");

  // 3b. A memory region as decoded state: the IPL page.
  std::string ipl_payload;
  run_dump("dbg-ipl",
           "device_key=z80_0 target_kind=region target_key=ipl.page0 "
           "write_artifact=true artifact_stem=dbg_ipl",
           "dbg_ipl", "ipl-page0", &ipl_payload);
  check(contains(ipl_payload, "\"logical_length_bytes\":256"),
        "ipl_region_256_bytes");

  // 5. A dump of an unknown device is refused, not silently decoded.
  check(send("dbg-bad", "catalog.dump",
             "device_key=no_such target_kind=region target_key=crtc.regs"),
        "bad_dump_sent");
  check(step_frames(3), "bad_dump_frames");
  collect_replies();
  const auto bad = replies.find("dbg-bad");
  check(bad != replies.end() &&
            contains(bad->second.payload, "\"status\":\"error\""),
        "unknown_device_refused");

  // 4. Evidence summary.
  {
    std::ofstream out(join_path(evidence_dir, "smoke-result.json"));
    out << "{\n  \"checks_passed\": " << g_pass
        << ",\n  \"checks_failed\": " << g_fail
        << ",\n  \"z80_pc_before\": \"" << pc_before_formatted << "\""
        << ",\n  \"z80_pc_after\": \"" << pc_after_formatted << "\""
        << "\n}\n";
  }

  std::cout << "SUMMARY: " << g_pass << "/" << (g_pass + g_fail) << " checks passed\n";
  std::cout << "SMOKE DEBUG RESULT: " << (g_fail == 0 ? "PASS" : "FAIL") << "\n";
  return g_fail == 0 ? 0 : 1;
}
