# osd_console on the Mac: design

This note is the design part of the ticket `Instructions/m5-osd-console.md`
(osd_console の Mac 具象化). It states the position of the Mac console in
the M5 control plane and how the two conflicts the ticket names (the
influence on the main loop, the avoidance of a second window) are solved.

The frozen core (`src/**`, `src/vm/**`) and every `.rc` file are not touched.
No preprocessor branch was needed, so nothing had to be escalated to the
auditor.

## 1. The position of the console

The boss decision (see `Instructions/m5-control-plane.md`) is:

> The execution core of the debugger belongs to the control plane (the
> inbox/outbox). The console is one of its clients.

The Mac port therefore splits the console into two parts:

| Part | Where | What it does |
| --- | --- | --- |
| The console surface | `NeoCSCP/platform/mac/osd_console.hpp` / `.cpp` | Moves bytes, keeps the attribute and the cursor state, assembles a command line out of the key presses. |
| The command semantics | the control plane, behind `IConsoleCommandClient` | Decides what a command means and answers. |

The console surface never parses a command. The command semantics of the
core stay in the core (`src/debugger.cpp`), which is the only authority for
them, so the Mac port cannot change them.

Two ways to drive the console exist, and they do not overlap:

* **The core drives the console.** The core's own debugger thread
  (`src/debugger.cpp`) calls the OSD surface of the core
  (`open_console`, `read_console_input`, `write_console`,
  `set_console_text_attribute`, ...). The Mac surface implements exactly
  those entry points, so the core can be reused unchanged. The command line
  is then assembled by the core, not by the Mac layer.
* **The control plane drives the console.** The control plane owns the
  execution core, so it needs a client that turns the key presses into
  command lines. `MacConsole::poll()` does that and submits the line to
  the `IConsoleCommandClient` of the control plane.

`ConsoleLineAssembler` is the mirror of the input loop of the core's
debugger (`src/debugger.cpp`): the backspace (0x08) deletes the last
character, 0x0d and 0x0a end the line, ESC [ A and ESC [ B walk the
command history and the printable range 0x20 .. 0x7e is appended with a
leading space ignored. The mirror is used only in the second case; the
first case leaves the assembly to the core.

## 2. Conflict 1: the influence on the main loop

The console must not slow the emulation down.

* The reads never block. `IConsoleChannel::read` has the contract "return
  what is available, never wait for a key", and the POSIX transports
  implement it with `poll(..., 0)`. A read on an empty console returns
  zero characters at once.
* The console is polled, it does not drive the loop. `MacConsole::poll()`
  is a step of the loop, not a loop of its own: it returns after one round
  trip and never sleeps.
* The console does not own a thread. The Win32 build gives the debugger
  its own thread (`debugger_thread` in `src/debugger.cpp`); on the Mac the
  console is a window that the loop polls, so there is no thread whose
  scheduling can interfere with the emulation.
* The writes are bounded. A write reports a short write instead of
  blocking, and the short write is counted (`ConsoleMetrics::short_writes`).
  The control plane may therefore drop the answer of a command instead of
  stalling the emulation.

Measured in the fixture: a thousand empty reads and a hundred polls of the
console finish in well under a second (`datastore/m5/TEM-0077/worker/fixture-results.txt`).

## 3. Conflict 2: the avoidance of a second window

The console is one window, no matter how many parts of the program ask for
it.

* `open_console` is a reference count, exactly like the core
  (`console_count` in `src/win32/osd_console.cpp`). The first call creates
  the window, further calls only count. The last `close_console` destroys
  it. The fixture checks that a second open does not open a second window
  and that the first close does not destroy it.
* The layer owns exactly one channel. A window is a channel, so there is
  one window. `PtyConsoleChannel` keeps the master side of a pseudo
  terminal and hands the slave path to the host, which attaches a window to
  it: the host cannot open a second window without a second channel, and
  the layer refuses to be constructed with two.
* The console does not create a window of its own. `TerminalConsoleChannel`
  attaches to the terminal the emulator runs in and never opens a new
  terminal process, so the console does not fork a shell the way the Win32
  telnet path does (`CreateProcess` of ttermpro / PuTTY / telnet in
  `src/win32/osd_console.cpp`).
* The close of the debugger console is a request, not a fight. The core
  calls `close_debugger_console` at the end of the session; the Mac layer
  records the request and closes its reference, the window itself is closed
  by the host.

## 4. The transport discipline

The transport is replaceable and the synchronization discipline lives in
the interface contract, not in the transport. This is the same rule the
control plane uses (`Instructions/m5-cp-base.md`).

The contract of `IConsoleChannel`:

| Entry point | Contract |
| --- | --- |
| `open` | Creates the window. Idempotent. |
| `close` | Destroys the window. Idempotent. |
| `write` | Never blocks longer than the channel allows. A short write is reported with the number of bytes that were written. |
| `read` | Never blocks and never waits for a key. Zero bytes when nothing is available. |
| `is_closed` | True when the user closed the window. |

The contract of `IConsoleCommandClient`:

| Entry point | Contract |
| --- | --- |
| `submit` | Submits one finished command line, without the terminator, and returns the text to render. The delay may be generous; the client is allowed to answer later. |

## 5. The mapping of the OSD surface

The Mac surface mirrors the console section of the core's OSD
(`src/win32/osd.h`):

| Core | Mac | Note |
| --- | --- | --- |
| `initialize_console` | `initialize_console` | Resets the reference count and the channel state. |
| `release_console` | `release_console` | Closes every reference. |
| `open_console(w, h, title)` | `open_console(w, h, title)` | Reference count, one window. |
| `close_console` | `close_console` | Reference count. |
| `get_console_code_page` | `get_console_code_page` | 437 or 932. The core compares against 932 to decide whether the half width katakana is printable (`src/debugger.cpp`). |
| `set_console_code_page` | `set_console_code_page` | Used by the printer path (`src/vm/bx1/printer.cpp`). |
| `get/set_console_cursor_position` | `get/set_console_cursor_position` | The cursor is tracked and the move is emitted. |
| `set_console_text_attribute` | `set_console_text_attribute` | The bits are `console_attr::*` (blue 1, green 2, red 4, intensity 8). |
| `write_console` | `write_console` | The core's `_TCHAR` buffer is a byte string on the Mac (`src/common.h`). |
| `write_console_char` | `write_console_char` | |
| `write_console_wchar` | `write_console_wchar` | Encoded to UTF-8, which is what the Mac terminal expects. |
| `read_console_input` | `read_console_input` | Never blocks. |
| `is_console_key_pressed` | `is_console_key_pressed` | Only true while the console has the focus, like the Win32 build (GetForegroundWindow). |
| `is_console_closed` | `is_console_closed` | |
| `close_debugger_console` | `close_debugger_console` | A request to the host. |

## 6. The differences to the Win32 build, and why

* **No telnet.** The Win32 build can open a telnet session and drive an
  external terminal program. The Mac port has a local terminal and a local
  window, so the telnet path is not carried over. The interface it needed
  (a byte transport) is kept as `IConsoleChannel`.
* **The DEL of the terminal becomes the Win32 backspace.** A Mac terminal
  sends 0x7f for the backspace key, the core expects 0x08
  (`src/debugger.cpp`). The layer converts it.
* **The arrow keys are passed through.** The terminal sends ESC [ A .. ESC [ D
  and the Win32 build writes exactly these three bytes for the arrow keys,
  so the core's debugger reads the history keys (ESC [ A and ESC [ B)
  unchanged.
* **The attributes are ANSI.** The Win32 build uses the console attributes
  of the Windows console, the telnet path of the same file already maps
  them onto ANSI. The Mac layer does the same mapping.
* **The line feed is a carriage return plus a line feed.** The Windows
  console turns a line feed into both in text mode and the core writes
  "\n" only, so the Mac terminal is configured with `ONLCR`.
