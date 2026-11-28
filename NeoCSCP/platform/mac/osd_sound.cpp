#include "osd_sound.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace neo::mac {
namespace {

Status status(neo::Status::Code code, const char* detail) {
  neo::Status s;
  s.code = code;
  s.detail = detail;
  return s;
}

Status ok_status() { return neo::Status{}; }

// Rounds up to the next power of two, with a lower bound of 2.
std::uint32_t next_power_of_two(std::uint32_t value) {
  std::uint32_t result = 2;
  while (result < value && result < (1u << 24)) result <<= 1;
  return result;
}

// The core clamps the per device volume to [-40, 0] dB
// (NeoCSCP/src/wasm/x1turbo/src/config.cpp).
int clamp_db(int db) { return std::max(-40, std::min(0, db)); }

// Linear gain of a dB value. -6 dB is about 0.5.
float gain_of_db(int db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }

} // namespace

MacSound::~MacSound() {
  if (initialized_) {
    release();
  }
}

Status MacSound::initialize(const SoundConfig& config) {
  if (initialized_) return status(neo::Status::InvalidArgument, "already initialized");
  if (config.source == nullptr) return status(neo::Status::InvalidArgument, "source is null");
  if (config.device == nullptr) return status(neo::Status::InvalidArgument, "device is null");
  if (config.sample_rate == 0) return status(neo::Status::InvalidArgument, "sample rate is zero");
  if (config.chunk_frames == 0) return status(neo::Status::InvalidArgument, "chunk frames is zero");
  if (config.device_buffer_frames == 0)
    return status(neo::Status::InvalidArgument, "device buffer frames is zero");

  config_ = config;
  volume_left_db_.store(clamp_db(config.volume_left_db), std::memory_order_relaxed);
  volume_right_db_.store(clamp_db(config.volume_right_db), std::memory_order_relaxed);
  muted_.store(config.muted, std::memory_order_relaxed);

  Status ring = allocate_ring();
  if (!ring.ok()) return ring;

  SoundFormat format;
  format.sample_rate = config.sample_rate;
  format.channels = 2;
  format.bytes_per_sample = 2;

  config_.device->set_sink(this);
  Status opened = config_.device->open(format, config.device_buffer_frames);
  if (!opened.ok()) {
    ring_.clear();
    capacity_frames_ = 0;
    return opened;
  }

  metrics_ = SoundMetrics{};
  metrics_.capacity_frames = capacity_frames_;
  callbacks_.store(0, std::memory_order_relaxed);
  frames_read_.store(0, std::memory_order_relaxed);
  underrun_frames_.store(0, std::memory_order_relaxed);
  muted_frames_.store(0, std::memory_order_relaxed);
  initialized_ = true;

  // The stream is not started here. It is started when the prebuffer is
  // filled, so the device never pulls from an empty ring.
  return ok_status();
}

Status MacSound::allocate_ring() {
  capacity_frames_ = next_power_of_two(std::max(config_.buffer_frames, config_.chunk_frames * 2u));
  if (config_.prebuffer_frames == 0) prebuffer_frames_ = capacity_frames_ / 4u;
  else prebuffer_frames_ = std::min(config_.prebuffer_frames, capacity_frames_ / 2u);
  ring_.assign(static_cast<std::size_t>(capacity_frames_) * 2u, 0);
  write_samples_.store(0, std::memory_order_relaxed);
  read_samples_.store(0, std::memory_order_relaxed);
  return ok_status();
}

Status MacSound::release() {
  if (!initialized_) return ok_status();
  if (config_.device != nullptr) {
    config_.device->stop();
    config_.device->close();
  }
  ring_.clear();
  capacity_frames_ = 0;
  prebuffer_frames_ = 0;
  write_samples_.store(0, std::memory_order_relaxed);
  read_samples_.store(0, std::memory_order_relaxed);
  initialized_ = false;
  stopped_by_user_ = false;
  return ok_status();
}

void MacSound::update_sound(int* extra_frames) {
  if (extra_frames != nullptr) *extra_frames = 0;
  if (!initialized_ || config_.source == nullptr) return;
  if (config_.device == nullptr) return;
  if (stopped_by_user_) return;

  const std::uint64_t write_pos = write_samples_.load(std::memory_order_relaxed);
  const std::uint64_t read_pos = read_samples_.load(std::memory_order_acquire);
  const std::uint64_t pending_samples = write_pos - read_pos;
  const std::uint64_t free_samples = ring_.size() - pending_samples;
  const std::uint64_t chunk_samples = static_cast<std::uint64_t>(config_.chunk_frames) * 2u;

  if (free_samples < chunk_samples) {
    // The device did not consume enough. Skipping the chunk keeps the audio
    // that is already queued and lets the emulator advance instead of
    // overwriting pending PCM.
    ++metrics_.throttled_updates;
    return;
  }

  std::vector<std::int16_t> chunk(config_.chunk_frames * 2u, 0);
  int extra = 0;
  const int produced = config_.source->fill_sound(chunk.data(), static_cast<int>(config_.chunk_frames), &extra);
  if (extra_frames != nullptr) *extra_frames = extra;
  metrics_.extra_frames += static_cast<std::uint64_t>(extra < 0 ? 0 : extra);

  if (produced <= 0) return;

  std::uint64_t non_zero = 0;
  for (int f = 0; f < produced; ++f) {
    if (chunk[static_cast<std::size_t>(f) * 2u] != 0 ||
        chunk[static_cast<std::size_t>(f) * 2u + 1u] != 0) {
      ++non_zero;
    }
  }

  const std::size_t samples = static_cast<std::size_t>(produced) * 2u;
  const std::size_t offset = static_cast<std::size_t>(write_pos % ring_.size());
  const std::size_t first = std::min(samples, ring_.size() - offset);
  std::memcpy(ring_.data() + offset, chunk.data(), first * sizeof(std::int16_t));
  if (first < samples) {
    std::memcpy(ring_.data(), chunk.data() + first, (samples - first) * sizeof(std::int16_t));
  }
  const std::uint64_t new_write = write_pos + samples;
  write_samples_.store(new_write, std::memory_order_release);
  ++metrics_.updates;
  metrics_.frames_written += static_cast<std::uint64_t>(produced);
  metrics_.non_zero_frames += non_zero;

  // The stream starts once the prebuffer is filled. A stream that was stopped
  // on purpose is not restarted behind the caller's back.
  if (!config_.device->running() && !stopped_by_user_ &&
      (new_write - read_samples_.load(std::memory_order_acquire)) / 2u >= prebuffer_frames_) {
    const Status started = config_.device->start();
    if (started.ok()) {
      ++metrics_.audio_epoch;
    } else {
      ++metrics_.start_failures;
    }
  }
}

void MacSound::mute_sound() { muted_.store(true, std::memory_order_relaxed); }

bool MacSound::streaming() const {
  return initialized_ && config_.device != nullptr && config_.device->running();
}

void MacSound::stop_sound() {
  if (!initialized_) return;
  if (config_.device != nullptr) {
    config_.device->stop();
  }
  stopped_by_user_ = true;
  ++metrics_.audio_epoch;
}

Status MacSound::start_sound() {
  if (!initialized_) return status(neo::Status::InvalidArgument, "not initialized");
  if (config_.device == nullptr) return status(neo::Status::InvalidArgument, "device is null");
  stopped_by_user_ = false;
  Status started = config_.device->start();
  if (!started.ok()) return started;
  ++metrics_.audio_epoch;
  return ok_status();
}

void MacSound::set_volume_db(int left_db, int right_db) {
  volume_left_db_.store(clamp_db(left_db), std::memory_order_relaxed);
  volume_right_db_.store(clamp_db(right_db), std::memory_order_relaxed);
}

void MacSound::set_muted(bool muted) { muted_.store(muted, std::memory_order_relaxed); }

SoundMetrics MacSound::metrics() const {
  SoundMetrics result = metrics_;
  const std::uint64_t write_pos = write_samples_.load(std::memory_order_acquire);
  const std::uint64_t read_pos = read_samples_.load(std::memory_order_acquire);
  const std::uint64_t pending_samples = write_pos >= read_pos ? (write_pos - read_pos) : 0u;
  result.callbacks = callbacks_.load(std::memory_order_relaxed);
  result.frames_read = frames_read_.load(std::memory_order_relaxed);
  result.underrun_frames = underrun_frames_.load(std::memory_order_relaxed);
  result.muted_frames = muted_frames_.load(std::memory_order_relaxed);
  result.pending_frames = static_cast<std::uint32_t>(pending_samples / 2u);
  result.capacity_frames = capacity_frames_;
  result.audio_epoch = metrics_.audio_epoch;
  return result;
}

void MacSound::apply_gain(const std::int16_t* in, std::int16_t* out, std::uint32_t frames) const {
  const float left = gain_of_db(volume_left_db_.load(std::memory_order_relaxed));
  const float right = gain_of_db(volume_right_db_.load(std::memory_order_relaxed));
  for (std::uint32_t frame = 0; frame < frames; ++frame) {
    out[frame * 2] = static_cast<std::int16_t>(std::lround(in[frame * 2] * left));
    out[frame * 2 + 1] = static_cast<std::int16_t>(std::lround(in[frame * 2 + 1] * right));
  }
}

std::uint32_t MacSound::pull_sound(std::int16_t* out, std::uint32_t frames) {
  if (out == nullptr || frames == 0) return 0;
  callbacks_.fetch_add(1u, std::memory_order_relaxed);
  if (ring_.empty()) {
    std::memset(out, 0, static_cast<std::size_t>(frames) * 2u * sizeof(std::int16_t));
    if (muted_.load(std::memory_order_relaxed)) {
      muted_frames_.fetch_add(frames, std::memory_order_relaxed);
    }
    return frames;
  }

  const std::uint64_t write_pos = write_samples_.load(std::memory_order_acquire);
  const std::uint64_t read_pos = read_samples_.load(std::memory_order_relaxed);
  const std::uint64_t pending_samples = write_pos >= read_pos ? (write_pos - read_pos) : 0u;
  const std::uint64_t wanted = static_cast<std::uint64_t>(frames) * 2u;
  const std::uint64_t available = std::min(pending_samples, wanted);

  if (available > 0) {
    const std::size_t offset = static_cast<std::size_t>(read_pos % ring_.size());
    const std::size_t first = static_cast<std::size_t>(std::min<std::uint64_t>(available, ring_.size() - offset));
    std::memcpy(out, ring_.data() + offset, first * sizeof(std::int16_t));
    if (first < available) {
      std::memcpy(out + first, ring_.data(), (available - first) * sizeof(std::int16_t));
    }
    read_samples_.store(read_pos + available, std::memory_order_release);
    frames_read_.fetch_add(available / 2u, std::memory_order_relaxed);
  }

  if (available < wanted) {
    // Underrun: the missing frames are silence, never uninitialised memory.
    underrun_frames_.fetch_add(static_cast<std::uint64_t>((wanted - available) / 2u),
                               std::memory_order_relaxed);
    std::memset(out + available, 0, static_cast<std::size_t>(wanted - available) * sizeof(std::int16_t));
  }

  if (muted_.load(std::memory_order_relaxed)) {
    std::memset(out, 0, static_cast<std::size_t>(wanted) * sizeof(std::int16_t));
    muted_frames_.fetch_add(frames, std::memory_order_relaxed);
  } else if (available > 0) {
    // The gain is applied in the consumer so that a volume or mute change is
    // audible on the audio that is already queued.
    apply_gain(out, out, static_cast<std::uint32_t>(available / 2u));
  }

  return frames;
}

namespace {

struct MacSoundAutoRegistrar {
  MacSoundAutoRegistrar() {
    register_mac_sound_factory([]() -> std::unique_ptr<IMacSound> {
      return std::unique_ptr<IMacSound>(new MacSound());
    });
  }
};

const MacSoundAutoRegistrar kMacSoundAutoRegistrar{};

} // namespace

} // namespace neo::mac
