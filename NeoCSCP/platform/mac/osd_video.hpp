#pragma once

#include "neo/render.hpp"
#include "neo/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace neo::mac {

// A frame of the video path.
//
// The pixels use the core's native RGB888 packing (0x00RRGGBB per pixel, the
// value that src/common.h builds with RGB_COLOR for a _RGB888 build). The
// layer converts them into the format of the target, so the backend never has
// to know the format of the VM framebuffer.
struct VideoFrame {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint32_t> pixels;

  bool valid() const {
    return width != 0 && height != 0 &&
           pixels.size() == static_cast<std::size_t>(width) * height;
  }
};

// The framebuffer the video frame is drawn into.
//
// This is the VM framebuffer of the core (the buffer behind
// src/win32/osd.h's vm_screen_buffer). The host owns it and hands it over
// through this interface, so the frozen core is never touched. The format is
// the format of the VM framebuffer:
//
//   Rgb565LE          16 bit little endian, (rr << 11) | (gg << 5) | bb
//   Rgb555LE          16 bit little endian, (rr << 10) | (gg << 5) | bb
//   LegacyArgb8888Value  32 bit numeric value, 0xAARRGGBB
//   Rgba8888          4 bytes per pixel, [R, G, B, A]
//
// The 5 and 6 bit channels are built exactly like the core does it
// (src/common.cpp, RGB_COLOR): the channel is multiplied by 0x1f (or 0x3f for
// the green channel of the 565 format) and divided by 0xff.
struct VideoTargetBuffer {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  PixelFormat format = PixelFormat::LegacyArgb8888Value;
  std::uint32_t stride_bytes = 0;
  std::uint8_t* bytes = nullptr;
};

class IVideoTarget {
 public:
  virtual ~IVideoTarget() = default;

  // Locks the framebuffer and reports its geometry. Returns false when the
  // framebuffer is not available; the layer then draws nothing.
  virtual bool lock(VideoTargetBuffer* buffer) = 0;

  // Unlocks the framebuffer that lock() returned.
  virtual void unlock() = 0;
};

// A capture device (a camera) of the machine.
struct CaptureDevice {
  std::string name;
  std::string unique_id;
};

// The backend seam of the video path.
//
// The layer never talks to AVFoundation itself, it only drives this
// interface. That keeps the rules of the reference (the scaling of the
// frame, the mute of the movie audio, the frame arithmetic of the LaserDisc
// device) testable without a camera and without a movie file.
class IVideoBackend {
 public:
  virtual ~IVideoBackend() = default;

  // Movie player.
  virtual Status open_movie(const std::string& path) = 0;
  virtual void close_movie() = 0;
  virtual Status play_movie() = 0;
  virtual Status pause_movie() = 0;
  virtual Status stop_movie() = 0;

  // Seeks to an absolute frame of the movie.
  virtual Status seek_movie(std::uint32_t frame) = 0;

  // The frame the movie is at. It is 0 when no movie is open.
  virtual std::uint32_t movie_frame() const = 0;

  // The frame rate of the movie in frames per second. It is 0 when no movie
  // is open.
  virtual double movie_frame_rate() const = 0;

  // The sample rate of the movie audio in Hz. It is 0 when the movie has no
  // audio track.
  virtual std::uint32_t movie_sound_rate() const = 0;

  virtual bool movie_playing() const = 0;
  virtual bool movie_paused() const = 0;

  // Mutes the movie audio. `left` and `right` are the mute flags of the two
  // channels.
  virtual Status set_movie_mute(bool left, bool right) = 0;

  // Capture device.
  virtual Status enum_capture_devs(std::vector<CaptureDevice>* devices) = 0;
  virtual Status open_capture(std::size_t index) = 0;
  virtual void close_capture() = 0;

  // Selects the channel of a TV tuner. The status is neo::Status::Unsupported
  // on a machine without a tuner.
  virtual Status set_capture_channel(int channel) = 0;

  // Lists the picture formats the capture device at `index` supports. The
  // strings are human readable, for example "640x480". The status is
  // neo::Status::Unavailable when the device does not exist.
  virtual Status capture_formats(std::size_t index,
                                  std::vector<std::string>* formats) = 0;

  // True while a capture device is open.
  virtual bool capture_open() const = 0;

  // Copies the latest frame of the active source (the movie or the capture
  // device) into `frame`. It never blocks and never waits for a frame; it
  // returns false when no frame is available.
  virtual bool fetch_frame(VideoFrame* frame) = 0;
};

// Configuration of the Mac video layer.
struct VideoConfig {
  // Required. The VM framebuffer the video frame is drawn into.
  IVideoTarget* target = nullptr;
  // The backend. It may be null on a machine without a video source; the
  // layer then stays alive and clears the framebuffer, like the reference
  // does when it has no sample grabber.
  IVideoBackend* backend = nullptr;
};

// Counters of the video path.
struct VideoMetrics {
  // Drawing.
  std::uint64_t frames_drawn = 0;       // frames written into the target
  std::uint64_t frames_cleared = 0;     // frames replaced by black
  std::uint64_t frames_missing = 0;     // polls without a frame
  std::uint64_t scaled_frames = 0;      // frames that were scaled
  std::uint64_t tiled_frames = 0;       // frames that were tiled before the scale
  std::uint64_t flipped_frames = 0;     // frames that were flipped vertically
  std::uint64_t lock_failures = 0;      // locks of the target that failed
  // Movie.
  std::uint64_t movie_opens = 0;
  std::uint64_t movie_closes = 0;
  std::uint64_t movie_plays = 0;
  std::uint64_t movie_pauses = 0;
  std::uint64_t movie_stops = 0;
  std::uint64_t movie_seeks = 0;
  std::uint64_t mute_requests = 0;
  std::uint64_t partial_mutes = 0;      // mutes of a single channel only
  // Capture.
  std::uint64_t capture_enumerations = 0;
  std::uint64_t capture_opens = 0;
  std::uint64_t capture_closes = 0;
  std::uint64_t capture_devices = 0;
  std::uint64_t channel_requests = 0;
  std::uint64_t channel_unsupported = 0;
};

// Mac implementation of the core's osd_video.
//
// The reference is src/win32/osd_video.cpp, which is built on DirectShow and
// realizes two features:
//
//   * the movie player (USE_MOVIE_PLAYER): a video file is played back and
//     its picture is superimposed on the VM framebuffer, which is how the
//     LaserDisc device of the core (src/vm/ld700.cpp) shows its picture;
//   * the capture device (USE_VIDEO_CAPTURE): a camera is opened and its
//     picture is superimposed on the VM framebuffer as well.
//
// Model:
//
//   core thread                     Mac layer                    backend
//   ------------                     ---------                    -------
//   get_video_buffer()  --draw-->  scale + convert  --frame-->  IVideoBackend
//   play/pause/stop/seek  ------->  state machine  --------->  AVPlayer
//   open/close capture   -------->  state machine  --------->  AVCaptureSession
//
// * The layer never includes a core header and never calls the emulator, so
//   src/** and every .rc file stay untouched.
// * The step never blocks. The Win32 build is event driven (the DirectShow
//   graph pushes the samples), the Mac layer polls the backend for the latest
//   frame instead, like the console and the sound layer do.
// * The scaling rules are the rules of the reference's get_video_buffer(): the
//   frame is copied one to one when the sizes are equal, it is scaled down
//   when the framebuffer is smaller, and it is tiled up to a multiple of its
//   own size and then scaled down when the framebuffer is bigger.
// * The scaling is nearest neighbour (the COLORONCOLOR mode of the
//   reference's StretchBlt), not bilinear, so the result is deterministic and
//   reproducible.
// * A .ogv movie is drawn upside down, exactly like the reference does
//   (bVerticalReversed is set from the file extension).
class MacVideo {
 public:
  MacVideo() = default;
  ~MacVideo();
  MacVideo(const MacVideo&) = delete;
  MacVideo& operator=(const MacVideo&) = delete;

  // Validates the configuration and prepares the layer.
  Status initialize(const VideoConfig& config);

  // Releases the sources and forgets the configuration.
  Status release();

  // True between initialize() and release().
  bool initialized() const { return initialized_; }

  // Core entry point: OSD::get_video_buffer. Draws the current frame of the
  // active source into the VM framebuffer, or clears the framebuffer when
  // there is no frame.
  void get_video_buffer();

  // Core entry point: OSD::mute_video_dev. The reference mutes the movie
  // audio (both channels) or moves the balance to one side.
  void mute_video_dev(bool left, bool right);

  // Core entry point: OSD::open_movie_file.
  bool open_movie_file(const std::string& path);

  // Core entry point: OSD::close_movie_file.
  void close_movie_file();

  // Core entry point: OSD::play_movie.
  void play_movie();

  // Core entry point: OSD::stop_movie.
  void stop_movie();

  // Core entry point: OSD::pause_movie.
  void pause_movie();

  // Core entry point: OSD::get_movie_frame_rate. The value is the frame rate
  // of the movie in frames per second, which is what the LaserDisc device
  // expects (src/vm/ld700.cpp scales its seek numbers with it).
  double get_movie_frame_rate() const;

  // Core entry point: OSD::get_movie_sound_rate. The value is the sample rate
  // of the movie audio in Hz.
  int get_movie_sound_rate() const;

  // Core entry point: OSD::set_cur_movie_frame.
  //
  // `frame` is the frame to seek to. A negative frame seeks backwards and a
  // positive frame seeks forwards, and `relative` makes the seek relative to
  // the current frame. The reference ignores the relative flag and always
  // seeks to the absolute position; the layer implements the flag because the
  // core passes it (src/vm/ld700.cpp).
  void set_cur_movie_frame(int frame, bool relative);

  // Core entry point: OSD::get_cur_movie_frame.
  std::uint32_t get_cur_movie_frame() const;

  // True while the movie plays, true while it is paused. They are the
  // now_movie_play and now_movie_pause flags of the reference.
  bool now_movie_play() const { return now_movie_play_; }
  bool now_movie_pause() const { return now_movie_pause_; }

  // Core entry point: OSD::enum_capture_devs.
  void enum_capture_devs();

  // Core entry point: OSD::get_num_capture_devs.
  int get_num_capture_devs() const { return static_cast<int>(capture_devs_.size()); }

  // Core entry point: OSD::get_capture_dev_name.
  std::string get_capture_dev_name(int index) const;

  // Core entry point: OSD::open_capture_dev. The `pin` flag of the reference
  // asks for the property page of the device; the Mac has no such page, so
  // the flag is ignored and the device is opened with its default format.
  void open_capture_dev(int index, bool pin);

  // Core entry point: OSD::close_capture_dev.
  void close_capture_dev();

  // Core entry point: OSD::get_cur_capture_dev_index. It is -1 when no device
  // is open.
  int get_cur_capture_dev_index() const { return cur_capture_dev_index_; }

  // The Mac counterpart of the reference's show_capture_dev_filter(),
  // show_capture_dev_pin() and show_capture_dev_source(). The reference opens
  // the property pages of the DirectShow device; the Mac has no such pages, so
  // the layer reports the formats of the device instead of opening a dialog.
  Status describe_capture_dev(int index, std::vector<std::string>* formats);

  // Core entry point: OSD::set_capture_dev_channel. The status is
  // neo::Status::Unsupported on a machine without a TV tuner.
  Status set_capture_dev_channel(int channel);

  // Counters of the video path.
  VideoMetrics metrics() const { return metrics_; }

 private:
  // True when a movie or a capture device is the active source.
  bool source_active() const;

  // Draws the frame into the target, following the rules of the reference.
  void draw_frame(const VideoFrame& frame, const VideoTargetBuffer& target);

  // Scales the frame into the size of the target, following the rules of the
  // reference's get_video_buffer(). The result is in RGB888.
  void scale_frame(const VideoFrame& frame, std::uint32_t dst_width,
                   std::uint32_t dst_height, std::vector<std::uint32_t>* out);

  // Writes the RGB888 image into the target buffer.
  void write_to_target(const std::vector<std::uint32_t>& image,
                       std::uint32_t dst_width, std::uint32_t dst_height,
                       const VideoTargetBuffer& target, bool flip_vertical);

  // The movie file is drawn upside down when its extension is .ogv, which is
  // what the reference does.
  bool vertical_reversed() const { return vertical_reversed_; }

  VideoConfig config_{};
  std::vector<CaptureDevice> capture_devs_;
  std::string movie_path_;
  bool vertical_reversed_ = false;
  bool now_movie_play_ = false;
  bool now_movie_pause_ = false;
  bool movie_open_ = false;
  int cur_capture_dev_index_ = -1;
  bool initialized_ = false;
  VideoMetrics metrics_{};
};

} // namespace neo::mac
