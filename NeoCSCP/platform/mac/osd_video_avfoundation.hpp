#pragma once

#include "osd_video.hpp"

#include <memory>

namespace neo::mac {

// Creates the AVFoundation backed video backend of the Mac layer.
//
// The backend realizes the two features of the reference's osd_video:
//
//   * the movie player is an AVPlayer with an AVPlayerItemVideoOutput, so the
//     picture of the movie is read back as a pixel buffer;
//   * the capture device is an AVCaptureSession with a video data output, so
//     the picture of the camera is read back as a pixel buffer.
//
// Returns nullptr when the platform is not macOS. The caller owns the
// backend and destroys it with the layer.
std::unique_ptr<IVideoBackend> create_avfoundation_video_backend();

} // namespace neo::mac
