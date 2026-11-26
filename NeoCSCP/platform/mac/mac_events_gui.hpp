#pragma once

// The adapters between the software window system of the Mac version and the
// GUI foundation of the port: the layout snapshot of the M4 layout
// (neo/layout.hpp) and the board view of the GUI (NeoCSCP/gui/board_view.hpp).
//
// The adapters build the object tree of the software window system out of the
// drawing objects of the GUI, so the events of the machine are captured by
// the very objects that are drawn.  The capture of an object produces the
// commands and the virtual keys of the GUI input layer, and the virtual keys
// are the actions of the M4 input router (NeoCSCP/src/input/input_router.cpp).
//
// The adapter of the layout snapshot is here; the adapter of the board view
// is in mac_events_board.hpp, because the board view is a module of the GUI
// and the port does not link it.

#include "mac_events.hpp"
#include "neo/layout.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace neo::mac {

// The sink of the actions of the objects of the software window system.
class IWsActionSink {
 public:
  virtual ~IWsActionSink() = default;

  // A command of a placement.
  virtual Status command(const neo::CommandKey& command, std::uint64_t source_id) = 0;

  // A virtual key of a placement.  The action is the one of the M4 input
  // router: the binding generation has to match the generation of the
  // profile of the router.
  virtual Status virtual_key(const neo::VirtualKeyAction& action) = 0;
};

// Builds the objects of a layout snapshot.
//
// Every placement of the snapshot becomes an object of the tree, in the
// order of the snapshot: the last placement of the snapshot is the topmost
// object.  The rectangle of the placement is the rectangle of the object and
// its hit region.  A placement that is not enabled is not interactive.
std::unique_ptr<WsObject> make_layout_objects(const neo::LayoutSnapshot& snapshot,
                                               IWsActionSink* sink);

}  // namespace neo::mac
