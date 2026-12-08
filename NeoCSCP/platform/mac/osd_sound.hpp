#pragma once

#include "neo/types.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace neo::mac {

// PCM encoding of the sound path.
//
// The core produces signed 16 bit little endian PCM with interleaved stereo
// (src/vm/event.cpp, EVENT::create_sound). The Mac layer keeps that encoding
// end to end: the CoreAudio queue is opened with kAudioFormatLinearPCM in
// 16 bit signed packed stereo, so no conversion happens on the audio path.
struct SoundFormat {
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  std::uint32_t bytes_per_sample = 2;

  // Frames are stereo sample pairs; one frame is channels * bytes_per_sample.
  std::uint32_t frame_bytes() const { return channels * bytes_per_sample; }
  std::uint32_t byte_rate() const { return sample_rate * frame_bytes(); }
};

// The core side of the sound path.
//
// The Mac layer never calls the frozen core directly. The host owns the
// emulator and hands the produced PCM over through this interface, which is
// the seam that keeps src/** untouched.
class ISoundSource {
 public:
  virtual ~ISoundSource() = default;

  // Fills at most `frames` stereo frames of S16LE PCM into `out` and returns
  // the number of frames written. `extra_frames` receives the number of extra
  // emulator frames that had to be driven to fill the chunk, which is the
  // value the core's OSD::update_sound reports back to the emulator.
  virtual int fill_sound(std::int16_t* out, int frames, int* extra_frames) = 0;
};

// The audio device the ring buffer is played through.
//
// The device pulls from the layer (IAudioSink), which is the model of
// src/Android/osd_sound.cpp: the emulator thread produces, the device callback
// thread consumes.
class IAudioDevice {
 public:
  virtual ~IAudioDevice() = default;

  // The consumer of the ring buffer. Must be called before open().
  virtual void set_sink(class ISoundSink* sink) = 0;

  // Opens the device for the given format. `frames_per_buffer` is the number
  // of stereo frames the device asks for per callback.
  virtual Status open(const SoundFormat& format, std::uint32_t frames_per_buffer) = 0;

  // Starts and stops the stream. start() advances the audio epoch.
  virtual Status start() = 0;
  virtual Status stop() = 0;

  // Releases the device. The layer calls close() on release().
  virtual void close() = 0;

  virtual bool running() const = 0;
};

// Consumer side of the ring buffer.
class ISoundSink {
 public:
  virtual ~ISoundSink() = default;

  // Fills `frames` stereo frames of S16LE PCM. Frames that are not available
  // are replaced by silence, so the device never has to underrun itself.
  virtual std::uint32_t pull_sound(std::int16_t* out, std::uint32_t frames) = 0;
};

// Configuration of the Mac sound layer.
struct SoundConfig {
  // Required. The producer of the emulator PCM.
  ISoundSource* source = nullptr;
  // Required. The device the PCM is played through.
  IAudioDevice* device = nullptr;
  // Sample rate in Hz. The core's default is 48000.
  std::uint32_t sample_rate = 48000;
  // Number of stereo frames the core produces per chunk. This is the core's
  // sound_samples value (rate * latency).
  std::uint32_t chunk_frames = 1024;
  // Capacity of the ring buffer in stereo frames. Rounded up to a power of two.
  std::uint32_t buffer_frames = 8192;
  // Number of stereo frames the device asks for per callback.
  std::uint32_t device_buffer_frames = 1024;
  // Number of stereo frames that are buffered before the stream is started.
  // Zero means a quarter of the ring capacity. The prebuffer keeps the first
  // callbacks of the device from running into an empty ring.
  std::uint32_t prebuffer_frames = 0;
  // Per channel volume in dB, clamped to [-40, 0] like the core's
  // config.sound_volume_l / sound_volume_r.
  int volume_left_db = 0;
  int volume_right_db = 0;
  // Master mute.
  bool muted = false;
};

// Counters of the sound path.
struct SoundMetrics {
  // Producer side.
  std::uint64_t updates = 0;            // chunks that were pushed to the ring
  std::uint64_t throttled_updates = 0;  // chunks skipped, the ring was too full
  std::uint64_t frames_written = 0;     // stereo frames pushed to the ring
  std::uint64_t non_zero_frames = 0;    // stereo frames pushed with non-zero PCM
  std::uint64_t extra_frames = 0;       // emulator frames reported by the core
  // Consumer side.
  std::uint64_t callbacks = 0;          // device pull_sound callbacks served
  std::uint64_t frames_read = 0;      // stereo frames handed to the device
  std::uint64_t underrun_frames = 0;  // stereo frames replaced by silence
  std::uint64_t muted_frames = 0;     // stereo frames silenced by the mute
  // State.
  std::uint32_t pending_frames = 0;  // frames currently waiting in the ring
  std::uint32_t capacity_frames = 0; // capacity of the ring in frames
  std::uint64_t audio_epoch = 0;     // advances whenever the stream is restarted
  std::uint64_t start_failures = 0;  // attempts to start the device that failed
};

// Mac implementation of the core's osd_sound.
//
// Buffering model (port of src/Android/osd_sound.cpp):
//
//   emulator thread            ring buffer                 device thread
//   ---------------            ------------                 -------------
//   update_sound()  --push-->  SPSC ring  --pull-->  AudioQueue callback
//
// * The ring is a single producer / single consumer buffer with 64 bit frame
//   counters, so no lock is needed on the audio path.
// * update_sound() never overwrites pending audio. When the ring cannot take
//   the whole chunk the update is skipped (throttled_updates) and the core
//   advances one emulator frame instead. This is the Android behaviour and it
//   keeps the emulator ahead of the device.
// * pull_sound() never returns uninitialised memory. When the ring is short
//   the missing frames are silence (underrun_frames). This is the Android
//   behaviour as well; the Win32 build instead skips the update until the
//   play head crossed the buffer half.
// * Volume and mute are applied in the consumer, so a mute takes effect on the
//   audio that is already queued.
//
// The Win32 recording feature (WAV capture) is not implemented here; it belongs
// to the media/capture side, not to the Mac sound path.
// Abstract Mac sound layer seam used by MacShell so legacy build targets that
// omit osd_sound.cpp / osd_sound_coreaudio.mm still link cleanly while full
// Mac builds auto-register MacSound and CoreAudioDevice before main().
class IMacSound {
 public:
  virtual ~IMacSound() = default;

  virtual Status initialize(const SoundConfig& config) = 0;
  virtual Status release() = 0;
  virtual void update_sound(int* extra_frames) = 0;
  virtual void mute_sound() = 0;
  virtual void stop_sound() = 0;
  virtual Status start_sound() = 0;
  virtual bool streaming() const = 0;
  virtual void set_volume_db(int left_db, int right_db) = 0;
  virtual int volume_left_db() const = 0;
  virtual int volume_right_db() const = 0;
  virtual void set_muted(bool muted) = 0;
  virtual bool muted() const = 0;
  virtual SoundMetrics metrics() const = 0;
  virtual std::uint64_t audio_epoch() const = 0;
};

using MacSoundFactory = std::function<std::unique_ptr<IMacSound>()>;
using MacAudioDeviceFactory = std::function<std::unique_ptr<IAudioDevice>()>;

void register_mac_sound_factory(MacSoundFactory factory);
void clear_mac_sound_factory();
bool mac_sound_factory_registered();
std::unique_ptr<IMacSound> create_mac_sound();

void register_mac_audio_device_factory(MacAudioDeviceFactory factory);
void clear_mac_audio_device_factory();
bool mac_audio_device_factory_registered();
std::unique_ptr<IAudioDevice> create_mac_audio_device();

class MacSound : public IMacSound, public ISoundSink {
 public:
  MacSound() = default;
  ~MacSound() override;
  MacSound(const MacSound&) = delete;
  MacSound& operator=(const MacSound&) = delete;

  // Validates the configuration, allocates the ring buffer and opens the
  // device. The stream itself is started when the prebuffer is filled, which
  // is what the Win32 build does with its first Play call.
  Status initialize(const SoundConfig& config) override;

  // Stops the stream and closes the device.
  Status release() override;

  // Core entry point. Pulls one chunk from the core and pushes it into the
  // ring buffer. `extra_frames` receives the number of extra emulator frames
  // the core had to drive, exactly like the core's OSD::update_sound.
  void update_sound(int* extra_frames) override;

  // Core entry point. Silences the output without stopping the stream.
  void mute_sound() override;

  // Core entry point. Stops the stream. The core calls it before it
  // re-initialises the sound device.
  void stop_sound() override;

  // Restarts a stopped stream.
  Status start_sound() override;

  // True while the device pulls from the ring buffer.
  bool streaming() const override;

  // Per channel volume in dB, clamped to [-40, 0].
  void set_volume_db(int left_db, int right_db) override;
  int volume_left_db() const override { return volume_left_db_.load(std::memory_order_relaxed); }
  int volume_right_db() const override { return volume_right_db_.load(std::memory_order_relaxed); }

  // Master mute.
  void set_muted(bool muted) override;
  bool muted() const override { return muted_.load(std::memory_order_relaxed); }

  // Counters of the sound path.
  SoundMetrics metrics() const override;

  // Audio epoch. It advances whenever the stream is started or stopped, which
  // is what neo::IRuntimeContinuity uses to detect that audio was restarted.
  std::uint64_t audio_epoch() const override { return metrics_.audio_epoch; }

  // ISoundSink.
  std::uint32_t pull_sound(std::int16_t* out, std::uint32_t frames) override;

 private:
  Status allocate_ring();
  void apply_gain(const std::int16_t* in, std::int16_t* out, std::uint32_t frames) const;

  SoundConfig config_{};
  std::vector<std::int16_t> ring_;
  std::uint32_t capacity_frames_ = 0;
  std::uint32_t prebuffer_frames_ = 0;
  std::atomic<std::uint64_t> write_samples_{0};
  std::atomic<std::uint64_t> read_samples_{0};
  std::atomic<std::uint64_t> callbacks_{0};
  std::atomic<std::uint64_t> frames_read_{0};
  std::atomic<std::uint64_t> underrun_frames_{0};
  std::atomic<std::uint64_t> muted_frames_{0};
  SoundMetrics metrics_{};
  std::atomic<int> volume_left_db_{0};
  std::atomic<int> volume_right_db_{0};
  std::atomic<bool> muted_{false};
  bool initialized_ = false;
  bool stopped_by_user_ = false;
};

} // namespace neo::mac
