#pragma once

#include "board_view.hpp"
#include "../include/neo/input.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace neo::gui {

enum class BoardPointerPhase { Down, Move, Up, Cancel };
struct BoardPointerEvent {
  std::uint64_t pointer_id = 0;
  std::int32_t surface_x = 0, surface_y = 0;
  BoardPointerPhase phase = BoardPointerPhase::Move;
};
struct BoardCommandRequest { CommandKey command; std::uint64_t source_id = 0; };
struct BoardInputOutcome {
  bool consumed = false;
  std::vector<VirtualKeyAction> virtual_keys;
  std::vector<BoardCommandRequest> commands;
};

class BoardInputController final {
 public:
  BoardInputController(const BoardDocument& document, const BoardTransform& transform,
                       Generation binding_generation);
  Result<BoardInputOutcome> pointer(const BoardPointerEvent& event);
  Result<BoardInputOutcome> focus_lost();
  Result<BoardInputOutcome> layout_destroyed();
  void set_transform(const BoardTransform& transform) { transform_ = transform; }
  std::size_t capture_count() const { return captures_.size(); }

 private:
  struct Binding {
    std::optional<VirtualKey> held_key;
    std::optional<CommandKey> command;
  };
  struct Capture { Binding binding; };
  Result<BoardInputOutcome> release(std::uint64_t pointer_id, KeyPhase phase);
  const Binding* hit(std::int32_t board_x, std::int32_t board_y) const;
  void release_all(BoardInputOutcome* outcome);
  const BoardDocument& document_;
  BoardTransform transform_;
  Generation binding_generation_ = 0;
  std::map<std::uint64_t, Capture> captures_;
};

}  // namespace neo::gui
