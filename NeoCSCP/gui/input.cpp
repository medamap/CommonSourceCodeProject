#include "../include/neo/layout.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace neo::gui {

// This file intentionally owns the GUI-only input contract.  The accepted
// public headers remain frozen: product command meanings and layout numbers
// are supplied by callers as synthetic immutable state.
enum class InputKind { Pointer, Key, Text, Focus };
enum class PointerPhase { Down, Move, Up, Cancel };
enum class TextPhase { CompositionUpdate, Commit, Cancel };

struct PointerInput {
  std::uint64_t pointer_id = 0;
  std::int64_t x_px = 0, y_px = 0;
  PointerPhase phase = PointerPhase::Move;
  Generation layout_generation = 0;
};
struct GuiKeyInput {
  VirtualKey key;
  KeyPhase phase = KeyPhase::Down;
  bool repeat = false;
  std::uint32_t modifiers = 0;
  std::uint64_t sequence = 0;
  Generation mapping_generation = 0;
};
struct GuiTextInput { TextPhase phase = TextPhase::CompositionUpdate; std::string utf8; };
struct GuiFocusInput { bool focused = false; };

struct GuiInputEvent {
  InputKind kind = InputKind::Pointer;
  Generation layout_generation = 0;
  std::optional<PointerInput> pointer;
  std::optional<GuiKeyInput> key;
  std::optional<GuiTextInput> text;
  std::optional<GuiFocusInput> focus;
};

struct GuiCommandRequest {
  std::string request_id;
  CommandKey key;
  Generation generation = 0;
};

struct GuiVmKey {
  VirtualKey key;
  KeyPhase phase = KeyPhase::Cancel;
  bool repeat = false;
  std::uint64_t source_id = 0;
  Generation binding_generation = 0;
};

struct GuiInputOutcome {
  bool consumed = false;
  std::vector<GuiCommandRequest> commands;
  std::vector<GuiVmKey> vm_keys;
  std::optional<std::string> focus_target;
};

class IEmulationOwnerPort {
 public:
  virtual ~IEmulationOwnerPort() = default;
  virtual Status command(const GuiCommandRequest&) = 0;
  virtual Status vm_key(const GuiVmKey&) = 0;
};

struct MenuItem {
  CommandKey command;
  bool enabled = false;
};

namespace {

bool contains(const Rect& r, std::int64_t x, std::int64_t y) {
  return x >= r.x && y >= r.y && x < static_cast<std::int64_t>(r.x) + r.width &&
         y < static_cast<std::int64_t>(r.y) + r.height;
}

bool has_payload(const GuiInputEvent& e) {
  const unsigned count = static_cast<unsigned>(e.pointer.has_value()) +
      static_cast<unsigned>(e.key.has_value()) + static_cast<unsigned>(e.text.has_value()) +
      static_cast<unsigned>(e.focus.has_value());
  if (count != 1) return false;
  switch (e.kind) {
    case InputKind::Pointer: return e.pointer.has_value();
    case InputKind::Key: return e.key.has_value();
    case InputKind::Text: return e.text.has_value();
    case InputKind::Focus: return e.focus.has_value();
  }
  return false;
}

}  // namespace

class IGui {
 public:
  virtual ~IGui() = default;
  virtual Result<GuiInputOutcome> handle_input(const GuiInputEvent&) = 0;
};

class GuiInput final : public IGui {
 public:
  explicit GuiInput(std::shared_ptr<const LayoutSnapshot> snapshot,
                    IEmulationOwnerPort* owner = nullptr)
      : snapshot_(std::move(snapshot)), owner_(owner),
        key_binding_generation_(snapshot_ ? snapshot_->generation : 0),
        command_state_generation_(snapshot_ ? snapshot_->generation : 0),
        menu_state_generation_(snapshot_ ? snapshot_->generation : 0) {}

  void set_snapshot(std::shared_ptr<const LayoutSnapshot> snapshot) {
    snapshot_ = std::move(snapshot);
  }
  void set_owner(IEmulationOwnerPort* owner) { owner_ = owner; }
  // These are deliberately separate domains even when a caller chooses equal
  // fixture values.  Layout rotation must not rewrite either one.
  void set_generation_domains(Generation key_binding, Generation command_state) {
    key_binding_generation_ = key_binding;
    command_state_generation_ = command_state;
  }
  void set_text_focus(bool focused, std::string target = {}) {
    text_focus_ = focused;
    if (focused && !target.empty()) focus_target_ = std::move(target);
    if (!focused) focus_target_.reset();
  }
  void set_popup_stack(std::vector<std::string> stack) { popup_stack_ = std::move(stack); }
  void set_menu(std::vector<MenuItem> items, bool active, std::string target = {},
                Generation state_generation = 0) {
    menu_ = std::move(items); menu_active_ = active; menu_target_ = std::move(target);
    menu_state_generation_ = state_generation ? state_generation : command_state_generation_;
    menu_index_ = menu_.empty() ? 0U : first_enabled();
  }

  Result<GuiInputOutcome> handle_input(const GuiInputEvent& event) override {
    if (!has_payload(event)) return {{Status::InvalidArgument, "exactly one matching payload required"}, std::nullopt};
    if (!snapshot_) return {{Status::InvalidArgument, "missing layout snapshot"}, std::nullopt};
    if (event.kind == InputKind::Pointer) {
      if (event.layout_generation != event.pointer->layout_generation)
        return {{Status::InvalidArgument, "outer and pointer layout generations differ"}, std::nullopt};
      const bool captured_release =
          (event.pointer->phase == PointerPhase::Up || event.pointer->phase == PointerPhase::Cancel) &&
          captures_.find(event.pointer->pointer_id) != captures_.end();
      if (!captured_release && event.layout_generation != snapshot_->generation)
        return {{Status::StaleGeneration, "input layout generation is not current"}, std::nullopt};
    } else if (event.kind == InputKind::Focus && !event.focus->focused) {
      // Focus loss is a release boundary.  It may arrive from the old
      // surface generation and must cancel saved captures before rejection.
    } else if (event.layout_generation != snapshot_->generation) {
      return {{Status::StaleGeneration, "input layout generation is not current"}, std::nullopt};
    }
    switch (event.kind) {
      case InputKind::Pointer: return pointer(*event.pointer);
      case InputKind::Key: return key(*event.key);
      case InputKind::Text: return text(*event.text);
      case InputKind::Focus: return focus(*event.focus);
    }
    return {{Status::InvalidArgument, "unknown input kind"}, std::nullopt};
  }

  // Surface loss has no payload in the wire contract; it follows the same
  // release-first rule as focus loss and is exposed as an explicit GUI seam.
  Result<GuiInputOutcome> surface_lost() {
    GuiInputOutcome out;
    release_all(out);
    out.consumed = !out.vm_keys.empty();
    text_focus_ = false; focus_target_.reset(); menu_active_ = false; popup_stack_.clear();
    return {{}, std::move(out)};
  }

  Status handle_and_dispatch(const GuiInputEvent& event) {
    if (!pending_.empty())
      return {Status::Backpressure, "pending outcome requires retry before a new event"};
    auto result = handle_input(event);
    if (!result.status.ok()) return result.status;
    return dispatch(std::move(*result.value));
  }

  Status dispatch(GuiInputOutcome outcome) {
    if (!pending_.empty()) return {Status::Backpressure, "pending outcome must be retried first"};
    if (!outcome.commands.empty() || !outcome.vm_keys.empty()) {
      if (!outcome.consumed) return {Status::InvalidArgument, "actions require consumed outcome"};
    }
    if (outcome.commands.empty() && outcome.vm_keys.empty()) return {};
    pending_.push_back(std::move(outcome));
    return retry_pending();
  }

  Status retry_pending() {
    if (pending_.empty()) return {};
    if (pending_.front().commands.empty() && pending_.front().vm_keys.empty()) {
      pending_.clear(); next_dispatch_ = 0; return {};
    }
    if (!owner_) return {Status::InvalidArgument, "missing emulation-owner port"};
    GuiInputOutcome& out = pending_.front();
    const std::size_t total = out.commands.size() + out.vm_keys.size();
    while (next_dispatch_ < total) {
      Status status;
      if (next_dispatch_ < out.commands.size()) status = owner_->command(out.commands[next_dispatch_]);
      else status = owner_->vm_key(out.vm_keys[next_dispatch_ - out.commands.size()]);
      if (status.code == Status::Backpressure) return status;
      if (!status.ok()) { pending_.clear(); next_dispatch_ = 0; return status; }
      ++next_dispatch_;
    }
    pending_.clear(); next_dispatch_ = 0;
    return {};
  }

 private:
  struct Capture {
    Placement placement;
    Generation layout_generation = 0;
    Generation binding_generation = 0;
  };

  std::size_t first_enabled() const {
    for (std::size_t i = 0; i < menu_.size(); ++i) if (menu_[i].enabled) return i;
    return 0;
  }

  const Placement* hit(std::int64_t x, std::int64_t y) const {
    // Layout vector order is the accepted stable draw/hit order.  The last
    // eligible placement wins; z is descriptive and never re-sorts ties.
    for (auto it = snapshot_->placements.rbegin(); it != snapshot_->placements.rend(); ++it) {
      const auto& placement = *it;
      if (!placement.enabled || !contains(placement.destination, x, y)) continue;
      return &placement;
    }
    return nullptr;
  }

  void add_release(const Capture& capture, PointerPhase phase, GuiInputOutcome& out,
                   std::uint64_t source) {
    if (capture.placement.held_key) {
      out.vm_keys.push_back({*capture.placement.held_key,
          phase == PointerPhase::Up ? KeyPhase::Up : KeyPhase::Cancel, false,
          source, capture.binding_generation});
    }
    if (capture.placement.command) {
      // Release never invokes a command: the saved binding is released first,
      // while command activation remains a down-only synthetic operation.
    }
  }

  void release_all(GuiInputOutcome& out) {
    for (const auto& item : captures_) add_release(item.second, PointerPhase::Cancel, out, item.first);
    captures_.clear();
  }

  Result<GuiInputOutcome> pointer(const PointerInput& input) {
    GuiInputOutcome out;
    auto found = captures_.find(input.pointer_id);
    if (input.phase == PointerPhase::Down) {
      if (input.layout_generation != snapshot_->generation)
        return {{Status::StaleGeneration, "pointer down layout generation is not current"}, std::nullopt};
      if (found != captures_.end()) return {{Status::InvalidArgument, "duplicate pointer down"}, std::nullopt};
      const Placement* placement = hit(input.x_px, input.y_px);
      if (!placement) return {{}, std::move(out)};
      captures_.emplace(input.pointer_id, Capture{*placement, snapshot_->generation,
                                                  key_binding_generation_});
      out.consumed = placement->command.has_value() || placement->held_key.has_value();
      out.focus_target = placement->id;
      if (placement->command)
        out.commands.push_back({"pointer-" + std::to_string(input.pointer_id), *placement->command,
                                command_state_generation_});
      if (placement->held_key)
        out.vm_keys.push_back({*placement->held_key, KeyPhase::Down, false, input.pointer_id,
                               key_binding_generation_});
      return {{}, std::move(out)};
    }
    if (found == captures_.end()) return {{Status::Unsupported, "late pointer release"}, std::nullopt};
    out.consumed = true; out.focus_target = found->second.placement.id;
    if (input.phase == PointerPhase::Move) return {{}, std::move(out)};
    if (input.phase == PointerPhase::Up || input.phase == PointerPhase::Cancel) {
      add_release(found->second, input.phase, out, input.pointer_id);
      captures_.erase(found);
    }
    return {{}, std::move(out)};
  }

  Result<GuiInputOutcome> key(const GuiKeyInput& input) {
    if (input.mapping_generation != key_binding_generation_)
      return {{Status::StaleGeneration, "key binding generation is not current"}, std::nullopt};
    GuiInputOutcome out;
    if (menu_active_ && input.phase == KeyPhase::Down) {
      const std::string& name = input.key.name;
      if (name == "Keyboard.ArrowDown" || name == "Keyboard.ArrowUp") {
        if (!menu_.empty()) {
          const int step = name == "Keyboard.ArrowDown" ? 1 : -1;
          for (std::size_t n = 0; n < menu_.size(); ++n) {
            menu_index_ = (menu_index_ + menu_.size() + step) % menu_.size();
            if (menu_[menu_index_].enabled) break;
          }
        }
        out.consumed = true; out.focus_target = menu_target_; return {{}, std::move(out)};
      }
      if (name == "Keyboard.Enter") {
        if (menu_state_generation_ != command_state_generation_)
          return {{Status::StaleGeneration, "menu command state generation is stale"}, std::nullopt};
        out.consumed = true; out.focus_target = menu_target_;
        if (!menu_.empty() && menu_[menu_index_].enabled)
          out.commands.push_back({"menu-" + std::to_string(input.sequence), menu_[menu_index_].command,
                                  command_state_generation_});
        return {{}, std::move(out)};
      }
      if (name == "Keyboard.Escape") { menu_active_ = false; out.consumed = true; return {{}, std::move(out)}; }
    }
    return {{}, std::move(out)};
  }

  Result<GuiInputOutcome> text(const GuiTextInput& input) {
    text_phase_ = input.phase;
    if (input.phase == TextPhase::CompositionUpdate) composition_ = input.utf8;
    else if (input.phase == TextPhase::Commit) { committed_text_ = input.utf8; composition_.clear(); }
    else composition_.clear();
    GuiInputOutcome out; out.consumed = text_focus_ || menu_active_; out.focus_target = focus_target_;
    return {{}, std::move(out)};
  }

  Result<GuiInputOutcome> focus(const GuiFocusInput& input) {
    GuiInputOutcome out;
    if (!input.focused) { release_all(out); text_focus_ = false; menu_active_ = false; popup_stack_.clear(); focus_target_.reset(); composition_.clear(); out.consumed = true; }
    return {{}, std::move(out)};
  }

  std::shared_ptr<const LayoutSnapshot> snapshot_;
  IEmulationOwnerPort* owner_ = nullptr;
  std::map<std::uint64_t, Capture> captures_;
  std::vector<MenuItem> menu_;
  std::vector<std::string> popup_stack_;
  std::size_t menu_index_ = 0;
  bool menu_active_ = false, text_focus_ = false;
  std::string menu_target_;
  TextPhase text_phase_ = TextPhase::Cancel;
  std::string composition_, committed_text_;
  Generation key_binding_generation_ = 0;
  Generation command_state_generation_ = 0;
  Generation menu_state_generation_ = 0;
  std::optional<std::string> focus_target_;
  std::deque<GuiInputOutcome> pending_;
  std::size_t next_dispatch_ = 0;
};

}  // namespace neo::gui
