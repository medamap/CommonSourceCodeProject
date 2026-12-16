#pragma once

// Sound layer of the Windows port (TEM-0420 slice 5).
//
// Pulls the S16 stereo PCM of the core (`VM_TEMPLATE::create_sound`, like
// the mac `MacX1SoundSource`) on every `OSD::update_sound` hook, resamples
// it from the core rate (62500 Hz on the X1) to the WASAPI mix rate, and
// pushes it into a single-producer/single-consumer ring, the port of the
// mac `MacSound` buffering model:
//
//   emulator thread            ring buffer              WASAPI thread
//   ---------------            ------------              -------------
//   update_sound()  --push-->  SPSC ring  --pull-->  render poll (10 ms)
//
// * `update_sound()` never overwrites pending audio. When the ring cannot
//   take the whole chunk the update is skipped (`throttled_updates`) and
//   the core advances one frame instead (the Android behaviour).
// * `pull_sound()` never returns uninitialised memory. Frames the ring is
//   short are silence; the native backend counts them as underruns.
// * Volume is fixed at 0 dB (the pilot has no mixer UI). Mute latches until
//   a shell exists to clear it; nothing in the pilot mutes.
// * The WASAPI device is best-effort: with no endpoint the layer runs in
//   observe mode (every chunk is still pulled from the core and counted,
//   but not buffered, so silence can never wedge the producer), and the
//   failure is reported honestly in the metrics, never hidden.
//
// Observation is the point: `metrics()` merges the producer counters with
// the native render-thread counters (`WinAudioStats`: the layer-3
// observation of what the device consumed), and `observe.sound` serves the
// merged JSON to the control plane.
//
// This header includes no core header; `win_sound.cpp` is a neutral
// translation unit (through `win_core_bridge.hpp`).

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "neo/types.hpp"

class EMU;

namespace neo::win {

struct WinAudio;  // Opaque native handle (win_os_api.hpp).

struct WinSoundMetrics {
  // Producer side (neutral, counted at update_sound).
  std::uint64_t updates = 0;  // chunks pulled from the core (pushed, or
                              // observed when no device is present)
  std::uint64_t throttled_updates = 0;  // chunks skipped, the ring was too full
  std::uint64_t frames_written = 0;  // stereo frames pushed to the ring
                                     // (device rate; 0 in observe mode)
  std::uint64_t non_zero_frames = 0;  // core-rate stereo frames pulled with
                                      // non-zero PCM (both modes)
  std::uint64_t extra_frames = 0;     // emulator frames reported by the core
  std::uint64_t muted_frames = 0;     // stereo frames consumed while muted
  // Consumer side (native WASAPI thread, mirrored on query).
  std::uint64_t callbacks = 0;         // render passes served
  std::uint64_t frames_read = 0;       // stereo frames handed to WASAPI
  std::uint64_t underrun_frames = 0;   // stereo frames the sink silenced
  std::int32_t wasapi_error = 0;       // first failing HRESULT, or 0
  int wasapi_stage = 0;                // where wasapi_error happened (1..9)
  bool streaming = false;              // the device is currently rendering
  // State.
  std::uint32_t pending_frames = 0;   // frames currently waiting in the ring
  std::uint32_t capacity_frames = 0;  // capacity of the ring in frames
  std::uint64_t audio_epoch = 0;      // advances whenever the stream restarts
  std::uint32_t sample_rate = 0;      // core rate in Hz (62500 on the X1)
  std::uint32_t chunk_frames = 0;     // core-rate frames per chunk
  std::uint32_t device_rate = 0;      // WASAPI mix rate in Hz (0 = no device)
  bool muted = false;
  bool device_present = false;
  std::string wasapi_detail;  // "streaming", or the honest failure cause
};

std::string format_sound_metrics_json(const WinSoundMetrics& metrics);

class WinSound {
 public:
  static Result<std::unique_ptr<WinSound>> create(EMU* emu);
  ~WinSound();
  WinSound(const WinSound&) = delete;
  WinSound& operator=(const WinSound&) = delete;

  // OSD hook entries (run on the emulation thread).
  void update_sound(int* extra_frames);
  void mute_sound();
  void stop_sound();
  // Reopens the endpoint after a stop (or a failed open). Returns the
  // reopen status; the producer never depends on it.
  Status start_sound();

  WinSoundMetrics metrics() const;

  // One-line startup state for the exe log.
  std::string status_line() const;

  // Native-backend pull (runs on the WASAPI render thread). Returns the
  // number of frames taken from the ring; the remainder of `out` is
  // silence. Never blocks.
  std::uint32_t pull_sound(std::int16_t* out, std::uint32_t frames);

  // Thunks for the OSD hooks and the native sink.
  static void update_thunk(void* user, int* extra_frames);
  static void mute_thunk(void* user);
  static void stop_thunk(void* user);
  static std::uint32_t pull_thunk(void* user, std::int16_t* out,
                                  std::uint32_t frames);

 private:
  explicit WinSound(EMU* emu);

  EMU* emu_ = nullptr;
  std::uint32_t sample_rate_ = 0;  // core rate in Hz
  std::uint32_t chunk_frames_ = 0;  // core-rate frames per chunk
  std::uint32_t device_rate_ = 0;   // WASAPI mix rate in Hz (0 = no device)
  double resample_pos_ = 0.0;       // persistent fractional position
  std::vector<std::int16_t> resample_tmp_;  // one resampled chunk, stereo
  std::vector<std::int16_t> ring_;
  std::uint32_t capacity_frames_ = 0;
  std::atomic<std::uint64_t> write_samples_{0};
  std::atomic<std::uint64_t> read_samples_{0};
  std::atomic<bool> muted_{false};

  // Producer counters (emulation thread only).
  std::uint64_t updates_ = 0;
  std::uint64_t throttled_updates_ = 0;
  std::uint64_t frames_written_ = 0;
  std::uint64_t non_zero_frames_ = 0;
  std::uint64_t extra_frames_ = 0;
  std::uint64_t audio_epoch_ = 0;
  // Consumer counter written by the render thread.
  std::atomic<std::uint64_t> muted_frames_{0};

  WinAudio* device_ = nullptr;
  bool stopped_by_user_ = false;
  std::string open_error_;
};

}  // namespace neo::win
