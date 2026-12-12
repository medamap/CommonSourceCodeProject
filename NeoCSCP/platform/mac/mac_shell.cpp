#include "mac_shell.hpp"

#include "mac_menu_actions_data.hpp"
#include "mac_menu_data_per_machine.hpp"

#include "mac_cp_observe.hpp"
#include "mac_config_rotation.hpp"
#include "mac_home.hpp"
#include "mac_home_assets.hpp"
#include "mac_assets_appkit.hpp"
#include "mac_screenshot.hpp"
#include "mac_state_grid.hpp"
#include "mac_process_priority.hpp"
#include "mac_locale_appkit.hpp"
#include "mac_strings.hpp"
#include "mac_switch.hpp"
#include "present_chain.hpp"
#include "software_surface.hpp"
#include "cg_present.hpp"
#include "metal_present.hpp"
#include "mac_toast.hpp"
#include "mac_ui_scale.hpp"
#include "mac_volume_ini.hpp"
#include "mac_volume_menu.hpp"
#include "osd_screen.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <deque>
#include <functional>
#include <sstream>
#include <sys/stat.h>

namespace neo::mac {
namespace {

// Values from the generated ID_FILTER_NONE radio group.
const char* host_effect(int type) {
  switch (type) {
    case 1: return "blur";
    case 2: return "rgb";
    case 3: return "green";
    default: return "normal";
  }
}

Status invalid(const std::string& detail) { return Status{Status::InvalidArgument, detail}; }

// The VM of the shell seen by the step boundary.
//
// The adapter drives the VM of the shell by one frame and reports the timing
// of the machine when the VM implements IMacFrameTiming.
class MacStepVmAdapter final : public IMacStepVm {
 public:
  explicit MacStepVmAdapter(IMacVm* vm) : vm_(vm) {}

  Status run_frame() override {
    if (vm_ == nullptr) return {Status::InvalidArgument, "the step has no VM"};
    return vm_->step();
  }

  std::uint32_t frame_interval() const override {
    if (vm_ == nullptr) return 0;
    const auto* timing = dynamic_cast<const IMacFrameTiming*>(vm_);
    return timing != nullptr ? timing->frame_interval() : 0;
  }

  std::uint32_t frame_rate() const override {
    if (vm_ == nullptr) return 0;
    const auto* timing = dynamic_cast<const IMacFrameTiming*>(vm_);
    return timing != nullptr ? timing->frame_rate() : 0;
  }

 private:
  IMacVm* vm_ = nullptr;
};

// The screen layer of the shell seen by the step boundary.
//
// The presenter of the step boundary shows the frame of the VM through the
// screen layer of the shell.
class MacStepPresenterAdapter final : public IMacStepPresenter {
 public:
  explicit MacStepPresenterAdapter(MacScreen* screen) : screen_(screen) {}

  Status present_frame() override {
    if (screen_ == nullptr) return {Status::InvalidArgument, "the step has no presenter"};
    return screen_->draw_screen();
  }

  Status present_frame_if_needed(bool* presented_out) override {
    if (screen_ == nullptr) return {Status::InvalidArgument, "the step has no presenter"};
    return screen_->draw_screen_if_dirty(presented_out);
  }

  std::uint64_t presented_frames() const override {
    return screen_ != nullptr ? screen_->presented_frames() : 0;
  }

 private:
  MacScreen* screen_ = nullptr;
};

} // namespace

// The dump of the menu of the machine (the verification seam of TEM-0248).
//
// The environment variable NEO_CSCP_MENU_DUMP asks the app to print the
// items of the menu of the running machine, so that the menu of a machine
// can be read without a screen: the label and the command of every item of
// the tree, the top levels first.
void dump_menu_of_machine(const std::string& machine, const MacMenuController* menu) {
  const char* env = std::getenv("NEO_CSCP_MENU_DUMP");
  if (env == nullptr || env[0] == '\0') return;
  if (menu == nullptr) {
    std::fprintf(stderr, "menu dump: machine=%s: the menu is not available\n",
                 machine.c_str());
    return;
  }
  std::fprintf(stderr, "menu dump: machine=%s\n", machine.c_str());
  for (const auto& item : menu->items()) {
    std::fprintf(stderr, "menu item: %s\t%s\n", item.first.c_str(), item.second.c_str());
  }
  std::fflush(stderr);
}

// Step-boundary hook bridge combining MacControlPlane (TEM-0095),
// MacCommonOpsController (TEM-0127 platform-independent mailbox common ops),
// MacMediaControlController (TEM-0126 fallback), MacControlController
// (TEM-0097), MacDeviceCatalogController (TEM-0098), MacObserveController
// (TEM-0096), and any caller-supplied IMacStepHooks without invalidating
// MacStepper::Deps::hooks.
class MacShell::StepHooksBridge final : public IMacStepHooks {
 public:
  MacShell* shell = nullptr;
  MacControlPlane* control_plane = nullptr;
  MacCommonOpsController* common_ops = nullptr;
  MacMediaControlController* media_control = nullptr;
  MacControlController* control = nullptr;
  MacDeviceCatalogController* device_catalog = nullptr;
    MacRawCatalogController* raw_catalog = nullptr;
  MacObserveController* observe = nullptr;
  MacVBlankController* vblank = nullptr;
  IMacStepHooks* user_hooks = nullptr;
  std::deque<MacControlMessage> pending_pointer_replies;

  static bool is_pointer_topic(const std::string& topic) {
    return topic == "control.pointer" || topic == "ui.pointer";
  }

  void handle_pointer_messages(const MacStepFrame& frame, MacMessageQueue* inbox) {
    if (inbox == nullptr || shell == nullptr) return;
    std::vector<MacControlMessage> passthrough;
    MacControlMessage msg;
    while (inbox->pop(&msg)) {
      if (!is_pointer_topic(msg.topic)) {
        passthrough.push_back(std::move(msg));
        continue;
      }
      std::string action = "tap";
      std::string request_id;
      std::int32_t x = 0;
      std::int32_t y = 0;
      std::uint64_t timestamp_ms = 0;
      std::uint64_t pointer_id = 1;
      std::istringstream iss(msg.payload);
      std::string token;
      while (iss >> token) {
        const std::size_t eq = token.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = token.substr(0, eq);
        const std::string val = token.substr(eq + 1);
        if (key == "action" || key == "phase") action = val;
        else if (key == "request_id" || key == "id") request_id = val;
        else if (key == "x") x = static_cast<std::int32_t>(std::strtol(val.c_str(), nullptr, 10));
        else if (key == "y") y = static_cast<std::int32_t>(std::strtol(val.c_str(), nullptr, 10));
        else if (key == "timestamp_ms" || key == "t") {
          timestamp_ms = static_cast<std::uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
        } else if (key == "pointer_id") {
          pointer_id = static_cast<std::uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
        }
      }
      if (pointer_id == 0) pointer_id = 1;

      Status st;
      if (!shell->ui_pointer_handler_) {
        st = Status{Status::Unavailable, "ui pointer handler is not bound"};
      } else if (action == "tap") {
        MacPointerEvent down;
        down.pointer_id = pointer_id;
        down.x = x;
        down.y = y;
        down.phase = MacPointerPhase::Down;
        down.buttons = 1u;
        down.timestamp_ms = timestamp_ms;
        st = shell->ui_pointer_handler_(down);
        if (st.ok()) {
          MacPointerEvent up = down;
          up.phase = MacPointerPhase::Up;
          up.buttons = 0u;
          st = shell->ui_pointer_handler_(up);
        }
      } else {
        MacPointerEvent ev;
        ev.pointer_id = pointer_id;
        ev.x = x;
        ev.y = y;
        ev.timestamp_ms = timestamp_ms;
        if (action == "down") {
          ev.phase = MacPointerPhase::Down;
          ev.buttons = 1u;
        } else if (action == "up") {
          ev.phase = MacPointerPhase::Up;
          ev.buttons = 0u;
        } else if (action == "cancel") {
          ev.phase = MacPointerPhase::Cancel;
          ev.buttons = 0u;
        } else {
          ev.phase = MacPointerPhase::Move;
          ev.buttons = 0u;
        }
        st = shell->ui_pointer_handler_(ev);
      }

      const MacMenuController* menu = shell->menu();
      const bool vis = menu != nullptr && menu->visible();
      const std::string crumb = menu != nullptr ? menu->breadcrumb() : std::string();
      const std::string sel = menu != nullptr ? menu->selected_id() : std::string();
      const std::size_t depth = menu != nullptr ? menu->open_path().size() : 0u;

      std::ostringstream os;
      os << "{\"command\":\"control.pointer\""
         << ",\"request_id\":\"" << request_id << "\""
         << ",\"status\":\"" << (st.ok() ? "ok" : "error") << "\""
         << ",\"action\":\"" << action << "\""
         << ",\"x\":" << x
         << ",\"y\":" << y
         << ",\"timestamp_ms\":" << timestamp_ms
         << ",\"frame_index\":" << frame.index
         << ",\"menu_visible\":" << (vis ? "true" : "false")
         << ",\"breadcrumb\":\"" << crumb << "\""
         << ",\"selected_id\":\"" << sel << "\""
         << ",\"depth\":" << depth << "}";
      MacControlMessage reply;
      reply.topic = "control.pointer.reply";
      reply.payload = os.str();
      pending_pointer_replies.push_back(std::move(reply));
    }
    for (auto& keep : passthrough) {
      inbox->push(std::move(keep));
    }
  }

  void on_frame_begin(const MacStepFrame& frame, MacMessageQueue* inbox) override {
    handle_pointer_messages(frame, inbox);
    if (control_plane != nullptr) control_plane->on_frame_begin(frame, inbox);
    if (common_ops != nullptr) common_ops->on_frame_begin(frame, inbox);
    if (media_control != nullptr) media_control->on_frame_begin(frame, inbox);
    if (control != nullptr) control->on_frame_begin(frame, inbox);
    if (device_catalog != nullptr) device_catalog->on_frame_begin(frame, inbox);
    if (raw_catalog != nullptr) raw_catalog->on_frame_begin(frame, inbox);
    if (observe != nullptr) observe->on_frame_begin(frame, inbox);
    if (vblank != nullptr) vblank->on_frame_begin(frame, inbox);
    if (user_hooks != nullptr) user_hooks->on_frame_begin(frame, inbox);
  }

  void on_frame_end(const MacStepFrame& frame, MacMessageQueue* outbox) override {
    if (outbox != nullptr) {
      while (!pending_pointer_replies.empty()) {
        outbox->push(std::move(pending_pointer_replies.front()));
        pending_pointer_replies.pop_front();
      }
    }
    if (control_plane != nullptr) control_plane->on_frame_end(frame, outbox);
    if (common_ops != nullptr) common_ops->on_frame_end(frame, outbox);
    if (media_control != nullptr) media_control->on_frame_end(frame, outbox);
    if (control != nullptr) control->on_frame_end(frame, outbox);
    if (device_catalog != nullptr) device_catalog->on_frame_end(frame, outbox);
    if (raw_catalog != nullptr) raw_catalog->on_frame_end(frame, outbox);
    if (observe != nullptr) observe->on_frame_end(frame, outbox);
    if (vblank != nullptr) vblank->on_frame_end(frame, outbox);
    if (user_hooks != nullptr) user_hooks->on_frame_end(frame, outbox);
  }
};

// Built-in default MacMenuActionTarget wired to the shell's own VM/state/layout
// subsystems so both GUI menu clicks and mailbox `menu.invoke` commands (such as
// ID_RESET, ID_SAVE_STATE*, ID_LOAD_STATE*, config switches) execute cleanly even
// when a host does not attach an external MacMenuActionTarget.
class MacShell::DefaultMenuActionTarget final : public MacMenuActionTarget {
 public:
  explicit DefaultMenuActionTarget(MacShell* shell) : shell_(shell) {}

  Status perform(neo::MenuCommandAction action, std::int32_t argument) override {
    if (shell_ == nullptr) {
      return Status{Status::Unavailable, "shell is not attached"};
    }
    switch (action) {
      case neo::MenuCommandAction::kReset:
        if (shell_->vm_control() != nullptr) {
          // TEM-0188: the reset action carries the kind of the reset in
          // its argument: the argument zero is the ordinary reset of the
          // machine, the special reset argument is the NMI of the
          // machine, which is the reset the reference handler of
          // ID_SPECIAL_RESET performs (EMU::special_reset).  Both go
          // through the same control plane path as the mailbox reset.
          if (argument == kSpecialResetArgument) {
            return shell_->vm_control()->vm_special_reset();
          }
          return shell_->vm_control()->vm_reset();
        }
        return Status{Status::Unsupported, "active VM does not support reset"};
      case neo::MenuCommandAction::kSaveState:
        if (shell_->state() != nullptr) {
          return shell_->state()->save_slot(argument);
        }
        return Status{Status::Unsupported, "state controller is not active"};
      case neo::MenuCommandAction::kLoadState:
        if (shell_->state() != nullptr) {
          return shell_->state()->load_slot(argument);
        }
        return Status{Status::Unsupported, "state controller is not active"};
      case neo::MenuCommandAction::kCaptureScreen:
        // The menu command shares the complete user-facing operation with
        // the Screenshot system icon: PNG placement/naming and its toast.
        return shell_->capture_screenshot_with_toast();
      case neo::MenuCommandAction::kExit:
        // TEM-0187: the menu's Exit command goes through the same exit
        // request path as the EXIT icon, so the app quits with the
        // existing shutdown flow (config saving included).  No new exit
        // handling is introduced here.
        shell_->request_exit();
        return Status{};
      default:
        return Status{Status::Unsupported, "menu command action is not bound on this host"};
    }
  }

  Status apply_config() override {
    if (shell_ != nullptr && shell_->menu_actions() != nullptr) {
      shell_->set_speed_mode(shell_->menu_actions()->config().full_speed
                                 ? MacSpeedMode::FullSpeed
                                 : MacSpeedMode::RealTime);
    }
    return Status{};
  }

  Status relayout_window() override {
    if (shell_ != nullptr) {
      return shell_->apply_menu_layout_config();
    }
    return Status{};
  }

 private:
  MacShell* shell_ = nullptr;
};

// Built-in default IMacIconActionTarget wired to the shell so tapping system
// icons matches Android clickOpenGlIcon() grammar (TEM-0128 / TEM-0129):
//   - CONFIG (round C): opens Root menu
//   - RESET: triggers VM reset
//   - COLORBLIND: cycles C -> P -> PA -> D -> DA -> C
//   - SOUND: toggles sound icon state
//   - EXIT: signals exit request to host
class MacShell::DefaultIconActionTarget final : public IMacIconActionTarget {
 public:
  explicit DefaultIconActionTarget(MacShell* shell) : shell_(shell) {}

  void on_icon_action(const gui::OverlayActionEvent& action) override {
    if (shell_ == nullptr) return;
    if (action.band != gui::IconBandKind::System) return;
    switch (action.system_kind) {
      case gui::SystemIconKind::Config:
        if (MacMenuController* menu = shell_->menu()) {
          if (menu->visible()) {
            menu->cancel();
          } else {
            menu->open_root();
          }
        }
        break;
      case gui::SystemIconKind::Reset:
        if (shell_->vm_control() != nullptr) {
          (void)shell_->vm_control()->vm_reset();
        }
        break;
      case gui::SystemIconKind::ColorBlind: {
        MacColorVisionMode cur = MacColorVisionMode::C;
        const auto parsed = parse_color_vision_mode(shell_->effective_filters().effective.color_vision);
        if (parsed.status.ok() && parsed.value.has_value()) {
          cur = *parsed.value;
        }
        // The filter change has no visible reaction of its own, so a
        // successful cycle raises a toast naming the new mode (TEM-0153,
        // the way the Android build reports it).
        const MacColorVisionMode next = cycle_color_vision_mode(cur);
        if (shell_->set_color_vision_mode(next, false).ok()) {
          std::string toast_text =
              mac_ui_string("toast.color_vision", shell_->ui_locale());
          const std::string mode_token = "{mode}";
          if (const std::size_t at = toast_text.find(mode_token);
              at != std::string::npos) {
            const std::string mode_name =
                (shell_->ui_locale() == "ja")
                    ? color_vision_display_name_ja(next)
                    : color_vision_display_name(next);
            toast_text.replace(at, mode_token.size(), mode_name);
          }
          shell_->show_toast(toast_text);
        }
        break;
      }
      case gui::SystemIconKind::Screenshot: {
        // MenuCommandAction::kCaptureScreen uses this same complete path.
        (void)shell_->capture_screenshot_with_toast();
        break;
      }
      case gui::SystemIconKind::Sound: {
        (void)shell_->toggle_sound_muted();
        break;
      }
      case gui::SystemIconKind::Mouse: {
        // TEM-0232: toggle mouse enable state, update icon display, release
        // capture when turning off, and persist to {machine}.ini.
        (void)shell_->toggle_mouse();
        break;
      }
      case gui::SystemIconKind::Joystick: {
        // TEM-0255: the click of the joystick icon rotates its mode (not
        // permitted -> permitted -> JoyKey -> not permitted) and reports the
        // new mode with a toast.
        (void)shell_->rotate_joystick_mode();
        break;
      }
      case gui::SystemIconKind::Pcg: {
        // TEM-0255: the PCG icon toggles the bit of the core dipswitch the
        // PCG of the machine uses (src/Android/android_main.cpp, switchPCG).
        (void)shell_->toggle_pcg();
        break;
      }
      case gui::SystemIconKind::Keyboard:
        // TEM-0323: unimplemented on Mac; show localized toast only without
        // toggling icon state or changing VM behavior.
        shell_->show_toast(mac_ui_string("toast.keyboard.unimplemented",
                                         shell_->ui_locale()));
        break;
      case gui::SystemIconKind::Wallpaper:
        // TEM-0323: unimplemented on Mac; show localized toast only without
        // changing icon state or VM behavior.
        shell_->show_toast(mac_ui_string("toast.wallpaper.unimplemented",
                                         shell_->ui_locale()));
        break;
      case gui::SystemIconKind::Midi:
        // TEM-0323: unimplemented on Mac; show localized toast only without
        // changing icon state or VM behavior.
        shell_->show_toast(mac_ui_string("toast.midi.unimplemented",
                                         shell_->ui_locale()));
        break;
      case gui::SystemIconKind::Exit:
        shell_->request_exit();
        break;
      default:
        break;
    }
  }

 private:
  MacShell* shell_ = nullptr;
};

// Bridges IMacVmMedia::query_media_activity into MacMediaController's
// IMediaActivitySource without coupling mac_vm.hpp to mac_media.hpp.
class MacShell::VmMediaActivityAdapter final : public IMediaActivitySource {
 public:
  explicit VmMediaActivityAdapter(const IMacVmMedia* vm_media) : vm_media_(vm_media) {}

  MediaAccessState query_activity(media::MediaKind kind,
                                  std::uint32_t slot) const override {
    MediaAccessState out;
    if (vm_media_ == nullptr) return out;
    const MacVmMediaActivity act = vm_media_->query_media_activity(kind, slot);
    out.loading = act.loading;
    out.indicator_green = act.indicator_green;
    out.medium_class = act.medium_class;
    return out;
  }

 private:
  const IMacVmMedia* vm_media_ = nullptr;
};

namespace {

std::int32_t grid_scale_pixels(double pixels, double scale) {
  return static_cast<std::int32_t>(std::lround(pixels * scale));
}

// The codepoints of a UTF-8 text (the same decoding the menu performs).
std::vector<std::uint32_t> grid_decode_utf8(const std::string& text) {
  std::vector<std::uint32_t> out;
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t codepoint = 0;
    std::size_t length = 0;
    if (lead < 0x80) {
      codepoint = lead;
      length = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      codepoint = lead & 0x1Fu;
      length = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      codepoint = lead & 0x0Fu;
      length = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      codepoint = lead & 0x07u;
      length = 4;
    } else {
      codepoint = lead;
      length = 1;
    }
    if (index + length > text.size()) break;
    for (std::size_t i = 1; i < length; ++i) {
      codepoint = (codepoint << 6) |
                  (static_cast<unsigned char>(text[index + i]) & 0x3Fu);
    }
    out.push_back(codepoint);
    index += length;
  }
  return out;
}

// The width of a text at a glyph scale, in pixels.
std::int32_t grid_text_width(const MacFontAtlas& font_atlas, const std::string& text,
                             double scale) {
  std::int32_t pen_total = 0;
  for (const auto codepoint : grid_decode_utf8(text)) {
    const MacFontGlyph& glyph = font_atlas.glyph(codepoint);
    pen_total += glyph.advance > 0 ? glyph.advance : 8;
  }
  return grid_scale_pixels(pen_total, scale);
}

// The current time of the steady clock, in milliseconds (the clock of
// the toast, TEM-0153).
std::int64_t toast_now_ms() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

// The alignment of a line of text in its box.
enum class GridTextAlign { Center, Left };

// Appends one line of text to a draw list, centered in its box and
// shrunk to fit when the text is wider than the box (the way the
// fit-shrink run of the menu works).  Used for the save-timestamp
// strips of the STATE thumbnail grid (TEM-0151) and for the
// toast (TEM-0153).  The glyph scale starts at `max_scale`.
//
// The rows of a list are left aligned (TEM-0241): a list of folders reads
// better from the left than from the centre.
void append_grid_text(DrawList& list, const MacFontAtlas& font_atlas,
                      TextureKey atlas_key, const std::string& text,
                      const Rect& box, PackedRgba8 tint, double max_scale,
                      GridTextAlign align = GridTextAlign::Center) {
  if (box.width <= 0 || box.height <= 0 || atlas_key.slot == 0) return;
  const auto codepoints = grid_decode_utf8(text);
  std::int32_t pen_total = 0;
  for (const auto codepoint : codepoints) {
    const MacFontGlyph& glyph = font_atlas.glyph(codepoint);
    pen_total += glyph.advance > 0 ? glyph.advance : 8;
  }
  if (pen_total <= 0) return;
  double scale = max_scale;
  if (grid_scale_pixels(pen_total, scale) > box.width) {
    scale = max_scale * static_cast<double>(box.width) /
            grid_scale_pixels(pen_total, max_scale);
  }
  const auto scaled = [&](double pixels) { return grid_scale_pixels(pixels, scale); };
  const std::int32_t line_height = scaled(font_atlas.line_height());
  const std::int32_t x0 = align == GridTextAlign::Left
                              ? box.x
                              : box.x + (box.width - scaled(pen_total)) / 2;
  const std::int32_t y0 = box.y + (box.height - line_height) / 2;
  DrawCommand run{DrawKind::GlyphRun, {}, {}, {}, Sampling::Nearest, tint, {}};
  std::int32_t pen = 0;
  for (const auto codepoint : codepoints) {
    const MacFontGlyph& glyph = font_atlas.glyph(codepoint);
    if (glyph.source.width > 0 && glyph.source.height > 0) {
      const std::int32_t left = pen + glyph.offset_left;
      const std::int32_t top = font_atlas.ascent() - glyph.offset_up;
      const Rect destination{x0 + scaled(left), y0 + scaled(top),
                             std::max(1, scaled(left + glyph.source.width) - scaled(left)),
                             std::max(1, scaled(top + glyph.source.height) - scaled(top))};
      run.glyphs.push_back({atlas_key, glyph.source, destination, tint});
    }
    pen += glyph.advance > 0 ? glyph.advance : 8;
  }
  if (!run.glyphs.empty()) list.commands.push_back(std::move(run));
}

// Splits a text into the lines that fit into `width` at the given scale.
//
// A line breaks at the character that does not fit any more (the
// Japanese text breaks anywhere); a newline in the text breaks the line
// as well.
std::vector<std::string> grid_wrap_text(const MacFontAtlas& font_atlas,
                                         const std::string& text,
                                         std::int32_t width, double scale) {
  std::vector<std::string> lines;
  if (text.empty() || width <= 0) return lines;
  std::string line;
  std::int32_t line_width = 0;
  std::size_t index = 0;
  while (index < text.size()) {
    if (text[index] == '\n') {
      lines.push_back(line);
      line.clear();
      line_width = 0;
      ++index;
      continue;
    }
    const auto lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 1;
    if (lead >= 0xF0) {
      length = 4;
    } else if (lead >= 0xE0) {
      length = 3;
    } else if (lead >= 0xC0) {
      length = 2;
    }
    if (index + length > text.size()) length = 1;
    const std::uint32_t codepoint = grid_decode_utf8(text.substr(index, length)).front();
    const MacFontGlyph& glyph = font_atlas.glyph(codepoint);
    const std::int32_t advance = glyph.advance > 0 ? glyph.advance : 8;
    const std::int32_t scaled = grid_scale_pixels(advance, scale);
    if (!line.empty() && line_width + scaled > width) {
      lines.push_back(line);
      line.clear();
      line_width = 0;
    }
    line.append(text, index, length);
    line_width += scaled;
    index += length;
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

// The rectangle of a text inside a band of the panel: the band keeps a
// margin on the left and on the right, so that no text of the dialog
// touches the edge of the panel (TEM-0253).
Rect inset_text_rect(const Rect& rect, std::int32_t margin) {
  return Rect{rect.x + margin, rect.y, std::max(0, rect.width - 2 * margin),
              rect.height};
}

// Appends a rounded rectangle to a draw list.
//
// The draw list of the app has no rounded rectangle, so the shape is built
// from the rows of the rectangle: the rows of the corners are shorter, the
// rows of the middle span the whole width.  The result is the rounded
// square of the counter indicator of the tap gestures (TEM-0231).
void append_rounded_rect(DrawList& list, const Rect& rect, std::int32_t radius,
                          PackedRgba8 color) {
  if (rect.width <= 0 || rect.height <= 0) return;
  const std::int32_t r = std::min(radius, std::min(rect.width, rect.height) / 2);
  if (r <= 0) {
    list.commands.push_back({DrawKind::FillRect, rect, {}, {}, Sampling::Nearest, color, {}});
    return;
  }
  const auto inset_of_row = [&](std::int32_t row) -> std::int32_t {
    double dy = 0.0;
    if (row < r) {
      dy = static_cast<double>(r) - static_cast<double>(row) - 0.5;
    } else if (row >= rect.height - r) {
      dy = static_cast<double>(row) - static_cast<double>(rect.height - r) + 0.5;
    } else {
      return 0;
    }
    const double value = static_cast<double>(r) * static_cast<double>(r) - dy * dy;
    if (value <= 0.0) return r;
    const auto inset = static_cast<std::int32_t>(
        std::lround(static_cast<double>(r) - std::sqrt(value)));
    return std::max(0, std::min(r, inset));
  };
  for (std::int32_t row = 0; row < rect.height; ++row) {
    const std::int32_t inset = inset_of_row(row);
    const std::int32_t width = rect.width - 2 * inset;
    if (width <= 0) continue;
    list.commands.push_back({DrawKind::FillRect,
                             Rect{rect.x + inset, rect.y + row, width, 1}, {}, {},
                             Sampling::Nearest, color, {}});
  }
}

// Appends a text that is wrapped into `lines` lines to a draw list.  The
// lines are drawn from the top of the box (TEM-0253: the explanation of
// the wizard is a long text).
void append_wrapped_grid_text(DrawList& list, const MacFontAtlas& font_atlas,
                               TextureKey atlas_key, const std::string& text,
                               const Rect& box, std::int32_t lines, PackedRgba8 tint,
                               double max_scale,
                               GridTextAlign align = GridTextAlign::Center) {
  if (box.width <= 0 || box.height <= 0 || lines <= 0) return;
  const std::vector<std::string> wrapped =
      grid_wrap_text(font_atlas, text, box.width, max_scale);
  const std::int32_t line_height = std::max(1, box.height / lines);
  const std::int32_t count =
      std::min<std::int32_t>(lines, static_cast<std::int32_t>(wrapped.size()));
  for (std::int32_t index = 0; index < count; ++index) {
    const Rect line_box{box.x, box.y + index * line_height, box.width, line_height};
    append_grid_text(list, font_atlas, atlas_key, wrapped[static_cast<std::size_t>(index)],
                     line_box, tint, max_scale, align);
  }
}

}  // namespace

// Shared overlay state combining the software GUI menu (z=5), the optional
// selected state-slot thumbnail preview card (z=5), and the portable
// in-canvas media file picker (z=6) onto MacScreen's gui_provider.
struct MacShell::GuiOverlayState {
  // The shell that owns the overlay: the counter indicator of the tap
  // gestures lives in it (TEM-0231).
  MacShell* shell = nullptr;
  MacMenuController* menu = nullptr;
  MacMediaController* media = nullptr;
  MacStateController* state = nullptr;
  MacQuitConfirmation* quit_confirmation = nullptr;
  // TEM-0241: the home folder wizard of the app's own GUI.
  MacHomeWizard* home_wizard = nullptr;
  // TEM-0291: the in-app dialogs of the Host > Input items.
  MacScreenMarginDialog* screen_margin_dialog = nullptr;
  MacMouseSettingsDialog* mouse_settings_dialog = nullptr;
  MacVolumeDialog* volume_dialog = nullptr;
  MacFontDialog* font_dialog = nullptr;
  MacPadAssignmentDialog* pad_assignment_dialog = nullptr;
  MacJoyToKeyDialog* joy_to_key_dialog = nullptr;
  MacJoystickDialog* joystick_dialog = nullptr;
  const std::string* ui_locale = nullptr;
  std::shared_ptr<const MacFontAtlas> quit_atlas;
  MacScreen* screen = nullptr;
  TextureKey atlas{};
  Generation atlas_generation = 0;
  // The toast (TEM-0153): drawn on top of everything while active,
  // even when the menu and the picker are both closed.
  MacToast toast;

  // Cached state-slot thumbnail texture for the currently selected menu row.
  TextureKey thumb_texture{};
  Generation thumb_generation = 0;
  int thumb_slot = -1;
  std::int64_t thumb_mtime = 0;
  std::uint32_t thumb_width = 0;
  std::uint32_t thumb_height = 0;

  // Cached thumbnail textures of the STATE grid (TEM-0151), one
  // entry per state slot, refreshed when the slot's file changes.
  struct GridThumb {
    TextureKey texture{};
    Generation generation = 0;
    std::int64_t mtime = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };
  GridThumb grid_thumbs[kStateSlotCount];

  void reset_thumbnail_cache() {
    thumb_texture = TextureKey{};
    thumb_generation = 0;
    thumb_slot = -1;
    thumb_mtime = 0;
    thumb_width = 0;
    thumb_height = 0;
    for (GridThumb& entry : grid_thumbs) entry = GridThumb{};
  }

  // Appends the STATE thumbnail grid (TEM-0151) to a draw list:
  // every state slot as a cell beside the menu panel, its recorded
  // thumbnail (or a placeholder for an empty slot) and its save
  // timestamp in white on a translucent black strip, with a frame on
  // the selected slot.  Returns false when the space beside the panel
  // is too small for a grid, so the caller can fall back to the
  // single-slot preview.
  bool append_state_grid(DrawList& combined, Generation generation,
                         const Rect& viewport, int selected_slot, bool has_atlas) {
    const Rect panel = MacMenuController::panel_rect(menu->metrics(), viewport);
    const StateGridLayout grid = layout_state_grid(viewport, panel);
    if (grid.empty()) return false;
    const std::vector<StateSlotInfo> infos = state->query_all_slots();
    if (infos.size() != static_cast<std::size_t>(kStateSlotCount)) return false;
    const MacFontAtlas& font_atlas = menu->atlas();
    for (const StateGridCell& cell : grid.cells) {
      const StateSlotInfo& info = infos[cell.slot];
      combined.commands.push_back({DrawKind::FillRect, cell.cell, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x2A2A3CFF}, {}});
      const Rect image_area{cell.image.x + 2, cell.image.y + 2,
                            cell.image.width - 4, cell.image.height - 2};
      bool image_drawn = false;
      if (info.has_thumbnail && image_area.width > 0 && image_area.height > 0) {
        GridThumb& cache = grid_thumbs[cell.slot];
        const bool need_upload = (cache.generation != generation ||
                                  cache.mtime != info.mtime_epoch_sec ||
                                  cache.texture.slot == 0);
        if (need_upload) {
          const auto decoded = state->load_slot_thumbnail(cell.slot);
          if (decoded.status.ok() && decoded.value.has_value()) {
            ImageView thumb_img{
                PixelFormat::Rgba8888, decoded.value->width, decoded.value->height,
                static_cast<std::uint32_t>(decoded.value->width) * 4u,
                Bytes{decoded.value->rgba8888.data(), decoded.value->rgba8888.size()}};
            const auto uploaded = screen->upload_texture(thumb_img);
            if (uploaded.status.ok() && uploaded.value.has_value()) {
              cache.texture = *uploaded.value;
              cache.generation = generation;
              cache.mtime = info.mtime_epoch_sec;
              cache.width = decoded.value->width;
              cache.height = decoded.value->height;
            }
          }
        }
        if (cache.texture.slot != 0 && cache.generation == generation &&
            cache.width > 0 && cache.height > 0) {
          std::int32_t draw_w = image_area.width;
          std::int32_t draw_h = static_cast<std::int32_t>(
              static_cast<std::int64_t>(draw_w) * cache.height / cache.width);
          if (draw_h > image_area.height) {
            draw_h = image_area.height;
            draw_w = static_cast<std::int32_t>(
                static_cast<std::int64_t>(draw_h) * cache.width / cache.height);
          }
          if (draw_w > 0 && draw_h > 0) {
            const Rect dst{image_area.x + (image_area.width - draw_w) / 2,
                           image_area.y + (image_area.height - draw_h) / 2,
                           draw_w, draw_h};
            const Rect src{0, 0, static_cast<std::int32_t>(cache.width),
                           static_cast<std::int32_t>(cache.height)};
            combined.commands.push_back({DrawKind::Image, dst, src, cache.texture,
                                         Sampling::Nearest, PackedRgba8{0xFFFFFFFF}, {}});
            image_drawn = true;
          }
        }
      }
      if (!image_drawn) {
        combined.commands.push_back({DrawKind::FillRect, image_area, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x1B1B26FF}, {}});
      }
      // The save timestamp: white text on a translucent black strip,
      // the reading the boss chose for the grid.
      const Rect label_area{cell.label.x + 2, cell.label.y, cell.label.width - 4,
                            cell.label.height - 2};
      combined.commands.push_back({DrawKind::FillRect, label_area, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x000000A6}, {}});
      if (has_atlas) {
        append_grid_text(combined, font_atlas, atlas, info.menu_label, label_area,
                         info.exists ? PackedRgba8{0xFFFFFFFF}
                                     : PackedRgba8{0x9A9AA6FF},
                         1.0);
      }
      if (cell.slot == selected_slot) {
        const std::int32_t border = 2;
        const PackedRgba8 frame{0xFFD600FF};
        const Rect& c = cell.cell;
        combined.commands.push_back(
            {DrawKind::FillRect, Rect{c.x, c.y, c.width, border}, {}, {},
             Sampling::Nearest, frame, {}});
        combined.commands.push_back(
            {DrawKind::FillRect, Rect{c.x, c.y + c.height - border, c.width, border},
             {}, {}, Sampling::Nearest, frame, {}});
        combined.commands.push_back(
            {DrawKind::FillRect, Rect{c.x, c.y, border, c.height}, {}, {},
             Sampling::Nearest, frame, {}});
        combined.commands.push_back(
            {DrawKind::FillRect, Rect{c.x + c.width - border, c.y, border, c.height},
             {}, {}, Sampling::Nearest, frame, {}});
      }
    }
    return true;
  }

  // Appends the counter indicator of the tap gestures (TEM-0231): a
  // rounded square at the bottom right of the screen (in the landscape
  // orientation below the lowest system icon).  TEM-0297: the square is on
  // the screen from the first frame of the app and it never disappears;
  // it always carries the count of the taps in black numerals of the font
  // of the menu (DotGothic16), the count being zero while no tap runs.
  // When a sequence commits, the square is filled with the colour of the
  // result for one second (TEM-0256); the numeral stays black in every
  // case.
  void append_tap_indicator(DrawList& combined, const Rect& viewport, bool has_atlas) {
    if (shell == nullptr) return;
    const MacTapIndicator& indicator = shell->tap_indicator();
    MacTapIndicatorLayout layout;
    const std::shared_ptr<const MacLayoutState> state = shell->layout_state();
    if (state) {
      layout.is_landscape = state->is_landscape;
      layout.icon_size_px = static_cast<std::int32_t>(state->system_band.icon_size_px);
      for (const MacIconPlacement& icon : state->icons) {
        if (icon.kind != MacIconBandKind::System) continue;
        const Rect& rect = icon.clipped_rect.width > 0 ? icon.clipped_rect : icon.rect;
        if (rect.width <= 0 || rect.height <= 0) continue;
        if (rect.y + rect.height >
            layout.lowest_system_icon.y + layout.lowest_system_icon.height) {
          layout.lowest_system_icon = rect;
        }
      }
    }
    const Rect box = tap_indicator_rect(viewport, layout);
    if (box.width <= 0 || box.height <= 0) return;
    PackedRgba8 fill{0xFFFFFFFF};
    switch (indicator.flash()) {
      case MacTapFlash::kYellow:
        fill = PackedRgba8{0xFFFF00FF};
        break;
      case MacTapFlash::kLightBlue:
        fill = PackedRgba8{0x00FFFFFF};
        break;
      case MacTapFlash::kBlue:
        fill = PackedRgba8{0x0000FFFF};
        break;
      case MacTapFlash::kRed:
        fill = PackedRgba8{0xFF0000FF};
        break;
      case MacTapFlash::kNone:
        break;
    }
    append_rounded_rect(combined, box, box.width / 4, fill);
    // The numeral of the count is always there and always black
    // (TEM-0297).  It needs the atlas of the font: the atlas of the menu
    // when the menu is there, the atlas of the quit dialog otherwise (the
    // square is drawn even before the menu of the machine exists).
    if (has_atlas) {
      const MacFontAtlas* font_atlas = menu != nullptr ? &menu->atlas() : nullptr;
      if (font_atlas == nullptr && quit_atlas) font_atlas = quit_atlas.get();
      if (font_atlas != nullptr) {
        const double scale = mac_ui_scale_for_viewport(viewport);
        append_grid_text(combined, *font_atlas, atlas, std::to_string(indicator.count()),
                         box, PackedRgba8{0x000000FF}, scale);
      }
    }
  }

  // Appends the toast card (TEM-0153): a translucent dark card at the
  // bottom center of the viewport with the message in white at the
  // menu's glyph scale.  Draw-only; it never takes input.
  void append_toast(DrawList& combined, const Rect& viewport, bool has_atlas) {
    if (!has_atlas || menu == nullptr) return;
    const MacFontAtlas& font_atlas = menu->atlas();
    const double scale = mac_ui_scale_for_viewport(viewport);
    const std::int32_t text_w = grid_text_width(font_atlas, toast.text(), scale);
    const std::int32_t line_h = grid_scale_pixels(font_atlas.line_height(), scale);
    const std::int32_t card_w = std::min(text_w + 32, std::max(0, viewport.width - 32));
    const std::int32_t card_h = line_h + 16;
    if (card_w <= 0 || card_h <= 0) return;
    const Rect card{viewport.x + (viewport.width - card_w) / 2,
                    viewport.y + viewport.height - card_h - 24, card_w, card_h};
    combined.commands.push_back({DrawKind::FillRect, card, {}, {},
                                 Sampling::Nearest, PackedRgba8{0x000000C0}, {}});
    append_grid_text(combined, font_atlas, atlas, toast.text(), card,
                     PackedRgba8{0xFFFFFFFF}, scale);
  }

  Result<std::shared_ptr<const DrawList>> draw(Generation generation) {
    const bool draw_menu = (menu != nullptr && menu->visible());
    const bool draw_picker = (media != nullptr && media->picker_open());
    const bool draw_toast = toast.visible(toast_now_ms());
    const bool draw_quit = quit_confirmation != nullptr && quit_confirmation->is_open();
    // TEM-0291: the in-app dialogs of the Host > Input items.
    const bool draw_joy_to_key = joy_to_key_dialog != nullptr && joy_to_key_dialog->is_open();
    const bool draw_mouse = mouse_settings_dialog != nullptr && mouse_settings_dialog->is_open();
    const bool draw_pads = pad_assignment_dialog != nullptr && pad_assignment_dialog->is_open();
    const bool draw_font = font_dialog != nullptr && font_dialog->is_open();
    const bool draw_volume = volume_dialog != nullptr && volume_dialog->is_open();
    const bool draw_margin = screen_margin_dialog != nullptr && screen_margin_dialog->is_open();
    const bool draw_joystick = joystick_dialog != nullptr && joystick_dialog->is_open();
    const bool draw_wizard = home_wizard != nullptr && home_wizard->is_open();
    const bool draw_indicator =
        shell != nullptr && shell->tap_indicator().visible();
    if (screen == nullptr ||
        (!draw_menu && !draw_picker && !draw_toast && !draw_quit && !draw_wizard &&
         !draw_indicator && !draw_joy_to_key && !draw_joystick && !draw_margin && !draw_mouse && !draw_volume && !draw_font && !draw_pads)) {
      return Result<std::shared_ptr<const DrawList>>{Status{}, std::nullopt};
    }
    const auto metrics = screen->metrics();
    if (!metrics.status.ok() || !metrics.value.has_value()) {
      return Result<std::shared_ptr<const DrawList>>{metrics.status, std::nullopt};
    }
    bool has_atlas = false;
    const MacFontAtlas* overlay_font = menu != nullptr ? &menu->atlas() : quit_atlas.get();
    if (overlay_font != nullptr) {
      if (atlas_generation != generation) {
        const MacFontAtlas& font_atlas = *overlay_font;
        ImageView image{PixelFormat::Rgba8888, font_atlas.width(), font_atlas.height(),
                        font_atlas.width() * 4,
                        Bytes{font_atlas.pixels().data(), font_atlas.pixels().size()}};
        const auto uploaded = screen->upload_texture(image);
        if (!uploaded.status.ok() || !uploaded.value.has_value()) {
          return Result<std::shared_ptr<const DrawList>>{
              uploaded.status.ok() ? Status{Status::Unavailable, "the atlas of the menu is empty"}
                                   : uploaded.status,
              std::nullopt};
        }
        atlas = *uploaded.value;
        atlas_generation = generation;
      }
      has_atlas = (atlas.slot != 0 && atlas_generation == generation);
    }
    const Rect viewport{0, 0, static_cast<std::int32_t>(metrics.value->width_px),
                        static_cast<std::int32_t>(metrics.value->height_px)};

    auto combined = std::make_shared<DrawList>();
    combined->layout_generation = generation;
    if (draw_menu) {
      const auto list = menu->draw(generation, atlas, viewport);
      if (!list.status.ok() || !list.value.has_value()) {
        return Result<std::shared_ptr<const DrawList>>{
            list.status.ok() ? Status{Status::Unavailable, "the menu has no draw list"}
                             : list.status,
            std::nullopt};
      }
      for (const DrawCommand& cmd : (*list.value)->commands) {
        combined->commands.push_back(cmd);
      }

      // While the menu is on a Save State / Load State page, render the
      // thumbnail grid of all state slots beside the menu panel (TEM-0151).
      // Otherwise, render the selected state slot's .scr<slot> thumbnail
      // beside the menu panel when a Save State / Load State item with a
      // thumbnail is selected.
      if (state != nullptr) {
        const std::string selected_cmd = menu->command_of(menu->selected_id());
        const auto parsed = parse_state_menu_command(selected_cmd);
        MacStateMenuAction page_action = MacStateMenuAction::Save;
        bool page_action_known = false;
        for (const auto& id : menu->current_level_ids()) {
          const auto cmd_parsed = parse_state_menu_command(menu->command_of(id));
          if (cmd_parsed.has_value()) {
            page_action = cmd_parsed->action;
            page_action_known = true;
            break;
          }
        }
        bool grid_drawn = false;
        if (page_action_known) {
          int frame_slot = (parsed.has_value() && parsed->action == page_action)
                           ? parsed->slot
                           : -1;
          grid_drawn = append_state_grid(*combined, generation, viewport,
                                         frame_slot, has_atlas);
        }
        if (!grid_drawn && parsed.has_value()) {
          const StateSlotInfo info = state->query_slot(parsed->slot);
          if (info.has_thumbnail) {
            const bool need_upload = (thumb_generation != generation ||
                                      thumb_slot != parsed->slot ||
                                      thumb_mtime != info.mtime_epoch_sec ||
                                      thumb_texture.slot == 0);
            if (need_upload) {
              const auto decoded = state->load_slot_thumbnail(parsed->slot);
              if (decoded.status.ok() && decoded.value.has_value()) {
                ImageView thumb_img{
                    PixelFormat::Rgba8888,
                    decoded.value->width,
                    decoded.value->height,
                    static_cast<std::uint32_t>(decoded.value->width) * 4u,
                    Bytes{decoded.value->rgba8888.data(), decoded.value->rgba8888.size()}};
                const auto uploaded = screen->upload_texture(thumb_img);
                if (uploaded.status.ok() && uploaded.value.has_value()) {
                  thumb_texture = *uploaded.value;
                  thumb_generation = generation;
                  thumb_slot = parsed->slot;
                  thumb_mtime = info.mtime_epoch_sec;
                  thumb_width = decoded.value->width;
                  thumb_height = decoded.value->height;
                }
              }
            }
            if (thumb_texture.slot != 0 && thumb_generation == generation &&
                thumb_width > 0 && thumb_height > 0) {
              const Rect panel = MacMenuController::panel_rect(menu->metrics(), viewport);
              const std::int32_t margin = 12;
              const std::int32_t border = 4;
              const std::int32_t avail_w = viewport.width - (panel.x + panel.width) - margin * 2;
              const std::int32_t avail_h = viewport.height - margin * 2;
              if (avail_w >= 64 && avail_h >= 48) {
                std::int32_t draw_w = avail_w < 240 ? avail_w : 240;
                std::int32_t draw_h = static_cast<std::int32_t>(
                    static_cast<std::int64_t>(draw_w) * thumb_height / thumb_width);
                if (draw_h > avail_h - border * 2) {
                  draw_h = avail_h - border * 2;
                  draw_w = static_cast<std::int32_t>(
                      static_cast<std::int64_t>(draw_h) * thumb_width / thumb_height);
                }
                if (draw_w > 0 && draw_h > 0) {
                  const Rect frame_rect{panel.x + panel.width + margin, margin,
                                        draw_w + border * 2, draw_h + border * 2};
                  const Rect image_rect{frame_rect.x + border, frame_rect.y + border,
                                        draw_w, draw_h};
                  const Rect source_rect{0, 0, static_cast<std::int32_t>(thumb_width),
                                         static_cast<std::int32_t>(thumb_height)};
                  combined->commands.push_back(
                      {DrawKind::FillRect, frame_rect, {}, {}, Sampling::Nearest,
                       PackedRgba8{0x2A2A3CFF}, {}});
                  combined->commands.push_back(
                      {DrawKind::Image, image_rect, source_rect, thumb_texture,
                       Sampling::Nearest, PackedRgba8{0xFFFFFFFF}, {}});
                }
              }
            }
          }
        }
      }
    }
    if (draw_picker) {
      const auto plist = media->draw_picker(
          generation, has_atlas ? &atlas : nullptr,
          menu != nullptr ? &menu->atlas() : nullptr, viewport);
      if (!plist.status.ok()) {
        return Result<std::shared_ptr<const DrawList>>{plist.status, std::nullopt};
      }
      if (plist.value.has_value() && *plist.value) {
        for (const DrawCommand& cmd : (*plist.value)->commands) {
          combined->commands.push_back(cmd);
        }
      }
    }
    if (draw_quit) {
      combined->commands.push_back({DrawKind::FillRect, viewport, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x000000A0}, {}});
      const auto layout = MacQuitConfirmation::layout(viewport);
      combined->commands.push_back({DrawKind::FillRect, layout.panel, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x20283AFF}, {}});
      const auto border = [&](const Rect& rect, PackedRgba8 color) {
        constexpr std::int32_t b = 2;
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, rect.width, b}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y + rect.height - b, rect.width, b}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, b, rect.height}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x + rect.width - b, rect.y, b, rect.height}, {}, {}, Sampling::Nearest, color, {}});
      };
      border(layout.panel, PackedRgba8{0x9AA9C8FF});
      // TEM-0253: the texts of the dialog come from the string table and
      // the legend of the keys is drawn inside the panel, as large as the
      // content of the dialog.
      const std::string& locale = ui_locale != nullptr ? *ui_locale : std::string("en");
      const std::string title = mac_ui_string("quit.title", locale);
      const std::string cancel = mac_ui_string("quit.cancel", locale);
      const std::string confirm = mac_ui_string("quit.confirm", locale);
      const std::string legend = mac_ui_string("quit.legend", locale);
      const bool cancel_selected =
          quit_confirmation->selected() == MacQuitConfirmation::Choice::Cancel;
      const PackedRgba8 selected_fill{0x476A9EFF};
      const PackedRgba8 idle_fill{0x30384AFF};
      const PackedRgba8 selected_border{0xFFE082FF};
      combined->commands.push_back({DrawKind::FillRect, layout.cancel_button, {}, {},
          Sampling::Nearest, cancel_selected ? selected_fill : idle_fill, {}});
      combined->commands.push_back({DrawKind::FillRect, layout.confirm_button, {}, {},
          Sampling::Nearest, cancel_selected ? idle_fill : selected_fill, {}});
      border(layout.cancel_button, cancel_selected ? selected_border : PackedRgba8{0x77819AFF});
      border(layout.confirm_button, cancel_selected ? PackedRgba8{0x77819AFF} : selected_border);
      combined->commands.push_back({DrawKind::FillRect, layout.footer, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x101521E8}, {}});
      if (has_atlas && overlay_font != nullptr) {
        const MacFontAtlas& font_atlas = *overlay_font;
        append_grid_text(*combined, font_atlas, atlas, title, layout.title,
                         PackedRgba8{0xFFFFFFFF}, layout.title_scale);
        append_grid_text(*combined, font_atlas, atlas, cancel, layout.cancel_button,
                         PackedRgba8{0xFFFFFFFF}, layout.content_scale);
        append_grid_text(*combined, font_atlas, atlas, confirm, layout.confirm_button,
                         PackedRgba8{0xFFFFFFFF}, layout.content_scale);
        append_grid_text(*combined, font_atlas, atlas, legend, layout.footer,
                         PackedRgba8{0xFFFFFFFF}, layout.content_scale);
      }
    }
    if (draw_joy_to_key || draw_joystick || draw_margin || draw_mouse || draw_volume || draw_font || draw_pads) {
      // TEM-0291: the in-app dialogs of the Host > Input items.
      combined->commands.push_back({DrawKind::FillRect, viewport, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x000000A0}, {}});
      const std::string& locale = ui_locale != nullptr ? *ui_locale : std::string("en");
      const auto border = [&](const Rect& rect, PackedRgba8 color) {
        constexpr std::int32_t b = 2;
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, rect.width, b}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y + rect.height - b, rect.width, b}, {}, {},
            Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, b, rect.height}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x + rect.width - b, rect.y, b, rect.height}, {}, {},
            Sampling::Nearest, color, {}});
      };
      const PackedRgba8 selected_fill{0x476A9EFF};
      const PackedRgba8 idle_fill{0x30384AFF};
      const PackedRgba8 selected_border{0xFFE082FF};
      const PackedRgba8 idle_border{0x77819AFF};
      const auto fill_token = [&](const std::string& text, const std::string& token,
                                  const std::string& value) {
        std::string out = text;
        const std::size_t at = out.find(token);
        if (at != std::string::npos) out.replace(at, token.size(), value);
        return out;
      };
      if (draw_pads && shell != nullptr) {
        const auto l = pad_assignment_dialog->layout(viewport);
        const auto fill = [&](const Rect& rect, PackedRgba8 color) {
          combined->commands.push_back({DrawKind::FillRect,rect,{},{},Sampling::Nearest,color,{}});
        };
        const auto text = [&](const std::string& value,const Rect& rect,double factor=1.) {
          if (has_atlas && overlay_font != nullptr)
            append_grid_text(*combined,*overlay_font,atlas,value,rect,PackedRgba8{0xFFFFFFFF},
                             mac_dialog_content_scale(viewport)*factor);
        };
        if (l.panel.width > 0) {
          fill(l.panel,PackedRgba8{0x20283AFF});
          border(l.panel,idle_border);
          text(mac_ui_string("pad.title",locale),l.title);
          const auto& pads = shell->host_pads();
          const auto& choices = pad_assignment_dialog->draft();
          const auto routed = mac_pad_resolve(choices,pads);
          const int focus = pad_assignment_dialog->selected();
          for (int i=0; i<static_cast<int>(l.rows.size()); ++i) {
            const auto& id=choices[i];
            std::string name;
            if (id=="auto") name=mac_ui_string("pad.auto",locale);
            else if (id=="off") name=mac_ui_string("pad.off",locale);
            if (id!="off") {
              const auto found=std::find_if(pads.begin(),pads.end(),[&](const auto& pad){
                return pad.id==routed[i];
              });
              if (found!=pads.end()) {
                if (!name.empty()) name+=": ";
                name+=found->name+" ["+found->id.substr(found->id.size()>8?found->id.size()-8:0)+"]";
              } else if (id!="auto") name=id+" ("+mac_ui_string("pad.disconnected",locale)+")";
            }
            fill(l.rows[i],i==focus?selected_fill:idle_fill);
            border(l.rows[i],i==focus?selected_border:idle_border);
            text(mac_ui_string("pad.port",locale)+" "+std::to_string(i+1)+"   < "+name+" >",l.rows[i],0.82);
          }
          for (int i=0; i<2; ++i) {
            const bool active=focus==pad_assignment_dialog->count()+i;
            fill(l.buttons[i],active?selected_fill:idle_fill);
            border(l.buttons[i],active?selected_border:idle_border);
            text(mac_ui_string(i==0?"margin.ok":"margin.cancel",locale),l.buttons[i]);
          }
          if (has_atlas && overlay_font != nullptr)
            append_wrapped_grid_text(*combined,*overlay_font,atlas,
                mac_ui_string("settings.legend",locale),l.legend,2,PackedRgba8{0xFFFFFFFF},
                mac_dialog_content_scale(viewport)*0.78);
          if (pad_assignment_dialog->failed()) text(mac_ui_string("pad.error",locale),l.error,.8);
        }
      }
      if (draw_font) {
        const auto l = font_dialog->layout(viewport);
        const auto fill = [&](const Rect& rect, PackedRgba8 color) {
          combined->commands.push_back({DrawKind::FillRect, rect, {}, {},
                                       Sampling::Nearest, color, {}});
        };
        const auto text = [&](const std::string& value, const Rect& box, double factor = 1.0) {
          if (has_atlas && overlay_font != nullptr)
            append_grid_text(*combined, *overlay_font, atlas, value, box,
                             PackedRgba8{0xFFFFFFFF}, mac_dialog_content_scale(viewport) * factor);
        };
        if (l.panel.width > 0) {
          fill(l.panel, PackedRgba8{0x20283AFF});
          border(l.panel, idle_border);
          text(mac_ui_string("font.title", locale), l.title);
          for (const auto& row : l.rows) {
            const auto& choice = font_dialog->choices()[row.index];
            const bool focused = row.index == font_dialog->focus();
            fill(row.box, row.index == font_dialog->selected() ? selected_fill : idle_fill);
            border(row.box, focused ? selected_border : idle_border);
            text((choice.path == font_dialog->current_path() ? "* " : "  ") + choice.family,
                 row.box, 0.9);
          }
          const char* labels[] = {"margin.ok", "margin.cancel"};
          for (int i = 0; i < 2; ++i) {
            const bool focused = font_dialog->focus() == font_dialog->count() + i;
            const bool disabled = i == 0 && !font_dialog->choice();
            fill(l.buttons[i], disabled ? PackedRgba8{0x20283AFF} :
                 focused ? selected_fill : idle_fill);
            border(l.buttons[i], focused && !disabled ? selected_border : idle_border);
            text(mac_ui_string(labels[i], locale), l.buttons[i]);
          }
          if (has_atlas && overlay_font != nullptr) {
            append_wrapped_grid_text(*combined, *overlay_font, atlas,
                mac_ui_string("settings.legend", locale), l.legend, 2,
                PackedRgba8{0xFFFFFFFF}, mac_dialog_content_scale(viewport) * 0.8);
          }
          if (font_dialog->failed()) text(mac_ui_string("font.error", locale), l.error, 0.8);
          else if (!font_dialog->choice()) text(mac_ui_string("font.empty", locale), l.error, 0.8);
        }
      }
      if (draw_volume) {
        const auto layout = volume_dialog->layout(viewport);
        const auto& names = volume_dialog->names();
        const auto& values = volume_dialog->values();
        const int selected = volume_dialog->selected();
        const auto fill = [&](const Rect& rect, PackedRgba8 color) {
          combined->commands.push_back({DrawKind::FillRect, rect, {}, {},
                                       Sampling::Nearest, color, {}});
        };
        fill(layout.panel, PackedRgba8{0x20283AFF});
        border(layout.panel, idle_border);
        const double scale = mac_dialog_content_scale(viewport);
        const auto text = [&](const std::string& value, const Rect& box,
                              double factor = 1.0) {
          if (has_atlas && overlay_font != nullptr)
            append_grid_text(*combined, *overlay_font, atlas, value, box,
                             PackedRgba8{0xFFFFFFFF}, scale * factor);
        };
        if (!layout.rows.empty()) {
          text(mac_ui_string("volume.title", locale) + "  " +
               std::to_string(layout.rows.front().device + 1) + "-" +
               std::to_string(layout.rows.back().device + 1) + "/" +
               std::to_string(names.size()), layout.title);
        }
        for (const auto& row : layout.rows) {
          text(names[row.device], row.name, 0.78);
          for (int lr = 0; lr < 2; ++lr) {
            const bool active = selected == 2 * row.device + lr;
            const int db = lr == 0 ? values[row.device].left_db : values[row.device].right_db;
            const Rect& track = row.tracks[lr];
            const Rect& control = row.controls[lr];
            fill(control, active ? selected_fill : idle_fill);
            border(control, active ? selected_border : idle_border);
            Rect label = control;
            label.width = track.x - label.x;
            text(std::string(lr == 0 ? "L " : "R ") + std::to_string(db) + " dB",
                 label, 0.68);
            fill(track, idle_border);
            const int x = track.x + track.width * (db - MacVolumeDialog::kMinDb) / 40;
            const int knob = std::max(2, layout.panel.width / 130);
            const int kh = std::max(2, control.height / 2);
            fill({x - knob / 2, track.y - kh / 2, knob, kh},
                 active ? selected_border : PackedRgba8{0xFFFFFFFF});
          }
        }
        const char* buttons[] = {"margin.ok", "margin.cancel", "volume.reset"};
        for (int i = 0; i < 3; ++i) {
          const bool active = selected == volume_dialog->slider_count() + i;
          fill(layout.buttons[i], active ? selected_fill : idle_fill);
          border(layout.buttons[i], active ? selected_border : idle_border);
          text(mac_ui_string(buttons[i], locale), layout.buttons[i]);
        }
        if (has_atlas && overlay_font != nullptr) {
          Rect hint = layout.footer;
          if (!volume_dialog->error().empty()) {
            Rect error = hint;
            error.height = hint.height / 2;
            text(mac_ui_string("volume.error", locale), error, 0.72);
            hint.y += error.height;
            hint.height -= error.height;
          }
          append_wrapped_grid_text(*combined, *overlay_font, atlas,
                                   mac_ui_string("settings.legend", locale),
                                   hint, 2, PackedRgba8{0xFFFFFFFF}, scale * 0.80);
        }
      }
      if (draw_margin) {
        const auto layout = MacScreenMarginDialog::layout(viewport);
        const auto fill = [&](const Rect& rect, PackedRgba8 color) {
          combined->commands.push_back({DrawKind::FillRect, rect, {}, {},
                                       Sampling::Nearest, color, {}});
        };
        fill(layout.panel, PackedRgba8{0x20283AFF});
        border(layout.panel, idle_border);
        const double scale = mac_dialog_content_scale(viewport);
        const auto text = [&](const std::string& value, const Rect& box) {
          if (has_atlas && overlay_font != nullptr)
            append_grid_text(*combined, *overlay_font, atlas, value, box,
                             PackedRgba8{0xFFFFFFFF}, scale);
        };
        text(mac_ui_string("margin.title", locale), layout.title);
        const char* names[] = {"margin.top", "margin.bottom", "margin.left", "margin.right"};
        for (int i = 0; i < 4; ++i) {
          const bool selected = screen_margin_dialog->selected() == i;
          fill(layout.rows[i], selected ? selected_fill : idle_fill);
          border(layout.rows[i], selected ? selected_border : idle_border);
          Rect label = layout.rows[i]; label.width = layout.panel.width / 4;
          text(mac_ui_string(names[i], locale) + " " +
               std::to_string(screen_margin_dialog->values()[i]), label);
          const Rect& track = layout.tracks[i];
          fill(track, idle_border);
          const int knob_width = std::max(2, layout.panel.width / 100);
          const int knob_height = std::max(2, layout.rows[i].height / 2);
          for (int tick = 0; tick <= 9; ++tick) {
            const int x = track.x + track.width * tick / 9;
            fill({x, track.y - knob_height / 4, 1, knob_height / 2}, idle_border);
          }
          const int x = track.x + track.width * screen_margin_dialog->values()[i] / 270;
          fill({x - knob_width / 2, track.y - knob_height / 2,
                knob_width, knob_height}, selected ? selected_border : PackedRgba8{0xFFFFFFFF});
        }
        for (int i = 0; i < 2; ++i) {
          const bool selected = screen_margin_dialog->selected() == 4 + i;
          fill(layout.buttons[i], selected ? selected_fill : idle_fill);
          border(layout.buttons[i], selected ? selected_border : idle_border);
          text(mac_ui_string(i == 0 ? "margin.ok" : "margin.cancel", locale), layout.buttons[i]);
        }
        if (has_atlas && overlay_font != nullptr) {
          const std::string legend = screen_margin_dialog->error().empty()
              ? mac_ui_string("settings.legend", locale) : screen_margin_dialog->error();
          append_wrapped_grid_text(*combined, *overlay_font, atlas, legend,
                                   layout.footer, 2, PackedRgba8{0xFFFFFFFF}, scale);
        }
      }
      if (draw_mouse) {
        const auto layout = MacMouseSettingsDialog::layout(viewport);
        const auto fill = [&](const Rect& rect, PackedRgba8 color) {
          combined->commands.push_back({DrawKind::FillRect, rect, {}, {},
                                       Sampling::Nearest, color, {}});
        };
        fill(layout.panel, PackedRgba8{0x20283AFF});
        border(layout.panel, idle_border);
        const double scale = mac_dialog_content_scale(viewport);
        const auto text = [&](const std::string& value, const Rect& box) {
          if (has_atlas && overlay_font != nullptr)
            append_grid_text(*combined, *overlay_font, atlas, value, box,
                             PackedRgba8{0xFFFFFFFF}, scale);
        };
        text(mac_ui_string("mouse.settings.title", locale), layout.title);
        const char* names[] = {"mouse.settings.mouse", "mouse.settings.wheel"};
        for (int i = 0; i < 2; ++i) {
          const bool selected = mouse_settings_dialog->selected() == i;
          fill(layout.rows[i], selected ? selected_fill : idle_fill);
          border(layout.rows[i], selected ? selected_border : idle_border);
          Rect label = layout.rows[i]; label.width = layout.panel.width * 9 / 20;
          text(mac_ui_string(names[i], locale) + " " +
               std::to_string(mouse_settings_dialog->values()[i]), label);
          const Rect& track = layout.tracks[i];
          fill(track, idle_border);
          const int knob_width = std::max(2, layout.panel.width / 100);
          const int knob_height = std::max(2, layout.rows[i].height / 2);
          for (int tick = 0; tick <= 10; ++tick) {
            const int x = track.x + track.width * tick / 10;
            fill({x, track.y - knob_height / 4, 1, knob_height / 2}, idle_border);
          }
          const int x = track.x + track.width * mouse_settings_dialog->values()[i] / 10;
          fill({x - knob_width / 2, track.y - knob_height / 2,
                knob_width, knob_height}, selected ? selected_border : PackedRgba8{0xFFFFFFFF});
        }
        for (int i = 0; i < 2; ++i) {
          const bool selected = mouse_settings_dialog->selected() == 2 + i;
          fill(layout.buttons[i], selected ? selected_fill : idle_fill);
          border(layout.buttons[i], selected ? selected_border : idle_border);
          text(mac_ui_string(i == 0 ? "margin.ok" : "margin.cancel", locale), layout.buttons[i]);
        }
        if (has_atlas && overlay_font != nullptr) {
          const std::string legend = mouse_settings_dialog->error().empty()
              ? mac_ui_string("settings.legend", locale) : mouse_settings_dialog->error();
          append_wrapped_grid_text(*combined, *overlay_font, atlas, legend,
                                   layout.footer, 2, PackedRgba8{0xFFFFFFFF}, scale);
        }
      }
      if (draw_joy_to_key && joy_to_key_dialog != nullptr) {
        const auto layout =
            MacJoyToKeyDialog::layout(viewport, joy_to_key_dialog->first_visible());
        combined->commands.push_back({DrawKind::FillRect, layout.panel, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x20283AFF}, {}});
        border(layout.panel, PackedRgba8{0x9AA9C8FF});
        combined->commands.push_back({DrawKind::FillRect, layout.footer, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x101521E8}, {}});
        const JoyToKeyConfig& config = joy_to_key_dialog->config();
        const bool capturing = joy_to_key_dialog->capturing();
        for (std::size_t index = 0; index < MacJoyToKeyDialog::kItemCount; ++index) {
          const Rect& row = layout.rows[index];
          if (row.width <= 0 || row.height <= 0) continue;
          const auto item = static_cast<MacJoyToKeyDialog::Item>(index);
          const bool selected = item == joy_to_key_dialog->selected();
          combined->commands.push_back({DrawKind::FillRect, row, {}, {},
                                       Sampling::Nearest, selected ? selected_fill : idle_fill, {}});
          border(row, selected ? selected_border : idle_border);
          std::string label;
          std::string value;
          switch (item) {
            case MacJoyToKeyDialog::Item::kEnable:
              label = mac_ui_string("joyto_key.enable", locale);
              value = config.enabled ? "[X]" : "[ ]";
              break;
            case MacJoyToKeyDialog::Item::kTypeCursor:
              label = mac_ui_string("joyto_key.type_cursor", locale);
              value = config.type == 0 ? "(*)" : "( )";
              break;
            case MacJoyToKeyDialog::Item::kTypeNumpad4:
              label = mac_ui_string("joyto_key.type_numpad4", locale);
              value = config.type == 1 ? "(*)" : "( )";
              break;
            case MacJoyToKeyDialog::Item::kTypeNumpad8:
              label = mac_ui_string("joyto_key.type_numpad8", locale);
              value = config.type == 2 ? "(*)" : "( )";
              break;
            case MacJoyToKeyDialog::Item::kNumpad5:
              label = mac_ui_string("joyto_key.numpad5", locale);
              value = config.numpad5 ? "[X]" : "[ ]";
              break;
            case MacJoyToKeyDialog::Item::kOk:
              label = mac_ui_string("joyto_key.ok", locale);
              break;
            case MacJoyToKeyDialog::Item::kCancel:
              label = mac_ui_string("margin.cancel", locale);
              break;
            case MacJoyToKeyDialog::Item::kReset:
              label = mac_ui_string("joyto_key.reset", locale);
              break;
            default:
              break;
          }
          if (item >= MacJoyToKeyDialog::Item::kButton1 &&
              item <= MacJoyToKeyDialog::Item::kButton8) {
            const std::size_t button = static_cast<std::size_t>(item) -
                                       static_cast<std::size_t>(
                                           MacJoyToKeyDialog::Item::kButton1);
            label = fill_token(mac_ui_string("joyto_key.button", locale), "{n}",
                               std::to_string(button + 1));
            if (capturing && selected) {
              value = mac_ui_string("joyto_key.capture", locale);
            } else {
              const int code = config.buttons[button];
              value = code == 0 ? mac_ui_string("joyto_key.none", locale)
                                : mac_legacy_key_name(-code);
            }
          }
          if (has_atlas && overlay_font != nullptr) {
            const MacFontAtlas& font_atlas = *overlay_font;
            Rect label_box = row;
            label_box.width = item >= MacJoyToKeyDialog::Item::kOk ? row.width : row.width / 2;
            append_grid_text(*combined, font_atlas, atlas, label, label_box,
                             PackedRgba8{0xFFFFFFFF}, layout.content_scale,
                             GridTextAlign::Left);
            Rect value_box = row;
            value_box.x = row.x + row.width / 2;
            value_box.width = row.width - row.width / 2;
            append_grid_text(*combined, font_atlas, atlas, value, value_box,
                             PackedRgba8{0xFFFFFFFF}, layout.content_scale);
          }
        }
        if (has_atlas && overlay_font != nullptr) {
          const MacFontAtlas& font_atlas = *overlay_font;
          append_grid_text(*combined, font_atlas, atlas,
                           mac_ui_string("joyto_key.title", locale), layout.title,
                           PackedRgba8{0xFFFFFFFF}, layout.title_scale);
          append_wrapped_grid_text(*combined, font_atlas, atlas,
                           mac_ui_string("settings.legend", locale), layout.footer, 2,
                           PackedRgba8{0xFFFFFFFF}, layout.content_scale);
        }
      }
      if (draw_joystick && joystick_dialog != nullptr) {
        const auto layout = MacJoystickDialog::layout(viewport);
        combined->commands.push_back({DrawKind::FillRect, layout.panel, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x20283AFF}, {}});
        border(layout.panel, PackedRgba8{0x9AA9C8FF});
        combined->commands.push_back({DrawKind::FillRect, layout.footer, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x101521E8}, {}});
        const std::array<int, 16>& buttons = joystick_dialog->buttons();
        const bool capturing = joystick_dialog->capturing();
        for (std::size_t index = 0; index < MacJoystickDialog::kItemCount; ++index) {
          const Rect& row = layout.rows[index];
          if (row.width <= 0 || row.height <= 0) continue;
          const auto item = static_cast<MacJoystickDialog::Item>(index);
          const bool selected = item == joystick_dialog->selected();
          combined->commands.push_back({DrawKind::FillRect, row, {}, {},
                                       Sampling::Nearest, selected ? selected_fill : idle_fill, {}});
          border(row, selected ? selected_border : idle_border);
          std::string label;
          std::string value;
          switch (item) {
            case MacJoystickDialog::Item::kOk:
              label = mac_ui_string("joyto_key.ok", locale);
              break;
            case MacJoystickDialog::Item::kCancel:
              label = mac_ui_string("margin.cancel", locale);
              break;
            case MacJoystickDialog::Item::kReset:
              label = mac_ui_string("joyto_key.reset", locale);
              break;
            default:
              break;
          }
          if (item <= MacJoystickDialog::Item::kButton6) {
            const std::size_t button = static_cast<std::size_t>(item);
            label = fill_token(mac_ui_string("joystick.button", locale), "{n}",
                               std::to_string(button + 1));
            if (capturing && selected) {
              value = mac_ui_string("joyto_key.capture", locale);
            } else {
              value = mac_joy_source_name(buttons[button]);
            }
          }
          if (has_atlas && overlay_font != nullptr) {
            const MacFontAtlas& font_atlas = *overlay_font;
            Rect label_box = row;
            label_box.width = item >= MacJoystickDialog::Item::kOk ? row.width : row.width / 2;
            append_grid_text(*combined, font_atlas, atlas, label, label_box,
                             PackedRgba8{0xFFFFFFFF}, layout.content_scale,
                             GridTextAlign::Left);
            Rect value_box = row;
            value_box.x = row.x + row.width / 2;
            value_box.width = row.width - row.width / 2;
            append_grid_text(*combined, font_atlas, atlas, value, value_box,
                             PackedRgba8{0xFFFFFFFF}, layout.content_scale);
          }
        }
        if (has_atlas && overlay_font != nullptr) {
          const MacFontAtlas& font_atlas = *overlay_font;
          const std::string title = joystick_dialog->pad() == 0
                                         ? mac_ui_string("joystick.title1", locale)
                                         : mac_ui_string("joystick.title2", locale);
          append_grid_text(*combined, font_atlas, atlas, title, layout.title,
                           PackedRgba8{0xFFFFFFFF}, layout.title_scale);
          append_wrapped_grid_text(*combined, font_atlas, atlas,
                           mac_ui_string("settings.legend", locale), layout.footer, 2,
                           PackedRgba8{0xFFFFFFFF}, layout.content_scale);
        }
      }
    }
    if (draw_wizard) {
      // TEM-0241: the home folder wizard of the app's own GUI.
      // TEM-0253: the panel and the text follow the size of the window,
      // and the legend of the keys is a band inside the panel, at its
      // bottom.
      combined->commands.push_back({DrawKind::FillRect, viewport, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x000000A0}, {}});
      const std::int32_t row_count =
          static_cast<std::int32_t>(home_wizard->rows().size());
      const auto layout = MacHomeWizard::layout(
          viewport, home_wizard->stage(), row_count);
      combined->commands.push_back({DrawKind::FillRect, layout.panel, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x20283AFF}, {}});
      const auto border = [&](const Rect& rect, PackedRgba8 color) {
        constexpr std::int32_t b = 2;
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, rect.width, b}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y + rect.height - b, rect.width, b}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x, rect.y, b, rect.height}, {}, {}, Sampling::Nearest, color, {}});
        combined->commands.push_back({DrawKind::FillRect,
            Rect{rect.x + rect.width - b, rect.y, b, rect.height}, {}, {}, Sampling::Nearest, color, {}});
      };
      border(layout.panel, PackedRgba8{0x9AA9C8FF});
      const bool show_path_field =
          MacHomeWizard::shows_path_field(home_wizard->stage());
      if (show_path_field) {
        combined->commands.push_back({DrawKind::FillRect, layout.path_field, {}, {},
                                     Sampling::Nearest, PackedRgba8{0x101722FF}, {}});
        border(layout.path_field, PackedRgba8{0x77819AFF});
      }
      const std::int32_t first = home_wizard->first_visible();
      const std::int32_t count = row_count;
      const PackedRgba8 selected_fill{0x476A9EFF};
      const PackedRgba8 idle_fill{0x30384AFF};
      const PackedRgba8 selected_border{0xFFE082FF};
      for (std::int32_t index = 0; index < layout.visible_rows; ++index) {
        const std::int32_t row_index = first + index;
        if (row_index >= count) break;
        const Rect row_rect = MacHomeWizard::row_rect(layout, index);
        const bool is_selected = row_index == home_wizard->selected();
        combined->commands.push_back({DrawKind::FillRect, row_rect, {}, {},
                                     Sampling::Nearest,
                                     is_selected ? selected_fill : idle_fill, {}});
        if (is_selected) border(row_rect, selected_border);
      }
      combined->commands.push_back({DrawKind::FillRect, layout.footer, {}, {},
                                   Sampling::Nearest, PackedRgba8{0x101521E8}, {}});
      if (has_atlas && overlay_font != nullptr) {
        const MacFontAtlas& font_atlas = *overlay_font;
        const std::string& locale = ui_locale != nullptr ? *ui_locale : std::string("en");
        append_grid_text(*combined, font_atlas, atlas, home_wizard->title(),
                         layout.title, PackedRgba8{0xFFFFFFFF}, layout.title_scale);
        if (!home_wizard->message().empty()) {
          append_wrapped_grid_text(*combined, font_atlas, atlas, home_wizard->message(),
                                   layout.message, layout.message_lines,
                                   PackedRgba8{0xC8CED8FF}, layout.content_scale);
        }
        if (show_path_field) {
          append_grid_text(*combined, font_atlas, atlas, home_wizard->path_field_text(),
                           inset_text_rect(layout.path_field, layout.margin),
                           PackedRgba8{0x9AD8FFFF},
                           layout.content_scale, GridTextAlign::Left);
        }
        for (std::int32_t index = 0; index < layout.visible_rows; ++index) {
          const std::int32_t row_index = first + index;
          if (row_index >= count) break;
          const std::string& label = home_wizard->rows()[static_cast<std::size_t>(row_index)].label;
          if (label.empty()) continue;
          const Rect row_rect = MacHomeWizard::row_rect(layout, index);
          append_grid_text(*combined, font_atlas, atlas, label,
                           inset_text_rect(row_rect, layout.margin),
                           PackedRgba8{0xFFFFFFFF}, layout.content_scale,
                           GridTextAlign::Left);
        }
        append_grid_text(*combined, font_atlas, atlas,
                         mac_ui_string("wizard.legend", locale),
                         layout.footer, PackedRgba8{0xFFFFFFFF}, layout.content_scale);
      }
    }
    // The toast and the counter indicator of the tap gestures are drawn on
    // top of everything, even on top of the dialogs: they are the reply of
    // the app to what the user just did (TEM-0153, TEM-0231).
    if (draw_toast) {
      append_toast(*combined, viewport, has_atlas);
    }
    if (draw_indicator) {
      append_tap_indicator(*combined, viewport, has_atlas);
    }
    if (combined->commands.empty()) {
      return Result<std::shared_ptr<const DrawList>>{Status{}, std::nullopt};
    }
    return Result<std::shared_ptr<const DrawList>>{Status{}, combined};
  }
};

const char* to_string(MacInitStep step) {
  switch (step) {
    case MacInitStep::Config: return "config";
    case MacInitStep::Vm: return "vm";
    case MacInitStep::Render: return "render";
  }
  return "unknown";
}

Status parse_mac_shell_options(int argc, const char* const* argv,
                               MacShellOptions* options, std::string* error) {
  if (options == nullptr) return invalid("the shell options are missing");
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index] != nullptr ? argv[index] : "";
    const bool has_value = index + 1 < argc;
    if (argument == "--config") {
      if (!has_value) {
        if (error != nullptr) *error = "--config needs a path";
        return invalid("--config needs a path");
      }
      options->config_path = argv[++index];
    } else if (argument == "--home-ini") {
      if (!has_value) {
        if (error != nullptr) *error = "--home-ini needs a path";
        return invalid("--home-ini needs a path");
      }
      options->home_ini_path = argv[++index];
    } else if (argument == "--machine") {
      if (!has_value) {
        if (error != nullptr) *error = "--machine needs a name";
        return invalid("--machine needs a name");
      }
      options->machine = argv[++index];
    } else if (argument == "--width" || argument == "--height") {
      if (!has_value) {
        if (error != nullptr) *error = argument + " needs a number";
        return invalid(argument + " needs a number");
      }
      const std::string value = argv[++index];
      const long parsed = std::strtol(value.c_str(), nullptr, 10);
      if (parsed <= 0) {
        if (error != nullptr) *error = argument + " needs a positive number";
        return invalid(argument + " needs a positive number");
      }
      if (argument == "--width") {
        options->default_width = static_cast<std::uint32_t>(parsed);
      } else {
        options->default_height = static_cast<std::uint32_t>(parsed);
      }
    } else if (argument == "--windowed") {
      options->fullscreen = false;
      options->fullscreen_overridden = true;
    } else if (argument == "--backend" || argument == "--render-backend") {
      if (!has_value) {
        if (error != nullptr) *error = argument + " needs a backend name (auto|metal|coregraphics|direct)";
        return invalid(argument + " needs a backend name");
      }
      const std::string raw = argv[++index];
      std::string canonical;
      if (!normalize_mac_render_backend(raw, &canonical)) {
        if (error != nullptr) {
          *error = "unknown render backend: " + raw + " (expected auto, metal, coregraphics, direct)";
        }
        return invalid("unknown render backend: " + raw);
      }
      options->render_backend = std::move(canonical);
      options->render_backend_overridden = true;
    } else if (argument.rfind("-psn_", 0) == 0) {
      // macOS LaunchServices may pass a Process Serial Number argument when
      // launching a .app bundle; ignore it so bundled launch accepts the same
      // CLI options as the bare executable.
      continue;
    } else {
      if (error != nullptr) *error = "unknown option: " + argument;
      return invalid("unknown option: " + argument);
    }
  }
  return Status{};
}

MacShell::MacShell() = default;

MacShell::~MacShell() { shutdown(); }

Result<std::unique_ptr<MacShell>> MacShell::create(const MacShellOptions& options) {
  auto shell = std::unique_ptr<MacShell>(new MacShell());
  shell->options_ = options;
  return {Status{}, std::move(shell)};
}

bool MacShell::has_saved_window_size() const {
  return config_.window_width > 0 && config_.window_height > 0;
}

std::uint32_t MacShell::window_width() const {
  std::uint32_t base = 0;
  if (has_saved_window_size()) {
    base = config_.window_width;
  } else {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    if (options_.geometry != nullptr &&
        options_.geometry->host_pixel_size(config_.fullscreen, &width, &height).ok() &&
        width != 0) {
      base = width;
    } else {
      base = options_.default_width;
    }
  }
  // The window scale (TEM-0193) multiplies the plain size of the window.
  return mac_scaled_window_size(base, config_.window_scale);
}

std::uint32_t MacShell::window_height() const {
  std::uint32_t base = 0;
  if (has_saved_window_size()) {
    base = config_.window_height;
  } else {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    if (options_.geometry != nullptr &&
        options_.geometry->host_pixel_size(config_.fullscreen, &width, &height).ok() &&
        height != 0) {
      base = height;
    } else {
      base = options_.default_height;
    }
  }
  // The window scale (TEM-0193) multiplies the plain size of the window.
  return mac_scaled_window_size(base, config_.window_scale);
}

Status MacShell::set_window_scale(std::uint32_t scale) {
  std::uint32_t canonical = 1;
  if (!normalize_mac_window_scale(scale, &canonical)) {
    return invalid("the window scale must be " + std::to_string(kMacMinWindowScale) +
                   ".." + std::to_string(kMacMaxWindowScale));
  }
  config_.window_scale = canonical;
  config_.has_window_scale = true;
  // The setting belongs to the ini file of the machine (the [mac] section).
  const std::string path = machine_ini_path_.empty() ? options_.config_path : machine_ini_path_;
  if (path.empty()) return Status{};
  // Preserve the machine's own [mac] settings when --config names another file.
  MacShellConfig machine_config = config_;
  if (path != options_.config_path) {
    machine_config = MacShellConfig{};
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0) {
      std::string error;
      const Status loaded = load_mac_shell_config(path, &machine_config, &error);
      if (!loaded.ok()) return loaded;
    }
  }
  machine_config.window_scale = canonical;
  machine_config.has_window_scale = true;
  std::string error;
  const Status saved = save_mac_shell_config(path, machine_config, &error);
  if (!saved.ok()) {
    return {saved.code,
            "the window scale changed but the ini file of the machine could not be saved: " +
                (error.empty() ? saved.detail : error)};
  }
  if (path == options_.config_path) {
    ++shell_config_save_count_;
  }
  return Status{};
}

void MacShell::record_window_geometry(std::uint32_t width_pt, std::uint32_t height_pt,
                                      bool has_position, std::int32_t x_pt, std::int32_t y_pt) {
  // TEM-0194: the size of the window in the fullscreen is the size of the
  // screen of the display, not the size of the window, so the size is not
  // recorded while the window is in the fullscreen.  The host knows the
  // state of the window and does not call this method while the native
  // transition runs.
  if (config_.fullscreen) return;
  if (width_pt > 0 && height_pt > 0) {
    // The ini file keeps the plain size of the window: the window scale
    // (TEM-0193) is the only multiplier, so the size does not drift when the
    // scale changes.
    config_.window_width = mac_unscaled_window_size(width_pt, config_.window_scale);
    config_.window_height = mac_unscaled_window_size(height_pt, config_.window_scale);
    window_geometry_dirty_ = true;
  }
  if (has_position) {
    config_.has_window_position = true;
    config_.window_x = x_pt;
    config_.window_y = y_pt;
    window_geometry_dirty_ = true;
  }
}

Status MacShell::save_shell_config() {
  if (options_.config_path.empty()) return Status{};
  std::string error;
  const Status saved = save_mac_shell_config(options_.config_path, config_, &error);
  if (!saved.ok()) return saved;
  ++shell_config_save_count_;
  window_geometry_dirty_ = false;
  return Status{};
}

std::uint32_t MacShell::dialog_threshold(bool headless) const {
  if (headless && options_.dialog_threshold_headless_overridden) {
    return options_.dialog_threshold_headless_override;
  }
  return headless ? config_.dialog_threshold_headless : config_.dialog_threshold_gui;
}

Status MacShell::set_dialog_threshold(bool headless, std::uint32_t threshold) {
  if (threshold > 3) return invalid("dialog threshold must be 0..3");
  // Menu changes always alter the saved mode value, even if this process was
  // launched with a transient headless override.
  if (headless) config_.dialog_threshold_headless = threshold;
  else config_.dialog_threshold_gui = threshold;
  return save_shell_config();
}

Status MacShell::set_sleep_inhibit_enabled(bool enabled) {
  if (sleep_inhibit_handler_ == nullptr) {
    return {Status::Unavailable, "sleep inhibition is not wired to the Mac host"};
  }
  const Status applied = sleep_inhibit_handler_(enabled);
  if (!applied.ok()) return applied;
  config_.sleep_inhibit = enabled;
  return save_shell_config();
}

bool MacShell::query_sleep_inhibit_state(const std::string& command,
                                         bool* enabled, bool* checked,
                                         bool* radio) const {
  if (command != "sleep_inhibit_toggle") return false;
  if (enabled != nullptr) *enabled = sleep_inhibit_handler_ != nullptr;
  if (checked != nullptr) *checked = config_.sleep_inhibit;
  if (radio != nullptr) *radio = false;
  return true;
}

Status MacShell::set_show_fps_enabled(bool enabled) {
  config_.show_fps = enabled;
  // The setting belongs to the ini file of the machine (the [mac] section).
  const std::string path = machine_ini_path_.empty() ? options_.config_path : machine_ini_path_;
  if (path.empty()) return Status{};
  // Preserve the machine's own [mac] settings when --config names another file.
  MacShellConfig machine_config = config_;
  if (path != options_.config_path) {
    machine_config = MacShellConfig{};
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0) {
      std::string error;
      const Status loaded = load_mac_shell_config(path, &machine_config, &error);
      if (!loaded.ok()) return loaded;
    }
  }
  machine_config.show_fps = enabled;
  std::string error;
  const Status saved = save_mac_shell_config(path, machine_config, &error);
  if (!saved.ok()) {
    return {saved.code, "the FPS display changed but the ini file of the machine could not be saved: " +
                            (error.empty() ? saved.detail : error)};
  }
  if (path == options_.config_path) {
    ++shell_config_save_count_;
  }
  return Status{};
}

Status MacShell::set_process_nice(std::int32_t value) {
  if (machine_ini_path_.empty()) {
    return {Status::Unavailable, "machine ini path is not resolved; priority not changed"};
  }
  // Preserve the machine's own [mac] settings when --config names another file.
  MacShellConfig machine_config = config_;
  if (machine_ini_path_ != options_.config_path) {
    machine_config = MacShellConfig{};
    struct stat st {};
    if (::stat(machine_ini_path_.c_str(), &st) == 0) {
      std::string error;
      const Status loaded = load_mac_shell_config(machine_ini_path_, &machine_config, &error);
      if (!loaded.ok()) return loaded;
    }
  }
  const Status applied = apply_process_nice(value);
  if (!applied.ok()) return applied;
  config_.has_process_nice = true;
  config_.process_nice = value;
  machine_config.has_process_nice = true;
  machine_config.process_nice = value;
  std::string error;
  const Status saved = save_mac_shell_config(machine_ini_path_, machine_config, &error);
  if (!saved.ok()) {
    return {saved.code, "priority changed but machine ini save failed: " +
                            (error.empty() ? saved.detail : error)};
  }
  return Status{};
}
bool MacShell::query_process_nice_state(const std::string& command, bool* enabled,
                                        bool* checked, bool* radio) const {
  int requested = 0;
  if (!process_nice_for_command(command, &requested)) return false;
  int actual = 0;
  const bool readable = read_process_nice(&actual).ok();
  if (enabled != nullptr) *enabled = readable && !machine_ini_path_.empty();
  if (checked != nullptr) *checked = readable && actual == requested;
  if (radio != nullptr) *radio = true;
  return true;
}
bool MacShell::dialog_stops(bool headless, std::uint32_t level) const {
  return level <= 3 && level >= dialog_threshold(headless);
}

void MacShell::set_gui_dialog_paused(bool paused) {
  gui_dialog_paused_ = paused;
}

void MacShell::set_headless_dialog_paused(bool paused) {
  headless_dialog_paused_ = paused;
}

ISurfacePort* MacShell::active_surface() const {
  return chain_ != nullptr ? chain_->active_surface() : nullptr;
}

std::string MacShell::machine_device_name() const {
  return vm_ != nullptr ? vm_->vm_device_name() : std::string();
}

PresentationPath MacShell::active_path() const {
  return chain_ != nullptr ? chain_->active_path() : PresentationPath::Direct;
}

std::string MacShell::render_backend_summary() const {
  std::ostringstream oss;
  oss << "active=" << to_string(active_path())
      << " requested=" << render_backend_requested_
      << " source=" << render_backend_source_
      << " fallback_reasons=" << (chain_ != nullptr ? chain_->fallback_reasons().size() : 0u);
  return oss.str();
}

bool MacShell::sound_streaming() const {
  return sound_ != nullptr && sound_->streaming();
}

void MacShell::set_sound_muted(bool muted) {
  sound_muted_ = muted;
  if (sound_ != nullptr) {
    sound_->set_muted(muted);
  }
  if (icons_wallpaper_ != nullptr) {
    (void)icons_wallpaper_->set_system_toggle(gui::SystemIconKind::Sound, !muted);
  }
  mark_visual_dirty();
}

bool MacShell::toggle_sound_muted() {
  set_sound_muted(!sound_muted_);
  const bool on = !sound_muted_;
  std::string toast_text = mac_ui_string("toast.sound", ui_locale());
  const std::string mode_token = "{state}";
  if (const std::size_t at = toast_text.find(mode_token);
      at != std::string::npos) {
    const std::string mode_id = std::string("sound.state.") +
                                (on ? "on" : "off") + "." +
                                (ui_locale() == "ja" ? "ja" : "en");
    toast_text.replace(at, mode_token.size(), mac_ui_string(mode_id, ui_locale()));
  }
  show_toast(toast_text);
  return sound_muted_;
}

SoundMetrics MacShell::sound_metrics() const {
  return sound_ != nullptr ? sound_->metrics() : SoundMetrics{};
}

std::string MacShell::sound_summary() const {
  std::ostringstream oss;
  const SoundMetrics m = sound_metrics();
  oss << "wired=" << (sound_ != nullptr ? "true" : "false")
      << " streaming=" << (sound_streaming() ? "true" : "false")
      << " muted=" << (sound_muted_ ? "true" : "false")
      << " sample_rate=" << (vm_sound_ != nullptr ? vm_sound_->sound_sample_rate() : 0u)
      << " chunk_frames=" << (vm_sound_ != nullptr ? vm_sound_->sound_chunk_frames() : 0u)
      << " updates=" << m.updates
      << " frames_written=" << m.frames_written
      << " frames_read=" << m.frames_read
      << " callbacks=" << m.callbacks
      << " muted_frames=" << m.muted_frames
      << " non_zero_frames=" << m.non_zero_frames
      << " audio_epoch=" << m.audio_epoch;
  if (!sound_error_.empty()) {
    oss << " error=" << sound_error_;
  }
  return oss.str();
}

void MacShell::mark_visual_dirty() {
  screen_.mark_dirty();
}

std::uint64_t MacShell::visual_state_hash() const {
  std::uint64_t h = 14695981039346656037ull;
  auto mix_u64 = [&h](std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  auto mix_str = [&mix_u64](const std::string& s) {
    mix_u64(static_cast<std::uint64_t>(s.size()));
    for (unsigned char c : s) {
      mix_u64(static_cast<std::uint64_t>(c));
    }
  };

  mix_u64(vm_ != nullptr ? vm_->frame_sequence() : 0u);
  mix_u64(screen_.layout_generation());
  mix_u64(screen_.generation());
  mix_u64(config_.fullscreen ? 1u : 0u);
  mix_u64(static_cast<std::uint64_t>(filter_settings_.sampling));
  mix_u64(filter_settings_.ui_color_vision ? 1u : 0u);
  mix_str(filter_settings_.effect);
  mix_str(filter_settings_.color_vision);

  if (menu_ != nullptr) {
    mix_u64(menu_->visible() ? 0xA1u : 0xA0u);
    if (menu_->visible()) {
      mix_str(menu_->breadcrumb());
      mix_str(menu_->selected_id());
      mix_u64(static_cast<std::uint64_t>(menu_->scroll_offset()));
      mix_u64(static_cast<std::uint64_t>(menu_->open_path().size()));
      // The states of the items of the menu: the menu is drawn in the same
      // surface as the VM, so the flip of a check item has to be part of the
      // fingerprint, or the frame that shows it would be skipped.
      mix_u64(menu_->state_fingerprint());
    }
  }
  if (quit_confirmation_.is_open()) {
    mix_u64(0x51554954u);
    mix_u64(static_cast<std::uint64_t>(quit_confirmation_.selected()));
  }
  // TEM-0241: the home folder wizard is drawn into the same surface, so its
  // state is part of the fingerprint of the presented picture.
  if (home_wizard_.is_open()) {
    mix_u64(0x57495A44u);
    mix_u64(static_cast<std::uint64_t>(home_wizard_.stage()));
    mix_u64(static_cast<std::uint64_t>(home_wizard_.selected()));
    mix_str(home_wizard_.message());
    mix_str(home_wizard_.app_folder());
    mix_str(home_wizard_.path_field_text());
  }
  if (icons_wallpaper_ != nullptr) {
    mix_u64(icons_wallpaper_->layout_generation());
    mix_u64(static_cast<std::uint64_t>(icons_wallpaper_->action_history().size()));
    // TEM-0255: the state of the icons (the toggles of the mouse and of the
    // PCG) is drawn into the same surface, so it has to be part of the
    // fingerprint of the presented picture.
    mix_u64(icons_wallpaper_->state_fingerprint());
  }
  if (board_view_ != nullptr) {
    mix_u64(board_view_->state_fingerprint());
  }
  // TEM-0255: the joystick icon carries a color that depends on its mode and
  // on the connection state of the joypad.  The icon is drawn into the same
  // surface as the VM, so both are part of the fingerprint of the presented
  // picture: without them the frame that shows the new color would be
  // skipped and the icon would keep the old color on the screen.
  mix_u64(static_cast<std::uint64_t>(joystick_mode_));
  mix_u64(joystick_connected_ ? 0x4A01u : 0x4A00u);
  mix_u64(sound_muted_ ? 0xC1u : 0xC0u);
  // TEM-0297: the tap counter indicator is always drawn into the presented
  // surface; its count and flash colour participate in the fingerprint so
  // idle frames still redraw whenever the count or flash changes.
  mix_u64(0x54415049u);
  mix_u64(static_cast<std::uint64_t>(tap_indicator_.count()));
  mix_u64(static_cast<std::uint64_t>(tap_indicator_.flash()));
  if (media_ != nullptr) {
    mix_u64(media_->picker_open() ? 0xB1u : 0xB0u);
    mix_u64(static_cast<std::uint64_t>(media_->event_history().size()));
    // The picker is drawn in the same surface as the VM.  Its navigation
    // state must therefore participate in the idle-present fingerprint:
    // clicking a row or using an arrow key changes no VM pixel and may not
    // append a media event, but it must still make the new selection visible.
    // (The TEM-0141 fixture called draw_screen() after each input, which
    // bypassed this production idle-skip path.)
    const auto& picker = media_->picker();
    if (media_->create_dialog_open()) {
      const auto& dialog = media_->create_dialog();
      mix_str(dialog.current_directory());
      mix_str(dialog.filename());
      mix_str(dialog.error_banner());
      mix_u64(dialog.awaiting_overwrite_confirmation() ? 1u : 0u);
      mix_u64(static_cast<std::uint64_t>(dialog.overwrite_warning_choice()));
      mix_u64(static_cast<std::uint64_t>(dialog.browser().selected_index()));
      mix_u64(static_cast<std::uint64_t>(dialog.browser().scroll_offset()));
    } else if (picker.is_open()) {
      mix_str(picker.current_directory());
      mix_u64(static_cast<std::uint64_t>(picker.selected_index()));
      mix_u64(static_cast<std::uint64_t>(picker.scroll_offset()));
      mix_u64(static_cast<std::uint64_t>(picker.selected_bank()));
      mix_str(picker.error_banner());
    }
    for (const auto& group : media_->manager().profile().slots) {
      for (std::uint32_t slot = 0; slot < group.count; ++slot) {
        const auto st = media_->manager().state(group.kind, slot);
        if (st.status.ok() && st.value.has_value()) {
          mix_u64(st.value->occupied ? 1u : 0u);
          mix_u64(st.value->bank);
          if (st.value->occupied) mix_str(st.value->path);
        }
        if (vm_media_ != nullptr) {
          const MacVmMediaActivity act = vm_media_->query_media_activity(group.kind, slot);
          mix_u64((act.loading ? 2u : 0u) | (act.indicator_green ? 1u : 0u) |
                  (static_cast<std::uint64_t>(act.medium_class) << 2) |
                  (act.accessed ? 16u : 0u));
        }
      }
    }
  }
  return h;
}

Status MacShell::initialize() {
  if (const char* env_home = std::getenv("NEO_CSCP_X1_ROM_HOME");
      env_home != nullptr && env_home[0] != '\0') {
    home_folder_ = env_home;
  }
  init_trace_.clear();
  step_count_ = 0;
  last_error_.clear();
  board_view_.reset();
  board_view_error_.clear();
  initialized_ = false;
  if (vm_sound_ != nullptr) {
    vm_sound_->attach_sound_sink(nullptr);
  }
  if (sound_ != nullptr) {
    sound_->stop_sound();
    (void)sound_->release();
    sound_.reset();
  }
  owned_audio_device_.reset();
  vm_sound_ = nullptr;
  sound_muted_ = false;
  sound_error_.clear();
  stepper_.reset();

  // 1. The configuration of the shell.
  std::string error;
  config_ = MacShellConfig{};
  font_dialog_.close();
  font_atlas_switches_ = 0;
  const Status config_status =
      load_mac_shell_config(options_.config_path, &config_, &error);
  if (!config_status.ok()) return config_status;
  if (!options_.machine.empty()) config_.machine = options_.machine;
  if (options_.fullscreen_overridden) {
    config_.fullscreen = options_.fullscreen;
  }
  std::string config_backend_norm = "auto";
  if (!normalize_mac_render_backend(config_.render_backend, &config_backend_norm)) {
    return invalid("invalid render_backend in configuration: " + config_.render_backend);
  }
  config_.render_backend = config_backend_norm;
  if (options_.render_backend_overridden) {
    std::string cli_backend_norm = "auto";
    if (!normalize_mac_render_backend(options_.render_backend, &cli_backend_norm)) {
      return invalid("invalid render_backend option: " + options_.render_backend);
    }
    config_.render_backend = cli_backend_norm;
    render_backend_requested_ = cli_backend_norm;
    render_backend_source_ = "cli";
  } else if (config_backend_norm != "auto") {
    render_backend_requested_ = config_backend_norm;
    render_backend_source_ = "config";
  } else {
    render_backend_requested_ = "auto";
    render_backend_source_ = "auto";
  }

  // The UI locale (TEM-0156): the setting comes from the options when
  // overridden, else from the shell configuration; "system" resolves
  // against the system language.
  {
    std::string setting = config_.ui_locale;
    if (options_.ui_locale_overridden) {
      std::string canonical;
      if (normalize_mac_ui_locale(options_.ui_locale, &canonical)) {
        setting = canonical;
      }
    }
    ui_locale_setting_ = setting;
    const std::string system_language = options_.system_language.empty()
                                            ? mac_system_preferred_language()
                                            : options_.system_language;
    ui_locale_ = mac_resolve_ui_locale(system_language, ui_locale_setting_);
  }

  // Resolve `{machine}.ini` before constructing the VM so that the M4-generated
  // `load_config()` runs before `new EMU()` boots the core machine.
  auto resolve_config_dir = [&]() -> std::string {
    if (!options_.machine_config_dir.empty()) return options_.machine_config_dir;
    const std::size_t slash = options_.config_path.find_last_of('/');
    if (slash != std::string::npos) {
      return options_.config_path.substr(0, slash);
    }
    return std::string();
  };
  machine_ini_path_.clear();
  if (!options_.machine_config_path.empty()) {
    machine_ini_path_ = options_.machine_config_path;
  } else if (!config_.machine.empty()) {
    machine_ini_path_ = mac_menu_config_path(resolve_config_dir(), config_.machine);
  }
  init_trace_.push_back(MacInitStep::Config);

  // 2. The VM.
  set_mac_vm_startup_config_path(machine_ini_path_);
  auto vm = create_mac_vm();
  set_mac_vm_startup_config_path(std::string());
  if (!vm.status.ok()) return vm.status;
  if (!vm.value.has_value()) {
    return {Status::Unsupported, "the VM module returned no VM"};
  }
  vm_ = std::move(*vm.value);
  vm_config_ = dynamic_cast<IMacVmConfig*>(vm_.get());
  vm_memory_ = dynamic_cast<IMacVmMemory*>(vm_.get());
  vm_semantic_ = dynamic_cast<IMacVmSemantic*>(vm_.get());
  vm_raw_catalog_ = dynamic_cast<IMacVmRawCatalog*>(vm_.get());
  // TEM-0229: the VBlank seam of the VM (the observation of the guest
  // vertical-blank edge). The seam is optional: a backend without it keeps
  // the behaviour of the mailbox exactly as it was.
  vm_vblank_ = dynamic_cast<IMacVmVBlank*>(vm_.get());
  vm_control_ = dynamic_cast<IMacVmControl*>(vm_.get());
  vm_media_ = dynamic_cast<IMacVmMedia*>(vm_.get());
  vm_sound_ = dynamic_cast<IMacVmSound*>(vm_.get());
  if (machine_ini_path_.empty() && vm_config_ != nullptr) {
    if (!vm_config_->config_file_path().empty()) {
      machine_ini_path_ = vm_config_->config_file_path();
    } else if (!vm_config_->config_name().empty() &&
               (!options_.machine_config_dir.empty() || !options_.config_path.empty())) {
      machine_ini_path_ =
          mac_menu_config_path(resolve_config_dir(), vm_config_->config_name());
      const Status loaded = vm_config_->load_core_config(machine_ini_path_);
      if (!loaded.ok()) return loaded;
    }
  }
  // The machine ini is authoritative if it differs from --config. A missing
  // key inherits the launcher's priority rather than forcing a new value.
  if (!machine_ini_path_.empty() && machine_ini_path_ != options_.config_path) {
    config_.has_process_nice = false;
    struct stat st {};
    if (::stat(machine_ini_path_.c_str(), &st) == 0) {
      MacShellConfig machine_config{};
      const Status loaded = load_mac_shell_config(machine_ini_path_, &machine_config, &error);
      if (!loaded.ok()) return loaded;
      config_.host_pad_assignments = machine_config.host_pad_assignments;
      config_.has_process_nice = machine_config.has_process_nice;
      config_.process_nice = machine_config.process_nice;
      // The window scale (TEM-0193) is a Mac setting of the machine ini too:
      // a machine ini that names a scale owns it.
      if (machine_config.has_window_scale) {
        config_.window_scale = machine_config.window_scale;
        config_.has_window_scale = true;
      }
      if (machine_config.has_stretch_mode) {
        config_.stretch_mode = machine_config.stretch_mode;
        config_.has_stretch_mode = true;
      }
    }
  }
  if (config_.has_process_nice) {
    const Status applied = apply_process_nice(config_.process_nice);
    if (!applied.ok()) {
      // Do not falsely display the saved request as the OS's actual value.
      std::fprintf(stderr, "mac_shell: saved process priority not applied: %s\n",
                   applied.detail.c_str());
    }
  }
  init_trace_.push_back(MacInitStep::Vm);

  // TEM-0308: initialize board_view for ONE_BOARD_MICRO_COMPUTER targets so
  // board assets and dynamic VM regions are composited through board_view.
  if (vm_->is_one_board_computer()) {
    std::string variant = vm_->board_variant_name();
    if (variant.empty()) variant = config_.machine;
    board_view_.reset(new MacBoardViewLayer());
    const Status board_status =
        board_view_->initialize(variant, home_folder_, vm_.get());
    if (!board_status.ok()) {
      board_view_error_ = board_status.detail;
      std::fprintf(stderr, "mac_shell: board_view init failed for %s: %s\n",
                   variant.c_str(), board_view_error_.c_str());
    }
  }
  IMacFrameProvider* active_frame_provider =
      (board_view_ != nullptr && board_view_->ready())
          ? static_cast<IMacFrameProvider*>(board_view_.get())
          : static_cast<IMacFrameProvider*>(vm_.get());
  IVmFrameSource* active_frame_source =
      (board_view_ != nullptr && board_view_->ready())
          ? static_cast<IVmFrameSource*>(board_view_.get())
          : static_cast<IVmFrameSource*>(vm_.get());

  // 3. The render chain.
  const std::uint32_t width = window_width();
  const std::uint32_t height = window_height();
  MacSwitchDeps deps;
  deps.frames = active_frame_provider;
  deps.continuity = &continuity_;
  deps.screen = &screen_;
  if (render_backend_requested_ == "metal") {
    deps.initial_backend = BackendRequest{false, BackendId::Metal};
  } else if (render_backend_requested_ == "coregraphics") {
    deps.initial_backend = BackendRequest{false, BackendId::CoreGraphicsQuartz};
  } else if (render_backend_requested_ == "direct") {
    deps.initial_backend = BackendRequest{false, BackendId::Direct};
  } else {
    deps.initial_backend = BackendRequest{true, std::nullopt};
  }
  auto chain = MacRenderSwitch::create(width, height, deps, &error);
  if (!chain.status.ok()) {
    if (!error.empty()) return {chain.status.code, error};
    return chain.status;
  }
  if (!chain.value.has_value()) {
    return {Status::NoRenderableBackend,
            "the render chain of the Mac version could not be opened"};
  }
  chain_ = std::move(*chain.value);

  ScreenConfig screen_config;
  screen_config.source = active_frame_source;
  // TEM-0194: the surface of the render chain always mirrors the content of
  // the window, so the mode of the screen is always the mode of the window.
  // The native fullscreen of macOS enlarges the window, and the resize of
  // the window follows the ordinary path of the resize; the placement of the
  // screen of the machine inside the surface belongs to the stretch mode.
  screen_config.mode = WindowMode::Window;
  // TEM-0195: apply persisted stretch mode from [mac] stretch_mode.
  screen_config.fullscreen_stretch = stretch_mode();
  screen_config.host_window_width = width;
  screen_config.host_window_height = height;
  layout_policy_ = make_default_layout_policy();
  surface_policy_ = MacSurfacePolicy{};
  surface_policy_.retina_scale = options_.backing_scale > 0 ? options_.backing_scale : 1u;
  filter_settings_ = FilterSettings{};
  filter_settings_.color_vision = to_string(MacColorVisionMode::C);
  screen_config.apply_layout = true;
  screen_config.layout_policy = layout_policy_;
  screen_config.surface_policy = surface_policy_;
  screen_config.file_icon_count = options_.file_icon_count;
  screen_config.system_icon_count = options_.system_icon_count;
  // The menu of the emulator.  The menu is optional: when the font of the
  // menu cannot be read, the shell keeps running without it and the reason
  // is kept for the report of the host.
  menu_error_.clear();
  menu_.reset();
  menu_actions_.reset();
  bool machine_ini_existed = false;
  if (!machine_ini_path_.empty()) {
    struct stat st {};
    machine_ini_existed = (::stat(machine_ini_path_.c_str(), &st) == 0);
  }
  menu_actions_ = MacMenuActions::create(machine_ini_path_, vm_config_,
                                          &mac_menu_nodes_per_machine(config_.machine));
  if (menu_actions_) {
    const auto& mc = menu_actions_->config();
    filter_settings_.effect = host_effect(mc.shader_type);
    screen_config.superimpose = mc.shader_superimpose;
  }
  filter_settings_.sampling = display_filter();
  screen_config.filter_settings = filter_settings_;
  if (menu_actions_ != nullptr && machine_ini_existed) {
    const auto loaded_policy = make_layout_policy_from_menu_config(menu_actions_->config());
    if (loaded_policy.status.ok() && loaded_policy.value.has_value()) {
      layout_policy_ = *loaded_policy.value;
      screen_config.layout_policy = layout_policy_;
      surface_policy_.safe_inset_left = menu_actions_->config().screen_left_margin;
      surface_policy_.safe_inset_right = menu_actions_->config().screen_right_margin;
      screen_config.surface_policy = surface_policy_;
    }
  }
  if (config_.menu_enabled) {
    // Share the Japanese base and all locale additions so switching language
    // needs neither a new atlas nor a rebuild of the canvas tree.
    // TEM-0242: the font of the menu lives inside the bundle; a relative
    // path is resolved against the resources of the bundle, so the app needs
    // no file of the checkout to draw its menu.
    auto menu = MacMenuController::create(mac_bundle_resource_path(config_.menu_font_path), "",
                                          static_cast<std::int32_t>(config_.menu_pixel_size),
                                          config_.machine);
    if (menu.status.ok() && menu.value.has_value()) {
      menu_ = std::move(*menu.value);
      dump_menu_of_machine(config_.machine, menu_.get());
    } else {
      menu_error_ = menu.status.detail;
    }
  }
  default_menu_target_.reset(new DefaultMenuActionTarget(this));
  if (menu_ != nullptr && menu_actions_ != nullptr) {
    MacMenuActions* actions = menu_actions_.get();
    menu_->set_state_hook([actions, this](const std::string& command, bool* radio) {
      bool enabled = true;
      bool checked = false;
      bool hook_radio = false;
      if (query_process_nice_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_display_filter_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_stretch_mode_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_fullscreen_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_draw_method_state(command, &enabled, &checked, &hook_radio,
                                  nullptr)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_ui_locale_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (query_sleep_inhibit_state(command, &enabled, &checked, &hook_radio)) {
        if (radio != nullptr) *radio = hook_radio;
        return checked;
      }
      if (radio != nullptr) *radio = actions->engine().is_radio(command);
      return actions->checked(command);
    });
    // The kind of the items of the menu: the state hook reports the state of
    // an item (checked and radio), but it cannot tell an unchecked check item
    // from a command, so the kind is asked to the engine of the semantics.
    // The kinds follow the origin of the Windows reference: a radio group is
    // a single selection and a check item is a multiple selection.
    menu_->set_item_kind_hook(
        [actions](const std::string& command, neo::mac::MacMenuItemKind* kind) {
          if (kind == nullptr) return false;
          if (command == "display_filter_bilinear" ||
              command == "display_filter_nearest" ||
              command.rfind("stretch_mode_", 0) == 0 ||
              process_nice_for_command(command, nullptr) ||
              command.rfind("draw_method_", 0) == 0 ||
              command.rfind("ui_locale_", 0) == 0 ||
              // TEM-0256: the left and the right margin of the screen are
              // radio items (the value of the configuration selects the
              // member, exactly like the top and the bottom margin).
              command.rfind("screen_left_margin_", 0) == 0 ||
              command.rfind("screen_right_margin_", 0) == 0) {
            *kind = neo::mac::MacMenuItemKind::kRadio;
            return true;
          }
          if (command == "sleep_inhibit_toggle") {
            *kind = neo::mac::MacMenuItemKind::kCheck;
            return true;
          }
          // TEM-0194: the Fullscreen item of the Display popup is a check
          // item (the tick shows that the window is in the fullscreen).
          if (command == "fullscreen_toggle") {
            *kind = neo::mac::MacMenuItemKind::kCheck;
            return true;
          }
          // TEM-0256: the maximize toggle of the Host > Screen area is a
          // check item (the tick shows that the maximized rendering is on).
          if (command == "screen_maximize_toggle") {
            *kind = neo::mac::MacMenuItemKind::kCheck;
            return true;
          }
          const neo::MenuActionSpec* spec = actions->engine().find(command);
          if (spec == nullptr) return false;
          switch (spec->kind) {
            case neo::MenuActionKind::kRadio:
              *kind = neo::mac::MacMenuItemKind::kRadio;
              return true;
            case neo::MenuActionKind::kCheck:
              *kind = (spec->rule == neo::MenuCheckRule::kCycle)
                          ? neo::mac::MacMenuItemKind::kSelect
                          : neo::mac::MacMenuItemKind::kCheck;
              return true;
            case neo::MenuActionKind::kCommand:
            case neo::MenuActionKind::kUnsupported:
              break;
          }
          *kind = neo::mac::MacMenuItemKind::kCommand;
          return true;
        });
    menu_->set_click_hook([this](const std::string& command) {
      const Status status = invoke_menu_command(command, nullptr);
      // File pickers keep their existing handoff: dismiss the menu after
      // invoking Open/Recent/Create, including synchronous external pickers.
      // Other commands (notably RESET/NMI and media eject/transport) stay open.
      const auto media_command = parse_media_menu_command(command);
      const bool opens_picker = media_command.has_value() &&
          (media_command->action == MacMediaMenuAction::Open ||
           media_command->action == MacMediaMenuAction::Recent);
      if (menu_ != nullptr &&
          (opens_picker || parse_blank_floppy_menu_command(command).has_value() ||
           parse_blank_hard_disk_menu_command(command).has_value() ||
           (media_ != nullptr && media_->picker_open()))) {
        menu_->cancel();
      }
      if (!status.ok() && process_nice_for_command(command, nullptr)) {
        std::fprintf(stderr, "mac_shell: process priority: %s\n", status.detail.c_str());
        show_toast("Priority failed: " + status.detail);
      }
    });
  }
  state_.reset();
  if (auto* vm_state = dynamic_cast<IMacVmState*>(vm_.get())) {
    auto created_state =
        MacStateController::create(vm_state, active_frame_provider, MacStateOptions{});
    if (created_state.status.ok() && created_state.value.has_value()) {
      state_ = std::move(*created_state.value);
    }
  }
  gui_overlay_ = std::make_shared<GuiOverlayState>();
  gui_overlay_->shell = this;
  gui_overlay_->menu = menu_.get();
  gui_overlay_->media = media_.get();
  gui_overlay_->state = state_.get();
  gui_overlay_->quit_confirmation = &quit_confirmation_;
  gui_overlay_->home_wizard = &home_wizard_;
  // TEM-0291: the in-app dialogs of the Host > Input items.
  gui_overlay_->screen_margin_dialog = &screen_margin_dialog_;
  gui_overlay_->mouse_settings_dialog = &mouse_settings_dialog_;
  gui_overlay_->volume_dialog = &volume_dialog_;
  gui_overlay_->font_dialog = &font_dialog_;
  gui_overlay_->pad_assignment_dialog = &pad_assignment_dialog_;
  gui_overlay_->joy_to_key_dialog = &joy_to_key_dialog_;
  gui_overlay_->joystick_dialog = &joystick_dialog_;
  gui_overlay_->ui_locale = &ui_locale_;
  if (media_ != nullptr) {
    media_->set_ui_locale(ui_locale_);
  }
  if (menu_ == nullptr) {
    auto atlas = MacFontAtlas::build(mac_bundle_resource_path(config_.menu_font_path),
                                     mac_shared_menu_charset(),
                                     static_cast<std::int32_t>(config_.menu_pixel_size));
    if (atlas.status.ok() && atlas.value.has_value()) gui_overlay_->quit_atlas = *atlas.value;
  }
  gui_overlay_->screen = &screen_;
  refresh_menu_hooks();
  auto overlay = gui_overlay_;
  screen_config.gui_provider = [overlay](Generation generation) {
    return overlay->draw(generation);
  };
  screen_config.visual_state_hash = [this]() {
    return this->visual_state_hash();
  };

  const Status configured = chain_->configure_screen(&screen_config);
  if (!configured.ok()) return configured;
  const Status screen_status = screen_.initialize(screen_config);
  if (!screen_status.ok()) return screen_status;
  (void)screen_.update_layout();

  // 4. The stepper: the step based main loop of the Mac version.
  //
  // The stepper is the whole main loop of one frame. It owns no loop: the
  // display synchronization of the host calls its step once per tick.
  step_vm_ = std::unique_ptr<IMacStepVm>(new MacStepVmAdapter(vm_.get()));
  step_presenter_ = std::unique_ptr<IMacStepPresenter>(new MacStepPresenterAdapter(&screen_));
  device_catalog_.reset();
  if (vm_semantic_ != nullptr) {
    MacDeviceCatalogOptions cat_opts;
    cat_opts.machine_key = vm_semantic_->semantic_machine_key();
    cat_opts.generation = vm_semantic_->semantic_generation();
    auto created_catalog = MacDeviceCatalogController::create(vm_semantic_, cat_opts);
    if (created_catalog.status.ok() && created_catalog.value.has_value()) {
      device_catalog_ = std::move(*created_catalog.value);
    }
  }
  raw_catalog_ = MacRawCatalogController::create(vm_raw_catalog_);
  observe_.reset();
  {
    MacObserveOptions obs_opts;
    obs_opts.machine_key = MachineKey{"mac", config_.machine.empty() ? "x1turbo" : config_.machine, "default"};
    if (vm_semantic_ != nullptr) {
      obs_opts.semantic_provider = vm_semantic_->semantic_provider();
      obs_opts.semantic_generation = vm_semantic_->semantic_generation();
    }
    auto created_observe =
        MacObserveController::create(vm_memory_, active_frame_provider, obs_opts);
    if (created_observe.status.ok() && created_observe.value.has_value()) {
      observe_ = std::move(*created_observe.value);
      bind_presented_screenshot_reader();
    }
  }
  control_plane_.reset();
  {
    auto created_cp = MacControlPlane::create(vm_memory_, MacControlPlaneOptions{});
    if (created_cp.status.ok() && created_cp.value.has_value()) {
      control_plane_ = std::move(*created_cp.value);
    }
  }
  // TEM-0229: the VBlank acquisition controller of the control plane.
  vblank_.reset();
  if (vm_vblank_ != nullptr) {
    auto created_vblank = MacVBlankController::create(
        vm_vblank_, vm_raw_catalog_, observe_.get(), control_plane_.get());
    if (created_vblank.status.ok() && created_vblank.value.has_value()) {
      vblank_ = std::move(*created_vblank.value);
    }
  }
  if (vblank_ != nullptr) {
    if (raw_catalog_ != nullptr) raw_catalog_->set_vblank_controller(vblank_.get());
    if (observe_ != nullptr) observe_->set_vblank_controller(vblank_.get());
  }
  control_.reset();
  if (vm_control_ != nullptr) {
    // TEM-0291: the joystick to key configuration of the machine reaches the
    // input layer here, so the conversion of the joypad into key input is
    // live from the first frame.
    MacControlOptions control_options;
    control_options.joy_to_key = joy_to_key_config();
    auto created_ctrl = MacControlController::create(vm_control_, vm_memory_, control_options);
    if (created_ctrl.status.ok() && created_ctrl.value.has_value()) {
      control_ = std::move(*created_ctrl.value);
      bind_control_mouse_handlers();
      if (menu_actions_ != nullptr && menu_actions_->config().mouse_enabled) {
        (void)set_mouse_enabled(true, /*persist=*/false);
      }
    }
  }
  if (!owned_joystick_connection_) {
    if (host_pad_ports() > 0) {
      auto physical = std::make_unique<MacHostPads>();
      physical_pads_ = physical.get();
      owned_joystick_connection_ = std::move(physical);
    } else {
      owned_joystick_connection_ = std::make_unique<MacJoystickConnectionNone>();
    }
  }
  if (joystick_connection_ == nullptr) joystick_connection_ = owned_joystick_connection_.get();
  joystick_connected_ = joystick_connection_->connected();
  if (!mac_pad_assignments_parse(config_.host_pad_assignments,host_pad_ports(),&pad_assignments_))
    pad_assignments_.assign(host_pad_ports(),"auto");
  observed_pad_ids_.clear();
  pad_assignment_dialog_.close();
  host_pad_toast_.clear();
  common_ops_.reset();
  {
    auto created_ops = MacCommonOpsController::create(this);
    if (created_ops.status.ok() && created_ops.value.has_value()) {
      common_ops_ = std::move(*created_ops.value);
    }
  }
  step_hooks_bridge_.reset(new StepHooksBridge());
  step_hooks_bridge_->shell = this;
  step_hooks_bridge_->control_plane = control_plane_.get();
  step_hooks_bridge_->common_ops = common_ops_.get();
  step_hooks_bridge_->media_control = media_control_.get();
  step_hooks_bridge_->control = control_.get();
  step_hooks_bridge_->device_catalog = device_catalog_.get();
  step_hooks_bridge_->observe = observe_.get();
  step_hooks_bridge_->raw_catalog = raw_catalog_.get();
  step_hooks_bridge_->vblank = vblank_.get();
  step_hooks_bridge_->user_hooks = options_.hooks;

  MacStepper::Deps stepper_deps;
  stepper_deps.vm = step_vm_.get();
  stepper_deps.presenter = step_presenter_.get();
  stepper_deps.clock = options_.clock;
  stepper_deps.hooks = step_hooks_bridge_.get();
  stepper_deps.idle_skip_present = true;
  stepper_ = std::unique_ptr<MacStepper>(new MacStepper(stepper_deps));

  // 5. Sound wiring (TEM-0134): connect MacSound + CoreAudioDevice to the
  // VM's ISoundSource and start output at launch when the sound factories are
  // linked (legacy targets that omit osd_sound.cpp skip gracefully).
  sound_.reset();
  owned_audio_device_.reset();
  sound_muted_ = false;
  sound_error_.clear();
  if (vm_sound_ != nullptr && vm_sound_->sound_source() != nullptr) {
    auto created_sound = create_mac_sound();
    IAudioDevice* device = options_.audio_device;
    if (device == nullptr) {
      owned_audio_device_ = create_mac_audio_device();
      device = owned_audio_device_.get();
    }
    if (created_sound != nullptr && device != nullptr) {
      SoundConfig sound_cfg;
      sound_cfg.source = vm_sound_->sound_source();
      sound_cfg.device = device;
      const std::uint32_t rate = vm_sound_->sound_sample_rate();
      const std::uint32_t chunk = vm_sound_->sound_chunk_frames();
      sound_cfg.sample_rate = rate > 0 ? rate : 48000u;
      sound_cfg.chunk_frames = chunk > 0 ? chunk : 1024u;
      sound_cfg.device_buffer_frames =
          sound_cfg.chunk_frames < 1024u ? sound_cfg.chunk_frames : 1024u;
      sound_cfg.buffer_frames =
          sound_cfg.chunk_frames * 2u > 8192u ? sound_cfg.chunk_frames * 2u : 8192u;
      sound_cfg.muted = false;
      const Status sound_init = created_sound->initialize(sound_cfg);
      if (sound_init.ok()) {
        sound_ = std::move(created_sound);
        vm_sound_->attach_sound_sink(sound_.get());
        const Status started = sound_->start_sound();
        if (!started.ok()) {
          sound_error_ = started.detail;
        }
      } else {
        sound_error_ = sound_init.detail;
        owned_audio_device_.reset();
      }
    }
  }

  init_trace_.push_back(MacInitStep::Render);
  initialized_ = true;

  // TEM-0241: the home folder wizard of the app's own GUI.
  //
  // The wizard is the app's own GUI: it is drawn into the overlay of the
  // canvas and it is driven by the keys and the pointer of the host.  When
  // the ini does not record a home that is still there, the wizard asks the
  // user for one; when the home is known, the files of the machine are
  // checked and the guidance for the missing ROM/FONT files is drawn by the
  // same wizard.
  if (!options_.home_ini_path.empty()) {
    std::string recorded;
    if (mac_home_resolve(options_.home_ini_path, &recorded)) {
      check_home_assets(recorded);
    } else {
      open_home_wizard();
    }
  }
  return Status{};
}

Status MacShell::step() {
  if (!initialized_) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  if (stepper_ == nullptr) {
    return {Status::InvalidArgument, "the shell has no stepper"};
  }
  // TEM-0231: the clock of the tap gestures.  A sequence of taps that has
  // waited long enough commits here (the config menu opens or the
  // configuration is undone).
  update_tap_gestures(toast_now_ms());
  poll_joystick_connection();
  if (dialog_paused()) return stepper_->service_control();
  // Sync live media mounted/loading states before stepping and presenting.
  if (media_ != nullptr) {
    media_->sync_icons();
    update_media_progress();
  }
  // The step of the stepper is the whole main loop of one frame: the VM is
  // driven, the frame boundary is crossed, the speed control decides whether
  // the frame is presented, and the control plane is served.
  const Status status = stepper_->step();
  if (!status.ok()) {
    last_error_ = status.detail;
    return status;
  }
  last_error_.clear();
  ++step_count_;
  return Status{};
}

Status MacShell::tick() {
  if (!initialized_) {
    return {Status::InvalidArgument, "the shell is not initialized"};
  }
  if (stepper_ == nullptr) {
    return {Status::InvalidArgument, "the shell has no stepper"};
  }
  // TEM-0231: the clock of the tap gestures (the mailbox run of the app
  // ticks the shell, not the stepper).
  update_tap_gestures(toast_now_ms());
  poll_joystick_connection();
  if (dialog_paused()) return stepper_->service_control();
  if (media_ != nullptr) {
    media_->sync_icons();
    update_media_progress();
  }
  const std::uint64_t frames_before = stepper_->frame_count();
  const Status status = stepper_->tick();
  if (!status.ok()) {
    last_error_ = status.detail;
    return status;
  }
  last_error_.clear();
  step_count_ += (stepper_->frame_count() - frames_before);
  return Status{};
}

MacMessageQueue* MacShell::inbox() {
  return stepper_ != nullptr ? &stepper_->inbox() : nullptr;
}

MacMessageQueue* MacShell::outbox() {
  return stepper_ != nullptr ? &stepper_->outbox() : nullptr;
}

MacSpeedMode MacShell::speed_mode() const {
  return stepper_ != nullptr ? stepper_->speed_mode() : MacSpeedMode::RealTime;
}

void MacShell::set_speed_mode(MacSpeedMode mode) {
  if (stepper_ != nullptr) stepper_->set_speed_mode(mode);
}

MacDriveMode MacShell::drive_mode() const {
  return stepper_ != nullptr ? stepper_->drive_mode() : MacDriveMode::FreeRun;
}

void MacShell::set_drive_mode(MacDriveMode mode) {
  if (stepper_ != nullptr) stepper_->set_drive_mode(mode);
}

void MacShell::request_drive_steps(std::uint64_t frames) {
  if (stepper_ != nullptr) stepper_->request_step(frames);
}

std::uint64_t MacShell::frame_count() const {
  return stepper_ != nullptr ? stepper_->frame_count() : 0;
}

std::uint64_t MacShell::skipped_frames() const {
  return stepper_ != nullptr ? stepper_->skipped_frames() : 0;
}

std::uint64_t MacShell::paced_skipped_ticks() const {
  return stepper_ != nullptr ? stepper_->paced_skipped_ticks() : 0;
}

std::uint64_t MacShell::idle_skipped_presents() const {
  return stepper_ != nullptr ? stepper_->idle_skipped_presents() : screen_.idle_skipped_presents();
}

std::uint64_t MacShell::virtual_ms() const {
  return stepper_ != nullptr ? stepper_->virtual_ms() : 0;
}

std::uint64_t MacShell::virtual_us() const {
  return stepper_ != nullptr ? stepper_->virtual_us() : 0;
}

Status MacShell::save_machine_config() {
  if (machine_ini_path_.empty()) {
    return invalid("no machine configuration file path is bound");
  }
  if (menu_actions_ != nullptr) {
    return menu_actions_->save();
  }
  if (vm_config_ != nullptr) {
    return vm_config_->save_core_config(machine_ini_path_);
  }
  return Status{Status::Unsupported, "no machine configuration backend is active"};
}

void MacShell::set_ui_pointer_handler(UiPointerHandler handler) {
  ui_pointer_handler_ = std::move(handler);
}

// TEM-0231: a pointer event of the canvas from outside the window.
Status MacShell::handle_ui_pointer(const MacPointerEvent& event) {
  if (!ui_pointer_handler_) {
    return Status{Status::Unavailable, "the pointer of the canvas is not bound"};
  }
  return ui_pointer_handler_(event);
}

void MacShell::request_exit() {
  if (exit_requested_ || !quit_confirmation_.open()) return;
  if (quit_dialog_started_handler_) quit_dialog_started_handler_();
  mark_visual_dirty();
}

bool MacShell::handle_quit_confirmation_key(const MacHostKeyEvent& event) {
  const bool owned = quit_confirmation_.is_open() || quit_confirmation_.owns_key(event);
  if (!owned) return false;
  const MacQuitConfirmation::Result result = quit_confirmation_.key(event);
  if (result == MacQuitConfirmation::Result::Confirmed) {
    exit_requested_ = true;
    if (exit_handler_) exit_handler_();
  }
  mark_visual_dirty();
  return true;
}

bool MacShell::handle_quit_confirmation_pointer(const MacPointerEvent& event) {
  if (!quit_confirmation_.is_open()) return false;
  std::uint32_t width = 0, height = 0;
  if (!screen_.draw_size(&width, &height).ok()) return true;
  const Rect viewport{0, 0, static_cast<std::int32_t>(width),
                      static_cast<std::int32_t>(height)};
  const MacQuitConfirmation::Result result = quit_confirmation_.pointer(event, viewport);
  if (result == MacQuitConfirmation::Result::Confirmed) {
    exit_requested_ = true;
    if (exit_handler_) exit_handler_();
  }
  mark_visual_dirty();
  return true;
}

bool MacShell::handle_quit_confirmation_scroll(const MacScrollIntent& intent) {
  (void)intent;
  return quit_confirmation_.is_open();
}

// --- TEM-0291: the in-app dialogs of the Host > Input items ---------------

// The joystick to key configuration of the machine.
//
// The values are the ones of the core config (`use_joy_to_key`,
// `joy_to_key_type`, `joy_to_key_numpad5` and `joy_to_key_buttons`), read
// through the configuration port of the core, so the dialog and the input
// layer use the configuration of the machine and not a copy of it.
JoyToKeyConfig MacShell::joy_to_key_config() const {
  JoyToKeyConfig config;
  if (vm_config_ == nullptr) return config;
  std::int32_t value = 0;
  if (vm_config_->read_core_config_int("use_joy_to_key", &value)) {
    config.enabled = (value != 0);
  }
  if (vm_config_->read_core_config_int("joy_to_key_type", &value)) {
    config.type = value;
  }
  if (vm_config_->read_core_config_int("joy_to_key_numpad5", &value)) {
    config.numpad5 = (value != 0);
  }
  for (std::size_t index = 0; index < config.buttons.size(); ++index) {
    const std::string field = "joy_to_key_buttons_" + std::to_string(index);
    if (vm_config_->read_core_config_int(field, &value)) {
      config.buttons[index] = value;
    }
  }
  return config;
}

// The assignment of the buttons of a pad of the machine
// (`joy_buttons`, the shape the core reads, src/emu.cpp:1470-1495).
std::array<int, 16> MacShell::joystick_mapping(int pad) const {
  std::array<int, 16> buttons{};
  if (vm_config_ == nullptr || pad < 0 || pad > 7) return buttons;
  for (std::size_t index = 0; index < buttons.size(); ++index) {
    const std::string field =
        "joy_buttons_" + std::to_string(pad) + "_" + std::to_string(index);
    std::int32_t value = 0;
    if (vm_config_->read_core_config_int(field, &value)) {
      buttons[index] = value;
    }
  }
  return buttons;
}

std::uint64_t MacShell::joy_to_key_key_events() const {
  if (control_ == nullptr) return 0;
  const MacInput* input = control_->input();
  if (input == nullptr) return 0;
  return input->joy_to_key_key_events();
}

int MacShell::joy_to_key_last_key() const {
  if (control_ == nullptr) return -1;
  const MacInput* input = control_->input();
  if (input == nullptr) return -1;
  return input->joy_to_key_last_key();
}

// The legacy key codes the core holds pressed (the VM side).
std::vector<int> MacShell::vm_held_keys() const {
  std::vector<int> held;
  if (vm_control_ == nullptr) return held;
  for (int code = 1; code < 256; ++code) {
    if (vm_control_->vm_key_pressed(code)) held.push_back(code);
  }
  return held;
}

// Writes the joystick to key configuration of the machine.
//
// The values are written through the configuration port of the core and the
// file of the machine is written by the writer of the core, so the values
// land in the [Input] section of the ini (`UseJoyToKey`, `JoyToKeyType`,
// `JoyToKeyNumPad5` and `JoyToKeyButtons1..16`, src/config.cpp:661-674).
Status MacShell::apply_joy_to_key_config(const JoyToKeyConfig& config) {
  if (vm_config_ == nullptr) {
    return Status{Status::Unavailable, "the machine has no configuration port"};
  }
  (void)vm_config_->write_core_config_int("use_joy_to_key", config.enabled ? 1 : 0);
  (void)vm_config_->write_core_config_int("joy_to_key_type", config.type);
  (void)vm_config_->write_core_config_int("joy_to_key_numpad5", config.numpad5 ? 1 : 0);
  for (std::size_t index = 0; index < config.buttons.size(); ++index) {
    (void)vm_config_->write_core_config_int("joy_to_key_buttons_" + std::to_string(index),
                                            config.buttons[index]);
  }
  const Status applied = vm_config_->apply_core_config();
  if (!applied.ok()) return applied;
  if (menu_actions_ != nullptr) {
    const Status saved = menu_actions_->save();
    if (!saved.ok()) return saved;
  }
  // The input layer follows the configuration of the machine, so the
  // conversion of the joypad uses the values that were just written.
  if (control_ != nullptr) {
    const Status pushed = control_->set_joy_to_key(config);
    if (!pushed.ok()) return pushed;
  }
  mark_visual_dirty();
  return Status{};
}

// Writes the assignment of the buttons of a pad of the machine.
//
// The values land in the [Input] section of the ini of the machine
// (`JoyButtonsEx{pad}_{button}`, src/config.cpp:661-667).
Status MacShell::apply_joystick_mapping(int pad, const std::array<int, 16>& buttons) {
  if (vm_config_ == nullptr) {
    return Status{Status::Unavailable, "the machine has no configuration port"};
  }
  if (pad < 0 || pad > 7) {
    return Status{Status::InvalidArgument, "the index of the pad is out of range"};
  }
  for (std::size_t index = 0; index < buttons.size(); ++index) {
    (void)vm_config_->write_core_config_int(
        "joy_buttons_" + std::to_string(pad) + "_" + std::to_string(index),
        buttons[index]);
  }
  const Status applied = vm_config_->apply_core_config();
  if (!applied.ok()) return applied;
  if (menu_actions_ != nullptr) {
    const Status saved = menu_actions_->save();
    if (!saved.ok()) return saved;
  }
  mark_visual_dirty();
  return Status{};
}

Status MacShell::open_joy_to_key_dialog() {
  if (joy_to_key_dialog_.is_open()) return Status{};
  if (!joy_to_key_dialog_.open(joy_to_key_config())) {
    return Status{Status::Unavailable, "the dialog of the joypad to key is open"};
  }
  mark_visual_dirty();
  return Status{};
}

Status MacShell::open_joystick_dialog(int pad) {
  if (joystick_dialog_.is_open()) return Status{};
  if (pad < 0 || pad > 7) {
    return Status{Status::InvalidArgument, "the index of the pad is out of range"};
  }
  if (!joystick_dialog_.open(pad, joystick_mapping(pad))) {
    return Status{Status::Unavailable, "the dialog of the joypad is open"};
  }
  mark_visual_dirty();
  return Status{};
}

Status MacShell::finish_screen_margin_dialog(MacScreenMarginDialog::Result result) {
  if (!screen_margin_dialog_.is_open()) return Status{Status::Unavailable, "screen margin dialog is closed"};
  Status status{};
  if (result == MacScreenMarginDialog::Result::Cancel) screen_margin_dialog_.close();
  if (result == MacScreenMarginDialog::Result::Commit) {
    status = screen_margin_dialog_.commit(menu_actions_->config(),
        [this]() { return apply_menu_layout_config(); },
        [this]() { return menu_actions_->save(); });
  }
  if (!screen_margin_dialog_.is_open() && menu_ != nullptr) menu_->set_visible(true);
  mark_visual_dirty();
  return status;
}

Status MacShell::finish_font_dialog(MacFontDialog::Result result) {
  if (!font_dialog_.is_open()) return {Status::Unavailable, "Font dialog is closed"};
  const auto fail = [&](Status status) {
    font_dialog_.show_error();
    mark_visual_dirty();
    std::fprintf(stderr, "mac_shell: font selection: %s\n", status.detail.c_str());
    return status;
  };
  if (result == MacFontDialog::Result::Commit) {
    const auto* choice = font_dialog_.choice();
    if (choice == nullptr || menu_ == nullptr || gui_overlay_ == nullptr)
      return fail({Status::Unavailable, "No compatible bundled font"});
    if (choice->path != config_.menu_font_path) {
      // Prepare both glyph metrics and the live texture before persisting.
      // On any failure the current config, atlas and menu remain unchanged.
      auto built = MacFontAtlas::build(mac_bundle_resource_path(choice->path),
          mac_shared_menu_charset(), static_cast<std::int32_t>(config_.menu_pixel_size));
      if (!built.status.ok()) return fail(built.status);
      if (!built.value) return fail({Status::Unavailable, "New font atlas is empty"});
      const auto& font = **built.value;
      const ImageView image{PixelFormat::Rgba8888, font.width(), font.height(),
          font.width() * 4, Bytes{font.pixels().data(), font.pixels().size()}};
      const auto uploaded = screen_.upload_texture(image);
      if (!uploaded.status.ok()) return fail(uploaded.status);
      if (!uploaded.value) return fail({Status::Unavailable, "New font texture is empty"});
      const auto before = config_.menu_font_path;
      config_.menu_font_path = choice->path;
      const auto saved = save_shell_config();
      if (!saved.ok()) {
        config_.menu_font_path = before;
        screen_.release_gui_texture(*uploaded.value);
        return fail(saved);
      }
      if (gui_overlay_->atlas_generation == screen_.generation())
        screen_.release_gui_texture(gui_overlay_->atlas);
      menu_->replace_atlas(std::move(*built.value));
      gui_overlay_->atlas = *uploaded.value;
      gui_overlay_->atlas_generation = screen_.generation();
      ++font_atlas_switches_;
    }
  }
  if (result != MacFontDialog::Result::None) {
    font_dialog_.close();
    if (menu_ != nullptr) menu_->set_visible(true);
  }
  mark_visual_dirty();
  return {};
}

Status MacShell::finish_volume_dialog(MacVolumeDialog::Result result) {
  if (!volume_dialog_.is_open()) return {Status::Unavailable, "Volume dialog is closed"};
  Status status{};
  if (result == MacVolumeDialog::Result::Cancel) volume_dialog_.close();
  if (result == MacVolumeDialog::Result::Commit) {
    if (vm_sound_ == nullptr || vm_config_ == nullptr)
      return {Status::Unavailable, "Machine sound config backend unavailable"};
    status = volume_dialog_.commit(*vm_sound_, [this](const auto& values) {
      return mac_save_volume_ini(*vm_config_, machine_ini_path_, values);
    });
  }
  if (!volume_dialog_.is_open() && menu_ != nullptr) menu_->set_visible(true);
  mark_visual_dirty();
  return status;
}

Status MacShell::finish_mouse_settings_dialog(MacMouseSettingsDialog::Result result) {
  if (!mouse_settings_dialog_.is_open()) return Status{Status::Unavailable, "mouse settings dialog is closed"};
  Status status{};
  if (result == MacMouseSettingsDialog::Result::Cancel) mouse_settings_dialog_.close();
  if (result == MacMouseSettingsDialog::Result::Commit) {
    status = mouse_settings_dialog_.commit(menu_actions_->config(),
        []() { return Status{}; },
        [this]() { return menu_actions_->save(); });
  }
  if (!mouse_settings_dialog_.is_open() && menu_ != nullptr) menu_->set_visible(true);
  mark_visual_dirty();
  return status;
}

bool MacShell::handle_input_dialog_key(const MacHostKeyEvent& event) {
  if (pad_assignment_dialog_.is_open()) {
    (void)finish_pad_assignment_dialog(pad_assignment_dialog_.key(event,host_pads())); return true;
  }
  if (font_dialog_.is_open()) {
    (void)finish_font_dialog(font_dialog_.key(event)); return true;
  }
  if (volume_dialog_.is_open()) {
    (void)finish_volume_dialog(volume_dialog_.key(event)); return true;
  }
  if (mouse_settings_dialog_.is_open()) {
    (void)finish_mouse_settings_dialog(mouse_settings_dialog_.key(event)); return true;
  }
  if (screen_margin_dialog_.is_open()) {
    (void)finish_screen_margin_dialog(screen_margin_dialog_.key(event));
    return true;
  }
  if (joy_to_key_dialog_.is_open()) {
    const bool owned = joy_to_key_dialog_.owns_key(event);
    const MacJoyToKeyDialog::Result result = joy_to_key_dialog_.key(event);
    if (result == MacJoyToKeyDialog::Result::Committed) {
      const Status applied = apply_joy_to_key_config(joy_to_key_dialog_.config());
      if (!applied.ok()) return true;
    }
    if (owned || event.phase == KeyPhase::Down || result != MacJoyToKeyDialog::Result::None) mark_visual_dirty();
    return true;
  }
  if (joystick_dialog_.is_open()) {
    const bool owned = joystick_dialog_.owns_key(event);
    const MacJoystickDialog::Result result = joystick_dialog_.key(event);
    if (result == MacJoystickDialog::Result::Committed) {
      const Status applied =
          apply_joystick_mapping(joystick_dialog_.pad(), joystick_dialog_.buttons());
      if (!applied.ok()) return true;
    }
    if (owned || event.phase == KeyPhase::Down || result != MacJoystickDialog::Result::None) mark_visual_dirty();
    return true;
  }
  return false;
}

bool MacShell::handle_input_dialog_pointer(const MacPointerEvent& event) {
  std::uint32_t width = 0, height = 0;
  if (!screen_.draw_size(&width, &height).ok()) return true;
  const Rect viewport{0, 0, static_cast<std::int32_t>(width),
                      static_cast<std::int32_t>(height)};
  if (pad_assignment_dialog_.is_open()) {
    (void)finish_pad_assignment_dialog(pad_assignment_dialog_.pointer(event,viewport,host_pads()));
    return true;
  }
  if (font_dialog_.is_open()) {
    (void)finish_font_dialog(font_dialog_.pointer(event, viewport)); return true;
  }
  if (volume_dialog_.is_open()) {
    (void)finish_volume_dialog(volume_dialog_.pointer(event, viewport)); return true;
  }
  if (mouse_settings_dialog_.is_open()) {
    (void)finish_mouse_settings_dialog(mouse_settings_dialog_.pointer(event, viewport)); return true;
  }
  if (screen_margin_dialog_.is_open()) {
    (void)finish_screen_margin_dialog(screen_margin_dialog_.pointer(event, viewport));
    return true;
  }
  if (joy_to_key_dialog_.is_open()) {
    const MacJoyToKeyDialog::Result result = joy_to_key_dialog_.pointer(event, viewport);
    if (result == MacJoyToKeyDialog::Result::Committed) {
      (void)apply_joy_to_key_config(joy_to_key_dialog_.config());
    }
    mark_visual_dirty();
    return true;
  }
  if (joystick_dialog_.is_open()) {
    const MacJoystickDialog::Result result = joystick_dialog_.pointer(event, viewport);
    if (result == MacJoystickDialog::Result::Committed) {
      (void)apply_joystick_mapping(joystick_dialog_.pad(), joystick_dialog_.buttons());
    }
    mark_visual_dirty();
    return true;
  }
  return false;
}

bool MacShell::handle_input_dialog_scroll(const MacScrollIntent& intent) {
  if (pad_assignment_dialog_.is_open()) {
    pad_assignment_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (font_dialog_.is_open()) {
    font_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (volume_dialog_.is_open()) {
    volume_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (mouse_settings_dialog_.is_open()) {
    mouse_settings_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (screen_margin_dialog_.is_open()) {
    screen_margin_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (joy_to_key_dialog_.is_open()) {
    joy_to_key_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  if (joystick_dialog_.is_open()) {
    joystick_dialog_.scroll(intent.dy); mark_visual_dirty(); return true;
  }
  return false;
}

// --- TEM-0241: the home folder wizard of the app's own GUI ---------------

namespace {

// Fills the {token} of a UI string.  Every occurrence of the token is
// filled (the explanation of the first run names the machine twice).
std::string home_fill_token(std::string text, const std::string& token,
                            const std::string& value) {
  if (token.empty()) return text;
  std::size_t at = text.find(token);
  while (at != std::string::npos) {
    text.replace(at, token.size(), value);
    at = text.find(token, at + value.size());
  }
  return text;
}

// TEM-0245: the log of the guidance.  The line names the files the machine
// still needs, so the guidance is observable outside the GUI as well (the
// prefix "required files are missing" is the line the checks of TEM-0246
// read).
void log_missing_assets(const MacAssetsCheck& check) {
  std::string names;
  for (const std::string& file : check.missing_files) {
    if (!names.empty()) names += " ";
    names += file;
  }
  std::fprintf(stderr, "mac_shell: required files are missing: %s%s%s\n",
               check.error.c_str(), names.empty() ? "" : ": ", names.c_str());
}

}  // namespace

void MacShell::set_home_wizard_context(const HomeWizardContext& context) {
  home_context_ = context;
  home_wizard_.set_row_provider([this]() { return home_wizard_rows(); });
  home_wizard_.set_label_provider(
      [this](MacHomeWizard::RowKind kind, const std::string& path) {
        return home_wizard_label(kind, path);
      });
  refresh_home_wizard_title();
}

// The title of the wizard names the machine.  The locale of the shell is
// resolved during the initialization path, so the title is refreshed
// whenever the wizard opens.
void MacShell::refresh_home_wizard_title() {
  home_wizard_.set_title(home_fill_token(
      mac_ui_string("wizard.title", ui_locale_), "{machine}",
      home_machine_name()));
}

std::string MacShell::home_machine_name() const {
  if (!options_.machine.empty()) return options_.machine;
  const std::string& ini = options_.home_ini_path;
  const std::size_t slash = ini.find_last_of('/');
  std::string leaf = slash == std::string::npos ? ini : ini.substr(slash + 1);
  if (leaf.size() > 4 && leaf.substr(leaf.size() - 4) == ".ini") {
    leaf = leaf.substr(0, leaf.size() - 4);
  }
  if (leaf.empty()) return "x1turbo";
  return leaf;
}

// TEM-0253: the first run offers exactly three choices: the folder the
// app sits in, the Documents place and the Application Support place.
// The list of the folders of the app folder and the line for a typed
// path are not part of this stage any more.
std::vector<MacHomeWizard::Row> MacShell::home_wizard_rows() {
  std::vector<MacHomeWizard::Row> rows;
  const std::string dir = home_wizard_.app_folder();
  rows.push_back({MacHomeWizard::RowKind::UseCurrent, "", dir});
  rows.push_back({MacHomeWizard::RowKind::Documents, "",
                  mac_home_documents_default(home_context_.user_home,
                                            home_context_.machine)});
  rows.push_back({MacHomeWizard::RowKind::AppSupport, "",
                  mac_home_appsupport_default(home_context_.user_home,
                                              home_context_.machine)});
  return rows;
}

// The folder the app sits in: the folder of the ini of the machine (the
// bundle sits in it).  TEM-0253: this is the folder the wizard starts
// in and the default of the first choice, not the home directory of the
// user.
std::string MacShell::home_app_folder() const {
  const std::string& ini = home_context_.ini_path;
  if (!ini.empty()) {
    const std::size_t slash = ini.find_last_of('/');
    if (slash != std::string::npos) {
      if (slash == 0) return "/";
      return ini.substr(0, slash);
    }
  }
  if (!home_folder_.empty()) return home_folder_;
  return home_context_.user_home;
}

std::string MacShell::home_wizard_label(MacHomeWizard::RowKind kind,
                                        const std::string& path) {
  const std::string& locale = ui_locale_;
  switch (kind) {
    case MacHomeWizard::RowKind::None:
      return std::string();
    case MacHomeWizard::RowKind::UseCurrent:
    case MacHomeWizard::RowKind::Accept:
      return mac_ui_string("wizard.list.use_current", locale);
    case MacHomeWizard::RowKind::Documents:
      return mac_ui_string("wizard.list.documents", locale);
    case MacHomeWizard::RowKind::AppSupport:
      return mac_ui_string("wizard.list.app_support", locale);
    case MacHomeWizard::RowKind::Back:
      return mac_ui_string("wizard.list.back", locale);
    case MacHomeWizard::RowKind::OpenInFinder:
      return mac_ui_string("wizard.list.open", locale);
    case MacHomeWizard::RowKind::Continue:
      return mac_ui_string("wizard.list.continue", locale);
    case MacHomeWizard::RowKind::CheckAgain:
      return mac_ui_string("wizard.list.check_again", locale);
    case MacHomeWizard::RowKind::Retry:
      return mac_ui_string("wizard.list.retry", locale);
    case MacHomeWizard::RowKind::Quit:
      return mac_ui_string("wizard.list.quit", locale);
    case MacHomeWizard::RowKind::File:
      return path;
  }
  return std::string();
}

void MacShell::open_home_wizard() {
  home_before_wizard_ = home_folder_;
  if (!home_wizard_.open(home_app_folder())) return;
  refresh_home_wizard_title();
  // TEM-0253: the explanation of the first run (the wording of the
  // boss) sits under the title of the wizard.
  home_wizard_.set_message(home_fill_token(
      mac_ui_string("wizard.first_run.info", ui_locale_), "{machine}",
      home_machine_name()));
  mark_visual_dirty();
}

void MacShell::check_home_assets(const std::string& home) {
  if (home.empty()) return;
  const MacAssetsCheck check = mac_assets_check(home, home_machine_name(), ui_locale_);
  if (check.ok) return;
  log_missing_assets(check);
  // The guidance is drawn by the wizard: the user places the ROM/FONT files
  // they dumped from the machine they own into the home folder.
  // TEM-0245: the guidance never ends the application: the stage
  // MissingRom has a "Continue" row, so the user closes the wizard and the
  // startup continues.
  if (!home_wizard_.is_open()) home_wizard_.open(home);
  refresh_home_wizard_title();
  home_wizard_.set_chosen_path(home);
  home_wizard_.set_missing_files(check.missing_files);
  home_wizard_.set_stage(MacHomeWizard::Stage::MissingRom, check.guidance);
  mark_visual_dirty();
}

void MacShell::apply_home_choice(const std::string& home) {
  if (home.empty()) return;
  std::string error;
  if (!mac_home_ensure_tree(home, &error)) {
    home_wizard_.set_stage(MacHomeWizard::Stage::Failed, error);
    mark_visual_dirty();
    return;
  }
  if (!home_context_.ini_path.empty() &&
      !mac_home_write_recorded(home_context_.ini_path, home, &error)) {
    home_wizard_.set_stage(MacHomeWizard::Stage::Failed, error);
    mark_visual_dirty();
    return;
  }
  home_folder_ = home;
  home_wizard_.set_chosen_path(home);
  // The files of the machine: the guidance when they are still missing.
  // TEM-0245: the guidance names the files and the startup continues (the
  // wizard has a "Continue" row); it never ends the application.
  const MacAssetsCheck check = mac_assets_check(home, home_machine_name(), ui_locale_);
  if (!check.ok) {
    log_missing_assets(check);
    home_wizard_.set_missing_files(check.missing_files);
    home_wizard_.set_stage(MacHomeWizard::Stage::MissingRom, check.guidance);
    mark_visual_dirty();
    return;
  }
  home_wizard_.set_stage(MacHomeWizard::Stage::Done,
                          mac_ui_string("wizard.done.message", ui_locale_));
  mark_visual_dirty();
}

void MacShell::apply_home_wizard_decision(MacHomeWizard::Decision decision) {
  if (decision == MacHomeWizard::Decision::Cancelled) {
    // Esc cancels the wizard: the application quits, as before.
    home_wizard_.close();
    exit_requested_ = true;
    if (exit_handler_) exit_handler_();
    mark_visual_dirty();
    return;
  }
  if (decision == MacHomeWizard::Decision::Accepted) {
    apply_home_choice(home_wizard_.chosen_path());
    return;
  }
  switch (home_wizard_.activated_kind()) {
    case MacHomeWizard::RowKind::OpenInFinder:
      if (home_open_folder_handler_) {
        home_open_folder_handler_(home_wizard_.chosen_path());
      }
      break;
    case MacHomeWizard::RowKind::CheckAgain:
      check_home_assets(home_wizard_.chosen_path());
      break;
    case MacHomeWizard::RowKind::Retry:
      home_wizard_.set_stage(MacHomeWizard::Stage::Location);
      break;
    case MacHomeWizard::RowKind::Continue:
      home_wizard_.close();
      // The machine starts with the chosen home: the application starts
      // again (the AppKit layer owns the restart).
      if (!home_before_wizard_.empty() &&
          home_before_wizard_ != home_wizard_.chosen_path() &&
          home_restart_handler_) {
        home_restart_handler_();
      }
      break;
    case MacHomeWizard::RowKind::Quit:
      home_wizard_.close();
      exit_requested_ = true;
      if (exit_handler_) exit_handler_();
      break;
    default:
      break;
  }
}

bool MacShell::handle_home_wizard_key(const MacHostKeyEvent& event) {
  const bool owned = home_wizard_.is_open() || home_wizard_.owns_key(event);
  if (!owned) return false;
  const MacHomeWizard::Decision decision = home_wizard_.key(event);
  apply_home_wizard_decision(decision);
  mark_visual_dirty();
  return true;
}

bool MacShell::handle_home_wizard_pointer(const MacPointerEvent& event) {
  if (!home_wizard_.is_open()) return false;
  std::uint32_t width = 0, height = 0;
  if (!screen_.draw_size(&width, &height).ok()) return true;
  const Rect viewport{0, 0, static_cast<std::int32_t>(width),
                      static_cast<std::int32_t>(height)};
  const MacHomeWizard::Decision decision = home_wizard_.pointer(event, viewport);
  apply_home_wizard_decision(decision);
  mark_visual_dirty();
  return true;
}

bool MacShell::handle_home_wizard_scroll(const MacScrollIntent& intent) {
  (void)intent;
  return home_wizard_.is_open();
}

Status MacShell::shutdown() {
  Status result;
  if (initialized_ && !options_.config_path.empty() && !config_.fullscreen &&
      (window_geometry_dirty_ || has_saved_window_size() || has_saved_window_position())) {
    const Status shell_saved = save_shell_config();
    if (!shell_saved.ok()) result = shell_saved;
  }
  if (initialized_ && !machine_ini_path_.empty() &&
      (menu_actions_ != nullptr || vm_config_ != nullptr)) {
    const Status saved = save_machine_config();
    if (!saved.ok()) result = saved;
  }
  if (vm_sound_ != nullptr) {
    vm_sound_->attach_sound_sink(nullptr);
  }
  if (sound_ != nullptr) {
    sound_->stop_sound();
    (void)sound_->release();
    sound_.reset();
  }
  owned_audio_device_.reset();
  vm_sound_ = nullptr;
  sound_muted_ = false;
  sound_error_.clear();
  stepper_.reset();
  step_hooks_bridge_.reset();
  common_ops_.reset();
  media_control_.reset();
  control_.reset();
  control_plane_.reset();
  device_catalog_.reset();
  observe_.reset();
  step_vm_.reset();
  step_presenter_.reset();
  if (gui_overlay_) {
    gui_overlay_->media = nullptr;
    gui_overlay_->state = nullptr;
    gui_overlay_->menu = nullptr;
    gui_overlay_->screen = nullptr;
    gui_overlay_->reset_thumbnail_cache();
  }
  if (menu_ != nullptr) {
    menu_->set_command_state_hook({});
  }
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_action_target(nullptr);
    icons_wallpaper_->set_board_view(nullptr);
  }
  state_.reset();
  media_.reset();
  media_activity_adapter_.reset();
  if (screen_.initialized()) {
    screen_.set_frame_composer({});
    const Status released = screen_.release();
    if (!released.ok()) result = released;
  }
  gui_overlay_.reset();
  icons_wallpaper_.reset();
  board_view_.reset();
  board_view_error_.clear();
  chain_.reset();
  menu_.reset();
  menu_actions_.reset();
  default_menu_target_.reset();
  default_icon_target_.reset();
  vm_config_ = nullptr;
  vm_memory_ = nullptr;
  vm_semantic_ = nullptr;
  vm_control_ = nullptr;
  vm_media_ = nullptr;
  machine_ini_path_.clear();
  vm_.reset();
  initialized_ = false;
  return result;
}

Status MacShell::resize_pixels(std::uint32_t width_px, std::uint32_t height_px,
                               std::uint32_t retina_scale) {
  if (!initialized_ || chain_ == nullptr || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  MacSurfacePolicy candidate_surface_policy = surface_policy_;
  if (retina_scale > 0) candidate_surface_policy.retina_scale = retina_scale;

  // Validate against TEM-0033 §5.9 BEFORE modifying the live surface so a
  // rejected resize retains the previous valid snapshot and surface intact.
  const auto geom = vm_->query_geometry();
  if (!geom.status.ok() || !geom.value.has_value()) return geom.status;
  const auto check = calculate_mac_layout_px(
      width_px, height_px, geom.value->screen_width, geom.value->screen_height,
      layout_policy_, candidate_surface_policy,
      options_.file_icon_count, options_.system_icon_count,
      screen_.layout_generation() + 1u);
  if (!check.status.ok()) {
    return check.status;
  }

  const Status resized = chain_->resize(width_px, height_px);
  if (!resized.ok()) return resized;
  surface_policy_ = candidate_surface_policy;
  const Status policy_status = screen_.set_surface_policy(surface_policy_);
  if (!policy_status.ok()) return policy_status;
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_surface_policy(surface_policy_);
    (void)icons_wallpaper_->cancel_captures();
    (void)icons_wallpaper_->update_layout(width_px, height_px,
                                          geom.value->screen_width, geom.value->screen_height);
  }
  if (media_ != nullptr) {
    media_->set_viewport(Rect{0, 0, static_cast<std::int32_t>(width_px),
                              static_cast<std::int32_t>(height_px)});
  }
  const auto updated = screen_.update_layout();
  return updated.status;
}

Status MacShell::resize_window_points(std::uint32_t width_pt, std::uint32_t height_pt,
                                      std::uint32_t retina_scale) {
  if (width_pt == 0 || height_pt == 0 || retina_scale == 0) {
    return invalid("window points and retina scale must be positive");
  }
  const std::uint64_t width_px = static_cast<std::uint64_t>(width_pt) * retina_scale;
  const std::uint64_t height_px = static_cast<std::uint64_t>(height_pt) * retina_scale;
  if (width_px > 0x7FFFFFFFull || height_px > 0x7FFFFFFFull) {
    return invalid("surface dimensions overflow int32");
  }
  return resize_pixels(static_cast<std::uint32_t>(width_px),
                       static_cast<std::uint32_t>(height_px), retina_scale);
}

Status MacShell::set_layout_policy(const LayoutPolicy& policy) {
  if (!initialized_) return invalid("the shell is not initialized");
  const Status valid = validate_layout_policy(policy);
  if (!valid.ok()) return valid;
  layout_policy_ = policy;
  if (layout_policy_.digest.empty()) {
    layout_policy_.digest = layout_policy_digest(layout_policy_);
  }
  const Status applied = screen_.set_layout_policy(layout_policy_);
  if (!applied.ok()) return applied;
  if (icons_wallpaper_ != nullptr) {
    (void)icons_wallpaper_->set_layout_policy(layout_policy_);
  }
  return screen_.update_layout().status;
}

Status MacShell::apply_menu_layout_config() {
  if (!initialized_ || menu_actions_ == nullptr) {
    return invalid("menu actions are not initialized");
  }
  const MacMenuConfig& mc = menu_actions_->config();
  if (mc.screen_left_margin < 0 || mc.screen_right_margin < 0 ||
      !is_valid_margin_px(static_cast<std::uint32_t>(mc.screen_left_margin)) ||
      !is_valid_margin_px(static_cast<std::uint32_t>(mc.screen_right_margin))) {
    return invalid("screen left/right margin is not on the 0..270 step-30 table");
  }
  const auto policy = make_layout_policy_from_menu_config(mc);
  if (!policy.status.ok() || !policy.value.has_value()) return policy.status;
  const Status lp_ok = set_layout_policy(*policy.value);
  if (!lp_ok.ok()) return lp_ok;

  MacSurfacePolicy next_surface = surface_policy_;
  next_surface.safe_inset_left = mc.screen_left_margin;
  next_surface.safe_inset_right = mc.screen_right_margin;
  next_surface.maximized = screen_maximized_;
  return set_surface_policy(next_surface);
}

Status MacShell::set_screen_maximized(bool maximized) {
  if (!initialized_) return invalid("the shell is not initialized");
  MacSurfacePolicy next_surface = surface_policy_;
  next_surface.maximized = maximized;
  const Status st = set_surface_policy(next_surface);
  if (!st.ok()) return st;
  screen_maximized_ = maximized;
  show_toast(MacTapGestureRecognizer::toast_of_maximize(screen_maximized_));
  return Status{};
}

Status MacShell::toggle_screen_maximized() {
  return set_screen_maximized(!screen_maximized_);
}

Status MacShell::set_surface_policy(const MacSurfacePolicy& policy) {
  if (!initialized_) return invalid("the shell is not initialized");
  if (policy.retina_scale == 0) return invalid("retina scale must be positive");
  const auto geom = vm_->query_geometry();
  if (!geom.status.ok() || !geom.value.has_value()) return geom.status;
  std::uint32_t w = 0, h = 0;
  const Status sized = screen_.draw_size(&w, &h);
  if (!sized.ok()) return sized;
  const auto check = calculate_mac_layout_px(
      w, h, geom.value->screen_width, geom.value->screen_height,
      layout_policy_, policy, options_.file_icon_count, options_.system_icon_count,
      screen_.layout_generation() + 1u);
  if (!check.status.ok()) return check.status;
  surface_policy_ = policy;
  const Status applied = screen_.set_surface_policy(surface_policy_);
  if (!applied.ok()) return applied;
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_surface_policy(surface_policy_);
    (void)icons_wallpaper_->cancel_captures();
    (void)icons_wallpaper_->update_layout(w, h, geom.value->screen_width, geom.value->screen_height);
  }
  return screen_.update_layout().status;
}

Status MacShell::set_filter_settings(const FilterSettings& settings) {
  if (!initialized_) return invalid("the shell is not initialized");
  const Status applied = screen_.set_filter_settings(settings);
  if (!applied.ok()) return applied;
  filter_settings_ = settings;
  return Status{};
}

namespace {

// Menu terms of the Draw Method group (TEM-0158).
bool draw_method_backend_of(const std::string& name, BackendId* id) {
  if (name == "metal") { *id = BackendId::Metal; return true; }
  if (name == "coregraphics") { *id = BackendId::CoreGraphicsQuartz; return true; }
  if (name == "direct") { *id = BackendId::Direct; return true; }
  if (name == "opengles30") { *id = BackendId::GLES31; return true; }
  if (name == "opengles20") { *id = BackendId::GLES20; return true; }
  return false;
}

std::string draw_method_active_label(PresentationPath path) {
  switch (path) {
    case PresentationPath::Metal: return "Metal";
    case PresentationPath::CoreGraphics: return "CoreGraphics";
    case PresentationPath::Direct: return "Direct";
    default: return "Direct";
  }
}

std::string draw_method_active_name(PresentationPath path) {
  switch (path) {
    case PresentationPath::Metal: return "metal";
    case PresentationPath::CoreGraphics: return "coregraphics";
    case PresentationPath::Direct: return "direct";
    default: return "direct";
  }
}

bool is_draw_method_command(const std::string& command, std::string* name) {
  static const char* kNames[] = {"auto", "metal", "opengles30", "opengles20",
                                 "coregraphics", "direct"};
  for (const char* n : kNames) {
    if (command == std::string("draw_method_") + n) {
      if (name != nullptr) *name = n;
      return true;
    }
  }
  return false;
}

}  // namespace

Status MacShell::set_ui_locale_setting(const std::string& setting) {
  std::string canonical;
  if (!normalize_mac_ui_locale(setting, &canonical)) {
    return Status{Status::InvalidArgument,
                  "unknown UI locale setting: " + setting};
  }
  ui_locale_setting_ = canonical;
  config_.ui_locale = canonical;
  const Status saved = save_shell_config();
  if (!saved.ok()) return saved;
  const std::string system_language = options_.system_language.empty()
                                          ? mac_system_preferred_language()
                                          : options_.system_language;
  ui_locale_ = mac_resolve_ui_locale(system_language, ui_locale_setting_);
  if (menu_ != nullptr) {
    menu_->set_label_overrides(mac_menu_label_overrides(mac_resolve_menu_locale(ui_locale_, config_.menu_locale)));
  }
  if (media_ != nullptr) {
    media_->set_ui_locale(ui_locale_);
  }
  mark_visual_dirty();
  return Status{};
}

bool MacShell::query_ui_locale_state(const std::string& command, bool* enabled,
                                     bool* checked, bool* radio) const {
  if (command.rfind("ui_locale_", 0) != 0) return false;
  const std::string want = command.substr(10);
  std::string canonical;
  if (!normalize_mac_ui_locale(want, &canonical) || want != canonical) return false;
  if (enabled != nullptr) *enabled = true;
  if (radio != nullptr) *radio = true;
  if (checked != nullptr) *checked = ui_locale_setting_ == want;
  return true;
}

std::string MacShell::draw_method_active() const {
  return draw_method_active_name(active_path());
}

bool MacShell::draw_method_available(const std::string& name) const {
  if (name == "auto" || name == "direct") return true;
  BackendId id;
  if (!draw_method_backend_of(name, &id)) return false;
  MacProbeProvider provider;
  SurfaceMetrics metrics{};
  metrics.width_px = window_width();
  metrics.height_px = window_height();
  const backend::BackendProbeReport report = provider.probe(id, metrics);
  return report.compiled_in && report.runtime_api_available &&
         report.surface_supported && !report.device_lost;
}

Status MacShell::set_draw_method(const std::string& name) {
  const Status applied = apply_draw_method(name);
  if (!applied.ok()) return applied;
  return save_shell_config();
}

// The live apply of the draw method: the render chain switches to the
// backend of the draw method without a restart.  The file of the machine is
// not written here, so the caller decides whether the change is persisted.
Status MacShell::apply_draw_method(const std::string& name) {
  std::string item;
  if (!is_draw_method_command("draw_method_" + name, &item)) {
    return Status{Status::InvalidArgument, "unknown draw method: " + name};
  }
  if (!initialized_ || chain_ == nullptr) {
    return Status{Status::Unavailable, "the render chain is not initialized"};
  }
  Status switched;
  if (name == "auto") {
    switched = chain_->switch_auto();
  } else {
    if (!draw_method_available(name)) {
      return Status{Status::Unsupported,
                    "the draw method is not available on this machine: " + name};
    }
    BackendId id;
    draw_method_backend_of(name, &id);
    switched = chain_->switch_to(id);
  }
  if (!switched.ok()) return switched;
  // The chain has a new surface now: the host of the window has to show the
  // frames of the new surface, so it is told that the presentation changed.
  if (presentation_changed_handler_ != nullptr) presentation_changed_handler_();
  render_backend_requested_ = name;
  render_backend_source_ = "menu";
  config_.render_backend = name;
  return Status{};
}

bool MacShell::query_draw_method_state(
    const std::string& command, bool* enabled, bool* checked, bool* radio,
    std::optional<std::string>* dynamic_label) const {
  std::string item;
  if (!is_draw_method_command(command, &item)) return false;
  if (enabled != nullptr) *enabled = draw_method_available(item);
  if (radio != nullptr) *radio = true;
  if (checked != nullptr) {
    if (render_backend_requested_ == "auto") {
      *checked = item == "auto";
    } else {
      *checked = item == draw_method_active();
    }
  }
  if (dynamic_label != nullptr && item == "auto") {
    if (render_backend_requested_ == "auto") {
      *dynamic_label =
          "Auto (" + draw_method_active_label(active_path()) + ")";
    } else {
      dynamic_label->reset();
    }
  }
  return true;
}

Status MacShell::set_display_filter(Sampling sampling) {
  if (!initialized_) return invalid("the shell is not initialized");
  FilterSettings next = filter_settings_;
  next.sampling = dot_mode() ? Sampling::Nearest : sampling;
  const Status applied = set_filter_settings(next);
  if (!applied.ok()) return applied;
  config_.display_filter =
      sampling == Sampling::Bilinear ? "bilinear" : "nearest";
  return save_shell_config();
}

bool MacShell::query_display_filter_state(const std::string& command,
                                          bool* enabled, bool* checked,
                                          bool* radio) const {
  if (command == "display_filter_bilinear") {
    if (enabled != nullptr) *enabled = display_filter_bilinear_supported();
    if (checked != nullptr) {
      *checked = effective_display_filter() == Sampling::Bilinear;
    }
    if (radio != nullptr) *radio = true;
    return true;
  }
  if (command == "display_filter_nearest") {
    if (enabled != nullptr) *enabled = true;
    if (checked != nullptr) {
      *checked = effective_display_filter() == Sampling::Nearest;
    }
    if (radio != nullptr) *radio = true;
    return true;
  }
  return false;
}

FullscreenStretch MacShell::stretch_mode() const {
  if (config_.stretch_mode == "dot_by_dot") return FullscreenStretch::DotByDot;
  if (config_.stretch_mode == "stretch_aspect") return FullscreenStretch::Stretch;
  if (config_.stretch_mode == "stretch_full" || config_.stretch_mode == "fill") return FullscreenStretch::Fill;
  return FullscreenStretch::Stretch;
}

std::string MacShell::stretch_mode_name() const {
  switch (stretch_mode()) {
    case FullscreenStretch::DotByDot: return "dot_by_dot";
    case FullscreenStretch::Stretch: return "aspect_stretch";
    case FullscreenStretch::StretchAspect: return "aspect_stretch";
    case FullscreenStretch::Fill: return "stretch_full";
  }
  return "aspect_stretch";
}

Status MacShell::set_stretch_mode(FullscreenStretch mode) {
  if (!initialized_) return invalid("the shell is not initialized");
  if (mode == FullscreenStretch::StretchAspect) mode = FullscreenStretch::Stretch;
  screen_.set_fullscreen_stretch(mode);
  switch (mode) {
    case FullscreenStretch::DotByDot: config_.stretch_mode = "dot_by_dot"; break;
    case FullscreenStretch::Stretch: config_.stretch_mode = "aspect_stretch"; break;
    case FullscreenStretch::StretchAspect: config_.stretch_mode = "aspect_stretch"; break;
    case FullscreenStretch::Fill: config_.stretch_mode = "stretch_full"; break;
  }
  config_.has_stretch_mode = true;
  return save_shell_config();
}

Status MacShell::set_stretch_mode_by_name(const std::string& name) {
  std::string canonical;
  if (!normalize_mac_stretch_mode(name, &canonical)) {
    return invalid("invalid stretch_mode: " + name);
  }
  if (canonical == "dot_by_dot") return set_stretch_mode(FullscreenStretch::DotByDot);
  if (canonical == "aspect_stretch") return set_stretch_mode(FullscreenStretch::Stretch);
  if (canonical == "stretch_full") return set_stretch_mode(FullscreenStretch::Fill);
  return set_stretch_mode(FullscreenStretch::Stretch);
}

bool MacShell::query_stretch_mode_state(const std::string& command,
                                        bool* enabled, bool* checked,
                                        bool* radio) const {
  FullscreenStretch target = FullscreenStretch::Stretch;
  if (command == "stretch_mode_dot_by_dot") {
    target = FullscreenStretch::DotByDot;
  } else if (command == "stretch_mode_stretch") {
    target = FullscreenStretch::Fill;
  } else if (command == "stretch_mode_stretch_aspect") {
    target = FullscreenStretch::Stretch;
  } else if (command == "stretch_mode_fill") {
    target = FullscreenStretch::Fill;
  } else {
    return false;
  }
  if (enabled != nullptr) *enabled = true;
  if (checked != nullptr) *checked = (stretch_mode() == target);
  if (radio != nullptr) *radio = true;
  return true;
}

Status MacShell::set_fullscreen_enabled(bool enabled) {
  // TEM-0194: the state of the fullscreen of the window is the state of the
  // window itself, so the host writes it back when the native transition
  // ends (and also when the green button or Esc leaves the fullscreen).
  if (config_.fullscreen == enabled) return Status{};
  config_.fullscreen = enabled;
  // The state belongs to the ini file of the machine (the [mac] section).
  return save_shell_config();
}

Status MacShell::toggle_fullscreen() {
  // TEM-0194: the shell never touches AppKit, so the native transition is
  // run by the host through the seam.  The host writes the new state back
  // with set_fullscreen_enabled() when the transition ends.
  if (fullscreen_toggle_handler_ == nullptr) {
    return {Status::Unavailable, "the fullscreen of the window is not wired to the Mac host"};
  }
  return fullscreen_toggle_handler_();
}

bool MacShell::query_fullscreen_state(const std::string& command, bool* enabled,
                                      bool* checked, bool* radio) const {
  if (command != "fullscreen_toggle") return false;
  if (enabled != nullptr) *enabled = fullscreen_toggle_handler_ != nullptr;
  if (checked != nullptr) *checked = config_.fullscreen;
  if (radio != nullptr) *radio = false;
  return true;
}

Status MacShell::set_color_vision_mode(MacColorVisionMode mode, bool apply_to_ui) {
  if (!initialized_) return invalid("the shell is not initialized");
  FilterSettings next = filter_settings_;
  next.color_vision = to_string(mode);
  next.ui_color_vision = apply_to_ui;
  return set_filter_settings(next);
}

void MacShell::update_media_progress() {
  const auto progress=media_ ? media_->tape_progress() : gui::ProgressBarState{};
  set_progress(progress.visible,progress.percent);
}

void MacShell::set_progress(bool visible, std::uint32_t percent) {
  screen_.set_progress(visible, percent);
  if (icons_wallpaper_ != nullptr) {
    icons_wallpaper_->set_progress(visible, percent);
  }
}

void MacShell::show_toast(const std::string& text) {
  if (gui_overlay_ == nullptr) return;
  gui_overlay_->toast.show(text, toast_now_ms());
}

// TEM-0231: the recovery of the configuration.
//
// "Undo Config" swaps the file of the configuration of the machine with its
// newest backup ({machine}.ini.0).  The undo and the redo are the same
// operation, so the action can be pressed again to go back.  Nothing is lost
// except through the normal rotation of the ten generations.
Status MacShell::undo_config() {
  const std::string path =
      machine_ini_path_.empty() ? options_.config_path : machine_ini_path_;
  if (path.empty()) {
    return invalid("the path of the configuration of the machine is unknown");
  }
  bool swapped = false;
  const Status swap_status = swap_config_with_backup(path, &swapped);
  if (!swap_status.ok()) return swap_status;
  if (!swapped) {
    return Status{Status::Unavailable, "there is no backup of the configuration to undo"};
  }

  // The settings of the shell are read again: the file of the machine is the
  // authority of the [mac] section.
  MacShellConfig reloaded;
  std::string error;
  const Status loaded = load_mac_shell_config(path, &reloaded, &error);
  if (!loaded.ok()) return loaded;
  if (!reloaded.machine.empty()) config_ = reloaded;
  config_.host_pad_assignments = reloaded.host_pad_assignments;
  if (!mac_pad_assignments_parse(config_.host_pad_assignments,host_pad_ports(),&pad_assignments_))
    pad_assignments_.assign(host_pad_ports(),"auto");
  refresh_host_pad_input();

  // The configuration of the menu is read again too, so the items of the
  // menu show the state of the restored configuration.
  if (menu_actions_ != nullptr) (void)menu_actions_->reload();

  // The settings that have a live apply path are applied right away: the
  // draw method switches the render chain without a restart and the display
  // filter is applied to the surface.  The other settings (the size of the
  // window, the position, the sleep inhibition) take full effect at the
  // next boot.
  if (!config_.render_backend.empty() && config_.render_backend != render_backend_requested_) {
    (void)apply_draw_method(config_.render_backend);
  }
  return apply_host_filters();
}

Status MacShell::apply_host_filters() {
  FilterSettings next = filter_settings_;
  next.sampling = display_filter();
  if (menu_actions_) {
    const auto& mc = menu_actions_->config();
    next.effect = host_effect(mc.shader_type);
    screen_.set_superimpose(mc.shader_superimpose);
  }
  return set_filter_settings(next);
}

bool MacShell::undo_config_available() const {
  const std::string path =
      machine_ini_path_.empty() ? options_.config_path : machine_ini_path_;
  if (path.empty()) return false;
  std::error_code ec;
  return std::filesystem::is_regular_file(config_backup_path(path, 0), ec);
}

// TEM-0231: the tap gestures of the recovery.
//
// The taps are counted while the gap between two consecutive taps is at most
// half a second.  The counts one and two are fully silent: no toast is
// raised and no menu is opened.
//
// TEM-0297: the counter of the indicator is on the screen from the start of
// the app, so the count of the taps is always visible (zero while no tap
// runs).
void MacShell::handle_tap_gesture_tap(std::int64_t now_ms) {
  tap_gestures_.tap(now_ms);
  const int count = tap_gestures_.count();
  if (count <= 1) {
    // A new sequence starts: the count of the indicator goes back to zero.
    tap_indicator_.begin_sequence();
  }
  tap_indicator_.set_count(count);
  // TEM-0296: emit a small host-side tick for every counted tap,
  // independent of display rendering and emulated sound devices.
  tap_audio_.emit(MacTapGestureRecognizer::sound_of_tap());
}

void MacShell::update_tap_gestures(std::int64_t now_ms) {
  // The flash of the result of the last sequence ends.
  tap_indicator_.tick(now_ms);
  MacTapGestureAction action = MacTapGestureAction::kNone;
  int committed = 0;
  if (!tap_gestures_.tick(now_ms, &action, &committed)) return;

  // TEM-0296: emit distinct host-side confirm sound for 3/5/10+ commits
  // before visual/action updates, independent of display rendering and
  // emulated sound devices.
  tap_audio_.emit(MacTapGestureRecognizer::sound_of_action(action));

  // The sequence committed: the square flashes the colour of the result for
  // one second and the numeral carries the count that has just been
  // committed (TEM-0297).
  tap_indicator_.flash(MacTapGestureRecognizer::flash_of_count(committed), committed, now_ms);

  if (action != MacTapGestureAction::kMaximizeToggle) {
    const std::string toast = MacTapGestureRecognizer::toast_of_count(committed);
    if (!toast.empty()) show_toast(toast);
  }

  switch (action) {
    case MacTapGestureAction::kConfigMenu: {
      // Exactly three taps: the config menu opens.
      if (menu_ != nullptr) menu_->open_root();
      break;
    }
    case MacTapGestureAction::kMaximizeToggle: {
      // TEM-0256: exactly five taps toggles maximized rendering and shows the
      // transition-specific toast ("5-TAP Maximize On" / "5-TAP Maximize Off").
      (void)toggle_screen_maximized();
      break;
    }
    case MacTapGestureAction::kUndoConfig: {
      // Ten taps or more: the configuration is undone.
      (void)undo_config();
      break;
    }
    case MacTapGestureAction::kNothing:
    case MacTapGestureAction::kNone:
      break;
  }
}

Result<std::string> MacShell::take_screenshot() {
  if (!initialized_ || vm_ == nullptr) {
    return {invalid("the shell is not initialized"), std::nullopt};
  }
  if (state_ == nullptr) {
    return {Status{Status::Unavailable, "state is not enabled"}, std::nullopt};
  }
  const IMacFrameProvider* provider =
      (board_view_ != nullptr && board_view_->ready())
          ? static_cast<const IMacFrameProvider*>(board_view_.get())
          : static_cast<const IMacFrameProvider*>(vm_.get());
  const Result<FramePacket> packet = provider->frame();
  if (!packet.status.ok() || !packet.value.has_value() ||
      packet.value->vm_frame == nullptr || packet.value->vm_frame->storage == nullptr) {
    return {packet.status.ok()
                ? Status{Status::Unavailable, "no VM frame is available"}
                : packet.status,
            std::nullopt};
  }
  const FrameLease& lease = *packet.value->vm_frame;
  if (lease.format != PixelFormat::Rgba8888 || lease.width == 0 || lease.height == 0) {
    return {Status{Status::UnsupportedFormat, "the VM frame is not non-empty RGBA8888"},
            std::nullopt};
  }
  const auto png = encode_png_rgba8888(
      lease.width, lease.height, Bytes{lease.storage->data(), lease.storage->size()});
  if (!png.status.ok() || !png.value.has_value()) {
    return {png.status.ok() ? Status{Status::Unavailable, "PNG encoding produced no data"}
                            : png.status,
            std::nullopt};
  }
  // TEM-0298: the screenshot lives in the "SCREENSHOT" folder directly
  // under the home folder of the machine, and its name is
  // "{machine}-yyyymmdd-hhmmss.png" (the name of the machine and the local
  // time).  The home folder of the machine is the one the [home] folder of
  // the ini of the machine records; when the launch resolved none (a run
  // without the ini of the machine), the folder of the state files is the
  // base, so the capture stays beside the state files of the machine.
  const std::string& home = home_folder();
  const std::string base_dir =
      home.empty()
          ? screenshot_base_directory_for_state_path(state_->state_path(0))
          : home;
  const std::string dir = screenshot_directory_for_home(base_dir);
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    return {Status{Status::Unavailable,
                   "could not create the screenshot folder: " + dir},
            std::nullopt};
  }
  const std::string machine =
      screenshot_machine_name(options_.machine, options_.home_ini_path,
                              state_->config_name());
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  const std::string base = screenshot_file_name(machine, local);
  std::string path;
  for (int n = 1; n <= 100; ++n) {
    const std::string candidate = dir + "/" + screenshot_numbered_name(base, n);
    if (!std::filesystem::exists(candidate)) {
      path = candidate;
      break;
    }
  }
  if (path.empty()) {
    return {Status{Status::Unavailable, "no free screenshot file name in: " + dir},
            std::nullopt};
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return {Status{Status::Unavailable, "could not open the screenshot file: " + path},
            std::nullopt};
  }
  out.write(reinterpret_cast<const char*>(png.value->data()),
            static_cast<std::streamsize>(png.value->size()));
  out.flush();
  if (!out) {
    return {Status{Status::Unavailable, "writing the screenshot failed: " + path},
            std::nullopt};
  }
  return {Status{}, path};
}

Status MacShell::capture_presented_window_png(const std::string& output_path) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  if (output_path.empty()) {
    return invalid("the output path is empty");
  }
  ISurfacePort* surface = active_surface();
  if (surface == nullptr) {
    return Status{Status::NoSurface, "the render chain has no active surface"};
  }
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  Result<ByteBuffer> readback{Status{Status::Unsupported, "surface has no readback"}, std::nullopt};
  if (auto* metal = dynamic_cast<MetalSurface*>(surface)) {
    readback = metal->read_back_last_present(&width, &height);
  } else if (auto* cg = dynamic_cast<CoreGraphicsSurface*>(surface)) {
    readback = cg->read_back_last_present(&width, &height);
  } else if (auto* direct = dynamic_cast<SoftwareSurface*>(surface)) {
    readback = direct->read_back_last_present(&width, &height);
  }
  if (!readback.status.ok() || !readback.value.has_value() || width == 0 || height == 0) {
    return readback.status.ok()
               ? Status{Status::NoSurface, "presented surface readback returned empty frame"}
               : readback.status;
  }
  const auto png = encode_png_rgba8888(
      width, height, Bytes{readback.value->data(), readback.value->size()});
  if (!png.status.ok() || !png.value.has_value()) {
    return png.status.ok() ? Status{Status::Unavailable, "PNG encoding produced no data"}
                           : png.status;
  }
  const std::filesystem::path dest(output_path);
  if (dest.has_parent_path()) {
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
  }
  std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return Status{Status::Unavailable, "could not open presented PNG path: " + output_path};
  }
  out.write(reinterpret_cast<const char*>(png.value->data()),
            static_cast<std::streamsize>(png.value->size()));
  out.flush();
  if (!out) {
    return Status{Status::Unavailable, "writing presented PNG failed: " + output_path};
  }
  return Status{};
}

Status MacShell::capture_screenshot_with_toast() {
  const auto shot = take_screenshot();
  if (shot.status.ok() && shot.value.has_value()) {
    const std::string& path = *shot.value;
    std::string toast_text = mac_ui_string("toast.screenshot_saved", ui_locale());
    const std::string file_token = "{file}";
    // TEM-0298: the toast names the file below the home folder of the
    // machine ("SCREENSHOT/{machine}-yyyymmdd-hhmmss.png"), so the user
    // sees where the capture went.
    const std::string file_name = screenshot_display_path(home_folder(), path);
    if (const std::size_t at = toast_text.find(file_token);
        at != std::string::npos) {
      toast_text.replace(at, file_token.size(), file_name);
    }
    show_toast(toast_text);
    return Status{};
  }

  show_toast(mac_ui_string("toast.screenshot_failed", ui_locale()));
  return shot.status.ok()
             ? Status{Status::Unavailable, "screenshot capture returned no file"}
             : shot.status;
}

Status MacShell::enable_icons_wallpaper(const gui::MachineIconCapabilities& capabilities) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  if (!icons_wallpaper_) {
    icons_wallpaper_.reset(new MacIconsWallpaperLayer());
  }
  if (!default_icon_target_) {
    default_icon_target_.reset(new DefaultIconActionTarget(this));
  }
  if (icons_wallpaper_->action_target() == nullptr) {
    icons_wallpaper_->set_action_target(default_icon_target_.get());
  }
  // TEM-0255: the set of the system icons is derived from the definitions the
  // core was compiled with, so the icons follow the original per machine.
  const Status cfg_ok =
      icons_wallpaper_->configure_machine(machine_icon_capabilities(capabilities));
  if (!cfg_ok.ok()) return cfg_ok;
  (void)icons_wallpaper_->set_system_toggle(gui::SystemIconKind::Sound, !sound_muted_);
  if (control_ != nullptr && control_->input() != nullptr) {
    const bool mouse_on = control_->input()->mouse_enabled();
    (void)icons_wallpaper_->set_system_toggle(gui::SystemIconKind::Mouse, mouse_on);
    // TEM-0255: the core OSD keeps the mouse state in step with the input
    // layer, so the state the original reads for the icon is the state of
    // the port.
    if (vm_control_ != nullptr) {
      (void)vm_control_->vm_set_mouse_enabled(mouse_on);
    }
  }
  refresh_joystick_icon();
  // TEM-0323: Keyboard, Wallpaper, and Midi are not yet implemented on Mac;
  // display them gray from startup via set_system_color regardless of initial
  // toggle state.
  (void)icons_wallpaper_->set_system_color(gui::SystemIconKind::Keyboard,
                                           gui::kColorIconDimGray);
  (void)icons_wallpaper_->set_system_color(gui::SystemIconKind::Wallpaper,
                                           gui::kColorIconDimGray);
  (void)icons_wallpaper_->set_system_color(gui::SystemIconKind::Midi,
                                           gui::kColorIconDimGray);
  const Status pol_ok = icons_wallpaper_->set_layout_policy(layout_policy_);
  if (!pol_ok.ok()) return pol_ok;
  icons_wallpaper_->set_surface_policy(surface_policy_);
  icons_wallpaper_->set_board_view(board_view_.get());
  attach_icons_wallpaper_to_screen(screen_, icons_wallpaper_.get());

  const auto geom = vm_->query_geometry();
  if (geom.status.ok() && geom.value.has_value()) {
    std::uint32_t w = 0, h = 0;
    if (screen_.draw_size(&w, &h).ok()) {
      (void)icons_wallpaper_->update_layout(w, h, geom.value->screen_width,
                                            geom.value->screen_height);
    }
  }
  if (media_ != nullptr) {
    media_->set_icons_layer(icons_wallpaper_.get());
  }
  return Status{};
}

// ---------------------------------------------------------------------------
// TEM-0255: the system icons of the machine
// ---------------------------------------------------------------------------

// The capabilities of the system icons of the machine.
//
// The set of the icons is derived from the definitions the core was compiled
// with (the VM reports them), exactly the conditions the original uses
// (src/Android/android_main.cpp, initializeGlIcons): the JOYSTICK icon under
// USE_JOYSTICK, the MOUSE icon under USE_MOUSE and the PCG icon for the
// machines that have a PCG.  No machine name is involved.
//
// The initial state of the toggles comes from the runtime: the MOUSE toggle
// starts at the mouse state of the input layer (the state the original reads
// from its OSD) and the PCG toggle starts at the bit of the core dipswitch
// the PCG of the machine uses.
gui::MachineIconCapabilities MacShell::machine_icon_capabilities(
    const gui::MachineIconCapabilities& capabilities) const {
  gui::MachineIconCapabilities out = capabilities;
  if (vm_ == nullptr) return out;
  const MacSystemIconFeatures features = vm_->system_icon_features();
  out.has_joystick = features.has_joystick;
  out.has_mouse = features.has_mouse;
  out.has_pcg = features.has_pcg;

  if (features.has_mouse && control_ != nullptr && control_->input() != nullptr) {
    out.mouse_initial_on = control_->input()->mouse_enabled();
  }
  if (features.has_pcg && features.pcg_dipswitch_bit >= 0 && vm_config_ != nullptr) {
    std::int32_t dipswitch = 0;
    if (vm_config_->read_core_config_int("dipswitch", &dipswitch)) {
      out.pcg_initial_on =
          (dipswitch & (1 << features.pcg_dipswitch_bit)) != 0;
    }
  }
  return out;
}

// The color of the joystick icon follows its mode and the connection state
// of the joypad (TEM-0255).
void MacShell::refresh_joystick_icon() {
  if (icons_wallpaper_ == nullptr) return;
  (void)icons_wallpaper_->set_system_color(
      gui::SystemIconKind::Joystick,
      mac_joystick_icon_color(joystick_mode_, joystick_connected_));
  // The icon is drawn into the surface of the VM, so the new color has to
  // reach the screen.
  mark_visual_dirty();
}

// The connection state of the joypad is read through the boundary, so the
// detection layer of the follow-up ticket only has to replace the boundary.
std::size_t MacShell::host_pad_ports() const {
  return vm_ == nullptr ? 0 : std::min(vm_->system_icon_features().joystick_ports,kMacHostPadLimit);
}

const std::vector<MacHostPad>& MacShell::host_pads() const {
  static const std::vector<MacHostPad> empty;
  return physical_pads_ && joystick_connection_ == physical_pads_ ? physical_pads_->pads() : empty;
}

std::string MacShell::host_pad_assignments() const {
  return mac_pad_assignments_text(pad_assignments_);
}

std::string MacShell::host_pad_resolved() const {
  auto resolved = mac_pad_resolve(pad_assignments_,host_pads());
  for (auto& id : resolved) if (id.empty()) id = "off";
  return mac_pad_assignments_text(resolved);
}

std::string MacShell::host_pad_words(bool guest_core) const {
  std::vector<std::string> words;
  for (std::size_t i=0;i<host_pad_ports();++i)
    words.push_back(std::to_string(!vm_control_ ? 0 : guest_core ?
        vm_control_->vm_guest_core_pad(static_cast<int>(i)) :
        vm_control_->vm_effective_pad(static_cast<int>(i))));
  return mac_pad_assignments_text(words);
}

void MacShell::refresh_host_pad_input() {
  if (!physical_pads_ || !control_ || !control_->input() || !vm_control_) return;
  auto* input=control_->input();
  std::array<std::uint32_t,4> words{};
  if (joystick_mode_ == MacJoystickMode::Permitted && !pad_assignment_dialog_.is_open() &&
      !dialog_paused()) {
    const auto& pads=host_pads();
    const auto resolved=mac_pad_resolve(pad_assignments_,pads);
    for (std::size_t i=0;i<resolved.size();++i) {
      const auto found=std::find_if(pads.begin(),pads.end(),[&](const auto& pad){
        return pad.id==resolved[i];
      });
      if (found!=pads.end()) words[i]=input->joystick_word(found->event);
    }
  }
  vm_control_->vm_set_physical_pads(words);
  if (input->set_physical_joy_to_key_word(words[0])) (void)input->update_input();
}

Status MacShell::set_host_pad_assignments(const std::string& value) {
  std::vector<std::string> parsed;
  if (!host_pad_ports() || !physical_pads_ || machine_ini_path_.empty())
    return {Status::Unavailable,"No assignable guest controller ports"};
  if (!mac_pad_assignments_parse(value,host_pad_ports(),&parsed))
    return {Status::InvalidArgument,"Expected one auto, off or unique device ID per guest port"};
  if (parsed==pad_assignments_ && config_.host_pad_assignments==value) return {};
  MacShellConfig for_machine = config_;
  if (machine_ini_path_ != options_.config_path) {
    for_machine=MacShellConfig{};
    const auto loaded=load_mac_shell_config(machine_ini_path_,&for_machine,nullptr);
    if (!loaded.ok()) return loaded;
  }
  for_machine.host_pad_assignments=value;
  const auto saved=save_mac_shell_config(machine_ini_path_,for_machine,nullptr);
  if (!saved.ok()) return saved;
  pad_assignments_ = std::move(parsed);
  config_.host_pad_assignments = value;
  refresh_host_pad_input();
  mark_visual_dirty();
  return {};
}

Status MacShell::set_host_pad_fixture(const std::string& value) {
  if (!physical_pads_ || joystick_connection_ != physical_pads_)
    return {Status::Unsupported,"Host pad fixture is unavailable"};
  const auto status=physical_pads_->set_fixture(value=="off" ? "" : value);
  if (status.ok()) poll_joystick_connection();
  return status;
}

Status MacShell::finish_pad_assignment_dialog(MacPadAssignmentDialog::Result result) {
  if (!pad_assignment_dialog_.is_open()) return {Status::Unavailable,"Host pad dialog is closed"};
  if (result==MacPadAssignmentDialog::Result::Commit) {
    const auto saved=set_host_pad_assignments(mac_pad_assignments_text(pad_assignment_dialog_.draft()));
    if (!saved.ok()) {
      pad_assignment_dialog_.fail();
      mark_visual_dirty();
      return saved;
    }
  }
  if (result!=MacPadAssignmentDialog::Result::None) {
    pad_assignment_dialog_.close();
    if (menu_ != nullptr) menu_->set_visible(true);
    refresh_host_pad_input();
  }
  mark_visual_dirty();
  return {};
}

void MacShell::poll_joystick_connection() {
  if (joystick_connection_ == nullptr) return;
  const bool physical = physical_pads_ && joystick_connection_ == physical_pads_;
  if (physical) physical_pads_->poll();
  const bool connected = joystick_connection_->connected();
  std::vector<std::string> ids;
  if (physical) for (const auto& pad : host_pads()) ids.push_back(pad.id);
  const bool changed_devices = physical && ids != observed_pad_ids_;
  bool attachment = connected;
  if (changed_devices) {
    attachment = std::any_of(ids.begin(),ids.end(),[&](const auto& id){
      return std::find(observed_pad_ids_.begin(),observed_pad_ids_.end(),id)==observed_pad_ids_.end();
    });
    observed_pad_ids_=std::move(ids);
  }
  refresh_host_pad_input();
  const bool still_connected = connected && joystick_connected_;
  if (connected == joystick_connected_ && !changed_devices) return;
  joystick_connected_ = connected;
  refresh_joystick_icon();
  std::string toast_text = mac_ui_string(still_connected ?
      (attachment ? "pad.attached" : "pad.detached") : "toast.joystick.connection",ui_locale());
  const auto count_at=toast_text.find("{count}");
  if (count_at!=std::string::npos)
    toast_text.replace(count_at,7,std::to_string(observed_pad_ids_.size()));
  const std::string state_token = "{state}";
  if (const std::size_t at = toast_text.find(state_token); at != std::string::npos) {
    const std::string state_id = std::string("joystick.state.") +
                                  (attachment ? "connected" : "disconnected") + "." +
                                  (ui_locale() == "ja" ? "ja" : "en");
    toast_text.replace(at,state_token.size(),mac_ui_string(state_id,ui_locale()));
  }
  host_pad_toast_ = toast_text;
  show_toast(toast_text);
}

Status MacShell::set_joystick_connection(IMacJoystickConnection* connection) {
  joystick_connection_ = connection;
  joystick_connected_ = connection != nullptr && connection->connected();
  refresh_joystick_icon();
  return Status{};
}

// The click of the joystick icon rotates its mode and reports the new mode
// with a toast (TEM-0255).
Status MacShell::rotate_joystick_mode() {
  if (vm_ != nullptr && !vm_->system_icon_features().has_joystick) {
    return {Status::Unsupported, "the machine has no joystick"};
  }
  const MacJoystickMode next = mac_joystick_next_mode(joystick_mode_);
  // The mode is applied to the VM first: the JoyKey mode turns the keyboard
  // input into joypad input there.
  if (vm_control_ != nullptr) {
    const Status applied = vm_control_->vm_set_joystick_mode(next);
    if (!applied.ok()) return applied;
  }
  joystick_mode_ = next;
  refresh_host_pad_input();
  refresh_joystick_icon();
  std::string toast_text = mac_ui_string("toast.joystick.mode", ui_locale());
  const std::string mode_token = "{mode}";
  if (const std::size_t at = toast_text.find(mode_token);
      at != std::string::npos) {
    const char* mode_name =
        (next == MacJoystickMode::NotPermitted) ? "not_permitted"
        : (next == MacJoystickMode::Permitted) ? "permitted"
                                                : "joykey";
    const std::string mode_id = std::string("joystick.mode.") + mode_name + "." +
                                (ui_locale() == "ja" ? "ja" : "en");
    toast_text.replace(at, mode_token.size(), mac_ui_string(mode_id, ui_locale()));
  }
  show_toast(toast_text);
  return Status{};
}

std::uint32_t MacShell::joystick_status() const {
  if (vm_control_ == nullptr) return 0;
  return vm_control_->vm_joystick_status(0);
}

// TEM-0233: sets the mode of the joystick icon to an explicit mode.
//
// The mode is applied to the VM first (the JoyKey mode turns the keyboard
// input into joypad input there), then the state of the icon follows.  The
// mailbox uses it, so the control plane can reach the mode in which the pad
// input reaches the emulator.
Status MacShell::set_joystick_mode(MacJoystickMode mode) {
  if (vm_ != nullptr && !vm_->system_icon_features().has_joystick) {
    return {Status::Unsupported, "the machine has no joystick"};
  }
  if (mode == joystick_mode_) return Status{};
  if (vm_control_ != nullptr) {
    const Status applied = vm_control_->vm_set_joystick_mode(mode);
    if (!applied.ok()) return applied;
  }
  joystick_mode_ = mode;
  refresh_host_pad_input();
  refresh_joystick_icon();
  return Status{};
}

// TEM-0233: the mouse state of the core (the state the guest reads).
MacVmMouseState MacShell::mouse_state() const {
  MacVmMouseState state;
  if (vm_control_ == nullptr) return state;
  (void)vm_control_->vm_mouse_state(&state);
  return state;
}

// TEM-0233: the state of the two I/O ports of the PSG.
std::vector<MacVmPsgPortState> MacShell::psg_port_state() const {
  std::vector<MacVmPsgPortState> ports;
  if (vm_control_ == nullptr) return ports;
  (void)vm_control_->vm_psg_port_state(&ports);
  return ports;
}

// The PCG icon reverses the bit of the core dipswitch the PCG of the machine
// uses (src/Android/android_main.cpp, switchPCG) and the displayed state
// follows the bit.
Status MacShell::toggle_pcg() {
  if (vm_ == nullptr) {
    return invalid("the shell has no VM");
  }
  const MacSystemIconFeatures features = vm_->system_icon_features();
  if (!features.has_pcg || features.pcg_dipswitch_bit < 0) {
    return {Status::Unsupported, "the machine has no PCG"};
  }
  if (vm_config_ == nullptr) {
    return {Status::Unsupported, "the active VM has no core configuration"};
  }
  std::int32_t dipswitch = 0;
  if (!vm_config_->read_core_config_int("dipswitch", &dipswitch)) {
    return {Status::Unsupported, "the core configuration has no dipswitch"};
  }
  const std::int32_t bit = 1 << features.pcg_dipswitch_bit;
  const std::int32_t next = dipswitch ^ bit;
  if (!vm_config_->write_core_config_int("dipswitch", next)) {
    return {Status::Unavailable, "the core configuration refused the dipswitch"};
  }
  // The core reads the dipswitch of the machine, so the new value is applied
  // to the running VM and persisted in {machine}.ini.
  (void)vm_config_->apply_core_config();
  (void)save_machine_config();
  const bool on = (next & bit) != 0;
  if (icons_wallpaper_ != nullptr) {
    (void)icons_wallpaper_->set_system_toggle(gui::SystemIconKind::Pcg, on);
  }
  std::string toast_text = mac_ui_string("toast.pcg", ui_locale());
  const std::string mode_token = "{state}";
  if (const std::size_t at = toast_text.find(mode_token);
      at != std::string::npos) {
    const std::string mode_id = std::string("pcg.state.") +
                                (on ? "on" : "off") + "." +
                                (ui_locale() == "ja" ? "ja" : "en");
    toast_text.replace(at, mode_token.size(), mac_ui_string(mode_id, ui_locale()));
  }
  show_toast(toast_text);
  return Status{};
}

// The action of a click on a system icon.  The mailbox taps an icon through
// it, so both paths share the same behaviour.
Status MacShell::activate_system_icon(gui::SystemIconKind kind) {
  if (!default_icon_target_) {
    return invalid("the shell has no icon action target");
  }
  gui::OverlayActionEvent action;
  action.band = gui::IconBandKind::System;
  action.icon_id = gui::make_system_icon_id(kind);
  action.system_kind = kind;
  default_icon_target_->on_icon_action(action);
  return Status{};
}

// The ids of the system icons of the machine (TEM-0255).
std::vector<std::string> MacShell::system_icon_ids() const {
  std::vector<std::string> ids;
  if (icons_wallpaper_ == nullptr) return ids;
  for (const gui::SystemIconState& icon : icons_wallpaper_->controller().system_icons()) {
    ids.push_back(icon.id);
  }
  return ids;
}

Status MacShell::enable_media(const media::MediaMachineProfile& profile,
                              media::IMediaPort* port,
                              const MacMediaOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  if (port == nullptr) {
    return invalid("media wiring requires a non-null IMediaPort");
  }
  if (!icons_wallpaper_) {
    const Status icons_ok =
        enable_icons_wallpaper(gui::make_machine_icon_capabilities(profile));
    if (!icons_ok.ok()) return icons_ok;
  }
  MacMediaOptions opts = options;
  if (opts.downstream_icon_target == nullptr && icons_wallpaper_ != nullptr &&
      icons_wallpaper_->action_target() != nullptr &&
      icons_wallpaper_->action_target() != media_.get()) {
    opts.downstream_icon_target = icons_wallpaper_->action_target();
  }
  media_activity_adapter_.reset();
  if (opts.activity_source == nullptr && vm_media_ != nullptr) {
    media_activity_adapter_.reset(new VmMediaActivityAdapter(vm_media_));
    opts.activity_source = media_activity_adapter_.get();
  }
  // TEM-0254: the tap of a media icon opens the menu of that media.  The
  // shell owns the menu, so the shell is the opener of the media menu.
  if (!opts.media_menu_opener) {
    opts.media_menu_opener = [this](media::MediaKind kind, std::uint32_t slot) {
      return open_media_menu(kind, slot);
    };
  }
  auto created = MacMediaController::create(profile, port, icons_wallpaper_.get(), opts);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "media controller creation failed"}
               : created.status;
  }
  media_ = std::move(*created.value);
  // New and replacement controllers must inherit the currently resolved UI locale.
  media_->set_ui_locale(ui_locale_);
  auto created_media_cp = MacMediaControlController::create(media_.get());
  if (!created_media_cp.status.ok() || !created_media_cp.value.has_value()) {
    return created_media_cp.status.ok()
               ? Status{Status::Unavailable, "media control controller creation failed"}
               : created_media_cp.status;
  }
  media_control_ = std::move(*created_media_cp.value);
  if (step_hooks_bridge_ != nullptr) {
    step_hooks_bridge_->media_control = media_control_.get();
  }
  std::uint32_t w = window_width();
  std::uint32_t h = window_height();
  (void)screen_.draw_size(&w, &h);
  media_->set_viewport(Rect{0, 0, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)});
  if (gui_overlay_) {
    gui_overlay_->media = media_.get();
  }
  refresh_menu_hooks();
  media_->sync_icons();
  return Status{};
}

void MacShell::sync_media_icons() {
  if (media_ != nullptr) {
    media_->sync_icons();
    update_media_progress();
  }
}

bool MacShell::open_media_menu(media::MediaKind kind, std::uint32_t slot) {
  if (menu_ == nullptr) return false;
  // The menu of the media is the popup that carries the commands of that
  // media.  The first command that the menu of the machine carries names
  // it (the machines name the drive of a media differently, the commands
  // are the same everywhere).
  for (const std::string& command : mac_media_menu_command_keys(kind, slot)) {
    const std::string popup = menu_->root_popup_id_for_command(command);
    if (popup.empty()) continue;
    // The menu opens at the Root level, and the popup of the media opens
    // under it: the breadcrumb reads "Root > FD0" (the name of the machine).
    menu_->open_root();
    if (!menu_->open_popup(popup)) continue;
    const std::vector<std::string> level = menu_->current_level_ids();
    if (!level.empty()) {
      menu_->select(level.front());
    }
    return true;
  }
  return false;
}

Status MacShell::invoke_menu_command(const std::string& command,
                                     bool* config_changed_out) {
  if (pad_assignment_dialog_.is_open() && command != kMacHostPadCommand)
    return {Status::Unavailable, "Host pad assignment is open"};
  if (font_dialog_.is_open() && command != kMacFontDialogCommand)
    return {Status::Unavailable, "Font dialog is open"};
  if (config_changed_out != nullptr) *config_changed_out = false;
  if (command.empty()) {
    return invalid("menu command is empty");
  }
  if (media_ != nullptr) {
    if (auto media_res = media_->handle_menu_command(command); media_res.has_value()) {
      return *media_res;
    }
  }
  if (state_ != nullptr) {
    if (auto state_res = state_->handle_menu_command(command); state_res.has_value()) {
      return *state_res;
    }
  }
  if (command == "open_home_folder") {
    // Mac-only shell command (TEM-0155): open the home folder in
    // Finder. The concept stays in the Mac shell; the handler is
    // wired by the host to NSWorkspace.
    if (home_folder_.empty()) {
      return Status{Status::Unavailable, "no home folder is resolved"};
    }
    if (open_folder_handler_ == nullptr) {
      return Status{Status::Unavailable, "open-in-Finder is not wired"};
    }
    open_folder_handler_(home_folder_);
    return Status{};
  }
  if (command == "sleep_inhibit_toggle") {
    return set_sleep_inhibit_enabled(!config_.sleep_inhibit);
  }
  if (command == "undo_config") {
    // TEM-0231: the recovery item of the menu.  It is a Mac-only command,
    // so it is handled here and not by the engine of the menu actions.
    // The mailbox reaches it through the same path (menu.invoke).
    return undo_config();
  }
  if (command == kMacHostPadCommand) {
    if (!host_pad_ports() || !physical_pads_ || !menu_ || machine_ini_path_.empty())
      return {Status::Unavailable,"No assignable guest controller ports"};
    if (pad_assignment_dialog_.is_open()) return {};
    if (home_wizard_.is_open() || quit_confirmation_.is_open() || volume_dialog_.is_open() ||
        joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() ||
        screen_margin_dialog_.is_open() || mouse_settings_dialog_.is_open() ||
        (media_ != nullptr && media_->picker_open()))
      return {Status::Unavailable,"Another canvas dialog is open"};
    pad_assignment_dialog_.open(pad_assignments_);
    refresh_host_pad_input();
    menu_->set_visible(false);
    mark_visual_dirty();
    return {};
  }
  if (command == kMacFontDialogCommand) {
    if (font_dialog_.is_open()) return {};
    if (options_.config_path.empty() || menu_ == nullptr || gui_overlay_ == nullptr)
      return {Status::Unavailable, "Font preferences require an app configuration"};
    if (home_wizard_.is_open() || quit_confirmation_.is_open() || volume_dialog_.is_open() ||
        joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() ||
        screen_margin_dialog_.is_open() || mouse_settings_dialog_.is_open() ||
        (media_ != nullptr && media_->picker_open()))
      return {Status::Unavailable, "Another canvas dialog is open"};
    std::ifstream choices(mac_bundle_resource_path("font/candidates/choices.tsv"));
    font_dialog_.open(mac_font_choices(choices, ui_locale_), config_.menu_font_path);
    menu_->set_visible(false);
    mark_visual_dirty();
    return {};
  }
  if (command == kMacVolumeDialogCommand) {
    if (vm_sound_ == nullptr || vm_config_ == nullptr || machine_ini_path_.empty())
      return {Status::Unavailable, "Machine sound config backend unavailable"};
    if (home_wizard_.is_open() || quit_confirmation_.is_open() ||
        joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() ||
        screen_margin_dialog_.is_open() || mouse_settings_dialog_.is_open() ||
        (media_ != nullptr && media_->picker_open()))
      return {Status::Unavailable, "Another canvas dialog is open"};
    const Status status = volume_dialog_.open(*vm_sound_);
    if (status.ok()) mark_visual_dirty();
    return status;
  }
  if (command == "volume_dialog_ok" || command == "volume_dialog_cancel") {
    bool changed = false;
    const bool apply = command == "volume_dialog_ok";
    if (apply && config_changed_out != nullptr && volume_dialog_.is_open() && vm_sound_ != nullptr) {
      const auto& draft = volume_dialog_.values();
      for (std::size_t i = 0; i < draft.size(); ++i) {
        const auto current = vm_sound_->sound_device_volume(i);
        if (current.value && (current.value->left_db != draft[i].left_db ||
                              current.value->right_db != draft[i].right_db)) {
          changed = true;
          break;
        }
      }
    }
    const auto status = finish_volume_dialog(apply ? MacVolumeDialog::Result::Commit
                                                   : MacVolumeDialog::Result::Cancel);
    if (status.ok() && config_changed_out != nullptr) *config_changed_out = changed;
    return status;
  }
  if (command == "screen_margin_dialog") {
    if (volume_dialog_.is_open() || mouse_settings_dialog_.is_open()) return Status{Status::Unavailable, "another canvas dialog is open"};
    if (menu_actions_ == nullptr) return Status{Status::Unavailable, "menu actions unavailable"};
    if (home_wizard_.is_open() || quit_confirmation_.is_open() ||
        joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() ||
        (media_ != nullptr && media_->picker_open())) {
      return Status{Status::Unavailable, "another canvas dialog is open"};
    }
    screen_margin_dialog_.open(menu_actions_->config());
    mark_visual_dirty(); return Status{};
  }
  if (command == "screen_margin_ok" || command == "screen_margin_cancel") {
    const auto before = menu_actions_ != nullptr
        ? MacScreenMarginDialog::current(menu_actions_->config()) : MacScreenMarginDialog::Values{};
    const Status status = finish_screen_margin_dialog(command == "screen_margin_ok"
        ? MacScreenMarginDialog::Result::Commit : MacScreenMarginDialog::Result::Cancel);
    if (status.ok() && config_changed_out != nullptr && menu_actions_ != nullptr)
      *config_changed_out = before != MacScreenMarginDialog::current(menu_actions_->config());
    return status;
  }
  if (command == "mouse_settings_dialog") {
    if (volume_dialog_.is_open()) return {Status::Unavailable, "another canvas dialog is open"};
    if (menu_actions_ == nullptr) return Status{Status::Unavailable, "menu actions unavailable"};
    if (home_wizard_.is_open() || quit_confirmation_.is_open() ||
        joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() || screen_margin_dialog_.is_open() ||
        (media_ != nullptr && media_->picker_open())) {
      return Status{Status::Unavailable, "another canvas dialog is open"};
    }
    mouse_settings_dialog_.open(menu_actions_->config());
    mark_visual_dirty(); return Status{};
  }
  if (command == "mouse_settings_ok" || command == "mouse_settings_cancel") {
    const auto before = menu_actions_ != nullptr
        ? MacMouseSettingsDialog::current(menu_actions_->config()) : MacMouseSettingsDialog::Values{};
    const Status status = finish_mouse_settings_dialog(command == "mouse_settings_ok"
        ? MacMouseSettingsDialog::Result::Commit : MacMouseSettingsDialog::Result::Cancel);
    if (status.ok() && config_changed_out != nullptr && menu_actions_ != nullptr)
      *config_changed_out = before != MacMouseSettingsDialog::current(menu_actions_->config());
    return status;
  }
  if (command == "screen_maximize_toggle") {
    // TEM-0256: Mac-local Host > Screen maximize toggle (fixed policy 2).
    // Shares the exact same state and toast as the 5-tap gesture.
    return toggle_screen_maximized();
  }
  if (command == "ID_INPUT_JOYTOKEY") {
    // TEM-0291: the item opens the in-app dialog of the conversion of the
    // joypad into key input (the shape of the original, which opens the
    // dialog IDD_JOYTOKEY, src/win32/winmain.cpp:1081-1085).  The item is a
    // check item, so its check mark follows `use_joy_to_key`; the check box
    // of the dialog changes the value.
    return open_joy_to_key_dialog();
  }
  if (command == "ID_INPUT_JOYSTICK0" || command == "ID_INPUT_JOYSTICK1") {
    // TEM-0291: the items open the in-app dialog of the assignment of the
    // buttons of the pad (the shape of the original, which opens the dialog
    // IDD_JOYSTICK, src/win32/winmain.cpp:1074-1080).
    return open_joystick_dialog(command == "ID_INPUT_JOYSTICK0" ? 0 : 1);
  }
  if (command.rfind("screen_left_margin_", 0) == 0 ||
      command.rfind("screen_right_margin_", 0) == 0) {
    if (menu_actions_ == nullptr) {
      return Status{Status::Unavailable, "menu actions are not initialized"};
    }
    const bool is_left = (command.rfind("screen_left_margin_", 0) == 0);
    const std::string suffix = command.substr(is_left ? 19 : 20);
    std::int32_t px = -1;
    try {
      std::size_t pos = 0;
      const int parsed = std::stoi(suffix, &pos);
      if (pos == suffix.size() && parsed >= 0) px = parsed;
    } catch (...) {
      px = -1;
    }
    if (px < 0 || !is_valid_margin_px(static_cast<std::uint32_t>(px))) {
      return Status{Status::InvalidArgument, "invalid screen margin command: " + command};
    }
    auto& target_field = is_left ? menu_actions_->config().screen_left_margin
                                 : menu_actions_->config().screen_right_margin;
    const bool changed = (target_field != px);
    const std::int32_t prev = target_field;
    target_field = px;
    const Status st = apply_menu_layout_config();
    if (!st.ok()) {
      target_field = prev;
      return st;
    }
    if (changed) {
      // TEM-0256: the value is persisted in the ini of the machine, in the
      // [Screen] section, exactly like every other value the menu changes.
      (void)menu_actions_->save();
    }
    if (config_changed_out != nullptr) *config_changed_out = changed;
    return Status{};
  }
  int requested_nice = 0;
  if (process_nice_for_command(command, &requested_nice)) {
    const bool changed = !config_.has_process_nice || config_.process_nice != requested_nice;
    const Status result = set_process_nice(requested_nice);
    if (result.ok() && config_changed_out != nullptr) *config_changed_out = changed;
    return result;
  }
  if (command == "display_filter_bilinear" ||
      command == "display_filter_nearest") {
    // Backward compatibility for scripted callers of the old command IDs.
    return set_display_filter(command == "display_filter_bilinear"
                                  ? Sampling::Bilinear
                                  : Sampling::Nearest);
  }
  if (command == "stretch_mode_dot_by_dot" ||
      command == "stretch_mode_stretch" ||
      command == "stretch_mode_stretch_aspect" ||
      command == "stretch_mode_fill") {
    // The Stretch Mode radio group of the platform menu (TEM-0195).
    const FullscreenStretch next =
        command == "stretch_mode_dot_by_dot" ? FullscreenStretch::DotByDot
        : command == "stretch_mode_stretch_aspect" ? FullscreenStretch::Stretch
        : command == "stretch_mode_fill" ? FullscreenStretch::Fill
                                         : FullscreenStretch::Fill;
    const bool changed = (next != stretch_mode());
    const Status st = set_stretch_mode(next);
    if (st.ok() && config_changed_out != nullptr) *config_changed_out = changed;
    return st;
  }
  if (command == "fullscreen_toggle") {
    // The Fullscreen item of the Display popup of the platform menu
    // (TEM-0194).  The shell asks the host to run the native transition of
    // the window; the host writes the state back when the transition ends.
    return toggle_fullscreen();
  }
  {
    if (query_ui_locale_state(command, nullptr, nullptr, nullptr)) {
      const auto want = command.substr(10);
      const bool changed = want != ui_locale_setting_;
      const auto status = set_ui_locale_setting(want);
      if (status.ok() && config_changed_out != nullptr) *config_changed_out = changed;
      return status;
    }
    std::string draw_name;
    if (is_draw_method_command(command, &draw_name)) {
      // The Draw Method radio group of the platform menu (TEM-0158).
      // The switch runs through the render switch, so the emulation
      // continues on the new backend without a restart.
      return set_draw_method(draw_name);
    }
  }
  if (menu_actions_ == nullptr) {
    return Status{Status::Unavailable, "menu actions are not initialized"};
  }
  const neo::MenuActionSpec* spec = menu_actions_->engine().find(command);
  if (spec == nullptr) {
    return Status{Status::InvalidArgument, "unknown menu command: " + command};
  }
  const bool was_checked = menu_actions_->checked(command);
  MacMenuActionTarget* target =
      menu_action_target_ != nullptr ? menu_action_target_ : default_menu_target_.get();
  const Status st = menu_actions_->click(command, target);
  if (!st.ok()) return st;

  if (spec->kind == neo::MenuActionKind::kRadio ||
      spec->kind == neo::MenuActionKind::kCheck) {
    if (config_changed_out != nullptr) {
      *config_changed_out = (spec->kind == neo::MenuActionKind::kCheck) || !was_checked;
    }
    if (spec->field == "shader_type" || spec->field == "shader_dot" ||
        spec->field == "shader_superimpose") {
      // A legacy Nearest preference must not lock DOT on after the
      // user explicitly turns it off in the unified Host menu.
      if (spec->field == "shader_dot" && !dot_mode() && config_.display_filter == "nearest") {
        config_.display_filter = "bilinear";
        const auto saved = save_shell_config();
        if (!saved.ok()) return saved;
      }
      return apply_host_filters();
    }
    if (spec->field == "full_speed") {
      set_speed_mode(menu_actions_->config().full_speed ? MacSpeedMode::FullSpeed
                                                        : MacSpeedMode::RealTime);
    }
    if (spec->field == "screen_top_margin" || spec->field == "screen_bottom_margin" ||
        spec->field == "screen_vertical_system_iconsize" ||
        spec->field == "screen_horizontal_system_iconsize" ||
        spec->field == "screen_vertical_file_iconsize" ||
        spec->field == "screen_horizontal_file_iconsize") {
      (void)apply_menu_layout_config();
    }
  }
  return Status{};
}

Status MacShell::invoke_menu_command_id(std::int32_t command_id,
                                        bool* config_changed_out) {
  if (config_changed_out != nullptr) *config_changed_out = false;
  if (menu_actions_ == nullptr) {
    return Status{Status::Unavailable, "menu actions are not initialized"};
  }
  const neo::MenuActionSpec* spec = menu_actions_->engine().find_by_id(command_id);
  if (spec == nullptr) {
    return Status{Status::InvalidArgument,
                  "unknown menu command id: " + std::to_string(command_id)};
  }
  return invoke_menu_command(spec->command, config_changed_out);
}

bool MacShell::query_menu_command(const std::string& command,
                                  std::int32_t* id_out,
                                  bool* checked_out) const {
  if (command == kMacHostPadCommand || command == kMacFontDialogCommand || command == kMacVolumeDialogCommand ||
      command == "volume_dialog_ok" ||
      command == "volume_dialog_cancel" || command == "screen_margin_dialog" ||
      command == "screen_margin_ok" ||
      command == "screen_margin_cancel" || command == "mouse_settings_dialog" ||
      command == "mouse_settings_ok" || command == "mouse_settings_cancel") {
    if (id_out != nullptr) *id_out = 0;
    if (checked_out != nullptr) *checked_out = false;
    return true;
  }
  if (command == "undo_config") {
    // TEM-0231: the recovery item of the menu (a Mac-only command).
    if (id_out != nullptr) *id_out = 0;
    if (checked_out != nullptr) *checked_out = false;
    return true;
  }
  if (query_screen_maximize_state(command, nullptr, checked_out, nullptr) ||
      query_screen_lr_margin_state(command, nullptr, checked_out, nullptr)) {
    if (id_out != nullptr) *id_out = 0;
    return true;
  }
  // TEM-0194: the state of the fullscreen of the window is the state of the
  // item of the menu of the fullscreen.
  if (query_fullscreen_state(command, nullptr, checked_out, nullptr)) {
    if (id_out != nullptr) *id_out = 0;
    return true;
  }
  if (query_ui_locale_state(command, nullptr, checked_out, nullptr) ||
      query_process_nice_state(command, nullptr, checked_out, nullptr)) {
    // Mac-only commands use names, not generated Windows command IDs.
    if (id_out != nullptr) *id_out = 0;
    return true;
  }
  if (menu_actions_ == nullptr) return false;
  const neo::MenuActionSpec* spec = menu_actions_->engine().find(command);
  if (spec == nullptr || (mac_is_device_menu_action(command) &&
                          !menu_actions_->device_command_present(command))) return false;
  if (id_out != nullptr) *id_out = spec->id;
  if (checked_out != nullptr) *checked_out = menu_actions_->checked(command);
  return true;
}

// TEM-0231: the state of the recovery item of the menu ("Undo Config").
bool MacShell::query_undo_config_state(const std::string& command, bool* enabled,
                                       bool* checked, bool* radio) const {
  if (command != "undo_config") return false;
  if (enabled != nullptr) *enabled = undo_config_available();
  if (checked != nullptr) *checked = false;
  if (radio != nullptr) *radio = false;
  return true;
}

// TEM-0256: Mac-local Host > Screen maximize toggle state.
bool MacShell::query_screen_maximize_state(const std::string& command, bool* enabled,
                                           bool* checked, bool* radio) const {
  if (command != "screen_maximize_toggle") return false;
  if (enabled != nullptr) *enabled = initialized_;
  if (checked != nullptr) *checked = screen_maximized_;
  if (radio != nullptr) *radio = false;
  return true;
}

// TEM-0256: Mac-local Host > Screen left/right margin radio state.
bool MacShell::query_screen_lr_margin_state(const std::string& command, bool* enabled,
                                            bool* checked, bool* radio) const {
  const bool is_left = (command.rfind("screen_left_margin_", 0) == 0);
  const bool is_right = (command.rfind("screen_right_margin_", 0) == 0);
  if (!is_left && !is_right) return false;
  const std::string suffix = command.substr(is_left ? 19 : 20);
  std::int32_t px = -1;
  try {
    std::size_t pos = 0;
    const int parsed = std::stoi(suffix, &pos);
    if (pos == suffix.size() && parsed >= 0) px = parsed;
  } catch (...) {
    return false;
  }
  if (px < 0 || !is_valid_margin_px(static_cast<std::uint32_t>(px))) return false;
  if (enabled != nullptr) *enabled = (menu_actions_ != nullptr);
  if (checked != nullptr) {
    const std::int32_t current =
        menu_actions_ != nullptr
            ? (is_left ? menu_actions_->config().screen_left_margin
                       : menu_actions_->config().screen_right_margin)
            : 0;
    *checked = (current == px);
  }
  if (radio != nullptr) *radio = true;
  return true;
}

bool MacShell::query_menu_command_id(std::int32_t command_id,
                                     std::string* name_out,
                                     bool* checked_out) const {  if (menu_actions_ == nullptr) return false;
  const neo::MenuActionSpec* spec = menu_actions_->engine().find_by_id(command_id);
  if (spec == nullptr) return false;
  if (!query_menu_command(spec->command, nullptr, checked_out)) return false;
  if (name_out != nullptr) *name_out = spec->command;
  return true;
}

void MacShell::refresh_menu_hooks() {
  if (menu_ == nullptr) return;
  MacMediaController* raw_media = media_.get();
  MacStateController* raw_state = state_.get();
  MacMenuActions* raw_actions = menu_actions_.get();
  const MacShell* raw_shell = this;
  menu_->set_command_state_hook(
      [raw_media, raw_state, raw_actions, raw_shell](
          const std::string& command, bool* enabled, bool* checked,
          bool* radio, std::optional<std::string>* dynamic_label) {
        if (raw_shell != nullptr && command == kMacHostPadCommand) {
          if (enabled != nullptr) *enabled = raw_shell->host_pad_ports() > 0;
          if (checked != nullptr) *checked = false;
          if (radio != nullptr) *radio = false;
          return true;
        }
        if (raw_shell != nullptr && command == kMacVolumeDialogCommand) {
          if (enabled != nullptr) *enabled = raw_shell->vm_config_ != nullptr &&
              !raw_shell->machine_ini_path_.empty() && raw_shell->vm_sound_ != nullptr &&
              !raw_shell->vm_sound_->sound_device_names().empty();
          if (checked != nullptr) *checked = false;
          if (radio != nullptr) *radio = false;
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_sleep_inhibit_state(command, enabled, checked, radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_undo_config_state(command, enabled, checked, radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_screen_maximize_state(command, enabled, checked, radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_screen_lr_margin_state(command, enabled, checked, radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_display_filter_state(command, enabled, checked,
                                                  radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_stretch_mode_state(command, enabled, checked,
                                                radio)) {
          return true;
        }
        // TEM-0194: the item of the fullscreen shows the state of the window.
        if (raw_shell != nullptr &&
            raw_shell->query_fullscreen_state(command, enabled, checked, radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_draw_method_state(command, enabled, checked,
                                               radio, dynamic_label)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_ui_locale_state(command, enabled, checked,
                                             radio)) {
          return true;
        }
        if (raw_shell != nullptr &&
            raw_shell->query_sleep_inhibit_state(command, enabled, checked,
                                                  radio)) {
          return true;
        }
        if (raw_media != nullptr &&
            raw_media->query_menu_command_state(command, enabled, checked, radio, dynamic_label)) {
          return true;
        }
        if (raw_state != nullptr &&
            raw_state->query_menu_command_state(command, enabled, checked, radio, dynamic_label)) {
          return true;
        }
        if (raw_actions != nullptr &&
            (mac_is_device_menu_action(command) || mac_is_floppy_option(command))) {
          if (enabled != nullptr) *enabled = mac_is_floppy_option(command)
              ? raw_actions->floppy_option_enabled(command)
              : raw_actions->device_command_enabled(command);
          if (radio != nullptr) *radio = raw_actions->engine().is_radio(command);
          if (checked != nullptr) *checked = raw_actions->checked(command);
          return true;
        }
        return false;
      });
  menu_->set_label_overrides(mac_menu_label_overrides(mac_resolve_menu_locale(ui_locale_, config_.menu_locale)));
}

Status MacShell::enable_state(const MacStateOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  auto* vm_state = dynamic_cast<IMacVmState*>(vm_.get());
  if (vm_state == nullptr) {
    return Status{Status::Unsupported, "the active VM does not implement IMacVmState"};
  }
  const IMacFrameProvider* provider =
      (board_view_ != nullptr && board_view_->ready())
          ? static_cast<const IMacFrameProvider*>(board_view_.get())
          : static_cast<const IMacFrameProvider*>(vm_.get());
  return enable_state(vm_state, provider, options);
}

Status MacShell::enable_state(IMacVmState* vm_state,
                              const IMacFrameProvider* frame_source,
                              const MacStateOptions& options) {
  if (!initialized_) {
    return invalid("the shell is not initialized");
  }
  auto created = MacStateController::create(vm_state, frame_source, options);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "state controller creation failed"}
               : created.status;
  }
  state_ = std::move(*created.value);
  if (gui_overlay_) {
    gui_overlay_->state = state_.get();
    gui_overlay_->reset_thumbnail_cache();
  }
  refresh_menu_hooks();
  return Status{};
}

Status MacShell::enable_control_plane(const MacControlPlaneOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  auto created = MacControlPlane::create(vm_memory_, options);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "control plane creation failed"}
               : created.status;
  }
  control_plane_ = std::move(*created.value);
  if (step_hooks_bridge_ != nullptr) {
    step_hooks_bridge_->control_plane = control_plane_.get();
  }
  return Status{};
}

Status MacShell::enable_device_catalog(const MacDeviceCatalogOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  auto created = MacDeviceCatalogController::create(vm_semantic_, options);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "device catalog controller creation failed"}
               : created.status;
  }
  device_catalog_ = std::move(*created.value);
  if (step_hooks_bridge_ != nullptr) {
    step_hooks_bridge_->device_catalog = device_catalog_.get();
  }
  return Status{};
}

Status MacShell::enable_observe(const MacObserveOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  const IMacFrameProvider* provider =
      (board_view_ != nullptr && board_view_->ready())
          ? static_cast<const IMacFrameProvider*>(board_view_.get())
          : static_cast<const IMacFrameProvider*>(vm_.get());
  auto created = MacObserveController::create(vm_memory_, provider, options);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "observe controller creation failed"}
               : created.status;
  }
  observe_ = std::move(*created.value);
  bind_presented_screenshot_reader();
  if (step_hooks_bridge_ != nullptr) {
    step_hooks_bridge_->observe = observe_.get();
  }
  return Status{};
}

void MacShell::bind_presented_screenshot_reader() {
  if (observe_ == nullptr) return;
  observe_->set_presented_frame_reader(
      [this]() {
        // The presented frame carries the GUI of the app: it is the frame to
        // read when the GUI shows something the frame of the machine does
        // not carry (a dialog, the toast, the counter indicator of the tap
        // gestures).
        if (quit_confirmation_.is_open() || home_wizard_.is_open() ||
            pad_assignment_dialog_.is_open()) return true;
        // TEM-0291: the dialogs of the Host > Input items are drawn through
        // the atlas of the font too, so the presented frame is the frame to
        // read when they are open.
        if (joy_to_key_dialog_.is_open() || joystick_dialog_.is_open() ||
            screen_margin_dialog_.is_open() || mouse_settings_dialog_.is_open()) return true;
        if (tap_indicator_.shows_transient_state()) return true;
        // TEM-0249: the picker of the media is a dialog of the app's own
        // GUI too, and it draws the names of the files of the media through
        // the font atlas, so it has to be readable from the mailbox (the
        // name of a file with kanji is drawn with the glyphs of the atlas).
        if (gui_overlay_ != nullptr && gui_overlay_->media != nullptr &&
            gui_overlay_->media->picker_open()) {
          return true;
        }
        return gui_overlay_ != nullptr && gui_overlay_->toast.visible(toast_now_ms());
      },
      [this](std::uint32_t* width, std::uint32_t* height) -> Result<ByteBuffer> {
        // Mailbox commands can be dispatched in the same frame as menu.invoke
        // or a selection change. Present any dirty GUI before reading it back.
        const Status presented = screen_.draw_screen_if_dirty();
        if (!presented.ok()) return {presented, std::nullopt};
        ISurfacePort* surface = active_surface();
        if (surface == nullptr) {
          return {Status{Status::NoSurface, "the render chain has no active surface"},
                  std::nullopt};
        }
        if (auto* metal = dynamic_cast<MetalSurface*>(surface)) {
          return metal->read_back_last_present(width, height);
        }
        if (auto* cg = dynamic_cast<CoreGraphicsSurface*>(surface)) {
          return cg->read_back_last_present(width, height);
        }
        if (auto* direct = dynamic_cast<SoftwareSurface*>(surface)) {
          return direct->read_back_last_present(width, height);
        }
        return {Status{Status::Unsupported, "the active surface has no readback API"},
                std::nullopt};
      });
}

Status MacShell::enable_control(const MacControlOptions& options) {
  if (!initialized_ || vm_ == nullptr) {
    return invalid("the shell is not initialized");
  }
  if (vm_control_ == nullptr) {
    return Status{Status::Unsupported, "the active VM does not implement IMacVmControl"};
  }
  auto created = MacControlController::create(vm_control_, vm_memory_, options);
  if (!created.status.ok() || !created.value.has_value()) {
    return created.status.ok()
               ? Status{Status::Unavailable, "control controller creation failed"}
               : created.status;
  }
  control_ = std::move(*created.value);
  bind_control_mouse_handlers();
  if (step_hooks_bridge_ != nullptr) {
    step_hooks_bridge_->control = control_.get();
  }
  return Status{};
}

void MacShell::bind_control_mouse_handlers() {
  if (control_ == nullptr) return;
  control_->set_mouse_toggle_handler([this](bool has_value, bool enabled) -> Status {
    return has_value ? set_mouse_enabled(enabled, /*persist=*/true) : toggle_mouse();
  });
  control_->set_mouse_capture_handler([this](bool has_value, bool captured) -> Status {
    return has_value ? set_mouse_captured(captured) : toggle_mouse_capture();
  });
}

bool MacShell::mouse_enabled() const {
  if (control_ == nullptr || control_->input() == nullptr) return false;
  return control_->input()->mouse_enabled();
}

bool MacShell::mouse_captured() const {
  if (control_ == nullptr || control_->input() == nullptr) return false;
  return control_->input()->mouse_captured();
}

Status MacShell::set_mouse_enabled(bool enabled, bool persist) {
  if (control_ == nullptr || control_->input() == nullptr) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  MacInput* input = control_->input();
  if (!enabled && input->mouse_captured()) {
    (void)set_mouse_captured(false);
  }
  const Status st = enabled ? input->enable_mouse() : input->disable_mouse();
  if (!st.ok()) return st;
  const bool now_enabled = input->mouse_enabled();
  if (icons_wallpaper_ != nullptr) {
    (void)icons_wallpaper_->set_system_toggle(gui::SystemIconKind::Mouse, now_enabled);
  }
  if (vm_control_ != nullptr) {
    (void)vm_control_->vm_set_mouse_enabled(now_enabled);
  }
  if (persist && menu_actions_ != nullptr) {
    menu_actions_->config().mouse_enabled = now_enabled;
    (void)menu_actions_->save();
  }
  mark_visual_dirty();
  return Status{};
}

Status MacShell::toggle_mouse() {
  const Status st = set_mouse_enabled(!mouse_enabled(), /*persist=*/true);
  if (st.ok()) {
    const bool enabled = mouse_enabled();
    std::string toast_text = mac_ui_string("toast.mouse", ui_locale());
    const std::string mode_token = "{state}";
    if (const std::size_t at = toast_text.find(mode_token);
        at != std::string::npos) {
      const std::string mode_id = std::string("mouse.state.") +
                                  (enabled ? "on" : "off") + "." +
                                  (ui_locale() == "ja" ? "ja" : "en");
      toast_text.replace(at, mode_token.size(), mac_ui_string(mode_id, ui_locale()));
    }
    show_toast(toast_text);
  }
  return st;
}

Status MacShell::set_mouse_captured(bool captured) {
  if (control_ == nullptr || control_->input() == nullptr) {
    return Status{Status::Unavailable, "MacInput layer is not initialized"};
  }
  MacInput* input = control_->input();
  const bool was_captured = input->mouse_captured();
  const Status st = input->set_mouse_captured(captured);
  if (!st.ok()) return st;
  const bool now_captured = input->mouse_captured();
  if (now_captured != was_captured && mouse_capture_callback_) {
    mouse_capture_callback_(now_captured);
  }
  return Status{};
}

Status MacShell::toggle_mouse_capture() {
  return set_mouse_captured(!mouse_captured());
}

Status MacShell::route_mouse_input(std::int32_t dx, std::int32_t dy,
                                   std::uint32_t buttons,
                                   std::uint64_t source_id) {
  (void)source_id;
  if (control_ == nullptr) {
    return Status{Status::Unavailable, "control controller is not initialized"};
  }
  return control_->inject_mouse(dx, dy, buttons);
}

Status MacShell::route_host_key(const MacHostKeyEvent& event) {
  if (control_ == nullptr) {
    return Status{Status::Unavailable, "control controller is not initialized"};
  }
  return control_->inject_host_key(event);
}

Status MacShell::release_host_keys() {
  if (control_ == nullptr) {
    return Status{Status::Unavailable, "control controller is not initialized"};
  }
  return control_->release_host_keys();
}

} // namespace neo::mac
