/*
    NeoCSCP - Windows compatibility prelude for the core (src/)

    The same role as the mac prelude
    (NeoCSCP/platform/mac/compat/include/neo_mac_core_osd.h): the core
    header src/emu.h declares the printer interface of the OSD with the
    types bitmap_t, font_t and pen_t, and it forward declares the OSD
    class of the platform, while the platform OSD header that defines
    them is reached through the preprocessor branch of src/emu.h
    (#if defined(OSD_QT) ... #elif defined(OSD_WIN32)).

    The core is not modified, so the Windows build of NeoCSCP does not
    take that branch either: with _WIN32 undefined the branch falls into
    `#else // oops!` (no OSD_* macro, no platform osd.h), and this
    prelude declares the same types and the OSD class with the same
    common part as the win32 OSD header.  It is force-included (/FI)
    into the core translation units of the Windows build only.

    _WIN32 stays undefined for the core on purpose.  The native branch
    (#include "win32/osd.h") drags the DirectX 9 SDK headers (d3d9.h,
    dinput.h, ...) which a stock Visual Studio 2022 does not ship, and
    it would couple every core translation unit to windows.h.  The
    platform interface of the port (window, input, sound) lives in the
    Windows-only translation units of NeoCSCP/platform/windows/ instead
    (implemented from step 2 on); the core stays neutral, exactly like
    the core of the mac build.

    The OSD of the Windows build is implemented by the Windows VM
    backend module (NeoCSCP/platform/windows/win_core_osd.cpp, step 2):
    the same method set as the mac backend, backed by the Win32 API.

    The Windows virtual key codes the core uses for the keyboard of the
    machine are declared here as well: the core keys its input with them
    on every platform (src/vm/x1/keyboard.cpp uses VK_INSERT, VK_SHIFT,
    ...).  The values are identical to the mac prelude.

    MSVC notes (TEM-0420 slice 1):
    - The debugger thread of the core (src/debugger.cpp) takes the
      pthread shape here: the _MSC_VER branch of that file means
      "MSVC on Windows with the Win32 API", and the _WIN32 axis fix of
      slice 1 selects it only when _WIN32 is defined.  The int handle
      shape (src/emu.h `#else` branch: `int debugger_thread_id`) is
      then used, and the pthread_* calls are redirected to the shims
      below, whose definitions the Windows backend provides in step 2
      (the same arrangement as the mac port).  pthread_exit needs a
      redirect too: Windows ships no pthread.h.
    - vswprintf needs no shim: the UCRT declares it.
    - The warning disables mirror src/common.h (_MSC_VER >= 1400,
      native branch): that block sits behind _WIN32 only because a
      native build always has both macros.  The survey build keeps the
      same posture so the log shows errors, not deprecation noise.
*/

#ifndef _NEO_CSCP_WIN_CORE_OSD_H_
#define _NEO_CSCP_WIN_CORE_OSD_H_

#ifdef _MSC_VER
#pragma warning(disable : 4244)
#pragma warning(disable : 4309)
#pragma warning(disable : 4819)
#pragma warning(disable : 4996)
#endif

// Parsed before anything else in every core translation unit: MSVC's own
// intrin0.inl.h declares __builtin_assume_aligned (used by <atomic>),
// which the compatibility macro of src/common.h would otherwise mangle
// when the STL headers are parsed later (error C2062).  The pragma-once
// guard of intrin0.inl.h makes the later inclusions no-ops.
#include <intrin.h>
// The neutral branch of src/common.cpp uses POSIX getcwd; MSVC declares
// the POSIX alias in <direct.h>.
#include <direct.h>

#include "common.h"
#include "../../../../include/neo/legacy_vk.hpp"

#include <stdarg.h>
#include <wchar.h>
#include <string>
#include <functional>
#include <utility>
#include <cctype>

typedef struct bitmap_s {
	// common
	inline bool initialized()
	{
		return (lpBmp != NULL);
	}
	inline scrntype_t* get_buffer(int y)
	{
		return lpBmp + width * (height - y - 1);
	}
	int width, height;
	// win dependent
	scrntype_t* lpBmp;
} bitmap_t;

typedef struct font_s {
	// common
	inline bool initialized()
	{
		return (width > 0);
	}
	_TCHAR family[64];
	int width, height, rotate;
	bool bold, italic;
} font_t;

typedef struct pen_s {
	// common
	inline bool initialized()
	{
		return (width > 0);
	}
	int width;
	uint8_t r, g, b;
} pen_t;

// The Windows virtual key codes the core uses.
#define VK_BACK		0x08
#define VK_TAB		0x09
#define VK_RETURN	0x0D
#define VK_SHIFT	0x10
#define VK_CONTROL	0x11
#define VK_MENU		0x12
#define VK_PAUSE	0x13
#define VK_CAPITAL	0x14
#define VK_KANA	neo::legacy_vk::kKana
#define VK_KANJI	neo::legacy_vk::kKanji
#define VK_CONVERT	0x1C
#define VK_NONCONVERT	0x1D
#define VK_ACCEPT	0x1E
#define VK_MODECHANGE	0x1F
#define VK_ESCAPE	0x1B
#define VK_SPACE	0x20
#define VK_PRIOR	0x21
#define VK_NEXT		0x22
#define VK_END		0x23
#define VK_HOME		0x24
#define VK_LEFT		0x25
#define VK_UP		0x26
#define VK_RIGHT	0x27
#define VK_DOWN		0x28
#define VK_INSERT	0x2D
#define VK_DELETE	0x2E
#define VK_0		0x30
#define VK_1		0x31
#define VK_2		0x32
#define VK_3		0x33
#define VK_4		0x34
#define VK_5		0x35
#define VK_6		0x36
#define VK_7		0x37
#define VK_8		0x38
#define VK_9		0x39
#define VK_A		0x41
#define VK_B		0x42
#define VK_C		0x43
#define VK_D		0x44
#define VK_E		0x45
#define VK_F		0x46
#define VK_G		0x47
#define VK_H		0x48
#define VK_I		0x49
#define VK_J		0x4A
#define VK_K		0x4B
#define VK_L		0x4C
#define VK_M		0x4D
#define VK_N		0x4E
#define VK_O		0x4F
#define VK_P		0x50
#define VK_Q		0x51
#define VK_R		0x52
#define VK_S		0x53
#define VK_T		0x54
#define VK_U		0x55
#define VK_V		0x56
#define VK_W		0x57
#define VK_X		0x58
#define VK_Y		0x59
#define VK_Z		0x5A
#define VK_LWIN	neo::legacy_vk::kLWin
#define VK_RWIN	neo::legacy_vk::kRWin
#define VK_NUMPAD0	0x60
#define VK_NUMPAD1	0x61
#define VK_NUMPAD2	0x62
#define VK_NUMPAD3	0x63
#define VK_NUMPAD4	0x64
#define VK_NUMPAD5	0x65
#define VK_NUMPAD6	0x66
#define VK_NUMPAD7	0x67
#define VK_NUMPAD8	0x68
#define VK_NUMPAD9	0x69
#define VK_MULTIPLY	0x6A
#define VK_ADD		0x6B
#define VK_SEPARATOR	0x6C
#define VK_SUBTRACT	0x6D
#define VK_DECIMAL	0x6E
#define VK_DIVIDE	0x6F
#define VK_F1		0x70
#define VK_F2		0x71
#define VK_F3		0x72
#define VK_F4		0x73
#define VK_F5		0x74
#define VK_F6		0x75
#define VK_F7		0x76
#define VK_F8		0x77
#define VK_F9		0x78
#define VK_F10		0x79
#define VK_F11		0x7A
#define VK_F12		0x7B
#define VK_NUMLOCK	0x90
#define VK_SCROLL	0x91
#define VK_LSHIFT	0xA0
#define VK_RSHIFT	0xA1
#define VK_LCONTROL	0xA2
#define VK_RCONTROL	0xA3
#define VK_LMENU	0xA4
#define VK_RMENU	0xA5
#define VK_BROWSER_BACK	0xA6
#define VK_BROWSER_FORWARD	0xA7
#define VK_BROWSER_REFRESH	0xA8
#define VK_BROWSER_STOP	0xA9
#define VK_BROWSER_SEARCH	0xAA
#define VK_BROWSER_FAVORITES	0xAB
#define VK_BROWSER_HOME	0xAC
#define VK_VOLUME_MUTE	0xAD
#define VK_VOLUME_DOWN	0xAE
#define VK_VOLUME_UP	0xAF
#define VK_MEDIA_NEXT_TRACK	0xB0
#define VK_MEDIA_PREV_TRACK	0xB1
#define VK_MEDIA_STOP	0xB2
#define VK_MEDIA_PLAY_PAUSE	0xB3
#define VK_LAUNCH_MAIL	0xB4
#define VK_LAUNCH_MEDIA_SELECT	0xB5
#define VK_LAUNCH_APP1	0xB6
#define VK_LAUNCH_APP2	0xB7
#define VK_OEM_1	0xBA
#define VK_OEM_PLUS	0xBB
#define VK_OEM_COMMA	0xBC
#define VK_OEM_MINUS	0xBD
#define VK_OEM_PERIOD	0xBE
#define VK_OEM_2	0xBF
#define VK_OEM_3	0xC0
#define VK_OEM_4	0xDB
#define VK_OEM_5	0xDC
#define VK_OEM_6	0xDD
#define VK_OEM_7	0xDE
#define VK_OEM_8	0xDF
#define VK_OEM_102	0xE2
#define VK_OEM_CLEAR	0xFE

// The core reaches the home directory of the port through these globals on
// the platforms that take no Win32 branch.  The Windows port owns them.
// Same seam as the mac port (TEM-0246): the literal of the core
// ("CommonSourceCodeProject") is dropped, so the core reads <home>/<file>.
class NeoWinHomePrefix {
 public:
  NeoWinHomePrefix() = default;
  explicit NeoWinHomePrefix(const std::string& home) : home_(home) {}

  // The literal of the core ("CommonSourceCodeProject") is dropped: the
  // application path of the port is the machine home.
  std::string operator+(const char*) const { return home_; }
  std::string operator+(const std::string&) const { return home_; }

  NeoWinHomePrefix& operator=(const std::string& home) {
    home_ = home;
    return *this;
  }

  const std::string& home() const { return home_; }

 private:
  std::string home_;
};

extern NeoWinHomePrefix cpp_homedir;
extern std::string my_procname;

// The core starts the thread of the debugger with an int handle (the
// `#else` branch of src/emu.h).  The calls are redirected to the shims
// of the Windows port (defined by the Windows backend in step 2).
int neo_win_pthread_create(int* id, const void* attr, void* (*entry)(void*), void* arg);
int neo_win_pthread_join(int id, void** retval);
#define pthread_create neo_win_pthread_create
#define pthread_join neo_win_pthread_join
void neo_win_pthread_exit(void* retval);
#define pthread_exit neo_win_pthread_exit

// The core creates the application directory when it looks for the ROMs.
// The Windows port never creates a directory outside of the checkout, so
// the call is redirected to a no-op of the Windows port (step 2).
void neo_win_my_mkdir(const std::string& dir);
#define _my_mkdir neo_win_my_mkdir

// The console text attributes of the OSD.
#define OSD_CONSOLE_BLUE	1
#define OSD_CONSOLE_GREEN	2
#define OSD_CONSOLE_RED		4
#define OSD_CONSOLE_INTENSITY	8

class VM_TEMPLATE;

class OSD
{
private:
	// console
	int console_count;

	// input
	uint8_t keycode_conv[256];
	uint8_t key_status[256];
	uint32_t joy_status[4];
	int32_t mouse_status[3];
	bool mouse_enabled;
	bool lost_focus;

	// screen
	int host_window_width, host_window_height;
	bool host_window_mode;
	int vm_screen_width, vm_screen_height;
	int vm_window_width, vm_window_height;
	int vm_window_width_aspect, vm_window_height_aspect;

	scrntype_t* vm_screen_buffer;
	int vm_screen_buffer_width, vm_screen_buffer_height;

	// sound
	int sound_rate, sound_samples;
	typedef void (*neo_win_sound_update_fn)(void* user_data, int* extra_frames);
	typedef void (*neo_win_sound_event_fn)(void* user_data);
	void* sound_hook_user_data_;
	neo_win_sound_update_fn sound_update_hook_;
	neo_win_sound_event_fn sound_mute_hook_;
	neo_win_sound_event_fn sound_stop_hook_;
	std::function<void()> debugger_wait_service_;

	// printer
	bitmap_t printer_bitmap;
	font_t printer_font;
	pen_t printer_pen;

public:
	OSD();
	~OSD() {}

	// common
	VM_TEMPLATE* vm;

	void initialize(int rate, int samples);
	void release();
	void power_off();
	void suspend();
	void restore();
	void lock_vm();
	void unlock_vm();
	bool is_vm_locked();
	void force_unlock_vm();
	void sleep(uint32_t ms);

	// common debugger
	void start_waiting_in_debugger();
	void finish_waiting_in_debugger();
	void process_waiting_in_debugger();
	void set_debugger_wait_service(std::function<void()> service) {
		debugger_wait_service_ = std::move(service);
	}

	// common console
	void open_console(int width, int height, const _TCHAR* title);
	void close_console();
	unsigned int get_console_code_page();
	void set_console_code_page(unsigned int cp);
	void get_console_cursor_position(int* x, int* y);
	void set_console_cursor_position(int x, int y);
	void set_console_text_attribute(unsigned short attr);
	void write_console(const _TCHAR* buffer, unsigned int length);
	void write_console_char(const char* buffer, unsigned int length);
	void write_console_wchar(const wchar_t* buffer, unsigned int length);
	int read_console_input(_TCHAR* buffer, unsigned int length);
	bool is_console_key_pressed(int vk);
	bool is_console_closed();
	void close_debugger_console();

	// common input
	void update_input();
	void key_down(int code, bool extended, bool repeat);
	void key_up(int code, bool extended);
	void key_down_native(int code, bool repeat);
	void key_up_native(int code);
	void key_lost_focus();
	void enable_mouse();
	void disable_mouse();
	void toggle_mouse();
	bool is_mouse_enabled();
	uint8_t* get_key_buffer();
	uint32_t* get_joy_buffer();
	int32_t* get_mouse_buffer();

	// common screen
	double get_window_mode_power(int mode);
	int get_window_mode_width(int mode);
	int get_window_mode_height(int mode);
	void set_host_window_size(int window_width, int window_height, bool window_mode);
	void set_vm_screen_size(int screen_width, int screen_height, int window_width,
	                         int window_height, int window_width_aspect, int window_height_aspect);
	void set_vm_screen_lines(int lines);
	int get_vm_window_width();
	int get_vm_window_height();
	int get_vm_window_width_aspect();
	int get_vm_window_height_aspect();
	scrntype_t* get_vm_screen_buffer(int y);
	int draw_screen();
	void reload_bitmap();
	void capture_screen();
	bool start_record_video(int fps);
	void stop_record_video();
	void restart_record_video();
	void add_extra_frames(int extra_frames);
	bool start_record_sound();
	void stop_record_sound();
	void restart_record_sound();

	// common sound
	void update_sound(int* extra_frames);
	void mute_sound();
	void stop_sound();
	int get_sound_rate() const { return sound_rate; }
	int get_sound_samples() const { return sound_samples; }
	void set_sound_hooks(void* user_data,
	                     void (*on_update)(void* user_data, int* extra_frames),
	                     void (*on_mute)(void* user_data),
	                     void (*on_stop)(void* user_data));

	// common printer
	void create_bitmap(bitmap_t* bitmap, int width, int height);
	void release_bitmap(bitmap_t* bitmap);
	void create_font(font_t* font, const _TCHAR* family, int width, int height,
	                 int rotate, bool bold, bool italic);
	void release_font(font_t* font);
	void create_pen(pen_t* pen, int width, uint8_t r, uint8_t g, uint8_t b);
	void release_pen(pen_t* pen);
	void clear_bitmap(bitmap_t* bitmap, uint8_t r, uint8_t g, uint8_t b);
	int get_text_width(bitmap_t* bitmap, font_t* font, const char* text);
	void draw_text_to_bitmap(bitmap_t* bitmap, font_t* font, int x, int y,
	                         const char* text, uint8_t r, uint8_t g, uint8_t b);
	void draw_line_to_bitmap(bitmap_t* bitmap, pen_t* pen, int sx, int sy,
	                         int ex, int ey);
	void draw_rectangle_to_bitmap(bitmap_t* bitmap, int x, int y, int width,
	                              int height, uint8_t r, uint8_t g, uint8_t b);
	void draw_point_to_bitmap(bitmap_t* bitmap, int x, int y, uint8_t r,
	                          uint8_t g, uint8_t b);
	void stretch_bitmap(bitmap_t* dest, int dest_x, int dest_y, int dest_width,
	                    int dest_height, bitmap_t* source, int source_x,
	                    int source_y, int source_width, int source_height);
	void write_bitmap_to_file(bitmap_t* bitmap, const _TCHAR* file_path);

	// common video
	void get_video_buffer();
	void mute_video_dev(bool l, bool r);
	bool open_movie_file(const _TCHAR* file_path);
	void close_movie_file();
	void play_movie();
	void stop_movie();
	void pause_movie();
	double get_movie_frame_rate();
	int get_movie_sound_rate();
	void set_cur_movie_frame(int frame, bool relative);
	uint32_t get_cur_movie_frame();
	int get_cur_capture_dev_index();
	int get_num_capture_devs();
	_TCHAR* get_capture_dev_name(int index);
	void open_capture_dev(int index, bool pin);
	void close_capture_dev();
	void show_capture_dev_filter();
	void show_capture_dev_pin();
	void show_capture_dev_source();
	void set_capture_dev_channel(int ch);

	// common midi
	void send_to_midi(uint8_t data);
	bool recv_from_midi(uint8_t* data);

	// common socket
	void update_socket();
	int get_socket(int ch);
	void notify_socket_connected(int ch);
	void notify_socket_disconnected(int ch);
	bool initialize_socket_tcp(int ch);
	bool initialize_socket_udp(int ch);
	bool connect_socket(int ch, uint32_t ipaddr, int port);
	void disconnect_socket(int ch);
	bool listen_socket(int ch);
	void send_socket_data_tcp(int ch);
	void send_socket_data_udp(int ch, uint32_t ipaddr, int port);
	void send_socket_data(int ch);
	void recv_socket_data(int ch);

	// The screen buffer of the core, in the native encoding of the core.
	scrntype_t* screen_buffer() const { return vm_screen_buffer; }
	int screen_width() const { return vm_screen_buffer_width; }
	int screen_height() const { return vm_screen_buffer_height; }

	bool screen_skip_line;
	bool now_record_video;
	bool now_record_sound;
	bool now_auto_key;
};

#endif
