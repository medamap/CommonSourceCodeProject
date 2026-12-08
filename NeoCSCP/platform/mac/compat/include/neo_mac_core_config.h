/*
    NeoCSCP - macOS generated config selector prelude (TEM-0094)

    Includes the M4 persistent-pipeline generated platform x machine config.h
    (NeoCSCP/src/wasm/x1turbo/src/config.h) before protected core headers
    (src/emu.h) reach `#include "config.h"`.

    Because the generated header defines `_CONFIG_H_`, protected core's
    `src/config.h` (`#ifndef _CONFIG_H_`) contributes zero declarations while
    remaining completely unmodified. The Mac build links
    `NeoCSCP/src/wasm/x1turbo/src/config.cpp` instead of `src/config.cpp`.
*/

#ifndef _NEO_CSCP_MAC_CORE_CONFIG_H_
#define _NEO_CSCP_MAC_CORE_CONFIG_H_

#if !defined(_X1TURBO)
#error "neo_mac_core_config.h requires -D_X1TURBO=1 to match NeoCSCP/src/wasm/x1turbo/src/config.h"
#endif

#include "../../../../src/wasm/x1turbo/src/config.h"

#ifndef _CONFIG_H_
#error "Generated config.h failed to define _CONFIG_H_"
#endif

#define NEO_MAC_USING_GENERATED_CONFIG 1
#define NEO_MAC_GENERATED_CONFIG_PATH "NeoCSCP/src/wasm/x1turbo/src/config.h"

#endif
