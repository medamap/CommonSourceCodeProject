#pragma once

#include "osd_sound.hpp"

#include <memory>

namespace neo::mac {

// Creates the CoreAudio backed device.
//
// The implementation uses an AudioQueue with 16 bit signed packed stereo
// Linear PCM, which is the encoding of the core's sound buffer, so the audio
// path needs no conversion. Returns nullptr when the platform is not macOS.
std::unique_ptr<IAudioDevice> create_coreaudio_device();

} // namespace neo::mac
