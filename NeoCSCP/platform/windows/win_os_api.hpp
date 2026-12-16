#pragma once

// Native Win32 backends of the Windows port (TEM-0420 slice 2).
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
struct WinWindowCallbacks {
  void* user = nullptr;
  void (*key_down)(void* user, int code, bool extended, bool repeat) = nullptr;
  void (*key_up)(void* user, int code, bool extended) = nullptr;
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

}  // namespace neo::win
