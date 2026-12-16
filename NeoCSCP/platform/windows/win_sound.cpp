// Sound layer of the Windows port (TEM-0420 slice 5). See win_sound.hpp.
//
// Neutral translation unit (through `win_core_bridge.hpp`): the core PCM is
// pulled here, the WASAPI device is driven through `win_os_api.hpp`.

#include "win_sound.hpp"

#include "win_core_bridge.hpp"
#include "win_os_api.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace neo::win {
namespace {

std::uint32_t next_power_of_two(std::uint32_t value) {
  std::uint32_t result = 2;
  while (result < value && result < (1u << 24)) result <<= 1;
  return result;
}

std::string json_escape(const std::string& input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char c : input) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

std::string json_string(const std::string& value) {
  return "\"" + json_escape(value) + "\"";
}

// Linear resample of `produced` core-rate stereo frames to the device rate.
// `pos` is the persistent fractional position in core-frame units, carried
// across chunks; the last core frame is clamped for the final tap (at most
// one output frame per chunk reads it: inaudible at 6k-frame chunks).
// Returns the number of device-rate frames written to `out` (at most the
// caller-sized capacity, which the caller keeps generous).
std::uint32_t resample_linear(const std::int16_t* in, int produced,
                              std::uint32_t core_rate, std::uint32_t dev_rate,
                              double* pos, std::int16_t* out,
                              std::uint32_t out_cap_frames) {
  if (core_rate == dev_rate) {
    const std::uint32_t n =
        std::min(static_cast<std::uint32_t>(produced), out_cap_frames);
    std::memcpy(out, in,
                static_cast<std::size_t>(n) * 2u * sizeof(std::int16_t));
    return n;
  }
  const double step = static_cast<double>(core_rate) / dev_rate;
  double p = *pos;
  std::uint32_t n = 0;
  while (p < produced && n < out_cap_frames) {
    const int i = static_cast<int>(p);
    const double f = p - i;
    const int j = i + 1 < produced ? i + 1 : produced - 1;
    for (int ch = 0; ch < 2; ++ch) {
      const double a = in[static_cast<std::size_t>(i) * 2u + ch];
      const double b = in[static_cast<std::size_t>(j) * 2u + ch];
      out[static_cast<std::size_t>(n) * 2u + ch] =
          static_cast<std::int16_t>(a + (b - a) * f);
    }
    ++n;
    p += step;
  }
  *pos = p - produced;
  return n;
}

}  // namespace

std::string format_sound_metrics_json(const WinSoundMetrics& m) {
  std::ostringstream os;
  os << "{";
  os << "\"protocol_version\":1,";
  os << "\"command\":\"observe.sound\",";
  os << "\"status\":\"ok\",";
  os << "\"updates\":" << m.updates << ",";
  os << "\"throttled_updates\":" << m.throttled_updates << ",";
  os << "\"frames_written\":" << m.frames_written << ",";
  os << "\"non_zero_frames\":" << m.non_zero_frames << ",";
  os << "\"extra_frames\":" << m.extra_frames << ",";
  os << "\"muted_frames\":" << m.muted_frames << ",";
  os << "\"callbacks\":" << m.callbacks << ",";
  os << "\"frames_read\":" << m.frames_read << ",";
  os << "\"underrun_frames\":" << m.underrun_frames << ",";
  os << "\"wasapi_error\":" << m.wasapi_error << ",";
  os << "\"wasapi_stage\":" << m.wasapi_stage << ",";
  os << "\"streaming\":" << (m.streaming ? "true" : "false") << ",";
  os << "\"pending_frames\":" << m.pending_frames << ",";
  os << "\"capacity_frames\":" << m.capacity_frames << ",";
  os << "\"audio_epoch\":" << m.audio_epoch << ",";
  os << "\"sample_rate\":" << m.sample_rate << ",";
  os << "\"chunk_frames\":" << m.chunk_frames << ",";
  os << "\"device_rate\":" << m.device_rate << ",";
  os << "\"muted\":" << (m.muted ? "true" : "false") << ",";
  os << "\"device_present\":" << (m.device_present ? "true" : "false") << ",";
  os << "\"wasapi\":" << json_string(m.wasapi_detail);
  os << "}";
  return os.str();
}

WinSound::WinSound(EMU* emu) : emu_(emu) {}

WinSound::~WinSound() {
  if (device_ != nullptr) {
    audio_close(device_);
    device_ = nullptr;
  }
}

Result<std::unique_ptr<WinSound>> WinSound::create(EMU* emu) {
  if (emu == nullptr) {
    return {Status{Status::InvalidArgument,
                   "WinSound requires the core EMU"},
            std::nullopt};
  }
  OSD* osd = emu->get_osd();
  if (osd == nullptr) {
    return {Status{Status::InvalidArgument,
                   "WinSound requires the core OSD"},
            std::nullopt};
  }
  std::unique_ptr<WinSound> sound(new WinSound(emu));
  const int rate = osd->get_sound_rate();
  const int samples = osd->get_sound_samples();
  sound->sample_rate_ =
      rate > 0 ? static_cast<std::uint32_t>(rate) : 0;
  sound->chunk_frames_ =
      samples > 0 ? static_cast<std::uint32_t>(samples) : 0;
  if (sound->sample_rate_ == 0 || sound->chunk_frames_ == 0) {
    sound->open_error_ = "the core reports no sound format";
    return {Status{}, std::move(sound)};
  }
  // Fixed for life (the render thread may pull as soon as the device opens,
  // so the ring must exist before `audio_open` and never move): room for
  // four core chunks, which also covers device rates far above the core.
  sound->capacity_frames_ = next_power_of_two(4u * sound->chunk_frames_);
  sound->ring_.assign(static_cast<std::size_t>(sound->capacity_frames_) * 2u,
                      0);
  // One resampled chunk: four core chunks of headroom covers device rates
  // up to 4x the core rate (250 kHz at 62500 Hz).
  sound->resample_tmp_.assign(
      static_cast<std::size_t>(4u * sound->chunk_frames_) * 2u, 0);
  WinAudioSink sink;
  sink.user = sound.get();
  sink.pull = &WinSound::pull_thunk;
  WinAudioFormat actual;
  char err[256] = {};
  sound->device_ = audio_open(&sink, &actual, err, sizeof(err));
  if (sound->device_ == nullptr) {
    sound->open_error_ = err[0] != '\0' ? err : "audio_open failed";
  } else {
    sound->device_rate_ = actual.sample_rate > 0
                              ? static_cast<std::uint32_t>(actual.sample_rate)
                              : sound->sample_rate_;
    ++sound->audio_epoch_;
  }
  return {Status{}, std::move(sound)};
}

void WinSound::update_sound(int* extra_frames) {
  if (extra_frames != nullptr) *extra_frames = 0;
  if (emu_ == nullptr || chunk_frames_ == 0) return;
  VM_TEMPLATE* vm = emu_->get_vm();
  OSD* osd = emu_->get_osd();
  if (vm == nullptr || osd == nullptr) return;
  if (stopped_by_user_) return;

  // Observe mode (no WASAPI device): every chunk is still pulled from the
  // core and counted, but not buffered. Silence can never wedge the
  // producer here, so the core output stays observable without a sink.
  if (device_ == nullptr || ring_.empty() || device_rate_ == 0) {
    int extra = 0;
    uint16_t* raw = vm->create_sound(&extra);
    if (extra_frames != nullptr) *extra_frames = extra;
    extra_frames_ += static_cast<std::uint64_t>(extra < 0 ? 0 : extra);
    if (raw == nullptr) return;
    const int osd_samples = osd->get_sound_samples();
    int produced = static_cast<int>(chunk_frames_);
    if (osd_samples > 0 && osd_samples < produced) produced = osd_samples;
    if (produced <= 0) return;
    const std::int16_t* pcm = reinterpret_cast<const std::int16_t*>(raw);
    std::uint64_t non_zero = 0;
    for (int f = 0; f < produced; ++f) {
      if (pcm[static_cast<std::size_t>(f) * 2u] != 0 ||
          pcm[static_cast<std::size_t>(f) * 2u + 1u] != 0) {
        ++non_zero;
      }
    }
    ++updates_;
    non_zero_frames_ += non_zero;
    return;
  }

  // Worst-case resampled chunk (rounded up): the ring must take it whole.
  const std::uint64_t worst_frames =
      (static_cast<std::uint64_t>(chunk_frames_) * device_rate_ +
       sample_rate_ - 1u) /
          sample_rate_ +
      2u;
  const std::uint64_t write_pos =
      write_samples_.load(std::memory_order_relaxed);
  const std::uint64_t read_pos =
      read_samples_.load(std::memory_order_acquire);
  const std::uint64_t pending_samples = write_pos - read_pos;
  const std::uint64_t free_samples =
      ring_.size() > pending_samples ? ring_.size() - pending_samples : 0;

  if (free_samples < worst_frames * 2u) {
    // The device did not consume enough. Skipping the chunk keeps the audio
    // that is already queued and lets the emulator advance instead of
    // overwriting pending PCM (the mac/Android backpressure rule).
    ++throttled_updates_;
    return;
  }

  int extra = 0;
  uint16_t* raw = vm->create_sound(&extra);
  if (extra_frames != nullptr) *extra_frames = extra;
  extra_frames_ += static_cast<std::uint64_t>(extra < 0 ? 0 : extra);
  if (raw == nullptr) return;

  const int osd_samples = osd->get_sound_samples();
  int produced = static_cast<int>(chunk_frames_);
  if (osd_samples > 0 && osd_samples < produced) produced = osd_samples;
  if (produced <= 0) return;

  const std::int16_t* pcm = reinterpret_cast<const std::int16_t*>(raw);
  std::uint64_t non_zero = 0;
  for (int f = 0; f < produced; ++f) {
    if (pcm[static_cast<std::size_t>(f) * 2u] != 0 ||
        pcm[static_cast<std::size_t>(f) * 2u + 1u] != 0) {
      ++non_zero;
    }
  }

  const std::uint32_t out_cap =
      static_cast<std::uint32_t>(resample_tmp_.size() / 2u);
  const std::uint32_t out_frames = resample_linear(
      pcm, produced, sample_rate_, device_rate_, &resample_pos_,
      resample_tmp_.data(), out_cap);
  const std::size_t samples = static_cast<std::size_t>(out_frames) * 2u;
  const std::size_t offset =
      static_cast<std::size_t>(write_pos % ring_.size());
  const std::size_t first = std::min(samples, ring_.size() - offset);
  std::memcpy(ring_.data() + offset, resample_tmp_.data(),
              first * sizeof(std::int16_t));
  if (first < samples) {
    std::memcpy(ring_.data(), resample_tmp_.data() + first,
                (samples - first) * sizeof(std::int16_t));
  }
  write_samples_.store(write_pos + samples, std::memory_order_release);
  ++updates_;
  frames_written_ += static_cast<std::uint64_t>(out_frames);
  non_zero_frames_ += non_zero;
  // No prebuffer gate: the WASAPI stream starts at open and the pull fills
  // silence until PCM arrives, so the first chunk is already audible.
}

void WinSound::mute_sound() { muted_.store(true, std::memory_order_relaxed); }

void WinSound::stop_sound() {
  if (device_ != nullptr) {
    audio_close(device_);
    device_ = nullptr;
  }
  stopped_by_user_ = true;
  ++audio_epoch_;
}

Status WinSound::start_sound() {
  if (chunk_frames_ == 0) {
    return Status{Status::Unsupported, "the core reports no sound format"};
  }
  stopped_by_user_ = false;
  if (device_ != nullptr) return Status{};
  WinAudioSink sink;
  sink.user = this;
  sink.pull = &WinSound::pull_thunk;
  WinAudioFormat actual;
  char err[256] = {};
  device_ = audio_open(&sink, &actual, err, sizeof(err));
  if (device_ == nullptr) {
    open_error_ = err[0] != '\0' ? err : "audio_open failed";
    return Status{Status::Unavailable, open_error_};
  }
  device_rate_ = actual.sample_rate > 0
                     ? static_cast<std::uint32_t>(actual.sample_rate)
                     : sample_rate_;
  open_error_.clear();
  ++audio_epoch_;
  return Status{};
}

std::uint32_t WinSound::pull_sound(std::int16_t* out, std::uint32_t frames) {
  if (out == nullptr || frames == 0) return 0;
  if (ring_.empty()) {
    std::memset(out, 0,
                static_cast<std::size_t>(frames) * 2u * sizeof(std::int16_t));
    if (muted_.load(std::memory_order_relaxed)) {
      muted_frames_.fetch_add(frames, std::memory_order_relaxed);
    }
    return 0;
  }
  const std::uint64_t write_pos =
      write_samples_.load(std::memory_order_acquire);
  const std::uint64_t read_pos =
      read_samples_.load(std::memory_order_relaxed);
  const std::uint64_t pending_samples =
      write_pos >= read_pos ? (write_pos - read_pos) : 0u;
  const std::uint64_t wanted = static_cast<std::uint64_t>(frames) * 2u;
  const std::uint64_t available = std::min(pending_samples, wanted);

  if (available > 0) {
    const std::size_t offset =
        static_cast<std::size_t>(read_pos % ring_.size());
    const std::size_t first =
        static_cast<std::size_t>(std::min<std::uint64_t>(available,
                                                         ring_.size() - offset));
    std::memcpy(out, ring_.data() + offset, first * sizeof(std::int16_t));
    if (first < available) {
      std::memcpy(out + first, ring_.data(),
                  (available - first) * sizeof(std::int16_t));
    }
    read_samples_.store(read_pos + available, std::memory_order_release);
  }
  const std::uint32_t consumed =
      static_cast<std::uint32_t>(available / 2u);
  if (muted_.load(std::memory_order_relaxed)) {
    std::memset(out, 0,
                static_cast<std::size_t>(wanted) * sizeof(std::int16_t));
    muted_frames_.fetch_add(frames, std::memory_order_relaxed);
  } else if (available < wanted) {
    std::memset(out + available, 0,
                static_cast<std::size_t>(wanted - available) *
                    sizeof(std::int16_t));
  }
  return consumed;
}

WinSoundMetrics WinSound::metrics() const {
  WinSoundMetrics m;
  m.updates = updates_;
  m.throttled_updates = throttled_updates_;
  m.frames_written = frames_written_;
  m.non_zero_frames = non_zero_frames_;
  m.extra_frames = extra_frames_;
  m.muted_frames = muted_frames_.load(std::memory_order_relaxed);
  m.capacity_frames = capacity_frames_;
  m.audio_epoch = audio_epoch_;
  m.sample_rate = sample_rate_;
  m.chunk_frames = chunk_frames_;
  m.device_rate = device_rate_;
  m.muted = muted_.load(std::memory_order_relaxed);
  const std::uint64_t write_pos =
      write_samples_.load(std::memory_order_acquire);
  const std::uint64_t read_pos =
      read_samples_.load(std::memory_order_acquire);
  const std::uint64_t pending_samples =
      write_pos >= read_pos ? (write_pos - read_pos) : 0u;
  m.pending_frames = static_cast<std::uint32_t>(pending_samples / 2u);
  WinAudioStats native;
  audio_stats(device_, &native);
  m.callbacks = native.callbacks;
  m.frames_read = native.frames_read;
  m.underrun_frames = native.underrun_frames;
  m.wasapi_error = native.last_error;
  m.wasapi_stage = native.last_error_stage;
  m.streaming = native.running;
  m.device_present = device_ != nullptr;
  if (device_ != nullptr) {
    m.wasapi_detail = native.running ? "streaming" : "device stopped";
    if (native.last_error != 0) {
      char buf[64];
      std::snprintf(buf, sizeof(buf), " (HRESULT 0x%08lx stage %d)",
                    static_cast<unsigned long>(native.last_error),
                    native.last_error_stage);
      m.wasapi_detail += buf;
    }
  } else if (stopped_by_user_) {
    m.wasapi_detail = "stopped by core";
  } else if (!open_error_.empty()) {
    m.wasapi_detail = "unavailable: " + open_error_;
  } else {
    m.wasapi_detail = "not initialized";
  }
  return m;
}

std::string WinSound::status_line() const {
  const WinSoundMetrics m = metrics();
  std::ostringstream os;
  os << "sound " << m.sample_rate << "Hz";
  if (m.device_rate != 0 && m.device_rate != m.sample_rate) {
    os << "->" << m.device_rate << "Hz";
  }
  os << " chunk=" << m.chunk_frames << " ring=" << m.capacity_frames
     << " wasapi=" << m.wasapi_detail;
  return os.str();
}

void WinSound::update_thunk(void* user, int* extra_frames) {
  auto* sound = static_cast<WinSound*>(user);
  if (sound != nullptr) sound->update_sound(extra_frames);
}

void WinSound::mute_thunk(void* user) {
  auto* sound = static_cast<WinSound*>(user);
  if (sound != nullptr) sound->mute_sound();
}

void WinSound::stop_thunk(void* user) {
  auto* sound = static_cast<WinSound*>(user);
  if (sound != nullptr) sound->stop_sound();
}

std::uint32_t WinSound::pull_thunk(void* user, std::int16_t* out,
                                  std::uint32_t frames) {
  auto* sound = static_cast<WinSound*>(user);
  if (sound == nullptr) return 0;
  return sound->pull_sound(out, frames);
}

}  // namespace neo::win
