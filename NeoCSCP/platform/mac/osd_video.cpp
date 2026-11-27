#include "osd_video.hpp"

#include <cctype>
#include <cstring>

namespace neo::mac {
namespace {

// The number of capture devices the layer keeps. The reference uses the same
// limit (MAX_CAPTURE_DEVS in src/win32/osd.h).
constexpr std::size_t kMaxCaptureDevices = 16;

bool has_extension(const std::string& path, const char* extension) {
  const std::size_t length = std::strlen(extension);
  if (path.size() < length) {
    return false;
  }
  const std::size_t offset = path.size() - length;
  for (std::size_t i = 0; i < length; ++i) {
    const char lhs = static_cast<char>(
        std::tolower(static_cast<unsigned char>(path[offset + i])));
    const char rhs = static_cast<char>(
        std::tolower(static_cast<unsigned char>(extension[i])));
    if (lhs != rhs) {
      return false;
    }
  }
  return true;
}

std::size_t bytes_per_pixel(PixelFormat format) {
  if (format == PixelFormat::Rgb565LE || format == PixelFormat::Rgb555LE) {
    return 2U;
  }
  return 4U;
}

// The channel packing of the core (src/common.cpp, RGB_COLOR): the channel is
// multiplied by the number of the levels and divided by 0xff.
std::uint32_t channel_5(std::uint32_t value) {
  return (value * 0x1fU) / 0xffU;
}

std::uint32_t channel_6(std::uint32_t value) {
  return (value * 0x3fU) / 0xffU;
}

void pack_pixel(std::uint32_t rgb, PixelFormat format, std::uint8_t* dst) {
  const std::uint32_t red = (rgb >> 16) & 0xffU;
  const std::uint32_t green = (rgb >> 8) & 0xffU;
  const std::uint32_t blue = rgb & 0xffU;
  switch (format) {
    case PixelFormat::Rgb565LE: {
      const std::uint16_t value = static_cast<std::uint16_t>(
          (channel_5(red) << 11) | (channel_6(green) << 5) | channel_5(blue));
      dst[0] = static_cast<std::uint8_t>(value & 0xffU);
      dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
      break;
    }
    case PixelFormat::Rgb555LE: {
      const std::uint16_t value = static_cast<std::uint16_t>(
          (channel_5(red) << 10) | (channel_5(green) << 5) | channel_5(blue));
      dst[0] = static_cast<std::uint8_t>(value & 0xffU);
      dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
      break;
    }
    case PixelFormat::Rgba8888: {
      dst[0] = static_cast<std::uint8_t>(red);
      dst[1] = static_cast<std::uint8_t>(green);
      dst[2] = static_cast<std::uint8_t>(blue);
      dst[3] = 0xffU;
      break;
    }
    case PixelFormat::LegacyArgb8888Value: {
      // The legacy value of the core is 0x00RRGGBB (src/common.h, RGB_COLOR).
      // The high byte is ignored by the render layer, which reads the alpha
      // of the framebuffer as 255.
      const std::uint32_t value = (red << 16) | (green << 8) | blue;
      dst[0] = static_cast<std::uint8_t>(value & 0xffU);
      dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
      dst[2] = static_cast<std::uint8_t>((value >> 16) & 0xffU);
      dst[3] = static_cast<std::uint8_t>((value >> 24) & 0xffU);
      break;
    }
  }
}

} // namespace

MacVideo::~MacVideo() {
  if (initialized_) {
    release();
  }
}

Status MacVideo::initialize(const VideoConfig& config) {
  if (config.target == nullptr) {
    return Status{Status::InvalidArgument, "the video layer needs a target"};
  }
  config_ = config;
  capture_devs_.clear();
  movie_path_.clear();
  vertical_reversed_ = false;
  now_movie_play_ = false;
  now_movie_pause_ = false;
  movie_open_ = false;
  cur_capture_dev_index_ = -1;
  metrics_ = VideoMetrics{};
  initialized_ = true;
  return Status{};
}

Status MacVideo::release() {
  if (!initialized_) {
    return Status{};
  }
  if (config_.backend != nullptr) {
    if (movie_open_) {
      config_.backend->close_movie();
    }
    if (cur_capture_dev_index_ != -1) {
      config_.backend->close_capture();
    }
  }
  movie_open_ = false;
  cur_capture_dev_index_ = -1;
  now_movie_play_ = false;
  now_movie_pause_ = false;
  vertical_reversed_ = false;
  movie_path_.clear();
  capture_devs_.clear();
  config_ = VideoConfig{};
  initialized_ = false;
  return Status{};
}

bool MacVideo::source_active() const {
  if (config_.backend == nullptr) {
    return false;
  }
  return movie_open_ || cur_capture_dev_index_ != -1;
}

void MacVideo::get_video_buffer() {
  if (!initialized_ || config_.target == nullptr) {
    return;
  }
  VideoTargetBuffer target;
  if (!config_.target->lock(&target)) {
    metrics_.lock_failures++;
    return;
  }
  if (target.bytes == nullptr || target.width == 0 || target.height == 0) {
    config_.target->unlock();
    return;
  }

  const std::size_t pixel_size = bytes_per_pixel(target.format);
  const std::size_t clear_bytes =
      static_cast<std::size_t>(target.width) * target.height * pixel_size;

  if (!source_active()) {
    // The reference clears the framebuffer when it has no sample grabber.
    std::memset(target.bytes, 0, clear_bytes);
    metrics_.frames_cleared++;
    config_.target->unlock();
    return;
  }

  VideoFrame frame;
  if (!config_.backend->fetch_frame(&frame) || !frame.valid()) {
    std::memset(target.bytes, 0, clear_bytes);
    metrics_.frames_cleared++;
    metrics_.frames_missing++;
    config_.target->unlock();
    return;
  }

  draw_frame(frame, target);
  config_.target->unlock();
}

void MacVideo::draw_frame(const VideoFrame& frame,
                           const VideoTargetBuffer& target) {
  std::vector<std::uint32_t> image;
  scale_frame(frame, target.width, target.height, &image);
  write_to_target(image, target.width, target.height, target,
                  vertical_reversed());
  metrics_.frames_drawn++;
}

void MacVideo::scale_frame(const VideoFrame& frame, std::uint32_t dst_width,
                           std::uint32_t dst_height,
                           std::vector<std::uint32_t>* out) {
  out->assign(static_cast<std::size_t>(dst_width) * dst_height, 0U);
  const std::uint32_t src_width = frame.width;
  const std::uint32_t src_height = frame.height;
  if (src_width == 0 || src_height == 0 || dst_width == 0 || dst_height == 0) {
    return;
  }

  if (dst_width == src_width && dst_height == src_height) {
    // The reference copies the frame one to one (BitBlt).
    for (std::uint32_t y = 0; y < dst_height; ++y) {
      const std::uint32_t* src = &frame.pixels[static_cast<std::size_t>(y) * src_width];
      std::uint32_t* dst = &(*out)[static_cast<std::size_t>(y) * dst_width];
      std::memcpy(dst, src, static_cast<std::size_t>(dst_width) * sizeof(std::uint32_t));
    }
    return;
  }

  std::vector<std::uint32_t> tiled;
  const std::uint32_t* source = frame.pixels.data();
  std::uint32_t width = src_width;
  std::uint32_t height = src_height;

  if (dst_width > src_width || dst_height > src_height) {
    // The reference tiles the frame up to a multiple of its own size and
    // scales the tiled picture down afterwards.
    const std::uint32_t tile_width = ((dst_width + src_width - 1U) / src_width) * src_width;
    const std::uint32_t tile_height = ((dst_height + src_height - 1U) / src_height) * src_height;
    tiled.assign(static_cast<std::size_t>(tile_width) * tile_height, 0U);
    for (std::uint32_t y = 0; y < tile_height; ++y) {
      const std::uint32_t* src = &frame.pixels[static_cast<std::size_t>(y % src_height) * src_width];
      std::uint32_t* dst = &tiled[static_cast<std::size_t>(y) * tile_width];
      for (std::uint32_t x = 0; x < tile_width; ++x) {
        dst[x] = src[x % src_width];
      }
    }
    source = tiled.data();
    width = tile_width;
    height = tile_height;
    metrics_.tiled_frames++;
  }

  // Nearest neighbour scaling, the COLORONCOLOR mode of the reference's
  // StretchBlt.
  for (std::uint32_t y = 0; y < dst_height; ++y) {
    const std::uint32_t sy = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(y) * height) / dst_height);
    const std::uint32_t* src = &source[static_cast<std::size_t>(sy) * width];
    std::uint32_t* dst = &(*out)[static_cast<std::size_t>(y) * dst_width];
    for (std::uint32_t x = 0; x < dst_width; ++x) {
      const std::uint32_t sx = static_cast<std::uint32_t>(
          (static_cast<std::uint64_t>(x) * width) / dst_width);
      dst[x] = src[sx];
    }
  }
  metrics_.scaled_frames++;
}

void MacVideo::write_to_target(const std::vector<std::uint32_t>& image,
                               std::uint32_t dst_width,
                               std::uint32_t dst_height,
                               const VideoTargetBuffer& target,
                               bool flip_vertical) {
  const std::size_t pixel_size = bytes_per_pixel(target.format);
  const std::uint32_t stride = target.stride_bytes != 0
                                   ? target.stride_bytes
                                   : dst_width * static_cast<std::uint32_t>(pixel_size);
  for (std::uint32_t y = 0; y < dst_height; ++y) {
    const std::uint32_t source_row = flip_vertical ? (dst_height - 1U - y) : y;
    const std::uint32_t* source = &image[static_cast<std::size_t>(source_row) * dst_width];
    std::uint8_t* dst = target.bytes + static_cast<std::size_t>(y) * stride;
    for (std::uint32_t x = 0; x < dst_width; ++x) {
      pack_pixel(source[x], target.format, dst + static_cast<std::size_t>(x) * pixel_size);
    }
  }
  if (flip_vertical) {
    metrics_.flipped_frames++;
  }
}

void MacVideo::mute_video_dev(bool left, bool right) {
  metrics_.mute_requests++;
  if (left != right) {
    // The reference moves the balance of the movie audio to one side. The Mac
    // player has no balance, so the layer reports the single channel mute as
    // what it is: a partial mute.
    metrics_.partial_mutes++;
  }
  if (config_.backend != nullptr) {
    config_.backend->set_movie_mute(left, right);
  }
}

bool MacVideo::open_movie_file(const std::string& path) {
  if (!initialized_ || config_.backend == nullptr) {
    return false;
  }
  if (!config_.backend->open_movie(path).ok()) {
    return false;
  }
  movie_path_ = path;
  movie_open_ = true;
  now_movie_play_ = false;
  now_movie_pause_ = false;
  // The reference draws a .ogv movie upside down (bVerticalReversed is set
  // from the file extension).
  vertical_reversed_ = has_extension(path, ".ogv");
  metrics_.movie_opens++;
  return true;
}

void MacVideo::close_movie_file() {
  if (config_.backend != nullptr && movie_open_) {
    config_.backend->close_movie();
  }
  movie_open_ = false;
  now_movie_play_ = false;
  now_movie_pause_ = false;
  metrics_.movie_closes++;
}

void MacVideo::play_movie() {
  if (!movie_open_ || config_.backend == nullptr) {
    return;
  }
  if (!config_.backend->play_movie().ok()) {
    return;
  }
  now_movie_play_ = true;
  now_movie_pause_ = false;
  metrics_.movie_plays++;
}

void MacVideo::stop_movie() {
  if (!movie_open_ || config_.backend == nullptr) {
    return;
  }
  config_.backend->stop_movie();
  now_movie_play_ = false;
  now_movie_pause_ = false;
  metrics_.movie_stops++;
}

void MacVideo::pause_movie() {
  if (!movie_open_ || config_.backend == nullptr) {
    return;
  }
  config_.backend->pause_movie();
  now_movie_pause_ = true;
  metrics_.movie_pauses++;
}

double MacVideo::get_movie_frame_rate() const {
  if (!movie_open_ || config_.backend == nullptr) {
    return 0.0;
  }
  return config_.backend->movie_frame_rate();
}

int MacVideo::get_movie_sound_rate() const {
  if (!movie_open_ || config_.backend == nullptr) {
    return 0;
  }
  return static_cast<int>(config_.backend->movie_sound_rate());
}

void MacVideo::set_cur_movie_frame(int frame, bool relative) {
  if (!movie_open_ || config_.backend == nullptr) {
    return;
  }
  const double frame_rate = config_.backend->movie_frame_rate();
  if (frame_rate <= 0.0) {
    return;
  }

  std::int64_t target = frame;
  if (relative) {
    // The relative seek is an extension of the reference, which always seeks
    // to the absolute position (the core passes the flag, see
    // src/vm/ld700.cpp). A negative frame goes backwards.
    target = static_cast<std::int64_t>(config_.backend->movie_frame()) + frame;
  } else if (target < 0) {
    // An absolute position cannot be negative, so the sign is dropped and
    // the magnitude is the position of the seek.
    target = -target;
  }
  if (target < 0) {
    target = 0;
  }
  if (!config_.backend->seek_movie(static_cast<std::uint32_t>(target)).ok()) {
    return;
  }
  metrics_.movie_seeks++;
}

std::uint32_t MacVideo::get_cur_movie_frame() const {
  if (!movie_open_ || config_.backend == nullptr) {
    return 0;
  }
  return config_.backend->movie_frame();
}

void MacVideo::enum_capture_devs() {
  capture_devs_.clear();
  metrics_.capture_enumerations++;
  if (config_.backend == nullptr) {
    return;
  }
  std::vector<CaptureDevice> devices;
  if (!config_.backend->enum_capture_devs(&devices).ok()) {
    return;
  }
  if (devices.size() > kMaxCaptureDevices) {
    devices.resize(kMaxCaptureDevices);
  }
  capture_devs_ = devices;
  metrics_.capture_devices = capture_devs_.size();
}

std::string MacVideo::get_capture_dev_name(int index) const {
  if (index < 0 || static_cast<std::size_t>(index) >= capture_devs_.size()) {
    return std::string();
  }
  return capture_devs_[static_cast<std::size_t>(index)].name;
}

void MacVideo::open_capture_dev(int index, bool pin) {
  (void)pin;
  if (!initialized_ || config_.backend == nullptr) {
    return;
  }
  if (index < 0 || static_cast<std::size_t>(index) >= capture_devs_.size()) {
    return;
  }
  if (cur_capture_dev_index_ != -1) {
    config_.backend->close_capture();
    cur_capture_dev_index_ = -1;
  }
  if (!config_.backend->open_capture(static_cast<std::size_t>(index)).ok()) {
    return;
  }
  cur_capture_dev_index_ = index;
  metrics_.capture_opens++;
}

void MacVideo::close_capture_dev() {
  if (config_.backend != nullptr && cur_capture_dev_index_ != -1) {
    config_.backend->close_capture();
  }
  cur_capture_dev_index_ = -1;
  metrics_.capture_closes++;
}

Status MacVideo::describe_capture_dev(int index, std::vector<std::string>* formats) {
  if (formats == nullptr) {
    return Status{Status::InvalidArgument, "the format list is missing"};
  }
  formats->clear();
  if (!initialized_ || config_.backend == nullptr) {
    return Status{Status::Unavailable, "there is no video backend"};
  }
  if (index < 0 || static_cast<std::size_t>(index) >= capture_devs_.size()) {
    return Status{Status::InvalidArgument, "there is no such capture device"};
  }
  return config_.backend->capture_formats(static_cast<std::size_t>(index), formats);
}

Status MacVideo::set_capture_dev_channel(int channel) {
  metrics_.channel_requests++;
  if (config_.backend == nullptr) {
    metrics_.channel_unsupported++;
    return Status{Status::Unavailable, "there is no video backend"};
  }
  const Status status = config_.backend->set_capture_channel(channel);
  if (!status.ok()) {
    metrics_.channel_unsupported++;
  }
  return status;
}

} // namespace neo::mac
