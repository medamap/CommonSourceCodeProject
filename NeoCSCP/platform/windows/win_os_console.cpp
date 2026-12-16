// Native console backend of the Windows port (TEM-0420 slice 2).
//
// Backs the console methods of the OSD with the Win32 Console API.  The only
// client of the core is the debugger thread (`src/debugger.cpp`), which the
// headless mailbox path of slice 2 never opens; the backend is still real so
// the windowed path and later slices can drive the debugger console.
//
// State discipline: the backend owns a process-wide reference count.  A
// console-subsystem process started from a terminal reuses the parent
// console; otherwise one console is allocated for the first open and freed
// on the last close.  When no console can be attached (headless SSH without
// standard handles) every function degrades to the standard handles, then
// to a silent sink, and never fails the caller.
//
// It includes no core header and is compiled with the compiler `_WIN32`.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstring>
#include <string>
#include <vector>

#include "win_os_api.hpp"

namespace neo::win {
namespace {

int g_console_count = 0;
bool g_owns_console = false;

bool ensure_console() {
  if (g_console_count > 0) return true;
  if (GetConsoleWindow() != nullptr) return true;
  if (AttachConsole(ATTACH_PARENT_PROCESS) != 0) return true;
  if (AllocConsole() != 0) {
    g_owns_console = true;
    return true;
  }
  return false;
}

HANDLE output_handle() {
  const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
  if (handle != nullptr && handle != INVALID_HANDLE_VALUE) return handle;
  return GetStdHandle(STD_ERROR_HANDLE);
}

HANDLE input_handle() { return GetStdHandle(STD_INPUT_HANDLE); }

bool is_console_handle(HANDLE handle) {
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return false;
  DWORD mode = 0;
  return GetConsoleMode(handle, &mode) != 0;
}

std::wstring widen_acp(const char* data, unsigned length) {
  std::wstring out;
  if (data == nullptr || length == 0) return out;
  const int needed =
      MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(length), nullptr, 0);
  if (needed <= 0) return out;
  out.resize(static_cast<std::size_t>(needed));
  MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(length), out.data(),
                      needed);
  return out;
}

}  // namespace

void console_open(int width, int height, const char* title) {
  (void)width;
  (void)height;
  if (g_console_count == 0) ensure_console();
  ++g_console_count;
  if (title != nullptr && GetConsoleWindow() != nullptr) {
    const std::wstring wide = widen_acp(title, static_cast<unsigned>(strlen(title)));
    if (!wide.empty()) SetConsoleTitleW(wide.c_str());
  }
}

void console_close() {
  if (g_console_count > 0) --g_console_count;
  if (g_console_count == 0 && g_owns_console) {
    g_owns_console = false;
    FreeConsole();
  }
}

unsigned console_code_page() {
  if (GetConsoleWindow() == nullptr && !is_console_handle(output_handle())) {
    return 932;
  }
  const unsigned cp = GetConsoleOutputCP();
  return cp != 0 ? cp : 932;
}

void console_set_code_page(unsigned cp) {
  if (cp == 0) return;
  SetConsoleOutputCP(cp);
  SetConsoleCP(cp);
}

void console_cursor_position(int* x, int* y) {
  int cx = 0;
  int cy = 0;
  const HANDLE handle = output_handle();
  if (is_console_handle(handle)) {
    CONSOLE_SCREEN_BUFFER_INFO info = {};
    if (GetConsoleScreenBufferInfo(handle, &info) != 0) {
      cx = info.dwCursorPosition.X;
      cy = info.dwCursorPosition.Y;
    }
  }
  if (x != nullptr) *x = cx;
  if (y != nullptr) *y = cy;
}

void console_set_cursor_position(int x, int y) {
  const HANDLE handle = output_handle();
  if (!is_console_handle(handle)) return;
  const COORD pos = {static_cast<SHORT>(x < 0 ? 0 : x),
                     static_cast<SHORT>(y < 0 ? 0 : y)};
  SetConsoleCursorPosition(handle, pos);
}

void console_set_text_attribute(unsigned short attr) {
  const HANDLE handle = output_handle();
  if (!is_console_handle(handle)) return;
  SetConsoleTextAttribute(handle, attr);
}

void console_write(const char* data, unsigned length) {
  if (data == nullptr || length == 0) return;
  const HANDLE handle = output_handle();
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return;
  if (is_console_handle(handle)) {
    const std::wstring wide = widen_acp(data, length);
    if (wide.empty()) return;
    DWORD written = 0;
    WriteConsoleW(handle, wide.c_str(), static_cast<DWORD>(wide.size()),
                  &written, nullptr);
    return;
  }
  DWORD written = 0;
  WriteFile(handle, data, length, &written, nullptr);
}

void console_write_wide(const wchar_t* data, unsigned length) {
  if (data == nullptr || length == 0) return;
  const HANDLE handle = output_handle();
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return;
  if (is_console_handle(handle)) {
    DWORD written = 0;
    WriteConsoleW(handle, data, length, &written, nullptr);
    return;
  }
  const int needed = WideCharToMultiByte(CP_ACP, 0, data, static_cast<int>(length),
                                         nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return;
  std::vector<char> narrow(static_cast<std::size_t>(needed));
  WideCharToMultiByte(CP_ACP, 0, data, static_cast<int>(length), narrow.data(),
                      needed, nullptr, nullptr);
  DWORD written = 0;
  WriteFile(handle, narrow.data(), static_cast<DWORD>(narrow.size()), &written,
            nullptr);
}

int console_read(char* buffer, unsigned length) {
  if (buffer == nullptr || length == 0) return 0;
  const HANDLE handle = input_handle();
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
    buffer[0] = '\0';
    return 0;
  }
  if (is_console_handle(handle)) {
    std::vector<wchar_t> wide(length + 1, L'\0');
    DWORD got = 0;
    if (ReadConsoleW(handle, wide.data(), length, &got, nullptr) == 0 || got == 0) {
      buffer[0] = '\0';
      return 0;
    }
    const int needed = WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(got),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
      buffer[0] = '\0';
      return 0;
    }
    std::vector<char> narrow(static_cast<std::size_t>(needed) + 1, '\0');
    WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(got), narrow.data(),
                        needed, nullptr, nullptr);
    const unsigned copy =
        static_cast<unsigned>(needed) < length ? static_cast<unsigned>(needed)
                                               : length - 1;
    memcpy(buffer, narrow.data(), copy);
    buffer[copy] = '\0';
    return static_cast<int>(copy);
  }
  DWORD got = 0;
  if (ReadFile(handle, buffer, length - 1, &got, nullptr) == 0) {
    buffer[0] = '\0';
    return 0;
  }
  buffer[got] = '\0';
  return static_cast<int>(got);
}

bool console_key_pressed(int vk) {
  return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool console_closed() { return g_console_count == 0; }

}  // namespace neo::win
