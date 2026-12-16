#pragma once

// The bridge to the core of the emulator (TEM-0420 slice 2).
//
// The Windows port links the core (src/) and does not modify it.  The core
// is compiled neutral (`_WIN32` undefined, the OSD prelude force-included),
// exactly like the core of the mac build; the translation units of the port
// that reach into the core through this bridge are compiled with the same
// neutral conditions (`/U_WIN32`, the OSD prelude, the generated config
// prelude and the device set header force-included, the bridge defines).
// See CMakeLists.txt.  The guards below fail the compile loudly when those
// conditions are not met, instead of silently taking a mismatched branch.
//
// The Win32 API is NOT used through this bridge: `windows.h` must never be
// included before it (the SDK headers and the neutral core headers share
// macro names such as `min`/`max` and the `VK_*` codes).  The real Win32
// backends (console, threads, window) live in the native translation units
// (`win_os_*.cpp`, compiled with the compiler `_WIN32`) behind the opaque
// `win_os_api.hpp` interface, which includes no core header.

#ifdef _WIN32
#error "win_core_bridge.hpp requires _WIN32 undefined: the core-facing translation units of the Windows port are neutral, like the core itself"
#endif
#ifndef NEO_WIN_USING_GENERATED_CONFIG
#error "win_core_bridge.hpp requires the generated config prelude force-included (/FI neo_win_core_config_<machine>.h)"
#endif
#ifndef NEO_MACHINE_DEVICE_COUNT
#error "win_core_bridge.hpp requires the device set header force-included (/FI machine_devices.h)"
#endif

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif

#include "emu.h"
#include "vm/vm_template.h"
#include "vm/device.h"

#ifdef _MSC_VER
#pragma warning(pop)
#endif
