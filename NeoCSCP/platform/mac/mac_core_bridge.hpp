#pragma once

// The bridge to the core of the emulator.
//
// The mac port links the core (src/) and does not modify it. The core is
// written for the Win32 tool chain, so its headers carry warnings that the
// mac build of the port treats as errors. The warnings of the core headers
// are muted here, and only here: the warnings of the port itself are still
// errors.
//
// The prelude of the compat directory declares the OSD of the mac port and
// the types the core expects of it. The core header emu.h declares the
// emulation class of the core.

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wheader-guard"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wsign-compare"

#include "compat/include/neo_mac_core_osd.h"

#if defined(NEO_MAC_GENERATED_CONFIG)
#if defined(NEO_MAC_GENERATED_CONFIG_HEADER)
// The generated config header of the machine that is built (TEM-0238): the
// build derives the path from the generated artifacts of the machine.
#include NEO_MAC_GENERATED_CONFIG_HEADER
#else
#include "compat/include/neo_mac_core_config.h"
#endif
#endif

#include "emu.h"

#pragma clang diagnostic pop
