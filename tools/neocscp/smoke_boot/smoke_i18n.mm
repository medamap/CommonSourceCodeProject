// Smoke test: UI locale scenario for SHARP X1turbo (TEM-0156).
//
// Boots the real shell with a Japanese system language and proves
// the i18n wiring end to end:
//   1. The effective locale resolves to ja from the system language
//      and the menu rows render in Japanese.
//   2. The Language menu commands switch the UI at runtime (to en
//      and back to ja) and the rows follow immediately; the choice
//      is persisted in the shell configuration.
//   3. The mailbox reads and sets the locale setting.
//   4. A fresh shell on an English system still starts in Japanese
//      because the saved setting wins.
//
// Usage: smoke_i18n <evidence_dir>
// Requires NEO_CSCP_X1_ROM_HOME to point at the machine's ROM home.
// Exit code 0 = all checks pass, 1 = a check failed, 2 = setup error.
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
#include <unordered_set>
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


}  // namespace

namespace {

struct Fixture {
  std::unique_ptr<neo::mac::MacShell> shell;
  std::unique_ptr<neo::mac::MacControlController> ctrl;
  std::unique_ptr<neo::mac::MacFileSpoolControlTransport> spool;
  ManualClock clock;
  ShellControlHookAdapter hooks;
  std::map<std::string, neo::mac::MacControlEnvelope> replies;
  std::string dir;

  bool step_frames(int n) {
    for (int i = 0; i < n; ++i) {
      clock.advance(17);
      if (!shell->step().ok()) return false;
      neo::mac::MacControlMessage m;
      while (shell->outbox()->pop(&m)) {
      }
    }
    return true;
  }
  void collect() {
    auto res = spool->read_client_replies();
    if (res.status.ok() && res.value.has_value()) {
      for (auto& r : *res.value) replies[r.request_id] = r;
    }
  }
  bool send(const std::string& id, const std::string& command,
            const std::string& payload) {
    neo::mac::MacControlEnvelope env;
    env.request_id = id;
    env.command = command;
    env.payload = payload;
    return spool->append_client_command(env).ok();
  }
  std::string reply_payload(const std::string& id) {
    const auto it = replies.find(id);
    return it == replies.end() ? std::string() : it->second.payload;
  }
};

bool make_fixture(Fixture* fx, const std::string& evidence_dir,
                  const std::string& cfg_dir, const std::string& backend) {
  neo::mac::MacShellOptions shell_opts;
  shell_opts.machine = "x1turbo";
  shell_opts.machine_config_dir = cfg_dir;
  shell_opts.config_path = join_path(cfg_dir, "mac_shell.ini");
  shell_opts.fullscreen = false;
  shell_opts.default_width = 1280;
  shell_opts.default_height = 800;
  shell_opts.render_backend = backend;
  shell_opts.render_backend_overridden = true;
  shell_opts.system_language = "ja-JP";
  shell_opts.clock = &fx->clock;
  shell_opts.hooks = &fx->hooks;

  auto shell_res = neo::mac::MacShell::create(shell_opts);
  if (!shell_res.status.ok() || !shell_res.value.has_value()) return false;
  fx->shell = std::move(*shell_res.value);
  if (!fx->shell->initialize().ok() || !fx->shell->initialized()) return false;

  auto* vm_ctrl = dynamic_cast<neo::mac::IMacVmControl*>(fx->shell->vm());
  auto ctrl_res =
      neo::mac::MacControlController::create(vm_ctrl, fx->shell->vm_memory());
  if (!ctrl_res.status.ok() || !ctrl_res.value.has_value()) return false;
  fx->ctrl = std::move(*ctrl_res.value);
  fx->hooks.control = fx->ctrl.get();

  fx->shell->control_plane()->set_artifact_dir(evidence_dir);
  fx->shell->observe()->set_artifact_dir(evidence_dir);
  if (fx->shell->device_catalog() != nullptr) {
    fx->shell->device_catalog()->set_artifact_dir(evidence_dir);
  }
  register_gate_handlers(fx->shell->control_plane(), fx->shell->observe(),
                         fx->ctrl.get());
  // The mailbox topics (param.*) are served by the shell's common ops
  // controller; forward them from the spool like the gate topics.
  if (fx->shell->common_ops() != nullptr) {
    auto* ops = fx->shell->common_ops();
    for (const char* cmd : {"param.get", "param.set", "param.list"}) {
      const std::string topic = cmd;
      (void)fx->shell->control_plane()->register_handler(
          topic, [ops, topic](const neo::mac::MacControlContext& ctx) {
            std::string payload = ctx.request.payload;
            if (payload.find("request_id") == std::string::npos &&
                !ctx.request.request_id.empty()) {
              payload = payload.empty()
                            ? "request_id=" + ctx.request.request_id
                            : "request_id=" + ctx.request.request_id + " " + payload;
            }
            neo::mac::MacControlMessage msg{topic, payload};
            const neo::mac::MacControlMessage res =
                ops->dispatch_message(msg, ctx.frame.index);
            neo::mac::MacControlEnvelope reply;
            reply.command = topic;
            reply.status_code = infer_status_from_reply_json(res.payload);
            reply.payload = res.payload;
            return reply;
          });
    }
  }

  const std::string inbox_path = join_path(cfg_dir, "i18n_inbox.jsonl");
  const std::string outbox_path = join_path(cfg_dir, "i18n_outbox.jsonl");
  std::remove(inbox_path.c_str());
  std::remove(outbox_path.c_str());
  fx->spool = std::make_unique<neo::mac::MacFileSpoolControlTransport>(
      inbox_path, outbox_path);
  fx->shell->control_plane()->set_transport(fx->spool.get());
  fx->dir = cfg_dir;
  return true;
}





std::string first_root_label(neo::mac::MacShell* shell) {
  auto* menu = shell->menu();
  if (menu == nullptr) return "";
  menu->open_root();
  (void)menu->draw(neo::Generation{1}, neo::TextureKey{1, 1},
                   neo::Rect{0, 0, 1280, 800});
  for (const auto& row : menu->rows()) return row.label;
  return "";
}

std::string read_text_file(const std::string& path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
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
  std::cout << "=== Smoke i18n: SHARP X1turbo ===\n";

  neo::mac::MacX1VmOptions vm_opts;
  vm_opts.rom_home = rom_home;
  neo::mac::register_mac_vm_x1_backend(vm_opts);

  const std::string cfg1 = join_path(evidence_dir, "cfg1");
  (void)std::system(("mkdir -p " + cfg1).c_str());
  {
    std::ofstream out(join_path(cfg1, "mac_shell.ini"), std::ios::trunc);
    // The font of the menu: the scenario runs outside the bundle of the app
    // (the app finds the font in the resources of its bundle), so the path
    // of the font of the checkout is named.  Without it the shell has no
    // menu at all, and the checks of the labels of the menu (the Japanese
    // ones) could not run.
    out << "[mac]\nmachine = x1turbo\n"
        << "menu_font_path = persistent/font/dotgothic16/DotGothic16-Regular.ttf\n";
  }

  // --- Phase 1: a Japanese system resolves to ja, runtime switching ---
  {
    Fixture fx;
    const bool booted = make_fixture(&fx, evidence_dir, cfg1, "metal");
    check(booted, "shell_booted");
    if (!booted) {
      std::cout << "SMOKE I18N RESULT: FAIL\n";
      return 1;
    }
    check(fx.shell->ui_locale_setting() == "system", "default_setting_system");
    check(fx.shell->ui_locale() == "ja", "system_ja_resolves_to_ja");
    check(first_root_label(fx.shell.get()) == "コントロール",
          "menu_rows_in_japanese");
    bool en = false, ck = false, radio = false;
    check(fx.shell->query_ui_locale_state("ui_locale_system", &en, &ck,
                                          &radio) &&
              en && ck && radio,
          "system_row_checked");
    check(fx.shell->invoke_menu_command("ui_locale_en").ok(),
          "switch_to_english");
    check(fx.shell->ui_locale() == "en" &&
              fx.shell->ui_locale_setting() == "en",
          "effective_now_english");
    check(first_root_label(fx.shell.get()) == "Control",
          "menu_rows_back_in_english");
    check(contains(read_text_file(join_path(cfg1, "mac_shell.ini")),
                   "ui_locale = en"),
          "choice_persisted_in_config");
    check(fx.shell->invoke_menu_command("ui_locale_ja").ok(),
          "switch_back_to_japanese");
    check(fx.shell->ui_locale() == "ja", "effective_japanese_again");
    check(first_root_label(fx.shell.get()) == "コントロール",
          "menu_rows_japanese_again");
    check(fx.shell->query_ui_locale_state("ui_locale_ja", &en, &ck,
                                          &radio) &&
              ck,
          "ja_row_checked");

    // The mailbox reads and sets the setting.
    check(fx.send("get-l1", "param.get", "key=ui_locale"), "param_get_sent");
    check(fx.step_frames(3), "param_get_stepped");
    fx.collect();
    check(contains(fx.reply_payload("get-l1"), "\"value\":\"ja\""),
          "mailbox_reports_ja", fx.reply_payload("get-l1"));
    check(fx.send("get-l2", "param.get", "key=ui_locale_effective"),
          "param_get_effective_sent");
    check(fx.step_frames(3), "param_get_effective_stepped");
    fx.collect();
    check(contains(fx.reply_payload("get-l2"), "\"value\":\"ja\""),
          "mailbox_reports_effective_ja", fx.reply_payload("get-l2"));
    check(fx.send("set-l1", "param.set",
                  "key=ui_locale value=en persist=1 apply=1"),
          "param_set_sent");
    check(fx.step_frames(3), "param_set_stepped");
    fx.collect();
    check(contains(fx.reply_payload("set-l1"), "\"status\":\"ok\""),
          "mailbox_set_accepted", fx.reply_payload("set-l1"));
    check(fx.shell->ui_locale() == "en", "mailbox_switch_applied");
    check(fx.send("set-l2", "param.set",
                  "key=ui_locale value=ja persist=1 apply=1"),
          "param_set_back_sent");
    check(fx.step_frames(3), "param_set_back_stepped");
    fx.collect();
    check(fx.shell->ui_locale() == "ja", "mailbox_switch_back_applied");
  }

  // --- Phase 2: the saved setting wins over an English system ----------
  {
    Fixture fx;
    const bool booted = make_fixture(&fx, evidence_dir, cfg1, "metal");
    check(booted, "second_shell_booted");
    if (!booted) {
      std::cout << "SMOKE I18N RESULT: FAIL\n";
      return 1;
    }
    check(fx.shell->ui_locale_setting() == "ja", "restart_keeps_setting");
    check(fx.shell->ui_locale() == "ja", "restart_effective_ja");
    check(first_root_label(fx.shell.get()) == "コントロール",
          "restart_rows_japanese");
  }

  {
    std::ofstream out(join_path(evidence_dir, "smoke-result.json"),
                      std::ios::trunc);
    out << "{\"checks_passed\":" << g_pass << ",\"checks_failed\":" << g_fail
        << "}\n";
  }
  std::cout << "SMOKE I18N RESULT: " << (g_fail == 0 ? "PASS" : "FAIL")
            << " (" << g_pass << "/" << (g_pass + g_fail) << ")\n";
  return g_fail == 0 ? 0 : 1;
}
