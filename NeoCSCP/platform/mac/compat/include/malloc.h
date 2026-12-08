/*
    NeoCSCP - macOS compatibility header for <malloc.h>

    The core includes it here:

        src/fifo.cpp:11     #include <malloc.h>

    macOS has no <malloc.h>: the allocator lives in <stdlib.h>. This header
    lives on the include path of the mac build only
    (NeoCSCP/platform/mac/compat/include), so it never shadows a real
    <malloc.h> of another platform.
*/

#ifndef _NEO_CSCP_MAC_MALLOC_H_
#define _NEO_CSCP_MAC_MALLOC_H_

#include <stdlib.h>

#ifndef _alloca
#include <alloca.h>
#define _alloca alloca
#endif

#endif
