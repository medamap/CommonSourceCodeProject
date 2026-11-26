/*
    NeoCSCP - wasm32 compatibility header for <io.h>

    <io.h> is a Microsoft CRT header. It does not exist on wasm32: neither
    wasi-libc nor the emscripten sysroot provides it.

    The core includes it here:

        src/common.h:112    #if !defined(__ANDROID__)
        src/common.h:113    #include <io.h>

    This header is the wasm side of that include. It lives on the include
    path of the wasm build only (NeoCSCP/platform/wasm/include), so it never
    shadows a real <io.h> of another platform.

    The generated wasm config (NeoCSCP/src/wasm/x1turbo/src/config.cpp) and
    the whole core header closure of it use no symbol of <io.h> - the header
    is included but nothing of it is referenced. The POSIX spellings below
    are the ones the MSVC <io.h> would have provided, so a later use of them
    in the core resolves to the wasm libc instead of failing.
*/

#ifndef _NEO_CSCP_WASM_IO_H_
#define _NEO_CSCP_WASM_IO_H_

#include <unistd.h>
#include <sys/stat.h>

#ifndef _access
#define _access access
#endif

#ifndef _unlink
#define _unlink unlink
#endif

#ifndef _rmdir
#define _rmdir rmdir
#endif

#ifndef _chmod
#define _chmod chmod
#endif

#endif
