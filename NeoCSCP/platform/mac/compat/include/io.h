/*
    NeoCSCP - macOS compatibility header for <io.h>

    <io.h> is a Microsoft CRT header. The core includes it unconditionally
    except on Android:

        src/common.h:112    #if !defined(__ANDROID__)
        src/common.h:113    #include <io.h>

    macOS has no <io.h> either. This header is the macOS side of that
    include. It lives on the include path of the mac build only
    (NeoCSCP/platform/mac/compat/include), so it never shadows a real <io.h>
    of another platform.

    No symbol of <io.h> is referenced by the core: the header is included but
    nothing of it is used. The POSIX spellings below are the ones the MSVC
    <io.h> would have provided, so a later use of them in the core resolves
    to the macOS libc instead of failing.
*/

#ifndef _NEO_CSCP_MAC_IO_H_
#define _NEO_CSCP_MAC_IO_H_

#include <limits.h>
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

#ifndef _filelength
#define _filelength filelength
#endif

#endif
