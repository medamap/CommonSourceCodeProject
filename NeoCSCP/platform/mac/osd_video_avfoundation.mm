#include "osd_video_avfoundation.hpp"

#if defined(__APPLE__)

#include <AVFoundation/AVFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace neo::mac {
namespace {

// The holder of the latest picture of the capture device.
//
// The capture device delivers its pictures on the queue of the video data
// output, the layer reads them from the emulation thread, so the picture is
// guarded by a mutex.
class CaptureFrameHolder {
 public:
  void store(CVPixelBufferRef buffer) {
    if (buffer == nullptr) {
      return;
    }
    CVPixelBufferRetain(buffer);
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_ != nullptr) {
      CVPixelBufferRelease(buffer_);
    }
    buffer_ = buffer;
    ++frames_;
  }

  bool copy(VideoFrame* frame) {
    if (frame == nullptr) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_ == nullptr) {
      return false;
    }
    return pixel_buffer_to_frame(buffer_, frame);
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_ != nullptr) {
      CVPixelBufferRelease(buffer_);
      buffer_ = nullptr;
    }
  }

  std::uint64_t frames() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return frames_;
  }

 private:
  static bool pixel_buffer_to_frame(CVPixelBufferRef buffer, VideoFrame* frame);

  mutable std::mutex mutex_;
  CVPixelBufferRef buffer_ = nullptr;
  std::uint64_t frames_ = 0;
};

// Converts a 32 bit BGRA pixel buffer into the RGB888 packing of the core
// (0x00RRGGBB per pixel, the value that src/common.h builds with RGB_COLOR).
bool convert_pixel_buffer(CVPixelBufferRef buffer, VideoFrame* frame) {
  if (buffer == nullptr || frame == nullptr) {
    return false;
  }
  if (CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
    return false;
  }
  const std::size_t width = CVPixelBufferGetWidth(buffer);
  const std::size_t height = CVPixelBufferGetHeight(buffer);
  const std::size_t stride = CVPixelBufferGetBytesPerRow(buffer);
  const std::uint8_t* base =
      static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(buffer));
  if (base == nullptr || width == 0 || height == 0) {
    CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
    return false;
  }
  frame->width = static_cast<std::uint32_t>(width);
  frame->height = static_cast<std::uint32_t>(height);
  frame->pixels.assign(width * height, 0U);
  for (std::size_t y = 0; y < height; ++y) {
    const std::uint8_t* row = base + y * stride;
    for (std::size_t x = 0; x < width; ++x) {
      const std::uint8_t blue = row[x * 4 + 0];
      const std::uint8_t green = row[x * 4 + 1];
      const std::uint8_t red = row[x * 4 + 2];
      frame->pixels[y * width + x] = (static_cast<std::uint32_t>(red) << 16) |
                                     (static_cast<std::uint32_t>(green) << 8) |
                                     static_cast<std::uint32_t>(blue);
    }
  }
  CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
  return true;
}

bool CaptureFrameHolder::pixel_buffer_to_frame(CVPixelBufferRef buffer,
                                                VideoFrame* frame) {
  return convert_pixel_buffer(buffer, frame);
}

} // namespace
} // namespace neo::mac

// The delegate of the capture device.
//
// The class is declared outside of the namespace because an Objective-C class
// cannot be declared inside one. It only forwards the picture into the
// holder, which lives in the namespace of the layer.
@interface NeoMacCaptureDelegate : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
@public
  neo::mac::CaptureFrameHolder* holder;
}
- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
           fromConnection:(AVCaptureConnection*)connection;
@end

@implementation NeoMacCaptureDelegate

- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
           fromConnection:(AVCaptureConnection*)connection {
  (void)output;
  (void)connection;
  if (holder == nullptr) {
    return;
  }
  CVImageBufferRef image = CMSampleBufferGetImageBuffer(sampleBuffer);
  if (image == nullptr) {
    return;
  }
  holder->store(image);
}

@end

namespace neo {
namespace mac {
namespace {

// The AVFoundation backed video backend.
//
// The movie player is an AVPlayer with an AVPlayerItemVideoOutput, so the
// picture of the movie is read back as a pixel buffer. The capture device is
// an AVCaptureSession with a video data output, so the picture of the camera
// is read back as a pixel buffer too.
class AvFoundationVideoBackend final : public IVideoBackend {
 public:
  AvFoundationVideoBackend() = default;

  ~AvFoundationVideoBackend() override {
    close_movie();
    close_capture();
  }

  Status open_movie(const std::string& path) override {
    close_movie();
    @autoreleasepool {
      NSString* ns_path = [NSString stringWithUTF8String:path.c_str()];
      if (ns_path == nil) {
        return Status{Status::InvalidArgument, "the movie path is not UTF-8"};
      }
      NSURL* url = [NSURL fileURLWithPath:ns_path];
      if (url == nil) {
        return Status{Status::InvalidArgument, "the movie path is not a file"};
      }
      AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
      if (asset == nil) {
        return Status{Status::Unavailable, "the movie could not be opened"};
      }

      AVPlayerItem* item = [AVPlayerItem playerItemWithAsset:asset];
      if (item == nil) {
        return Status{Status::Unavailable, "the movie has no player item"};
      }

      AVPlayerItemVideoOutput* output = [[AVPlayerItemVideoOutput alloc]
          initWithPixelBufferAttributes:@{
            (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey:
                @((int)kCVPixelFormatType_32BGRA)
          }];
      if (output == nil) {
        return Status{Status::Unavailable, "the video output could not be made"};
      }
      [item addOutput:output];

      AVPlayer* player = [AVPlayer playerWithPlayerItem:item];
      if (player == nil) {
        [output release];
        return Status{Status::Unavailable, "the player could not be made"};
      }
      [player setActionAtItemEnd:AVPlayerActionAtItemEndPause];
      [player setVolume:1.0f];
      [player setMuted:NO];

      double rate = 0.0;
      // The metadata of the asset is read with the synchronous accessors of
      // AVAsset. They are deprecated since macOS 15, but they are the only
      // ones that answer without a run loop, and the layer needs the frame
      // rate of the movie right after it was opened (the LaserDisc device of
      // the core asks for it in the same step).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      AVAssetTrack* video_track = [[asset tracksWithMediaType:AVMediaTypeVideo] firstObject];
      if (video_track != nil) {
        rate = static_cast<double>([video_track nominalFrameRate]);
      }

      std::uint32_t sound_rate = 0;
      AVAssetTrack* audio_track = [[asset tracksWithMediaType:AVMediaTypeAudio] firstObject];
      if (audio_track != nil) {
        for (id description in [audio_track formatDescriptions]) {
          CMAudioFormatDescriptionRef format =
              (__bridge CMAudioFormatDescriptionRef)description;
          const AudioStreamBasicDescription* basic =
              CMAudioFormatDescriptionGetStreamBasicDescription(format);
          if (basic != nullptr && basic->mSampleRate > 0) {
            sound_rate = static_cast<std::uint32_t>(basic->mSampleRate);
            break;
          }
        }
      }

#pragma clang diagnostic pop
      player_ = [player retain];
      video_output_ = output;
      item_ = [item retain];
      frame_rate_ = rate;
      sound_rate_ = sound_rate;
      return Status{};
    }
  }

  void close_movie() override {
    @autoreleasepool {
      if (player_ != nil) {
        [player_ pause];
        [player_ release];
        player_ = nil;
      }
      if (video_output_ != nil) {
        [video_output_ release];
        video_output_ = nil;
      }
      if (item_ != nil) {
        [item_ release];
        item_ = nil;
      }
      frame_rate_ = 0.0;
      sound_rate_ = 0;
    }
  }

  Status play_movie() override {
    if (player_ == nil) {
      return Status{Status::InvalidArgument, "no movie is open"};
    }
    @autoreleasepool {
      [player_ play];
    }
    return Status{};
  }

  Status pause_movie() override {
    if (player_ == nil) {
      return Status{Status::InvalidArgument, "no movie is open"};
    }
    @autoreleasepool {
      [player_ pause];
    }
    return Status{};
  }

  Status stop_movie() override {
    if (player_ == nil) {
      return Status{Status::InvalidArgument, "no movie is open"};
    }
    @autoreleasepool {
      [player_ pause];
      [player_ seekToTime:kCMTimeZero
          toleranceBefore:kCMTimeZero
           toleranceAfter:kCMTimeZero];
    }
    return Status{};
  }

  Status seek_movie(std::uint32_t frame) override {
    if (player_ == nil) {
      return Status{Status::InvalidArgument, "no movie is open"};
    }
    if (frame_rate_ <= 0.0) {
      return Status{Status::Unsupported, "the movie has no frame rate"};
    }
    @autoreleasepool {
      const double seconds = static_cast<double>(frame) / frame_rate_;
      const CMTime time = CMTimeMakeWithSeconds(seconds, 600);
      [player_ seekToTime:time
          toleranceBefore:kCMTimeZero
           toleranceAfter:kCMTimeZero];
    }
    return Status{};
  }

  std::uint32_t movie_frame() const override {
    if (player_ == nil || frame_rate_ <= 0.0) {
      return 0;
    }
    const CMTime time = [player_ currentTime];
    if (CMTIME_IS_INVALID(time)) {
      return 0;
    }
    const double seconds = CMTimeGetSeconds(time);
    if (seconds < 0.0) {
      return 0;
    }
    return static_cast<std::uint32_t>(seconds * frame_rate_ + 0.5);
  }

  double movie_frame_rate() const override { return frame_rate_; }

  std::uint32_t movie_sound_rate() const override { return sound_rate_; }

  bool movie_playing() const override {
    if (player_ == nil) {
      return false;
    }
    return [player_ rate] != 0.0f;
  }

  bool movie_paused() const override {
    if (player_ == nil) {
      return false;
    }
    return [player_ rate] == 0.0f;
  }

  Status set_movie_mute(bool left, bool right) override {
    if (player_ == nil) {
      return Status{Status::InvalidArgument, "no movie is open"};
    }
    @autoreleasepool {
      // The Mac player has no balance, so a mute of a single channel is
      // applied as the volume of the whole player.
      [player_ setMuted:(left && right) ? YES : NO];
      [player_ setVolume:1.0f];
    }
    return Status{};
  }

  Status enum_capture_devs(std::vector<CaptureDevice>* devices) override {
    if (devices == nullptr) {
      return Status{Status::InvalidArgument, "the device list is missing"};
    }
    devices->clear();
    @autoreleasepool {
      NSArray* types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera ];
      if (@available(macOS 14.0, *)) {
        types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera,
                   AVCaptureDeviceTypeExternal ];
      }
      AVCaptureDeviceDiscoverySession* session =
          [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                                mediaType:AVMediaTypeVideo
                                                                 position:AVCaptureDevicePositionUnspecified];
      if (session == nil) {
        return Status{Status::Unavailable, "the capture devices could not be listed"};
      }
      for (AVCaptureDevice* device in [session devices]) {
        CaptureDevice entry;
        entry.name = device.localizedName.UTF8String != nullptr
                         ? device.localizedName.UTF8String
                         : "";
        entry.unique_id = device.uniqueID.UTF8String != nullptr
                              ? device.uniqueID.UTF8String
                              : "";
        devices->push_back(entry);
      }
    }
    return Status{};
  }

  Status open_capture(std::size_t index) override {
    close_capture();
    @autoreleasepool {
      NSArray* types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera ];
      if (@available(macOS 14.0, *)) {
        types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera,
                   AVCaptureDeviceTypeExternal ];
      }
      AVCaptureDeviceDiscoverySession* session =
          [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                                mediaType:AVMediaTypeVideo
                                                                 position:AVCaptureDevicePositionUnspecified];
      if (session == nil) {
        return Status{Status::Unavailable, "the capture devices could not be listed"};
      }
      NSArray* devices = [session devices];
      if (index >= [devices count]) {
        return Status{Status::InvalidArgument, "there is no such capture device"};
      }
      AVCaptureDevice* device = devices[index];
      NSError* error = nil;
      AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device
                                                                           error:&error];
      if (input == nil) {
        return Status{Status::Unavailable,
                      "the capture device could not be opened, the camera access is "
                      "most likely not granted"};
      }
      AVCaptureSession* session_capture = [[AVCaptureSession alloc] init];
      if (session_capture == nil) {
        [input release];
        return Status{Status::Unavailable, "the capture session could not be made"};
      }
      [session_capture beginConfiguration];
      if (![session_capture canAddInput:input]) {
        [session_capture commitConfiguration];
        [session_capture release];
        [input release];
        return Status{Status::Unavailable, "the capture device was refused"};
      }
      [session_capture addInput:input];

      AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
      [output setVideoSettings:@{
        (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey:
            @((int)kCVPixelFormatType_32BGRA)
      }];
      [output setAlwaysDiscardsLateVideoFrames:YES];
      if (![session_capture canAddOutput:output]) {
        [session_capture commitConfiguration];
        [session_capture release];
        [output release];
        [input release];
        return Status{Status::Unavailable, "the capture output was refused"};
      }
      [session_capture addOutput:output];
      [session_capture commitConfiguration];

      NeoMacCaptureDelegate* delegate = [[NeoMacCaptureDelegate alloc] init];
      delegate->holder = &holder_;
      [output setSampleBufferDelegate:delegate queue:dispatch_get_main_queue()];

      [session_capture startRunning];

      capture_session_ = session_capture;
      capture_output_ = output;
      capture_delegate_ = delegate;
      capture_input_ = input;
      return Status{};
    }
  }

  void close_capture() override {
    @autoreleasepool {
      if (capture_session_ != nil) {
        [capture_session_ stopRunning];
        [capture_session_ release];
        capture_session_ = nil;
      }
      if (capture_output_ != nil) {
        [capture_output_ setSampleBufferDelegate:nil queue:NULL];
        [capture_output_ release];
        capture_output_ = nil;
      }
      if (capture_delegate_ != nil) {
        capture_delegate_->holder = nullptr;
        [capture_delegate_ release];
        capture_delegate_ = nil;
      }
      if (capture_input_ != nil) {
        [capture_input_ release];
        capture_input_ = nil;
      }
      holder_.clear();
    }
  }

  Status set_capture_channel(int channel) override {
    (void)channel;
    // The Mac has no TV tuner in the AVFoundation capture stack, so the
    // layer reports the missing feature instead of pretending to select it.
    return Status{Status::Unsupported, "the Mac capture stack has no TV tuner"};
  }

  Status capture_formats(std::size_t index, std::vector<std::string>* formats) override {
    if (formats == nullptr) {
      return Status{Status::InvalidArgument, "the format list is missing"};
    }
    formats->clear();
    @autoreleasepool {
      NSArray* types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera ];
      if (@available(macOS 14.0, *)) {
        types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera,
                   AVCaptureDeviceTypeExternal ];
      }
      AVCaptureDeviceDiscoverySession* session =
          [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                                mediaType:AVMediaTypeVideo
                                                                 position:AVCaptureDevicePositionUnspecified];
      if (session == nil || index >= [[session devices] count]) {
        return Status{Status::InvalidArgument, "there is no such capture device"};
      }
      AVCaptureDevice* device = [[session devices] objectAtIndex:index];
      for (AVCaptureDeviceFormat* format in device.formats) {
        const CMVideoDimensions size = CMVideoFormatDescriptionGetDimensions(
            format.formatDescription);
        char text[64];
        std::snprintf(text, sizeof(text), "%dx%d", static_cast<int>(size.width),
                      static_cast<int>(size.height));
        formats->push_back(std::string(text));
      }
    }
    return Status{};
  }

  bool capture_open() const override { return capture_session_ != nil; }

  bool fetch_frame(VideoFrame* frame) override {
    if (frame == nullptr) {
      return false;
    }
    @autoreleasepool {
      if (capture_session_ != nil) {
        return holder_.copy(frame);
      }
      if (video_output_ == nil) {
        return false;
      }
      const CMTime item_time = [player_ currentTime];
      if (CMTIME_IS_INVALID(item_time)) {
        return false;
      }
      CVPixelBufferRef buffer =
          [video_output_ copyPixelBufferForItemTime:item_time itemTimeForDisplay:nullptr];
      if (buffer == nullptr) {
        return false;
      }
      const bool ok = convert_pixel_buffer(buffer, frame);
      CVPixelBufferRelease(buffer);
      return ok;
    }
  }

 private:
  AVPlayer* player_ = nil;
  AVPlayerItem* item_ = nil;
  AVPlayerItemVideoOutput* video_output_ = nil;
  AVCaptureSession* capture_session_ = nil;
  AVCaptureVideoDataOutput* capture_output_ = nil;
  AVCaptureDeviceInput* capture_input_ = nil;
  NeoMacCaptureDelegate* capture_delegate_ = nil;
  CaptureFrameHolder holder_;
  double frame_rate_ = 0.0;
  std::uint32_t sound_rate_ = 0;
};

} // namespace

std::unique_ptr<IVideoBackend> create_avfoundation_video_backend() {
  return std::unique_ptr<IVideoBackend>(new AvFoundationVideoBackend());
}

} // namespace mac
} // namespace neo

#else

namespace neo {
namespace mac {

std::unique_ptr<IVideoBackend> create_avfoundation_video_backend() {
  return nullptr;
}

} // namespace mac
} // namespace neo

#endif
