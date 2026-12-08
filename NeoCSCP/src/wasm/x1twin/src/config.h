#pragma once

// The device set of the machine (TEM-0238, pass 1): the core devices
// that the own vcxproj of the machine compiles.
#include "machine_devices.h"
/*
	Skelton for retropc emulator

	Author : Takeda.Toshiya
	Date   : 2006.08.18 -

	[ config ]
*/

#define _CONFIG_H_

#include "../../../../../src/vm/vm.h"
#include "../../../../../src/fileio.h"


#define MAX_HISTORY	8

	#define USE_CART_TMP		USE_CART
	#define USE_FLOPPY_DISK_TMP	USE_FLOPPY_DISK
	#define USE_QUICK_DISK_TMP	USE_QUICK_DISK
	#define USE_HARD_DISK_TMP	USE_HARD_DISK
	#define USE_TAPE_TMP		USE_TAPE
	#define USE_COMPACT_DISC_TMP	USE_COMPACT_DISC
	#define USE_LASER_DISC_TMP	USE_LASER_DISC
	#define USE_BINARY_FILE_TMP	USE_BINARY_FILE
	#define USE_BUBBLE_TMP		USE_BUBBLE
		#define MAX_VOLUME_TMP	USE_SOUND_VOLUME
	#define USE_GENERAL_PARAM_TMP	USE_GENERAL_PARAM

void DLL_PREFIX initialize_config();
void DLL_PREFIX load_config(const _TCHAR* config_path);
void DLL_PREFIX save_config(const _TCHAR* config_path);
bool DLL_PREFIX process_config_state(void *f, bool loading);

typedef struct {
	// control
		int joystick_type;
		int sound_type;
		int monitor_type;
		bool scan_line;
		bool scan_line_auto;
		int printer_type;
		int serial_type;
		bool correct_disk_timing[/*USE_FLOPPY_DISK_TMP*/16];
		bool ignore_disk_crc[/*USE_FLOPPY_DISK_TMP*/16];
		bool wave_shaper[USE_TAPE_TMP];
		bool direct_load_mzt[USE_TAPE_TMP];
		bool baud_high[USE_TAPE_TMP];
	bool compress_state;
	int cpu_power;
	bool full_speed, drive_vm_in_opecode;
	
	// recent files
		_TCHAR initial_cart_dir[_MAX_PATH];
		_TCHAR recent_cart_path[USE_CART_TMP][MAX_HISTORY][_MAX_PATH];
		_TCHAR initial_floppy_disk_dir[_MAX_PATH];
		_TCHAR recent_floppy_disk_path[USE_FLOPPY_DISK_TMP][MAX_HISTORY][_MAX_PATH];
		_TCHAR initial_hard_disk_dir[_MAX_PATH];
		_TCHAR recent_hard_disk_path[USE_HARD_DISK_TMP][MAX_HISTORY][_MAX_PATH];
		_TCHAR last_hard_disk_path[USE_HARD_DISK_TMP][_MAX_PATH];
		_TCHAR initial_tape_dir[_MAX_PATH];
		_TCHAR recent_tape_path[USE_TAPE_TMP][MAX_HISTORY][_MAX_PATH];

    // mouse

	// screen
	int window_mode;
	int window_stretch_type;
	int fullscreen_stretch_type;
//	#if defined(USE_SHARED_DLL) || defined(USE_SCREEN_ROTATE)
		int rotate_type;
//	#endif
	
	// filter
		int filter_type;


	
	// sound
	int sound_frequency;
	int sound_latency;
	bool sound_strict_rendering;
		bool sound_noise_fdd;
		bool sound_noise_cmt;
		bool sound_tape_signal;
		bool sound_tape_voice;
		int sound_volume_l[MAX_VOLUME_TMP];
		int sound_volume_r[MAX_VOLUME_TMP];
	
	// input
		int joy_buttons[8][16];
		bool use_joy_to_key;
		int joy_to_key_type;
		bool joy_to_key_numpad5;
		int joy_to_key_buttons[16];
		bool romaji_to_kana;
	
	// printer
		_TCHAR printer_dll_path[_MAX_PATH];
	
	// misc
	
	// debug
	bool print_statistics;
	bool special_debug_fdc;
	
	// win32
	
	// qt
} config_t;

extern DLL_PREFIX config_t config;


