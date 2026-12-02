#pragma once

#include "osd_midi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// A CoreMIDI destination (an output endpoint of the machine).
struct CoreMidiDestination {
  std::string name;
  std::string manufacturer;
  std::string unique_id;
};

// Lists the CoreMIDI destinations of the machine.
//
// The status is neo::Status::Unavailable when the machine has no MIDI output
// at all. The list is never faked: a machine without a destination reports
// that fact.
Status list_coremidi_destinations(std::vector<CoreMidiDestination>& out);

// Creates the CoreMIDI backed output device for the destination at `index`.
//
// The device opens the destination when the layer opens it. When the machine
// has no destination the open fails with neo::Status::Unavailable. Returns
// nullptr when the platform is not macOS.
std::unique_ptr<IMidiOutputDevice> create_coremidi_output(std::size_t index = 0);

} // namespace neo::mac
