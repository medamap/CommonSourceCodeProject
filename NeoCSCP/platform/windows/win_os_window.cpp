// Native window backend of the Windows port (TEM-0420 slice 5).
//
// Opens one Win32 window and presents the guest frame of the OSD into it
// with GDI (`StretchDIBits`, top-down 32bpp: the 0x00RRGGBB `scrntype_t`
// under `_RGB888` is the DIB pixel verbatim).  The keyboard and the mouse
// of the window are forwarded to the neutral side: keys with the resolved
// Win32 virtual-key codes (left/right variants, like the original
// `src/win32` message handling), mouse motion as relative deltas with an
// absolute button word.  Focus loss (WM_KILLFOCUS) is relayed so the
// neutral side can release the physical key holds.  No menus, no scaling
// options.
//
// It includes no core header and is compiled with the compiler `_WIN32`.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>

#include <new>
#include <string>

#include "win_os_api.hpp"

namespace neo::win {
namespace {

constexpr wchar_t kWindowClass[] = L"NeoWinGuest";
constexpr int kMaxSide = 4096;

struct NativeWindow {
  HWND hwnd = nullptr;
  WinWindowCallbacks callbacks;
  BITMAPINFO bitmap = {};
  bool closed = false;
  int width = 0;
  int height = 0;
  bool mouse_seen = false;
  int mouse_last_x = 0;
  int mouse_last_y = 0;
  unsigned mouse_buttons = 0;
};

std::wstring widen_title(const char* title, const char* fallback) {
  const char* text = (title != nullptr && title[0] != '\0') ? title : fallback;
  const int needed =
      MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
  std::wstring out;
  if (needed <= 0) return L"NeoWindows";
  out.resize(static_cast<std::size_t>(needed));
  MultiByteToWideChar(CP_ACP, 0, text, -1, out.data(), needed);
  out.resize(static_cast<std::size_t>(needed > 0 ? needed - 1 : 0));
  return out;
}

NativeWindow* from_hwnd(HWND hwnd) {
  return reinterpret_cast<NativeWindow*>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

// Resolves the aggregate modifiers to their left/right variants (real key
// events carry VK_SHIFT for both shifts; the scan code and the extended bit
// select the side) and VK_PROCESSKEY through MapVirtualKey, like the
// original `src/win32/winmain.cpp` handling.  Anything else passes through.
int resolve_key_code(WPARAM wparam, LPARAM lparam) {
  const int code = static_cast<int>(wparam) & 0xff;
  const bool extended = ((lparam >> 24) & 1) != 0;
  const unsigned scan = (static_cast<unsigned>(lparam) >> 16) & 0xffu;
  if (code == VK_SHIFT) {
    const UINT resolved = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
    if (resolved == VK_LSHIFT || resolved == VK_RSHIFT) {
      return static_cast<int>(resolved);
    }
    return VK_LSHIFT;
  }
  if (code == VK_CONTROL) return extended ? VK_RCONTROL : VK_LCONTROL;
  if (code == VK_MENU) return extended ? VK_RMENU : VK_LMENU;
  if (code == VK_PROCESSKEY) {
    const UINT resolved = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
    if (resolved != 0) return static_cast<int>(resolved) & 0xff;
  }
  return code;
}

void report_mouse_move(NativeWindow* window, int x, int y) {
  if (!window->mouse_seen) {
    window->mouse_seen = true;
    window->mouse_last_x = x;
    window->mouse_last_y = y;
    return;
  }
  const int dx = x - window->mouse_last_x;
  const int dy = y - window->mouse_last_y;
  window->mouse_last_x = x;
  window->mouse_last_y = y;
  if ((dx != 0 || dy != 0) && window->callbacks.mouse_move != nullptr) {
    window->callbacks.mouse_move(window->callbacks.user, dx, dy);
  }
}

void report_mouse_buttons(NativeWindow* window, unsigned buttons) {
  if (window->mouse_buttons == buttons) return;
  window->mouse_buttons = buttons;
  if (window->callbacks.mouse_buttons != nullptr) {
    window->callbacks.mouse_buttons(window->callbacks.user, buttons);
  }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                             LPARAM lparam) {
  NativeWindow* window = from_hwnd(hwnd);
  switch (message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
      if (window != nullptr && window->callbacks.key_down != nullptr) {
        const bool extended = ((lparam >> 24) & 1) != 0;
        const bool repeat = ((lparam >> 30) & 1) != 0;
        window->callbacks.key_down(window->callbacks.user,
                                   resolve_key_code(wparam, lparam), extended,
                                   repeat);
      }
      return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
      if (window != nullptr && window->callbacks.key_up != nullptr) {
        const bool extended = ((lparam >> 24) & 1) != 0;
        window->callbacks.key_up(window->callbacks.user,
                                 resolve_key_code(wparam, lparam), extended);
      }
      return 0;
    case WM_KILLFOCUS:
      if (window != nullptr && window->callbacks.focus_lost != nullptr) {
        window->callbacks.focus_lost(window->callbacks.user);
      }
      return 0;
    case WM_MOUSEMOVE: {
      if (window != nullptr) {
        const int x = GET_X_LPARAM(lparam);
        const int y = GET_Y_LPARAM(lparam);
        report_mouse_move(window, x, y);
      }
      return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: {
      if (window != nullptr) {
        const int x = GET_X_LPARAM(lparam);
        const int y = GET_Y_LPARAM(lparam);
        report_mouse_move(window, x, y);
        unsigned buttons = window->mouse_buttons;
        const unsigned bit = (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)
                                 ? 1u
                                 : (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
                                       ? 2u
                                       : 4u;
        const bool down = (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
                           message == WM_MBUTTONDOWN);
        if (down) {
          buttons |= bit;
        } else {
          buttons &= ~bit;
        }
        report_mouse_buttons(window, buttons);
      }
      return 0;
    }
    case WM_CLOSE:
      if (window != nullptr && !window->closed) {
        window->closed = true;
        if (window->callbacks.closed != nullptr) {
          window->callbacks.closed(window->callbacks.user);
        }
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (window != nullptr && !window->closed) {
        window->closed = true;
        if (window->callbacks.closed != nullptr) {
          window->callbacks.closed(window->callbacks.user);
        }
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool ensure_class() {
  static bool registered = false;
  if (registered) return true;
  WNDCLASSEXW klass = {};
  klass.cbSize = sizeof(klass);
  klass.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
  klass.lpfnWndProc = window_proc;
  klass.hInstance = GetModuleHandleW(nullptr);
  klass.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  klass.lpszClassName = kWindowClass;
  if (RegisterClassExW(&klass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }
  registered = true;
  return true;
}

}  // namespace

WinWindow* window_open(int width, int height, const char* title,
                       const WinWindowCallbacks* callbacks) {
  if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide) {
    return nullptr;
  }
  if (!ensure_class()) return nullptr;
  NativeWindow* window = new (std::nothrow) NativeWindow();
  if (window == nullptr) return nullptr;
  if (callbacks != nullptr) window->callbacks = *callbacks;
  window->width = width;
  window->height = height;

  RECT rect = {0, 0, width, height};
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  const std::wstring caption = widen_title(title, "NeoWindows");
  HWND hwnd = CreateWindowExW(
      0, kWindowClass, caption.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
      CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr,
      nullptr, GetModuleHandleW(nullptr), nullptr);
  if (hwnd == nullptr) {
    delete window;
    return nullptr;
  }
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
  window->hwnd = hwnd;

  BITMAPINFO& bitmap = window->bitmap;
  bitmap.bmiHeader.biSize = sizeof(bitmap.bmiHeader);
  bitmap.bmiHeader.biWidth = width;
  bitmap.bmiHeader.biHeight = -height;  // Top-down: first row is the top row.
  bitmap.bmiHeader.biPlanes = 1;
  bitmap.bmiHeader.biBitCount = 32;
  bitmap.bmiHeader.biCompression = BI_RGB;

  ShowWindow(hwnd, SW_SHOWNORMAL);
  UpdateWindow(hwnd);
  return reinterpret_cast<WinWindow*>(window);
}

void window_present(WinWindow* handle, const std::uint32_t* pixels, int width,
                    int height) {
  NativeWindow* window = reinterpret_cast<NativeWindow*>(handle);
  if (window == nullptr || window->hwnd == nullptr || window->closed) return;
  if (pixels == nullptr || width <= 0 || height <= 0) return;
  if (width != window->width || height != window->height) return;
  HDC dc = GetDC(window->hwnd);
  if (dc == nullptr) return;
  StretchDIBits(dc, 0, 0, width, height, 0, 0, width, height, pixels,
                &window->bitmap, DIB_RGB_COLORS, SRCCOPY);
  ReleaseDC(window->hwnd, dc);
}

bool window_poll(WinWindow* handle) {
  NativeWindow* window = reinterpret_cast<NativeWindow*>(handle);
  if (window == nullptr) return false;
  MSG message = {};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
    if (message.message == WM_QUIT) {
      window->closed = true;
      if (window->callbacks.closed != nullptr) {
        window->callbacks.closed(window->callbacks.user);
      }
      return false;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return !window->closed;
}

void window_close(WinWindow* handle) {
  NativeWindow* window = reinterpret_cast<NativeWindow*>(handle);
  if (window == nullptr) return;
  if (window->hwnd != nullptr) {
    DestroyWindow(window->hwnd);
    window->hwnd = nullptr;
  }
  delete window;
}

}  // namespace neo::win
