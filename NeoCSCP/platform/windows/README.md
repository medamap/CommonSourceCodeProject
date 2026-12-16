# NeoCSCP Windows port (NeoWindows)

Build entry of the Windows port. Slice 1 (TEM-0420) compiles, for one
machine target, the portable CSCP core plus the platform-independent
part of NeoCSCP with MSVC from the command line. There is no link
step yet: the OSD implementation and the entry point arrive in step 2.

## Layout

- `CMakeLists.txt` — the build entry. Runs `win_plan.py` at configure
  time and maps the derived plan onto two MSVC OBJECT libraries
  (`neowin_core`, `neowin_common`). No source list is written here.
- `win_plan.py` — derives the plan of a machine with the same
  `tools/neocscp/machine_plan.py` derivation the mac build uses
  (`vc++2017/{machine}.vcxproj` + `src/vm/{machine}` + the pass 1
  generated config), and writes the MSVC config prelude.
- `compat/include/neo_win_core_osd.h` — the OSD prelude
  force-included (/FI) into the core translation units. Same role as
  the mac prelude; see the file header for why `_WIN32` stays
  undefined for the core.
- `build.cmd` — one-command configure + build; keeps the full log in
  `build/build-<machine>.log`.
- `build/` — CMake binary dir and logs (git-ignored).

## Requirements

Visual Studio 2022 (MSVC, x64), CMake >= 3.24, Python 3.
No vcvars setup is needed: the Visual Studio generator locates the
toolchain itself, and `cmake --build` drives MSBuild. The checkout
path must not contain spaces (/FI paths are passed unquoted).

## Usage

```
NeoCSCP\platform\windows> build.cmd [machine]
```

Default machine: `x1turbo`. The full log (configure + compile) goes to
`build/build-<machine>.log` in UTF-8.

## Flag correspondence with the mac build

Mac reference: `tools/neocscp/mac_app_bundle.py::compile_machine_bare`.

Core translation units (mac `core_flags` -> MSVC):

| mac (clang++)          | Windows (MSVC)              | note |
|---|---|---|
| `-std=c++17`            | `/std:c++17`                 | same language level |
| `-Wno-register`        | (none)                      | MSVC accepts `register` silently |
| `-fno-operator-names`  | (none)                      | MSVC has no alternative-token keywords |
| `-D...` (plan)         | `/D...` (same plan)         | `_X1TURBO`, `_MB8877_COMPAT`, `NEO_WIN_GENERATED_CONFIG` |
| `-D_ftprintf=fprintf`  | `/D_ftprintf=fprintf`        | same override as mac (the header maps to `printf`, wrong for `FILE*`) |
| `-U...` (plan)         | `/U...` (same plan)         | `_WIN32` stays undefined, like mac |
| `-I<gen-config-dir>`   | `/I<gen-config-dir>`        | same generated config |
| `-Isrc`                | `/Isrc`                     | — |
| `-I<mac-compat>`       | `/I<win-compat>`            | this directory's `compat/include` |
| `-include <osd-prelude>` | `/FI<osd-prelude>`        | `neo_win_core_osd.h` |
| `-include <cfg-prelude>` | `/FI<cfg-prelude>`        | MSVC flavor, generated into `build/` |
| (clang default)        | `/EHsc`                     | exceptions on, like clang |
| `-Wall -Wextra -Werror`| `/W3`, no `/WX`             | survey: warnings must not fail the build |
| (none)                 | (no `/utf-8`)               | the core carries CP932 files |

Dropped from the mac set: the clang-only warning flags. The prelude carries the same warning
disables (4244/4309/4819/4996) the native `src/common.h` MSVC block
uses, so the log shows errors, not deprecation noise.

Shared NeoCSCP translation units (render + gui + shared src/):

Compiled with `/std:c++17 /EHsc /W3 /utf-8` and
`-I NeoCSCP/include -I NeoCSCP -I NeoCSCP/render`. They include no
core headers (verified), so no machine defines and no config prelude
are applied. `/utf-8` because the shared headers carry UTF-8 text
without a BOM. Step 2 adds the Windows-only frontend (window, input,
sound, main) with the bridge defines and the device-set header, the
way the mac frontend carries them.
