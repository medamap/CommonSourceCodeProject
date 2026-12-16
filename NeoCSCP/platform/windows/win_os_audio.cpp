// Native WASAPI render backend of the Windows port (TEM-0420 slice 5).
//
// Renders the S16LE stereo PCM of the neutral sound layer through the
// default-console endpoint in shared mode. One worker thread owns the whole
// COM streaming session (CoInitializeEx, endpoint, client, render loop,
// teardown), pulling PCM through the borrowed `WinAudioSink`; the neutral
// side only sees the opaque handle and the render-thread counters
// (`WinAudioStats`: the layer-3 observation of what the device consumed).
//
// It includes no core header and is compiled with the compiler `_WIN32`.
// Links ole32 (COM).

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <thread>

#include "win_os_api.hpp"

namespace neo::win {
namespace {

constexpr int kChannels = 2;
constexpr int kBitsPerSample = 16;
// Shared-mode buffer: 100 ms of PCM, the same latency the core produces
// per chunk at its default (48 kHz * 100 ms = 4800 frames).
constexpr long long kBufferHundredNanos = 100LL * 1000LL * 10LL;
// Render quantum: poll the padding every 10 ms.
constexpr DWORD kPollMs = 10;

const char* stage_name(int stage) {
  switch (stage) {
    case 1: return "CoInitializeEx";
    case 2: return "CoCreateInstance/MMDeviceEnumerator";
    case 3: return "GetDefaultAudioEndpoint(eRender,eConsole)";
    case 4: return "Activate(IAudioClient)";
    case 5: return "IAudioClient::Initialize(shared,S16LE,stereo)";
    case 6: return "GetBufferSize";
    case 7: return "GetService(IAudioRenderClient)";
    case 8: return "IAudioClient::Start";
    case 9: return "render loop (padding/buffer/release)";
    default: return "unknown stage";
  }
}

struct NativeAudio {
  WinAudioSink sink;
  int sample_rate = 0;
  HANDLE stop_event = nullptr;
  HANDLE ready_event = nullptr;
  std::thread worker;
  std::atomic<std::uint64_t> callbacks_{0};
  std::atomic<std::uint64_t> frames_read_{0};
  std::atomic<std::uint64_t> underrun_frames_{0};
  std::atomic<long> last_error_{0};
  std::atomic<int> last_error_stage_{0};
  std::atomic<bool> running_{false};
  // Written by the worker before it signals ready_event; read by audio_open
  // after the wait. No further synchronization needed (event release).
  long open_error = 0;
  int open_stage = 0;
};

void record_error(NativeAudio* audio, long hr, int stage) {
  long expected = 0;
  if (audio->last_error_.compare_exchange_strong(expected, hr)) {
    audio->last_error_stage_.store(stage, std::memory_order_relaxed);
  }
}

// The whole COM session runs here so no interface crosses an apartment.
void render_thread(NativeAudio* audio) {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_up = SUCCEEDED(hr);
  if (!com_up) {
    record_error(audio, hr, 1);
    audio->open_error = hr;
    audio->open_stage = 1;
    SetEvent(audio->ready_event);
    return;
  }

  IMMDeviceEnumerator* enumerator = nullptr;
  hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                        __uuidof(IMMDeviceEnumerator),
                        reinterpret_cast<void**>(&enumerator));
  IMMDevice* device = nullptr;
  IAudioClient* client = nullptr;
  IAudioRenderClient* render = nullptr;
  UINT32 buffer_frames = 0;

  auto fail = [&](int stage, HRESULT code) {
    record_error(audio, code, stage);
    audio->open_error = code;
    audio->open_stage = stage;
  };

  if (SUCCEEDED(hr)) {
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (FAILED(hr)) fail(3, hr);
  } else {
    fail(2, hr);
  }
  if (audio->open_stage == 0) {
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                          reinterpret_cast<void**>(&client));
    if (FAILED(hr)) fail(4, hr);
  }
  if (audio->open_stage == 0) {
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = kChannels;
    format.nSamplesPerSec = static_cast<DWORD>(audio->sample_rate);
    format.wBitsPerSample = kBitsPerSample;
    format.nBlockAlign =
        static_cast<WORD>(kChannels * kBitsPerSample / 8);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferHundredNanos,
                            0, &format, nullptr);
    if (FAILED(hr)) fail(5, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->GetBufferSize(&buffer_frames);
    if (FAILED(hr)) fail(6, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->GetService(__uuidof(IAudioRenderClient),
                            reinterpret_cast<void**>(&render));
    if (FAILED(hr)) fail(7, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->Start();
    if (FAILED(hr)) {
      fail(8, hr);
    } else {
      audio->running_.store(true, std::memory_order_release);
    }
  }
  SetEvent(audio->ready_event);

  if (audio->open_stage == 0) {
    // Prime the buffer with silence so the first underrun is clean, then
    // render until the stop event. Every poll that moves PCM is one
    // callback; polls that find a full buffer cost nothing.
    while (WaitForSingleObject(audio->stop_event, kPollMs) == WAIT_TIMEOUT) {
      UINT32 padding = 0;
      hr = client->GetCurrentPadding(&padding);
      if (FAILED(hr)) {
        record_error(audio, hr, 9);
        break;
      }
      const UINT32 free_frames =
          buffer_frames > padding ? buffer_frames - padding : 0;
      if (free_frames == 0) continue;
      BYTE* out = nullptr;
      hr = render->GetBuffer(free_frames, &out);
      if (FAILED(hr)) {
        record_error(audio, hr, 9);
        break;
      }
      std::uint32_t got = 0;
      if (audio->sink.pull != nullptr && out != nullptr) {
        got = audio->sink.pull(audio->sink.user,
                               reinterpret_cast<std::int16_t*>(out),
                               free_frames);
        if (got > free_frames) got = free_frames;
      }
      if (got < free_frames && out != nullptr) {
        std::memset(out + static_cast<std::size_t>(got) * kChannels *
                              (kBitsPerSample / 8),
                    0,
                    static_cast<std::size_t>(free_frames - got) * kChannels *
                        (kBitsPerSample / 8));
      }
      hr = render->ReleaseBuffer(free_frames, 0);
      if (FAILED(hr)) {
        record_error(audio, hr, 9);
        break;
      }
      audio->callbacks_.fetch_add(1, std::memory_order_relaxed);
      audio->frames_read_.fetch_add(got, std::memory_order_relaxed);
      audio->underrun_frames_.fetch_add(free_frames - got,
                                        std::memory_order_relaxed);
    }
    audio->running_.store(false, std::memory_order_release);
    client->Stop();
  }

  if (render != nullptr) render->Release();
  if (client != nullptr) client->Release();
  if (device != nullptr) device->Release();
  if (enumerator != nullptr) enumerator->Release();
  CoUninitialize();
}

void format_open_error(char* err, std::size_t err_len, long hr, int stage) {
  if (err == nullptr || err_len == 0) return;
  std::snprintf(err, err_len, "%s failed: HRESULT 0x%08lx",
                stage_name(stage), static_cast<unsigned long>(hr));
  err[err_len - 1] = '\0';
}

}  // namespace

WinAudio* audio_open(int sample_rate, const WinAudioSink* sink, char* err,
                     std::size_t err_len) {
  if (sink == nullptr || sink->pull == nullptr) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: null sink");
      err[err_len - 1] = '\0';
    }
    return nullptr;
  }
  if (sample_rate <= 0) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: bad sample rate %d",
                    sample_rate);
      err[err_len - 1] = '\0';
    }
    return nullptr;
  }
  NativeAudio* audio = new (std::nothrow) NativeAudio();
  if (audio == nullptr) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: out of memory");
      err[err_len - 1] = '\0';
    }
    return nullptr;
  }
  audio->sink = *sink;
  audio->sample_rate = sample_rate;
  audio->stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  audio->ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (audio->stop_event == nullptr || audio->ready_event == nullptr) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: CreateEvent failed (%lu)",
                    static_cast<unsigned long>(GetLastError()));
      err[err_len - 1] = '\0';
    }
    if (audio->stop_event != nullptr) CloseHandle(audio->stop_event);
    if (audio->ready_event != nullptr) CloseHandle(audio->ready_event);
    delete audio;
    return nullptr;
  }
  try {
    audio->worker = std::thread(render_thread, audio);
  } catch (...) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: render thread failed");
      err[err_len - 1] = '\0';
    }
    CloseHandle(audio->stop_event);
    CloseHandle(audio->ready_event);
    delete audio;
    return nullptr;
  }
  // The open is synchronous for the caller: wait for the worker to finish
  // the endpoint handshake (or fail it) before returning.
  const DWORD waited =
      WaitForSingleObject(audio->ready_event, 10000);
  if (waited != WAIT_OBJECT_0) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len,
                    "audio_open: endpoint handshake timed out");
      err[err_len - 1] = '\0';
    }
    SetEvent(audio->stop_event);
    if (audio->worker.joinable()) audio->worker.join();
    CloseHandle(audio->stop_event);
    CloseHandle(audio->ready_event);
    delete audio;
    return nullptr;
  }
  if (audio->open_stage != 0) {
    format_open_error(err, err_len, audio->open_error, audio->open_stage);
    SetEvent(audio->stop_event);
    if (audio->worker.joinable()) audio->worker.join();
    CloseHandle(audio->stop_event);
    CloseHandle(audio->ready_event);
    delete audio;
    return nullptr;
  }
  return reinterpret_cast<WinAudio*>(audio);
}

void audio_close(WinAudio* handle) {
  NativeAudio* audio = reinterpret_cast<NativeAudio*>(handle);
  if (audio == nullptr) return;
  SetEvent(audio->stop_event);
  if (audio->worker.joinable()) audio->worker.join();
  CloseHandle(audio->stop_event);
  CloseHandle(audio->ready_event);
  delete audio;
}

bool audio_running(const WinAudio* handle) {
  const NativeAudio* audio = reinterpret_cast<const NativeAudio*>(handle);
  if (audio == nullptr) return false;
  return audio->running_.load(std::memory_order_acquire);
}

void audio_stats(const WinAudio* handle, WinAudioStats* out) {
  if (out == nullptr) return;
  *out = WinAudioStats{};
  const NativeAudio* audio = reinterpret_cast<const NativeAudio*>(handle);
  if (audio == nullptr) return;
  out->callbacks = audio->callbacks_.load(std::memory_order_relaxed);
  out->frames_read = audio->frames_read_.load(std::memory_order_relaxed);
  out->underrun_frames =
      audio->underrun_frames_.load(std::memory_order_relaxed);
  out->last_error = audio->last_error_.load(std::memory_order_relaxed);
  out->last_error_stage =
      audio->last_error_stage_.load(std::memory_order_relaxed);
  out->running = audio->running_.load(std::memory_order_acquire);
}

}  // namespace neo::win
