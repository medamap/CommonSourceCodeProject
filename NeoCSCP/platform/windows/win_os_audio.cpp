// Native WASAPI render backend of the Windows port (TEM-0420 slice 5).
//
// Renders the S16 stereo PCM of the neutral sound layer through the
// default-console endpoint in shared mode, using the mix format of the
// endpoint verbatim (the only format shared mode guarantees: requesting
// anything else fails with AUDCLNT_E_UNSUPPORTED_FORMAT). The neutral side
// resamples the core PCM to the mix rate; this backend converts the S16
// stereo to the mix encoding (16-bit PCM, 32-bit PCM, or 32-bit float).
//
// One worker thread owns the whole COM streaming session (CoInitializeEx,
// endpoint, client, render loop, teardown), pulling PCM through the
// borrowed `WinAudioSink`; the neutral side only sees the opaque handle,
// the selected `WinAudioFormat`, and the render-thread counters
// (`WinAudioStats`: the layer-3 observation of what the device consumed).
//
// It includes no core header and is compiled with the compiler `_WIN32`.
// Links ole32 (COM).

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "win_os_api.hpp"

namespace neo::win {
namespace {

constexpr int kChannels = 2;
// Shared-mode buffer: 100 ms of PCM.
constexpr long long kBufferHundredNanos = 100LL * 1000LL * 10LL;
// Render quantum: poll the padding every 10 ms.
constexpr DWORD kPollMs = 10;

// KSDATAFORMAT_SUBTYPE_PCM / KSDATAFORMAT_SUBTYPE_IEEE_FLOAT of ksmedia.h
// as local constants (fixed spec values): the extensible mix format carries
// one of these, and spelling them here avoids the extra headers and libs.
constexpr GUID kSubtypePcm = {0x00000001,
                              0x0000,
                              0x0010,
                              {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kSubtypeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

const char* stage_name(int stage) {
  switch (stage) {
    case 1: return "CoInitializeEx";
    case 2: return "CoCreateInstance/MMDeviceEnumerator";
    case 3: return "GetDefaultAudioEndpoint(eRender,eConsole)";
    case 4: return "Activate(IAudioClient)";
    case 5: return "GetMixFormat";
    case 6: return "IAudioClient::Initialize(shared,mix format)";
    case 7: return "GetBufferSize";
    case 8: return "GetService(IAudioRenderClient)";
    case 9: return "IAudioClient::Start";
    case 10: return "render loop (padding/buffer/release)";
    default: return "unknown stage";
  }
}

struct NativeAudio {
  WinAudioSink sink;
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
  char open_detail[128] = {};
  WinAudioFormat format;
  // Render-loop scratch, owned by the worker thread only.
  std::vector<std::int16_t> conv_tmp;
  int mix_bytes_per_frame = 0;
};

void record_error(NativeAudio* audio, long hr, int stage) {
  long expected = 0;
  if (audio->last_error_.compare_exchange_strong(expected, hr)) {
    audio->last_error_stage_.store(stage, std::memory_order_relaxed);
  }
}

// Converts `frames` S16 stereo frames to the mix encoding. `out` holds at
// least `frames` mix frames.
void convert_to_mix(const WinAudioFormat& format, const std::int16_t* in,
                    BYTE* out, std::uint32_t frames) {
  if (format.bits == 16 && !format.is_float) {
    std::memcpy(out, in,
                static_cast<std::size_t>(frames) * 2u * sizeof(std::int16_t));
    return;
  }
  if (format.bits == 32 && !format.is_float) {
    std::int32_t* dst = reinterpret_cast<std::int32_t*>(out);
    for (std::uint32_t i = 0; i < frames * 2u; ++i) {
      dst[i] = static_cast<std::int32_t>(in[i]) << 16;
    }
    return;
  }
  // 32-bit float.
  float* dst = reinterpret_cast<float*>(out);
  for (std::uint32_t i = 0; i < frames * 2u; ++i) {
    dst[i] = static_cast<float>(in[i]) / 32768.0f;
  }
}

// Reads the mix encoding. Returns false for anything but stereo 16-bit PCM,
// 32-bit PCM, or 32-bit float.
bool parse_mix_format(const WAVEFORMATEX* mix, WinAudioFormat* format,
                      char* detail, std::size_t detail_len) {
  if (mix == nullptr || format == nullptr) return false;
  *format = WinAudioFormat{};
  if (mix->nChannels != kChannels || mix->nSamplesPerSec == 0) {
    if (detail != nullptr && detail_len > 0) {
      std::snprintf(detail, detail_len,
                    "mix is %u ch %lu Hz (stereo required)",
                    static_cast<unsigned>(mix->nChannels),
                    static_cast<unsigned long>(mix->nSamplesPerSec));
      detail[detail_len - 1] = '\0';
    }
    return false;
  }
  format->sample_rate = static_cast<int>(mix->nSamplesPerSec);
  if (mix->wFormatTag == WAVE_FORMAT_PCM &&
      mix->wBitsPerSample == 16) {
    format->bits = 16;
    return true;
  }
  if (mix->wFormatTag == WAVE_FORMAT_PCM &&
      mix->wBitsPerSample == 32) {
    format->bits = 32;
    return true;
  }
  if (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT &&
      mix->wBitsPerSample == 32) {
    format->bits = 32;
    format->is_float = true;
    return true;
  }
  if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
      mix->cbSize >= 22) {
    const WAVEFORMATEXTENSIBLE* ext =
        reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix);
    if (ext->Format.nChannels == kChannels &&
        (ext->SubFormat == kSubtypePcm || ext->SubFormat == kSubtypeFloat) &&
        (ext->Samples.wValidBitsPerSample == 16 ||
         ext->Samples.wValidBitsPerSample == 32)) {
      format->bits = ext->Samples.wValidBitsPerSample;
      format->is_float = ext->SubFormat == kSubtypeFloat;
      if (format->is_float && format->bits != 32) {
        // No such thing as 16-bit float from the mixer; fall through.
      } else {
        return true;
      }
    }
  }
  if (detail != nullptr && detail_len > 0) {
    std::snprintf(detail, detail_len,
                  "mix encoding tag=%u bits=%u (S16/S32/float32 required)",
                  static_cast<unsigned>(mix->wFormatTag),
                  static_cast<unsigned>(mix->wBitsPerSample));
    detail[detail_len - 1] = '\0';
  }
  return false;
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
  WAVEFORMATEX* mix = nullptr;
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
    hr = client->GetMixFormat(&mix);
    if (FAILED(hr)) {
      fail(5, hr);
    } else if (!parse_mix_format(mix, &audio->format, audio->open_detail,
                                 sizeof(audio->open_detail))) {
      fail(5, AUDCLNT_E_UNSUPPORTED_FORMAT);
    }
  }
  if (audio->open_stage == 0) {
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferHundredNanos,
                            0, mix, nullptr);
    if (FAILED(hr)) fail(6, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->GetBufferSize(&buffer_frames);
    if (FAILED(hr)) fail(7, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->GetService(__uuidof(IAudioRenderClient),
                            reinterpret_cast<void**>(&render));
    if (FAILED(hr)) fail(8, hr);
  }
  if (audio->open_stage == 0) {
    hr = client->Start();
    if (FAILED(hr)) {
      fail(9, hr);
    } else {
      audio->running_.store(true, std::memory_order_release);
    }
  }
  SetEvent(audio->ready_event);

  if (audio->open_stage == 0) {
    audio->mix_bytes_per_frame = kChannels * (audio->format.bits / 8);
    audio->conv_tmp.assign(static_cast<std::size_t>(buffer_frames) * 2u, 0);
    while (WaitForSingleObject(audio->stop_event, kPollMs) == WAIT_TIMEOUT) {
      UINT32 padding = 0;
      hr = client->GetCurrentPadding(&padding);
      if (FAILED(hr)) {
        record_error(audio, hr, 10);
        break;
      }
      const UINT32 free_frames =
          buffer_frames > padding ? buffer_frames - padding : 0;
      if (free_frames == 0) continue;
      BYTE* out = nullptr;
      hr = render->GetBuffer(free_frames, &out);
      if (FAILED(hr)) {
        record_error(audio, hr, 10);
        break;
      }
      std::uint32_t got = 0;
      if (audio->sink.pull != nullptr && out != nullptr &&
          free_frames * 2u <= audio->conv_tmp.size()) {
        got = audio->sink.pull(audio->sink.user, audio->conv_tmp.data(),
                               free_frames);
        if (got > free_frames) got = free_frames;
        convert_to_mix(audio->format, audio->conv_tmp.data(), out, got);
      }
      if (got < free_frames && out != nullptr) {
        std::memset(out + static_cast<std::size_t>(got) *
                              audio->mix_bytes_per_frame,
                    0,
                    static_cast<std::size_t>(free_frames - got) *
                        audio->mix_bytes_per_frame);
      }
      hr = render->ReleaseBuffer(free_frames, 0);
      if (FAILED(hr)) {
        record_error(audio, hr, 10);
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

  if (mix != nullptr) CoTaskMemFree(mix);
  if (render != nullptr) render->Release();
  if (client != nullptr) client->Release();
  if (device != nullptr) device->Release();
  if (enumerator != nullptr) enumerator->Release();
  CoUninitialize();
}

void format_open_error(const NativeAudio* audio, char* err,
                       std::size_t err_len) {
  if (err == nullptr || err_len == 0) return;
  if (audio->open_detail[0] != '\0') {
    std::snprintf(err, err_len, "%s: %s", stage_name(audio->open_stage),
                  audio->open_detail);
  } else {
    std::snprintf(err, err_len, "%s failed: HRESULT 0x%08lx",
                  stage_name(audio->open_stage),
                  static_cast<unsigned long>(audio->open_error));
  }
  err[err_len - 1] = '\0';
}

}  // namespace

WinAudio* audio_open(const WinAudioSink* sink, WinAudioFormat* actual,
                     char* err, std::size_t err_len) {
  if (sink == nullptr || sink->pull == nullptr) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: null sink");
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
  const DWORD waited = WaitForSingleObject(audio->ready_event, 10000);
  if (waited != WAIT_OBJECT_0) {
    if (err != nullptr && err_len > 0) {
      std::snprintf(err, err_len, "audio_open: endpoint handshake timed out");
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
    format_open_error(audio, err, err_len);
    SetEvent(audio->stop_event);
    if (audio->worker.joinable()) audio->worker.join();
    CloseHandle(audio->stop_event);
    CloseHandle(audio->ready_event);
    delete audio;
    return nullptr;
  }
  if (actual != nullptr) *actual = audio->format;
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
