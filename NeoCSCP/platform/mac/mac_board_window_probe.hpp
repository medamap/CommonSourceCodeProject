#pragma once

// Opt-in acceptance probe, following the existing presented-window probes.
// Runs only after the caller has opened a real AppKit window. The operator
// must authorize each launch; this hook never launches another application.
#include "mac_board_view.hpp"
#include "mac_main.hpp"
#include "mac_shell.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace neo::mac {
inline Status capture_board_window_probe(MacMainHost& host, const std::string& directory) {
  MacShell* shell = host.shell();
  if (!shell || !shell->board_view() || !host.events())
    return {Status::Unavailable, "board window probe requires an active board window"};
  auto wait_presented = [&](bool initial = false) {
    const auto before = shell->presented_frames();
    // Static boards intentionally omit redundant presents. Initial readiness
    // needs one visible frame; each pointer transition needs one NEW frame.
    const auto target = initial ? 1u : before + 1u;
    const auto start = std::chrono::steady_clock::now();
    (void)host.pump_events([&]() {
      return host.quit_requested() ||
          (host.window_visible() && shell->presented_frames() >= target) ||
          std::chrono::steady_clock::now() - start > std::chrono::seconds(8);
    });
    std::fprintf(stdout, "Board probe present: initial=%d before=%llu after=%llu target=%llu steps=%llu visible=%d\n",
                 initial, static_cast<unsigned long long>(before),
                 static_cast<unsigned long long>(shell->presented_frames()),
                 static_cast<unsigned long long>(target),
                 static_cast<unsigned long long>(shell->step_count()), host.window_visible());
    return host.window_visible() && shell->presented_frames() >= target;
  };
  if (!wait_presented(true))
    return {Status::Unavailable, "board window did not present"};
  auto* board = shell->board_view();
  auto objects = board->build_ws_object(nullptr);
  if (!objects || objects->children().empty())
    return {Status::Unavailable, "board has no hit controls"};
  const Rect button = objects->children().front()->bounds();
  MacPointerEvent pointer;
  pointer.pointer_id = 353;
  pointer.x = button.x + button.width / 2;
  pointer.y = button.y + button.height / 2;
  const std::filesystem::path output(directory);
  std::filesystem::create_directories(output);
  auto status = shell->capture_presented_window_png((output / "released.png").string());
  if (!status.ok()) return status;
  pointer.phase = MacPointerPhase::Down;
  pointer.buttons = 1;
  status = shell->handle_ui_pointer(pointer);
  if (!status.ok()) return status;
  if (!wait_presented()) {
    (void)host.events()->cancel();
    return {Status::Unavailable, "held board button did not present"};
  }
  status = shell->capture_presented_window_png((output / "pressed.png").string());
  pointer.phase = MacPointerPhase::Up;
  pointer.buttons = 0;
  const auto released = shell->handle_ui_pointer(pointer);
  if (!status.ok()) return status;
  if (!released.ok()) return released;
  if (!wait_presented())
    return {Status::Unavailable, "released board button did not present"};
  status = shell->capture_presented_window_png((output / "restored.png").string());
  if (!status.ok()) return status;
  const Rect viewport = board->transform().viewport;
  std::ofstream metadata(output / "window.json");
  metadata << "{\"machine\":\"" << board->variant()
           << "\",\"window_visible\":true,\"presented_frames\":" << shell->presented_frames()
           << ",\"input_path\":\"MacShell::handle_ui_pointer -> MacEventRouter\""
           << ",\"capture_path\":\"capture_presented_window_png\""
           << ",\"board_viewport\":[" << viewport.x << ',' << viewport.y << ','
           << viewport.width << ',' << viewport.height << ']'
           << ",\"button_rect\":[" << button.x << ',' << button.y << ','
           << button.width << ',' << button.height << "]}\n";
  if (!metadata) return {Status::Unavailable, "cannot write board window metadata"};
  return {};
}
} // namespace neo::mac
