// Native window backend of the Windows port (TEM-0420 slice 2).
//
// Opens one Win32 window and presents the guest frame of the OSD into it
// with GDI (`StretchDIBits`, top-down 32bpp: the 0x00RRGGBB `scrntype_t`
// under `_RGB888` is the DIB pixel verbatim).  The keyboard of the window
// is forwarded to the neutral side with the Win32 virtual-key codes the
// core keys its input with.  This is the slice 2 minimum: no menus, no
// scaling options, no sound.
//
// It includes no core header and is compiled with the compiler `_WIN32`.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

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
                                   static_cast<int>(wparam), extended, repeat);
      }
      return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
      if (window != nullptr && window->callbacks.key_up != nullptr) {
        const bool extended = ((lparam >> 24) & 1) != 0;
        window->callbacks.key_up(window->callbacks.user,
                                 static_cast<int>(wparam), extended);
      }
      return 0;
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
