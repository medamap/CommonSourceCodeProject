# NeoCSCP Windows port (NeoWindows)

Build entry of the Windows port. For one machine target, it builds the
console executable `neowin_<machine>` with MSVC from the command line:
the portable CSCP core, the platform-independent part of NeoCSCP, and
the Windows-only frontend (the OSD backend, the VM owner, the mailbox,
the native Win32 backends, the entry point).

## Layout

- `CMakeLists.txt` — the build entry. Runs `win_plan.py` at configure
  time and maps the derived plan onto four MSVC OBJECT libraries
  (`neowin_core`, `neowin_common`, `neowin_front`, `neowin_native`),
  linked into `neowin_<machine>`. No source list is written here.
- `win_plan.py` — derives the plan of a machine with the same
  `tools/neocscp/machine_plan.py` derivation the mac build uses
  (`vc++2017/{machine}.vcxproj` + `src/vm/{machine}` + the pass 1
  generated config), and writes the MSVC config prelude.
- `compat/include/neo_win_core_osd.h` — the OSD prelude
  force-included (/FI) into the core translation units. Same role as
  the mac prelude; see the file header for why `_WIN32` stays
  undefined for the core.
- `win_core_bridge.hpp` — the bridge to the core for the neutral
  frontend units (OSD backend, VM owner, entry point). Same role as
  the mac bridge; see the file header for the `/FI` contract.
- `win_core_osd.cpp` — the OSD backend: the method set of the prelude
  with the same file placement and method set as `mac_core_osd.cpp`.
- `win_vm.hpp` / `win_vm.cpp` — the VM owner (`new EMU()`, one frame
  per `run_frame()`, the live device catalog, the mailbox control surface:
  `media.*` via the shared `MailboxOpsDispatcher`, `control.reset`,
  `observe.memory`, `device.dump`, `observe.targets`, `control.key` /
  `control.text_*` via `WinKeyController`, `observe.sound` /
  `observe.input` via `WinSound` / the window input latch).
- `win_key.hpp` / `win_key.cpp` — the key controller: the shared
  `LegacyKeyBridge` aggregation with a per-topic owner table, the Windows
  key profile, the existing-AutoKey-FIFO text surface, and the physical
  window-key domain (released on focus loss).
- `win_sound.hpp` / `win_sound.cpp` — the sound layer: core PCM pulled on
  `OSD::update_sound` into an SPSC ring, rendered by the native WASAPI
  backend, with producer + consumer metrics for `observe.sound`.
- `win_autokey_text.hpp` — the AutoKey text validator (from
  `mac_autokey_text.hpp`).
- `win_vm_device_catalog.hpp` / `win_vm_device_catalog.cpp` — the ported
  per-chip semantic declarators (from `mac_vm_device_catalog.cpp`).
- `win_x1_text_layout.hpp` — the X1 text VRAM layout helper (from
  `mac_x1_text_layout.hpp`).
- `win_mailbox.hpp` / `win_mailbox.cpp` — the minimal file-spool
  mailbox (the mac JSONL wire format; `device.catalog` / `device.dump` /
  `media.*` / `control.reset` / `observe.memory` / `observe.targets` /
  `control.key` / `control.text_*` / `observe.sound` / `observe.input` +
  `control.quit`).
- `win_os_api.hpp` — the only seam to the real Win32 API (opaque
  handles, no core headers, no SDK headers).
- `win_os_audio.cpp` / `win_os_console.cpp` / `win_os_thread.cpp` /
  `win_os_window.cpp` — the native Win32 backends (WASAPI render,
  console, debugger thread, GDI window with key/mouse/focus relay).
- `win_main.cpp` — the console entry point. Same shape as the mac
  `--headless`: shared initialization, `--headless` requires
  `--mailbox-dir` and skips the window for the mailbox tick rotation.
- `build.cmd` — one-command configure + build; keeps every full log in
  `build/build-<machine>-<stamp>.log` plus a `build-<machine>.log`
  copy of the latest.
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

Default machine: `x1turbo`. The full log (configure + compile + link)
goes to `build/build-<machine>-<stamp>.log` in UTF-8 (one log per
build; `build-<machine>.log` is a copy of the latest). The executable
lands at `build/Release/neowin_<machine>.exe`.

```
build\Release\neowin_x1turbo.exe --headless --mailbox-dir <dir>
```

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
without a BOM.

Windows-only frontend translation units (step 2, slice 3 adds the catalog,
slice 4 adds the key controller, slice 5 adds the sound layer and the
WASAPI backend):

- Core-facing units (`win_core_osd.cpp`, `win_vm.cpp`, `win_key.cpp`,
  `win_sound.cpp`, `win_vm_device_catalog.cpp`, `win_main.cpp`):
  the neutral conditions of the core (`/U_WIN32`, the bridge defines)
  plus the mac frontend environment (the NeoCSCP include paths and the
  device-set header, `/FI`ed like the mac `-include`), and the
  generated config prelude. They reach into the core through
  `win_core_bridge.hpp` and never include `windows.h`.
- Native units (`win_mailbox.cpp`, `win_os_audio.cpp`,
  `win_os_console.cpp`, `win_os_thread.cpp`, `win_os_window.cpp`):
  compiled with the compiler `_WIN32`
  (`/std:c++17 /EHsc /W3 /utf-8`). They include no
  core header. `win_os_api.hpp` is the only seam between the two
  worlds, so the neutral core headers and the SDK headers never meet.
