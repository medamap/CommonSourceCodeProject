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
- `neocscp_control.proto` — the gRPC control contract (`package
  neocscp.control.v1`, unary `Execute` only; slice 7).
- `win_grpc_queue.hpp` / `win_grpc_server.hpp` / `win_grpc_server.cpp` —
  the gRPC server: an in-memory queue hands each RPC to the same
  `dispatch_command` the spool uses (frame boundary, emulation
  thread); a stub when built without gRPC (slice 7).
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
WASAPI backend, slice 7 adds the gRPC server TU to the native group):

- Core-facing units (`win_core_osd.cpp`, `win_vm.cpp`, `win_key.cpp`,
  `win_sound.cpp`, `win_vm_device_catalog.cpp`, `win_main.cpp`):
  the neutral conditions of the core (`/U_WIN32`, the bridge defines)
  plus the mac frontend environment (the NeoCSCP include paths and the
  device-set header, `/FI`ed like the mac `-include`), and the
  generated config prelude. They reach into the core through
  `win_core_bridge.hpp` and never include `windows.h`.
- Native units (`win_grpc_server.cpp`, `win_mailbox.cpp`,
  `win_os_audio.cpp`, `win_os_console.cpp`, `win_os_thread.cpp`,
  `win_os_window.cpp`): compiled with the compiler `_WIN32`
  (`/std:c++17 /EHsc /W3 /utf-8`). They include no
  core header. `win_os_api.hpp` is the only seam between the two
  worlds, so the neutral core headers and the SDK headers never meet.
  (`win_grpc_server.cpp` needs the real `_WIN32` for the gRPC
  headers; it compiles as a stub without them.)

## Pilot runbook (TEM-0420 slice 8)

How the pilot was built, driven, and proven, from the slice evidence
(`MewMew/Staging/TEM-0420/slice*-report.md` in the main checkout).
Everything below is measured on the pilot host, not cargo-culted.

### Environment

- Host: Windows box `rtx3060` (i7-12700KF 12C/20T, 31.8 GB RAM).
- Toolchain (measured every slice): Visual Studio 2022 Community,
  MSVC 19.42.34436.0, MSBuild 17.12.12, Windows SDK 10.0.22621.0,
  CMake 3.29.3, Python 3.12.10, x64/Release.
- No vcvars setup is needed (the VS generator finds the toolchain;
  `cmake --build` drives MSBuild; the IDE is never used).
- The checkout path must not contain spaces (`/FI` paths are passed
  unquoted). Keep it short as well (next rule).
- vcpkg (gRPC builds only): the pilot keeps a bootstrapped vcpkg in
  the git-ignored `build/vcpkg-measure/vcpkg/` (`git clone` ~34 s,
  `bootstrap-vcpkg.bat` ~9 s). Toolchain file:
  `build/vcpkg-measure/vcpkg/scripts/buildsystems/vcpkg.cmake`.
  `vcpkg install grpc:x64-windows` pulls grpc 1.86.0 + protobuf
  7.37.0 + 9 more packages, all source-built (~56-59 min wall).
- MANDATORY short-path rule for vcpkg/grpc: run vcpkg from a short
  path (the pilot used `subst V: "<vcpkg-dir>"` and ran `V:\vcpkg.exe`,
  per `build/grpc-deps-run.cmd`). Why: Windows MAX_PATH (260). With
  vcpkg 101 chars deep under the checkout, a generated gRPC include
  resolves to 269 chars and `cl.exe` fails it deterministically with
  C1083 (reproduced 3/3 at -j21 and -j8, so not a parallelism race);
  via `V:\` the same path is 171 chars and the build completes.
  After a subst build, grep `installed/` for `V:/` leakage before
  using it (the pilot's check found 0; slice 7b).

### Deriving the TU set (`win_plan.py`) and building

- Single source of truth, shared with the mac build:
  `tools/neocscp/machine_plan.py` over `vc++2017/{machine}.vcxproj`
  + `src/vm/{machine}` + the pass-1 generated config. No machine name
  and no source list is written into the Windows files.
- For x1turbo the 55 `ClCompile` entries derive to 47 core TUs
  (`src/{common,debugger,emu,fifo,fileio}.cpp` + 42 under `src/vm/`;
  `src/config.cpp` is replaced by the generated config TU and the 7
  `src/win32/*` entries are excluded) + 1 generated config TU + 19
  shared NeoCSCP TUs (`MAC_NEO_SOURCES` minus `NeoCSCP/platform/`,
  zero exclusions) = 67 TUs, each existence-checked at derive time.
- Default build (no gRPC): `build.cmd [machine]` (default `x1turbo`).
  Configure prints `neowin: grpc=OFF`. The exe lands at
  `build/Release/neowin_<machine>.exe`; the full log (configure +
  compile + link) goes to `build/build-<machine>-<stamp>.log` plus a
  `build-<machine>.log` copy of the latest.
- gRPC build: use a SEPARATE build dir (never reuse `build/`):
  `cmake -S . -B build/grpc -G "Visual Studio 17 2022" -A x64
  -DNEOWIN_MACHINE=x1turbo
  -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`,
  then `cmake --build build/grpc --config Release --parallel`.
  Configure prints `neowin: grpc=ON`. The exe lands at
  `build/grpc/Release/neowin_x1turbo.exe` with 7 vcpkg DLLs staged
  next to it. `NEOWIN_GRPC` is auto-detected (Protobuf + gRPC +
  `gRPC::grpc_cpp_plugin` must all resolve), not a `-D` flag.

### Why `_WIN32` stays undefined (the OSD prelude design)

- `src/emu.h`'s `_WIN32` branch includes `src/win32/osd.h`, which
  needs the DirectX 9 SDK (`d3d9.h`). A stock VS2022 ships no
  `d3d9.h` (measured absent in SDK 10.0.22621.0 `um/`; `dsound.h`
  is present), so the native branch cannot compile as-is.
- The core and the core-facing frontend therefore compile with
  `/U_WIN32` plus the force-included OSD prelude
  (`compat/include/neo_win_core_osd.h` via `/FI`), the generated
  config prelude, and — for the frontend — the device-set header.
  The feared POSIX-branch fallthrough was disproven by survey: every
  `unistd.h`/`sys/*` include sits under `_USE_QT`/`__ANDROID__`
  guards and every `windows.h`/`MessageBox` use is guarded, so none
  opens under the pilot conditions.
- Corollary: neutral TUs never include `windows.h` (the `/FI`
  contract is `#error`-enforced by `win_core_bridge.hpp`) and native
  TUs never include a core header; real Win32 backing (console,
  thread, window, WASAPI) hides behind `win_os_api.hpp`.

### Mailbox wire format and command surface

- Wire-identical to the mac mailbox: one JSON object per line with
  `request_id`/`command`/`sequence`/`frame_index`/`virtual_time_us`/
  `generation`/`is_reply`/`status`/`status_detail`/`payload`, spooled
  `inbox/commands.jsonl` -> `outbox/replies.jsonl` (append-only,
  offset-resumed), so the same client tools talk to both ports.
- Envelope `status` is lowercase snake_case —
  `ok`/`invalid_argument`/`unsupported`/`stale_generation`/
  `unavailable` (slice 6; reads also accept the legacy `Ok` etc.).
  The envelope carries the transport verdict; the payload carries
  its own `status`/`error`, the mac separation.
- Commands (dotted canonical; pure-`underscore` aliases are accepted
  and dotted input is passed through untouched):

  | canonical (+ aliases) | handler |
  |---|---|
  | `device.catalog` (+ `catalog.devices`, `catalog.list`) | ported per-chip semantic catalog (7 devices / 12 regions / 50 registers for x1turbo) |
  | `device.dump` (+ `catalog.dump`, `catalog.decode`) | shared declaration-driven decoder |
  | `media.*` (`media.insert` + `media.mount`/`media.open`/eject/status/list via the shared dispatcher) | floppy only; non-floppy honestly `Unsupported` |
  | `control.reset` (+ `vm.reset`) | `EMU::reset` (hard default) / `special_reset` |
  | `observe.memory` (+ `memory.read`) | semantic reads + Display-serialized-state raw fallback |
  | `observe.targets` (+ `observe.list`) | raw `.state` inventory + semantic summary |
  | `observe.sound` (+ `sound.stats`) | producer + WASAPI-consumer metrics |
  | `observe.input` (+ `input.state`) | mouse latch/odometer + held keys |
  | `control.key` (+ `key.send`, `control.key_send`) | shared-bridge key delivery |
  | `control.text_send` / `control.text_stop` / `control.text_status` | existing-AutoKey-FIFO text surface |
  | `control.quit` | Windows-added (no mac counterpart); sets `quit_requested` |

- Proven against the TEM-0419 A4 suite (slice 6, all PASS): F1 alias
  + autokey (both FAIL on mac), F2 known-disk MARK read, F3 sound
  layer. Unknown commands reply `invalid_argument` with
  `status_detail: "unknown command: <name>"`.

### gRPC surface

- Contract: `neocscp_control.proto`, `package neocscp.control.v1`,
  unary `Execute` only: `ExecuteRequest{command, payload_json}` ->
  `ExecuteResponse{status, payload_json}`.
- Same command surface as the spool: the server thread only queues
  each RPC; `poll_grpc` drains the queue at the frame boundary on
  the emulation thread through the shared `dispatch_command` (no
  handler is duplicated). Counters are split (`commands` = spool,
  `grpc_commands` = gRPC).
- Flags: `--grpc-port <n> [--grpc-bind <addr>] [--grpc-token <t>]`.
  Without a port the plane is fully off (no socket, no extra
  thread, no log-line changes). With a port the server prints
  `win_main: grpc listening on <addr>:<n> (auth=none|token)` and the
  exit line gains `grpc_commands=<n>`.
- Auth rules (L0/L1; L2 is out of scope):
  - Default bind is `127.0.0.1`. Wildcard binds (`0.0.0.0`, `::`)
    are refused at startup (rc=2).
  - L0: loopback binds (`127.0.0.1`, `::1`, `localhost`) may run
    without a token.
  - L1: a non-loopback bind without `--grpc-token` is refused at
    startup (rc=2); with a token, every RPC must present
    `authorization: Bearer <t>`, checked before queueing —
    missing/wrong tokens are rejected `UNAUTHENTICATED`.
- A binary built without gRPC refuses `--grpc-port` with
  `win_main: gRPC support not built` (rc=1). Proven end-to-end by
  the auditor (slice 7c): 11 RPCs all True including the Hu-BASIC
  banner observation and both token rejections, exit
  `grpc_commands=9`.

### Running headless and windowed

- Headless:
  `neowin_x1turbo.exe --headless --mailbox-dir <dir> --home <dir>
  [--speed 1x|no-wait]`. `--headless` requires `--mailbox-dir` and
  opens no window; initialization is shared with the windowed path,
  then the mailbox tick rotation runs until `control.quit`. Default
  speed is `no-wait` (full-speed free-run); `1x` is realtime (1 ms
  ticks). Exit codes are mac-shaped: 0 ok, 1 runtime failure,
  2 bad arguments.
- `--home` is the machine ROM dir. The pilot assembled git-ignored
  work areas under `build/`: `build/slice3home/` (IPLROM.X1T +
  fonts + CGROM + EMM.BIN) and
  `build/slice3media/CZ8FB01.d88` (348,848 bytes).
- Use a FRESH mailbox dir per run: the spool replays from offset 0,
  so reusing a dir whose inbox still holds a `control.quit` line
  exits immediately.
- Windowed: run without `--headless` (needs a GUI session; prints
  `win_main: window 640x400`). Over SSH, Win32-OpenSSH kills the
  whole child process tree when the session ends, so a
  `Start-Process` "background" run dies with the session — this is
  SSH teardown, not an exe defect (measured slice 2). Run headless
  in the foreground over SSH; run windowed via `schtasks /IT` on
  the interactive console session, then delete the task. The pilot
  left zero stray tasks and zero stray processes after every run.
- Not implemented (refused honestly with an error instead of
  silently misbehaving): `alert/` gating, `--drive-mode`, and
  `--dialog-threshold`.

### Known warnings and the `/WX` decision

- Default build: 9 warnings, all pre-existing core patterns, stable
  across every slice since slice 1: `src/common.cpp` C4267 x1
  (`size_t` -> `DWORD`) and `src/vm/disk.cpp` C5208 x8
  (anonymous-class typedefs). Pilot-owned code: 0 warnings, every
  slice. A from-clean build additionally shows
  `NeoCSCP/gui/board_view.cpp(691)` C4996 (`fopen`) x1.
- The gRPC build additionally shows C4996 from the gRPC headers
  (`grpc::experimental::IdentityKeyCertPair` deprecation, via
  `xmemory`) in each TU that includes them (the generated proto TU
  and `win_grpc_server.cpp`).
- `/WX` decision (made in slice 8, step 5): the pilot keeps `/W3`
  with warnings visible; `/WX` adoption is deferred to the
  generalization ticket (B2, the M21 follow-up past the B1 pilot).
  Rationale: (1) all 9 are pre-existing core declaration patterns
  whose fix needs core edits outside the pilot's rules (slice 1);
  (2) the pilot is a survey — failing the build on warnings would
  trade the honest MSVC-friction signal for red builds; (3) `/WX`
  needs per-machine warning baselines, which exist only once B2
  generalizes past x1turbo. The 9 are the standing baseline: any new
  warning is a regression.

### Remainders index

Pointers into the staging reports (`MewMew/Staging/TEM-0420/`).
Status is what the cited report's own VERDICT says.

| id | subject | status |
|---|---|---|
| R5-1 | window 40-column text glyph order (§4.3; pre-existing, A/B-confirmed) | open — `slice5-report.md` §7 |
| R5-2 | mouse read-drain follow (`MouseRtsWatcherDevice` equivalent) | open — `slice5-report.md` §7 |
| R5-3 | windowed pacing redesign (vsync/audio-clocked) | open — `slice5-report.md` §7 |
| R5-4 | volume/mute UI | open — `slice5-report.md` §7 |
| R5-5 | `observe.sound` `device_rate` follow on device switch | open — `slice5-report.md` §7 |
| R6-1 | F3 step 4 (silence-after-stop) unmeasured | open — `slice6-report.md` §6, `slice6-conformance.md` §3 |
| R7-2 | `installed/` `V:/` leakage check | closed in slice 7b (0 leaks); re-check stands for future dep rebuilds |
| R7-3 | short-path vcpkg operation | standing practice — see Environment above |
| R7-4 | Windows checkout normalization | closed in slice 7b (both checkouts clean at `4d602e76`) |
| R6-2/R7-1/R7-5/R7b-1 | gRPC integration + end-to-end proof | closed by slices 7–7c (auditor proof `slice7c-auditor-proof.md`) |

## Adding a machine (TEM-0421 generalization)

How a second machine (pc8801) was added past the x1turbo pilot, and
the procedure for machine #3. Measured values are from
`MewMew/Staging/TEM-0421/slice*-report.md` in the main checkout.

### Entry point

```
NeoCSCP\platform\windows> build.cmd [machine] [scope]
```

Defaults: machine `x1turbo`, scope `all`. `scope=core` builds only
`neowin_core` + `neowin_common` (no link) for the compile survey;
`all` builds every target including `neowin_<machine>.exe`.
The log goes to `build/build-<machine>-<stamp>.log` plus a
`build-<machine>.log` copy of the latest; the first line carries
`machine=` and `scope=`.

### How the machine flows through the build

1. `vc++2017/{machine}.vcxproj` + `src/vm/{machine}` + the pass-1
   generated config (`NeoCSCP/src/wasm/{machine}/src/`) are derived by
   `tools/neocscp/machine_plan.py` through `win_plan.py` (run at CMake
   configure time with `--machine`). No machine name and no source list
   is written into the Windows files; `win_plan.py` needed no changes
   for machine #2.
2. The derivation emits the core TU set (vcxproj `ClCompile` entries
   minus `src/config.cpp`, replaced by the generated config TU, minus
   the `src/win32/*` entries), the machine `-D`/`-U` flags in MSVC
   `/D`/`/U` form, and the generated config prelude path.
3. The machine `-D` (pc8801: `/D_PC8801=1`) selects the `CONFIG_NAME`
   branch of the vm header (`src/vm/pc8801/pc8801.h:24-26` ->
   `"pc8801"`; x1turbo: `src/vm/x1/x1.h:19-21` -> `"x1turbo"`).
   The generated config prelude (`neo_win_core_config_{machine}.h`)
   is force-included (`/FI`) into every neutral TU, so `CONFIG_NAME`
   reaches the whole neutral world with no new define, header, or
   CMake plumbing.
4. `MachineKey{"windows", CONFIG_NAME, "default"}` is used in both
   places from that single origin: the live collect path
   (`win_vm.cpp:889` passes it to `collect_from_vm`, mirroring the mac
   `mac_vm_x1.cpp`) and the catalog default
   (`win_vm_device_catalog.hpp`, `#ifdef CONFIG_NAME`; the `#else`
   `x1turbo` fallback only keeps the header parseable outside the
   plan flow and never survives `collect_from_vm`).

### Measured two-machine table

| machine | core-side TUs | front | native | total | build | warnings | catalog key + digest | exe |
|---|---|---|---|---|---|---|---|---|
| x1turbo | 47+1+19=67 | 6 | 6 | 79 | rc=0 | 10 | `windows/x1turbo/default`, `1a78e6d280fade72` (7 devices) | `neowin_x1turbo.exe` (1,229,312 bytes) |
| pc8801 | 37+1+19=57 | 6 | 6 | 69 | rc=0 | 22 | `windows/pc8801/default`, `010e9c96606f88e2` (6 devices) | `neowin_pc8801.exe` (1,208,320 bytes) |

Core-side = core TUs + generated config TU + shared NeoCSCP TUs.
The pc8801 object count (38+19+6+6=69) was counted after a clean
full build; the x1turbo total follows from the same fixed 6+6
frontend lists. Warning counts are from clean builds only (note b).

### Machine-addition procedure

In order, for machine #3:

1. Pick the machine. Criteria used for pc8801: `vc++2017/{machine}.vcxproj`
   exists with its pass-1 generated config; the device composition is
   materially different from the covered machines (different maker,
   board, and peripheral set — near-variants of a covered machine are
   excluded); mid-size fits the slice budget. ROM/media availability
   is not needed for the compile survey. Check `CONFIG_NAME` against
   the machine name first (note c).
2. `build.cmd <machine> core` — the core+common compile survey (no link).
3. Fix errors by cause class. Core (`src/`) changes are
   preprocessor-guard narrowings only; if more seems needed, bring the
   evidence to the auditor first.
4. `build.cmd <machine>` (full) — front+native under the machine's
   conditions, then the link.
5. Headless catalog smoke with a FRESH mailbox dir (run-A shape:
   `device.catalog` + pre-loaded `control.quit`): confirm the machine
   key and digest. Boot-banner readback only when a valid ROM is on hand.
6. x1turbo regression: clean build, warnings exactly the known 10,
   catalog key and digest unchanged.

### Operational notes (slices 1-2)

a. Over Win32-OpenSSH, avoid `if`/`else` chains inside one cmd line
   chain — the tail after an `if`/`else` can silently vanish. Split
   execution calls and diagnostic calls.
b. Warning counts are only valid from CLEAN builds: incremental reuse
   of the machine-independent `neowin_common` hides the
   `board_view.cpp` C4996 (x1turbo reads 9 incrementally vs 10 clean).
c. `CONFIG_NAME` can differ from the machine key: `src/vm/bx1/bx1.h`
   carries an `ax1` `CONFIG_NAME` branch (under `_AX1`), so a machine
   whose `-D` selects such a branch would catalog under that name.
   The catalog follows `CONFIG_NAME` by design — the default and the
   collected value share that origin — so check this when choosing
   machine #3.
d. Some device `.state` regions are huge (`uPD765A FDC (Sub)` ~19 MB,
   FDD-buffer-sized) — pass explicit lengths on raw reads.
e. vcpkg/gRPC work on the Windows box requires the `subst V:` short
   path (see Environment above).
f. A valid 32 KiB N88-BASIC ROM is the one missing item for a pc8801
   boot retest; the boot driver and criteria remain in `build/`
   (`slice2_boot.py` in the staging dir).

## Per-machine warning baselines (`/WX` decision, B2 update)

B1 deferred `/WX` to the generalization ticket; the two-machine
measurement is now in, and the decision is updated as follows: the
pilot keeps `/W3` with warnings visible, and `/WX` adoption stays
deferred. The B1 rationale stands (every warning is a pre-existing
core declaration pattern whose fix needs core edits; the survey needs
the honest MSVC-friction signal), and the per-machine baselines that
B1 asked for now exist:

- x1turbo baseline, 10: C4267 x1 (`src/common.cpp:1273`,
  `size_t` -> `DWORD`), C5208 x8 (`src/vm/disk.cpp`, anonymous-class
  typedefs), C4996 x1 (`NeoCSCP/gui/board_view.cpp:691`, `fopen`).
- pc8801 baseline, 22: the same 10 + C5208 x4
  (`src/vm/pc8801/pc88.h:68/111`, x2 TUs) + C4838 x8
  (`src/vm/pc8801/pc88.cpp:278`, `int` -> `const uint8_t` narrowing).

Pilot-owned code (`NeoCSCP/platform/windows/`) carries 0 warnings on
both machines. Any NEW warning is a regression. Warning counts are
taken from clean builds only (note b above).

## Distribution layout (decided 2026-12-17)

Owner decision, recorded here as the decided release form.
Documentation only — this ticket implements no packaging step.

The release ships ONE zip. Unzipped, it contains one folder per
machine; each machine folder contains `<machine>.exe` (renamed from
the build name `neowin_<machine>.exe` at packaging time), a
`Resources\` folder whose relative layout mirrors the Mac bundle's
`Contents/Resources`, and the runtime DLLs beside the exe. Example:
`x1turbo\x1turbo.exe`, `x1turbo\Resources\`, `x1turbo\*.dll`;
`pc8801ma\pc8801ma.exe`, `pc8801ma\Resources\`, `pc8801ma\*.dll`.
