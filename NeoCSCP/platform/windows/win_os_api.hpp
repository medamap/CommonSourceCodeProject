#pragma once

// Native Win32 backends of the Windows port (TEM-0420 slice 5).
//
// This header is the only seam between the neutral translation units of the
// port (compiled with `_WIN32` undefined, reaching into the core through
// `win_core_bridge.hpp`) and the real Win32 API.  It includes no core header
// and no SDK header: the neutral side only sees opaque handles and plain
// C++ types, while the definitions (`win_os_*.cpp`, compiled with the
// compiler `_WIN32`) include `windows.h`.
//
// All strings on this interface are narrow (`char`, UTF-8 preferred); the
// native side converts to the wide API explicitly.  Character data that
// crosses from the core (`_TCHAR`, which is `char` in this build) is passed
// through unchanged.

#include <cstddef>
#include <cstdint>

namespace neo::win {

// ---------------------------------------------------------------------------
// Console backend (win_os_console.cpp)
// ---------------------------------------------------------------------------

// Process-wide console state.  A console-subsystem process started from a
// terminal reuses the parent console; a headless process (SSH, no console)
// falls back to the standard handles, and to a silent sink when even those
// are unavailable.  Every function is safe to call in any state.
void console_open(int width, int height, const char* title);
void console_close();
unsigned console_code_page();
void console_set_code_page(unsigned cp);
void console_cursor_position(int* x, int* y);
void console_set_cursor_position(int x, int y);
void console_set_text_attribute(unsigned short attr);
void console_write(const char* data, unsigned length);
void console_write_wide(const wchar_t* data, unsigned length);
int console_read(char* buffer, unsigned length);
bool console_key_pressed(int vk);
bool console_closed();

// ---------------------------------------------------------------------------
// Thread backend (win_os_thread.cpp)
// ---------------------------------------------------------------------------

// Small int-handle thread table for the debugger thread of the core, the
// same shape the mac port uses for its pthread shim.  The entry has the
// pthread shape (`void* (*)(void*)`); the backend adapts it to the Win32
// thread entry internally.
int thread_create(int* id, void* (*entry)(void*), void* arg);
int thread_join(int id, void** retval);
void thread_exit(void* retval);

// ---------------------------------------------------------------------------
// Window backend (win_os_window.cpp)
// ---------------------------------------------------------------------------

struct WinWindow;  // Opaque native window.

// Callbacks into the neutral side.  `user` is passed through untouched.
//
// Key codes are Win32 virtual-key codes with the left/right variants already
// resolved by the native side (VK_SHIFT/VK_CONTROL/VK_MENU never arrive: the
// scan code and the extended flag select VK_LSHIFT/VK_RSHIFT and friends,
// like the original `src/win32` message handling; VK_PROCESSKEY is resolved
// through MapVirtualKey).  `extended` is still passed through for future
// numpad disambiguation; the slice 5 neutral side ignores it.
//
// `focus_lost` fires on WM_KILLFOCUS: the neutral side releases the physical
// key holds (the focus-loss relay the mac mailbox path never wired).
// `mouse_move` reports relative client-area motion in pixels since the
// previous mouse message; `mouse_buttons` reports the absolute button word
// (bit0 = left, bit1 = right, bit2 = middle, the OSD convention) whenever
// a button changes.
struct WinWindowCallbacks {
  void* user = nullptr;
  void (*key_down)(void* user, int code, bool extended, bool repeat) = nullptr;
  void (*key_up)(void* user, int code, bool extended) = nullptr;
  void (*focus_lost)(void* user) = nullptr;
  void (*mouse_move)(void* user, int dx, int dy) = nullptr;
  void (*mouse_buttons)(void* user, unsigned buttons) = nullptr;
  void (*closed)(void* user) = nullptr;
};

// Opens a window for the guest frame (`title` in the ACP/CP932 bytes of the
// core; converted for display).  Returns null when no GUI session is
// available (headless SSH): the caller must treat null as "no window".
WinWindow* window_open(int width, int height, const char* title,
                       const WinWindowCallbacks* callbacks);
// Presents one guest frame.  `pixels` is `width*height` entries of
// `0x00RRGGBB` (`scrntype_t` under `_RGB888`), top row first.
void window_present(WinWindow* window, const std::uint32_t* pixels, int width,
                    int height);
// Pumps the message queue of the calling thread.  Returns false after the
// window was closed (by the user or by `window_close`).
bool window_poll(WinWindow* window);
void window_close(WinWindow* window);

// ---------------------------------------------------------------------------
// Audio backend (win_os_audio.cpp, slice 5)
// ---------------------------------------------------------------------------

struct WinAudio;  // Opaque native WASAPI render stream.

// Consumer side of the neutral ring buffer: fills `frames` stereo frames of
// S16 PCM at the device rate (`WinAudioFormat::sample_rate`).  The return
// value is the number of frames taken from the ring; the backend silences
// the rest and counts the underrun.  Runs on the WASAPI render thread.
struct WinAudioSink {
  void* user = nullptr;
  std::uint32_t (*pull)(void* user, std::int16_t* out,
                        std::uint32_t frames) = nullptr;
};

// Device format selected by `audio_open`: the shared-mode mix format of the
// endpoint, constrained to stereo.  The neutral side resamples the core PCM
// to `sample_rate`; the backend converts the S16 stereo to the mix encoding
// (`bits`/`is_float`).
struct WinAudioFormat {
  int sample_rate = 0;
  int bits = 0;  // 16 (PCM) or 32 (PCM or float)
  bool is_float = false;
};

// Counters of the native render thread (the layer-3 observation: what the
// device actually consumed, as opposed to what the core produced).
struct WinAudioStats {
  std::uint64_t callbacks = 0;        // render passes served
  std::uint64_t frames_read = 0;      // stereo frames handed to WASAPI
  std::uint64_t underrun_frames = 0;  // stereo frames the sink silenced
  std::int32_t last_error = 0;        // first failing HRESULT, or 0
  int last_error_stage = 0;           // where last_error happened (1..10)
  bool running = false;               // the stream is currently rendering
};

// Opens the default-console render endpoint in shared mode with its own mix
// format (the only format shared mode guarantees) and starts streaming,
// pulling S16 stereo at the mix rate through `sink`.  The selected format
// is returned in `actual` (when non-null).  Returns null on failure with a
// one-line cause in `err` (when non-null).  The sink stays borrowed until
// `audio_close`.
WinAudio* audio_open(const WinAudioSink* sink, WinAudioFormat* actual,
                     char* err, std::size_t err_len);
// Stops the stream and releases the endpoint.  Safe on null.
void audio_close(WinAudio* audio);
// True while the stream is rendering.
bool audio_running(const WinAudio* audio);
// Copies the render-thread counters.  Safe on null (yields zeros).
void audio_stats(const WinAudio* audio, WinAudioStats* out);

}  // namespace neo::win
