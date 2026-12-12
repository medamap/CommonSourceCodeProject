#pragma once

// The adapter between the software window system of the Mac version and the
// board view of the GUI (NeoCSCP/gui/board_view.hpp).
//
// The board view draws the layers of a board through the one transform of
// the board, and the input of the board is captured by its hit regions.  The
// adapter turns the board into an object of the software window system: every
// hit region of the board document becomes a child object, and its rectangle
// is the rectangle of the layer of the region, mapped onto the surface
// through the transform of the board view.  The mapping is the one of the
// board view itself, so the click of the machine and the picture of the board
// cannot disagree.

#include "mac_events.hpp"
#include "mac_events_gui.hpp"
#include "../../gui/board_view.hpp"

#include <memory>
#include <functional>

namespace neo::mac {

// Product callback uses the explicit placement identity, never the document's
// evidence-only legacy_code_literal. `inside` is relative to the hit control.
using BoardPointerHandler = std::function<bool(const std::string&,
                                               const MacPointerEvent&, bool)>;

// Builds the object of a board.
//
// The children of the object are the hit regions of the board document, in
// the order of the document: the last region of the document is the topmost
// object.  A region whose layer is disabled is not interactive, and a region
// without a layer is not an object at all.
std::unique_ptr<WsObject> make_board_object(const neo::gui::BoardDocument& document,
                                             const neo::gui::BoardTransform& transform,
                                             IWsActionSink* sink,
                                             BoardPointerHandler pointer = {});

}  // namespace neo::mac
