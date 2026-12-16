// The OSD backend of the Windows port (TEM-0420 slice 2).
//
// Implements the OSD method set the OSD prelude
// (`compat/include/neo_win_core_osd.h`) declares, the same file placement
// and the same method set as the mac backend (`mac_core_osd.cpp`).  The
// neutral core-facing logic (key state machine, screen buffer, sound hooks,
// in-memory printer bitmaps) is the mac logic; the host-facing seams are
// backed by the Win32 API through `win_os_api.hpp` (console, threads,
// window, WASAPI audio) or by the standard library (file, time).  Display
// and input backends are the slice 2 minimum, sound hooks drive `WinSound`
// since slice 5 (see the method comments and the slice report for the
// exact implemented/stub split); every stub below is marked STUB.
//
// This is a neutral translation unit: `_WIN32` stays undefined (like the
// core), the OSD prelude, the generated config prelude and the device set
// header are force-included, and `windows.h` is never included here.

#include "win_core_bridge.hpp"
#include "win_os_api.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

// TEM-0246 (mac parity): the application path of the core is the machine
// home itself: the ROM/FONT files of the machine are read from
// <home>/<file>, on the same level as the media folders (DISK/, CART/, ...).
// The prefix owns that path and drops the "CommonSourceCodeProject" literal
// of the core (see the compat prelude).
NeoWinHomePrefix cpp_homedir;
std::string my_procname;

#undef _my_mkdir
void neo_win_my_mkdir(const std::string& dir) { (void)dir; }

#undef pthread_create
#undef pthread_join
#undef pthread_exit

int neo_win_pthread_create(int* id, const void* attr,
                           void* (*entry)(void*), void* arg) {
  (void)attr;
  return neo::win::thread_create(id, entry, arg);
}

int neo_win_pthread_join(int id, void** retval) {
  return neo::win::thread_join(id, retval);
}

void neo_win_pthread_exit(void* retval) { neo::win::thread_exit(retval); }

namespace {

void write_bitmap_stream(std::ostream& out, bitmap_t* bitmap) {
  // 32bpp BI_RGB BMP, bottom-up rows.  The scrntype_t pixel (0x00RRGGBB
  // under _RGB888) is the DIB pixel verbatim.
  const int width = bitmap->width;
  const int height = bitmap->height;
  const std::uint32_t row_bytes = static_cast<std::uint32_t>(width) * 4u;
  const std::uint32_t pixel_bytes = row_bytes * static_cast<std::uint32_t>(height);
  const std::uint32_t file_size = 14u + 40u + pixel_bytes;
  unsigned char file_header[14] = {'B', 'M', 0, 0, 0, 0, 0, 0,
                                   0, 0, 54, 0, 0, 0};
  file_header[2] = static_cast<unsigned char>(file_size & 0xffu);
  file_header[3] = static_cast<unsigned char>((file_size >> 8) & 0xffu);
  file_header[4] = static_cast<unsigned char>((file_size >> 16) & 0xffu);
  file_header[5] = static_cast<unsigned char>((file_size >> 24) & 0xffu);
  unsigned char info_header[40] = {};
  info_header[0] = 40;
  info_header[4] = static_cast<unsigned char>(width & 0xff);
  info_header[5] = static_cast<unsigned char>((width >> 8) & 0xff);
  info_header[6] = static_cast<unsigned char>((width >> 16) & 0xff);
  info_header[7] = static_cast<unsigned char>((width >> 24) & 0xff);
  info_header[8] = static_cast<unsigned char>(height & 0xff);
  info_header[9] = static_cast<unsigned char>((height >> 8) & 0xff);
  info_header[10] = static_cast<unsigned char>((height >> 16) & 0xff);
  info_header[11] = static_cast<unsigned char>((height >> 24) & 0xff);
  info_header[12] = 1;
  info_header[14] = 32;
  out.write(reinterpret_cast<const char*>(file_header), sizeof(file_header));
  out.write(reinterpret_cast<const char*>(info_header), sizeof(info_header));
  // get_buffer(y) counts from the bottom row up (height-y-1), so y = 0
  // is the bottom row the BMP comes first.
  for (int y = 0; y < height; ++y) {
    out.write(reinterpret_cast<const char*>(bitmap->get_buffer(y)),
              static_cast<std::streamsize>(row_bytes));
  }
}

std::string capture_path() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tick = std::chrono::system_clock::to_time_t(now);
  std::tm fields = {};
#if defined(_MSC_VER)
  localtime_s(&fields, &tick);
#else
  localtime_r(&tick, &fields);
#endif
  std::ostringstream name;
  name << "capture_" << std::put_time(&fields, "%Y%m%d_%H%M%S") << ".bmp";
  const std::string& home = cpp_homedir.home();
  if (home.empty()) return name.str();
  if (home.back() == '/' || home.back() == '\\') return home + name.str();
  return home + "/" + name.str();
}

}  // namespace

OSD::OSD()
    : console_count(0),
      mouse_enabled(false),
      lost_focus(false),
      host_window_width(0),
      host_window_height(0),
      host_window_mode(false),
      vm_screen_width(0),
      vm_screen_height(0),
      vm_window_width(0),
      vm_window_height(0),
      vm_window_width_aspect(0),
      vm_window_height_aspect(0),
      vm_screen_buffer(nullptr),
      vm_screen_buffer_width(0),
      vm_screen_buffer_height(0),
      sound_rate(0),
      sound_samples(0),
      sound_hook_user_data_(nullptr),
      sound_update_hook_(nullptr),
      sound_mute_hook_(nullptr),
      sound_stop_hook_(nullptr),
      screen_skip_line(false),
      now_record_video(false),
      now_record_sound(false),
      now_auto_key(false) {
  const neo::legacy_vk::LegacyKeyRemapTable default_remap;
  for (int i = 0; i < 256; ++i) {
    keycode_conv[i] = default_remap.entries[static_cast<std::size_t>(i)];
  }
  std::memset(key_status, 0, sizeof(key_status));
  std::memset(joy_status, 0, sizeof(joy_status));
  std::memset(mouse_status, 0, sizeof(mouse_status));
  std::memset(&printer_bitmap, 0, sizeof(printer_bitmap));
  std::memset(&printer_font, 0, sizeof(printer_font));
  std::memset(&printer_pen, 0, sizeof(printer_pen));
  vm = nullptr;
}

void OSD::initialize(int rate, int samples) {
  sound_rate = rate;
  sound_samples = samples;
  vm_screen_width = SCREEN_WIDTH;
  vm_screen_height = SCREEN_HEIGHT;
  vm_window_width = WINDOW_WIDTH;
  vm_window_height = WINDOW_HEIGHT;
  vm_window_width_aspect = WINDOW_WIDTH_ASPECT;
  vm_window_height_aspect = WINDOW_HEIGHT_ASPECT;
  set_vm_screen_size(vm_screen_width, vm_screen_height, vm_window_width,
                     vm_window_height, vm_window_width_aspect,
                     vm_window_height_aspect);
}

void OSD::release() {
  sound_hook_user_data_ = nullptr;
  sound_update_hook_ = nullptr;
  sound_mute_hook_ = nullptr;
  sound_stop_hook_ = nullptr;
  debugger_wait_service_ = {};
  if (vm_screen_buffer != nullptr) {
    std::free(vm_screen_buffer);
    vm_screen_buffer = nullptr;
    vm_screen_buffer_width = 0;
    vm_screen_buffer_height = 0;
  }
}

void OSD::power_off() {}

void OSD::suspend() { mute_sound(); }

void OSD::restore() {}

void OSD::lock_vm() {}

void OSD::unlock_vm() {}

bool OSD::is_vm_locked() { return false; }

void OSD::force_unlock_vm() {}

void OSD::sleep(uint32_t ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void OSD::start_waiting_in_debugger() {}

void OSD::finish_waiting_in_debugger() {}

void OSD::process_waiting_in_debugger() {
  if (debugger_wait_service_) debugger_wait_service_();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void OSD::open_console(int width, int height, const _TCHAR* title) {
  ++console_count;
  neo::win::console_open(width, height, title);
}

void OSD::close_console() {
  if (console_count > 0) --console_count;
  neo::win::console_close();
}

unsigned int OSD::get_console_code_page() {
  return neo::win::console_code_page();
}

void OSD::set_console_code_page(unsigned int cp) {
  neo::win::console_set_code_page(cp);
}

void OSD::get_console_cursor_position(int* x, int* y) {
  neo::win::console_cursor_position(x, y);
}

void OSD::set_console_cursor_position(int x, int y) {
  neo::win::console_set_cursor_position(x, y);
}

void OSD::set_console_text_attribute(unsigned short attr) {
  neo::win::console_set_text_attribute(attr);
}

void OSD::write_console(const _TCHAR* buffer, unsigned int length) {
  neo::win::console_write(buffer, length);
}

void OSD::write_console_char(const char* buffer, unsigned int length) {
  neo::win::console_write(buffer, length);
}

void OSD::write_console_wchar(const wchar_t* buffer, unsigned int length) {
  neo::win::console_write_wide(buffer, length);
}

int OSD::read_console_input(_TCHAR* buffer, unsigned int length) {
  const int got = neo::win::console_read(buffer, length);
  if (got <= 0 && buffer != nullptr && length > 0) buffer[0] = _T('\0');
  return got < 0 ? 0 : got;
}

bool OSD::is_console_key_pressed(int vk) {
  return neo::win::console_key_pressed(vk);
}

bool OSD::is_console_closed() { return console_count == 0; }

void OSD::close_debugger_console() { close_console(); }

void OSD::update_input() {
  for (int i = 0; i < 256; ++i) {
    if (key_status[i] & 0x7f) {
      key_status[i] = static_cast<uint8_t>((key_status[i] & 0x80) | ((key_status[i] & 0x7f) - 1));
    }
  }
}

void OSD::key_down(int code, bool extended, bool repeat) {
  (void)extended;
  key_down_native(code, repeat);
}

void OSD::key_up(int code, bool extended) {
  (void)extended;
  key_up_native(code);
}

void OSD::key_down_native(int code, bool repeat) {
  if (code < 0 || code >= 256) return;
  bool keep_frames = false;
  if (now_auto_key) {
    if (code == 0xf0) {
      code = VK_CAPITAL;
      keep_frames = true;
    } else if (code == 0xf1 || code == 0xf2) {
      code = VK_KANA;
      keep_frames = true;
    } else if (code == 0xf3 || code == 0xf4) {
      code = VK_KANJI;
      keep_frames = true;
    }
  }
  if (!(code == VK_LSHIFT || code == VK_RSHIFT || code == VK_LCONTROL ||
        code == VK_RCONTROL || code == VK_LMENU || code == VK_RMENU)) {
    code = keycode_conv[code];
  }
  if (key_status[code] == 0 || keep_frames) repeat = false;
  key_status[code] = 0x80;
  if (!now_auto_key) return;

  const uint8_t previous_shift = key_status[VK_SHIFT];
  const uint8_t previous_control = key_status[VK_CONTROL];
  const uint8_t previous_menu = key_status[VK_MENU];
  key_status[VK_SHIFT] = key_status[VK_LSHIFT] | key_status[VK_RSHIFT];
  key_status[VK_CONTROL] = key_status[VK_LCONTROL] | key_status[VK_RCONTROL];
  key_status[VK_MENU] = key_status[VK_LMENU] | key_status[VK_RMENU];

  if (vm != nullptr) {
    if ((code == VK_LSHIFT || code == VK_RSHIFT) && previous_shift == 0 &&
        key_status[VK_SHIFT] != 0) {
      vm->key_down(VK_SHIFT, repeat);
    } else if ((code == VK_LCONTROL || code == VK_RCONTROL) &&
               previous_control == 0 && key_status[VK_CONTROL] != 0) {
      vm->key_down(VK_CONTROL, repeat);
    } else if ((code == VK_LMENU || code == VK_RMENU) && previous_menu == 0 &&
               key_status[VK_MENU] != 0) {
      vm->key_down(VK_MENU, repeat);
    }
    vm->key_down(code, repeat);
  }
}

void OSD::key_up_native(int code) {
  if (code < 0 || code >= 256) return;
  if (now_auto_key) {
    if (code == 0xf0) {
      code = VK_CAPITAL;
    } else if (code == 0xf1 || code == 0xf2) {
      code = VK_KANA;
    } else if (code == 0xf3 || code == 0xf4) {
      code = VK_KANJI;
    }
  }
  if (!(code == VK_LSHIFT || code == VK_RSHIFT || code == VK_LCONTROL ||
        code == VK_RCONTROL || code == VK_LMENU || code == VK_RMENU)) {
    code = keycode_conv[code];
  }
  if (!now_auto_key) {
    key_status[code] &= 0x7f;
    return;
  }
  if (key_status[code] == 0) return;
  if ((key_status[code] &= 0x7f) != 0) return;
  if (vm != nullptr) vm->key_up(code);

  const uint8_t previous_shift = key_status[VK_SHIFT];
  const uint8_t previous_control = key_status[VK_CONTROL];
  const uint8_t previous_menu = key_status[VK_MENU];
  key_status[VK_SHIFT] = key_status[VK_LSHIFT] | key_status[VK_RSHIFT];
  key_status[VK_CONTROL] = key_status[VK_LCONTROL] | key_status[VK_RCONTROL];
  key_status[VK_MENU] = key_status[VK_LMENU] | key_status[VK_RMENU];

  if (vm != nullptr) {
    if ((code == VK_LSHIFT || code == VK_RSHIFT) && previous_shift != 0 &&
        key_status[VK_SHIFT] == 0) {
      vm->key_up(VK_SHIFT);
    } else if ((code == VK_LCONTROL || code == VK_RCONTROL) &&
               previous_control != 0 && key_status[VK_CONTROL] == 0) {
      vm->key_up(VK_CONTROL);
    } else if ((code == VK_LMENU || code == VK_RMENU) && previous_menu != 0 &&
               key_status[VK_MENU] == 0) {
      vm->key_up(VK_MENU);
    }
  }
}

void OSD::key_lost_focus() { lost_focus = true; }

void OSD::enable_mouse() { mouse_enabled = true; }

void OSD::disable_mouse() { mouse_enabled = false; }

void OSD::toggle_mouse() { mouse_enabled = !mouse_enabled; }

bool OSD::is_mouse_enabled() { return mouse_enabled; }

uint8_t* OSD::get_key_buffer() { return key_status; }

uint32_t* OSD::get_joy_buffer() { return joy_status; }

int32_t* OSD::get_mouse_buffer() { return mouse_status; }

double OSD::get_window_mode_power(int mode) { return mode + 1; }

int OSD::get_window_mode_width(int mode) {
  return static_cast<int>(vm_window_width * get_window_mode_power(mode));
}

int OSD::get_window_mode_height(int mode) {
  return static_cast<int>(vm_window_height * get_window_mode_power(mode));
}

void OSD::set_host_window_size(int window_width, int window_height, bool window_mode) {
  if (window_width > 0) host_window_width = window_width;
  if (window_height > 0) host_window_height = window_height;
  host_window_mode = window_mode;
}

void OSD::set_vm_screen_size(int screen_width, int screen_height, int window_width,
                             int window_height, int window_width_aspect,
                             int window_height_aspect) {
  if (screen_width <= 0 || screen_height <= 0) return;
  if (window_width <= 0) window_width = screen_width;
  if (window_height <= 0) window_height = screen_height;
  if (window_width_aspect <= 0) window_width_aspect = window_width;
  if (window_height_aspect <= 0) window_height_aspect = window_height;

  vm_screen_width = screen_width;
  vm_screen_height = screen_height;
  vm_window_width = window_width;
  vm_window_height = window_height;
  vm_window_width_aspect = window_width_aspect;
  vm_window_height_aspect = window_height_aspect;

  if (vm_screen_buffer_width != screen_width || vm_screen_buffer_height != screen_height) {
    if (vm_screen_buffer != nullptr) std::free(vm_screen_buffer);
    const std::size_t pixels = static_cast<std::size_t>(screen_width) * screen_height;
    vm_screen_buffer = static_cast<scrntype_t*>(std::calloc(pixels, sizeof(scrntype_t)));
    vm_screen_buffer_width = vm_screen_buffer != nullptr ? screen_width : 0;
    vm_screen_buffer_height = vm_screen_buffer != nullptr ? screen_height : 0;
  }
}

void OSD::set_vm_screen_lines(int lines) { (void)lines; }

int OSD::get_vm_window_width() { return vm_window_width; }

int OSD::get_vm_window_height() { return vm_window_height; }

int OSD::get_vm_window_width_aspect() { return vm_window_width_aspect; }

int OSD::get_vm_window_height_aspect() { return vm_window_height_aspect; }

scrntype_t* OSD::get_vm_screen_buffer(int y) {
  if (vm_screen_buffer == nullptr) return nullptr;
  if (y < 0 || y >= vm_screen_buffer_height) return nullptr;
  return vm_screen_buffer + static_cast<std::size_t>(y) * vm_screen_buffer_width;
}

int OSD::draw_screen() {
  if (vm != nullptr) vm->draw_screen();
  return 0;
}

void OSD::capture_screen() {
  if (vm_screen_buffer == nullptr || vm_screen_buffer_width <= 0 ||
      vm_screen_buffer_height <= 0) {
    return;
  }
  bitmap_t view;
  view.width = vm_screen_buffer_width;
  view.height = vm_screen_buffer_height;
  view.lpBmp = vm_screen_buffer;
  std::ofstream out(capture_path(), std::ios::binary | std::ios::trunc);
  if (!out.is_open()) return;
  write_bitmap_stream(out, &view);
}

// STUB (mac parity): video/sound recording has no backend in slice 2.
bool OSD::start_record_video(int fps) {
  (void)fps;
  return false;
}

void OSD::stop_record_video() { now_record_video = false; }

void OSD::restart_record_video() {}

void OSD::add_extra_frames(int extra_frames) { (void)extra_frames; }

// STUB (mac parity): video/sound recording has no backend in slice 2.
bool OSD::start_record_sound() { return false; }

void OSD::stop_record_sound() { now_record_sound = false; }

void OSD::restart_record_sound() {}

void OSD::set_sound_hooks(void* user_data,
                          void (*on_update)(void* user_data, int* extra_frames),
                          void (*on_mute)(void* user_data),
                          void (*on_stop)(void* user_data)) {
  sound_hook_user_data_ = user_data;
  sound_update_hook_ = on_update;
  sound_mute_hook_ = on_mute;
  sound_stop_hook_ = on_stop;
}

void OSD::update_sound(int* extra_frames) {
  if (extra_frames != nullptr) *extra_frames = 0;
  if (sound_update_hook_ != nullptr) {
    sound_update_hook_(sound_hook_user_data_, extra_frames);
  }
}

void OSD::mute_sound() {
  if (sound_mute_hook_ != nullptr) {
    sound_mute_hook_(sound_hook_user_data_);
  }
}

void OSD::stop_sound() {
  if (sound_stop_hook_ != nullptr) {
    sound_stop_hook_(sound_hook_user_data_);
  }
}

void OSD::create_bitmap(bitmap_t* bitmap, int width, int height) {
  if (bitmap == nullptr) return;
  std::memset(bitmap, 0, sizeof(*bitmap));
  bitmap->width = width;
  bitmap->height = height;
  const std::size_t pixels = static_cast<std::size_t>(width) * height;
  bitmap->lpBmp = static_cast<scrntype_t*>(std::calloc(pixels, sizeof(scrntype_t)));
}

void OSD::release_bitmap(bitmap_t* bitmap) {
  if (bitmap == nullptr) return;
  if (bitmap->lpBmp != nullptr) std::free(bitmap->lpBmp);
  std::memset(bitmap, 0, sizeof(*bitmap));
}

void OSD::create_font(font_t* font, const _TCHAR* family, int width, int height,
                      int rotate, bool bold, bool italic) {
  if (font == nullptr) return;
  std::memset(font, 0, sizeof(*font));
  if (family != nullptr) {
    std::strncpy(font->family, family, sizeof(font->family) - 1);
  }
  font->width = width;
  font->height = height;
  font->rotate = rotate;
  font->bold = bold;
  font->italic = italic;
}

void OSD::release_font(font_t* font) {
  if (font == nullptr) return;
  std::memset(font, 0, sizeof(*font));
}

void OSD::create_pen(pen_t* pen, int width, uint8_t r, uint8_t g, uint8_t b) {
  if (pen == nullptr) return;
  std::memset(pen, 0, sizeof(*pen));
  pen->width = width;
  pen->r = r;
  pen->g = g;
  pen->b = b;
}

void OSD::release_pen(pen_t* pen) {
  if (pen == nullptr) return;
  std::memset(pen, 0, sizeof(*pen));
}

void OSD::clear_bitmap(bitmap_t* bitmap, uint8_t r, uint8_t g, uint8_t b) {
  if (bitmap == nullptr || bitmap->lpBmp == nullptr) return;
  const scrntype_t color = RGB_COLOR(r, g, b);
  const std::size_t pixels = static_cast<std::size_t>(bitmap->width) * bitmap->height;
  for (std::size_t i = 0; i < pixels; ++i) bitmap->lpBmp[i] = color;
}

int OSD::get_text_width(bitmap_t* bitmap, font_t* font, const char* text) {
  (void)bitmap;
  const int width = font != nullptr && font->width > 0 ? font->width : 8;
  if (text == nullptr) return 0;
  return static_cast<int>(std::strlen(text)) * width;
}

// STUB (mac parity): the printer text rasterizer is not ported in slice 2.
void OSD::draw_text_to_bitmap(bitmap_t* bitmap, font_t* font, int x, int y,
                              const char* text, uint8_t r, uint8_t g, uint8_t b) {
  (void)bitmap;
  (void)font;
  (void)x;
  (void)y;
  (void)text;
  (void)r;
  (void)g;
  (void)b;
}

void OSD::draw_point_to_bitmap(bitmap_t* bitmap, int x, int y, uint8_t r,
                               uint8_t g, uint8_t b) {
  if (bitmap == nullptr || bitmap->lpBmp == nullptr) return;
  if (x < 0 || y < 0 || x >= bitmap->width || y >= bitmap->height) return;
  bitmap->lpBmp[static_cast<std::size_t>(y) * bitmap->width + x] = RGB_COLOR(r, g, b);
}

void OSD::draw_line_to_bitmap(bitmap_t* bitmap, pen_t* pen, int sx, int sy,
                              int ex, int ey) {
  if (bitmap == nullptr || pen == nullptr) return;
  int dx = ex - sx;
  int dy = ey - sy;
  const int step_x = dx >= 0 ? 1 : -1;
  const int step_y = dy >= 0 ? 1 : -1;
  dx = dx >= 0 ? dx : -dx;
  dy = dy >= 0 ? dy : -dy;
  int x = sx;
  int y = sy;
  while (true) {
    draw_point_to_bitmap(bitmap, x, y, pen->r, pen->g, pen->b);
    if (x == ex && y == ey) break;
    if (dx > dy) {
      x += step_x;
      dx -= dy;
    } else {
      y += step_y;
      dy -= dx;
    }
  }
}

void OSD::draw_rectangle_to_bitmap(bitmap_t* bitmap, int x, int y, int width,
                                   int height, uint8_t r, uint8_t g, uint8_t b) {
  if (bitmap == nullptr) return;
  for (int row = 0; row < height; ++row) {
    for (int col = 0; col < width; ++col) {
      draw_point_to_bitmap(bitmap, x + col, y + row, r, g, b);
    }
  }
}

void OSD::stretch_bitmap(bitmap_t* dest, int dest_x, int dest_y, int dest_width,
                         int dest_height, bitmap_t* source, int source_x,
                         int source_y, int source_width, int source_height) {
  if (dest == nullptr || source == nullptr) return;
  if (dest->lpBmp == nullptr || source->lpBmp == nullptr) return;
  if (dest_width <= 0 || dest_height <= 0) return;
  if (source_width <= 0 || source_height <= 0) return;
  for (int row = 0; row < dest_height; ++row) {
    const int sy = source_y + row * source_height / dest_height;
    for (int col = 0; col < dest_width; ++col) {
      const int sx = source_x + col * source_width / dest_width;
      if (sx < 0 || sy < 0 || sx >= source->width || sy >= source->height) continue;
      const int dx = dest_x + col;
      const int dy = dest_y + row;
      if (dx < 0 || dy < 0 || dx >= dest->width || dy >= dest->height) continue;
      dest->lpBmp[static_cast<std::size_t>(dy) * dest->width + dx] =
          source->lpBmp[static_cast<std::size_t>(sy) * source->width + sx];
    }
  }
}

void OSD::write_bitmap_to_file(bitmap_t* bitmap, const _TCHAR* file_path) {
  if (bitmap == nullptr || bitmap->lpBmp == nullptr) return;
  if (file_path == nullptr || file_path[0] == _T('\0')) return;
  if (bitmap->width <= 0 || bitmap->height <= 0) return;
  std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) return;
  write_bitmap_stream(out, bitmap);
}

// STUB (mac parity): no bitmap cache backend in slice 2.
void OSD::reload_bitmap() {}

// STUB (mac parity): the video/movie/capture/midi/socket surfaces have no
// backend in slice 2.  Every method below keeps the mac contract (safe
// no-op, false/0/-1/empty).
void OSD::get_video_buffer() {}

void OSD::mute_video_dev(bool l, bool r) {
  (void)l;
  (void)r;
}

bool OSD::open_movie_file(const _TCHAR* file_path) {
  (void)file_path;
  return false;
}

void OSD::close_movie_file() {}

void OSD::play_movie() {}

void OSD::stop_movie() {}

void OSD::pause_movie() {}

double OSD::get_movie_frame_rate() { return 0.0; }

int OSD::get_movie_sound_rate() { return 0; }

void OSD::set_cur_movie_frame(int frame, bool relative) {
  (void)frame;
  (void)relative;
}

uint32_t OSD::get_cur_movie_frame() { return 0; }

int OSD::get_cur_capture_dev_index() { return -1; }

int OSD::get_num_capture_devs() { return 0; }

_TCHAR* OSD::get_capture_dev_name(int index) {
  (void)index;
  static _TCHAR empty[] = _T("");
  return empty;
}

void OSD::open_capture_dev(int index, bool pin) {
  (void)index;
  (void)pin;
}

void OSD::close_capture_dev() {}

void OSD::show_capture_dev_filter() {}

void OSD::show_capture_dev_pin() {}

void OSD::show_capture_dev_source() {}

void OSD::set_capture_dev_channel(int ch) { (void)ch; }

void OSD::send_to_midi(uint8_t data) { (void)data; }

bool OSD::recv_from_midi(uint8_t* data) {
  if (data != nullptr) *data = 0;
  return false;
}

void OSD::update_socket() {}

int OSD::get_socket(int ch) {
  (void)ch;
  return -1;
}

void OSD::notify_socket_connected(int ch) { (void)ch; }

void OSD::notify_socket_disconnected(int ch) { (void)ch; }

bool OSD::initialize_socket_tcp(int ch) {
  (void)ch;
  return false;
}

bool OSD::initialize_socket_udp(int ch) {
  (void)ch;
  return false;
}

bool OSD::connect_socket(int ch, uint32_t ipaddr, int port) {
  (void)ch;
  (void)ipaddr;
  (void)port;
  return false;
}

void OSD::disconnect_socket(int ch) { (void)ch; }

bool OSD::listen_socket(int ch) {
  (void)ch;
  return false;
}

void OSD::send_socket_data_tcp(int ch) { (void)ch; }

void OSD::send_socket_data_udp(int ch, uint32_t ipaddr, int port) {
  (void)ch;
  (void)ipaddr;
  (void)port;
}

void OSD::send_socket_data(int ch) { (void)ch; }

void OSD::recv_socket_data(int ch) { (void)ch; }
