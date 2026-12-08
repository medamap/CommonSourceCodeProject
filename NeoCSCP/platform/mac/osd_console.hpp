#pragma once

// Mac concretization of the core's osd_console.
//
// The layer realizes the console part of the frozen core's OSD interface
// (src/win32/osd_console.cpp, src/Android/osd_console.cpp) on the Mac.
// The frozen core (src/**, src/vm/**) and every .rc file are not touched:
// the layer never includes a core header, it only mirrors the console
// vocabulary of the core as constants, exactly like the render layer
// mirrors the core's screen semantics.
//
// Position in the M5 design (boss decision, Instructions/m5-control-plane.md):
//
//   * The debugger *execution core* lives on the control plane (inbox/outbox).
//     This layer is one *client window* of that control plane. It carries
//     the bytes of the console and nothing else: it never parses a debugger
//     command, never decides what a command means and never drives the VM.
//     The command semantics stay in the core (src/debugger.cpp), which is the
//     only authority for them, so the Mac port cannot change them.
//   * The layer owns exactly *one* console channel (one window). Opening it
//     twice is a reference count, not a second window: the second open does
//     not create another channel and the second close does not destroy the
//     first one's user. This is the same discipline as the core's
//     `console_count` in src/win32/osd_console.cpp and it is what keeps the
//     Mac port from windowing the console twice.
//   * The layer never blocks the emulation main loop. `read_console_input`
//     drains a queue and, at most, performs one non-blocking read on the
//     channel. The debugger thread of the core (src/debugger.cpp) polls it,
//     so the main loop of the VM is not slowed down by the console.
//
// Transport discipline (the same rule the control plane uses): the transport
// is replaceable (IConsoleChannel) and the *synchronization* discipline lives
// in the interface contract, not in the transport. The contract is:
// `read` never blocks and never waits for a key, `write` never blocks longer
// than the channel allows and reports a short write, and the channel is used
// from exactly one thread at a time.

#include "neo/types.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

// Text attribute bits of the core's console (src/win32/osd.h).
namespace console_attr {
enum : std::uint16_t {
  kBlue = 1,       // OSD_CONSOLE_BLUE
  kGreen = 2,      // OSD_CONSOLE_GREEN
  kRed = 4,        // OSD_CONSOLE_RED
  kIntensity = 8,  // OSD_CONSOLE_INTENSITY
};
}

// Code pages the core can ask for (src/debugger.cpp compares against 932).
enum class ConsoleCodePage : std::uint32_t {
  kOem437 = 437,
  kCp932 = 932,
};

// Geometry of the console window, in character cells.
struct ConsoleGeometry {
  int columns = 120;
  int rows = 30;
};

// Byte transport of the console.
//
// The transport is deliberately dumb: it moves bytes and knows nothing about
// debugger commands. The layer above it owns the OSD semantics.
class IConsoleChannel {
 public:
  virtual ~IConsoleChannel() = default;

  // Opens the window / attaches the terminal. `title` is the window title
  // the core asks for ("Debugger - <device>").
  virtual Status open(const ConsoleGeometry& geometry, const std::string& title) = 0;

  // Releases the window. Must be idempotent.
  virtual void close() = 0;

  virtual bool is_open() const = 0;

  // Writes bytes. A short write is reported as Ok with the number of bytes
  // that were written in `written`; a failure is reported as an error.
  virtual Status write(const char* data, std::size_t length, std::size_t* written) = 0;

  // Reads the bytes that are already available. Never blocks and never waits
  // for a key. `read` is 0 when nothing is available.
  virtual Status read(char* data, std::size_t capacity, std::size_t* read) = 0;

  // True when the user closed the window (or the peer went away).
  virtual bool is_closed() const = 0;
};

// The control plane side of the console.
//
// The console is *one client* of the control plane (the boss decision in
// Instructions/m5-control-plane.md: the debugger execution core belongs to
// the control plane, the console is a client window). The client submits a
// finished command line and gets the text back; the console renders it.
//
// The console layer never interprets a command. The command semantics stay
// where the core puts them (src/debugger.cpp), so the Mac port cannot
// change them.
class IConsoleCommandClient {
 public:
  virtual ~IConsoleCommandClient() = default;

  // Submits one command line, without the line terminator, and returns the
  // text the console has to render. An empty response means "nothing to
  // render".
  virtual Status submit(const std::string& line, std::string* response) = 0;
};

// Assembles the input of the console into a command line.
//
// The rules are a mirror of the input loop of the core's debugger
// (src/debugger.cpp, the block that reads `ir` and fills `command`):
//
//   * 0x08 deletes the last character and echoes "\b \b",
//   * 0x0d and 0x0a end the line,
//   * ESC [ A and ESC [ B walk the command history,
//   * the printable range 0x20 .. 0x7e is appended, and a leading space is
//     ignored.
//
// The mirror exists because the console has to be able to drive a control
// plane that does not run the core's debugger thread. When the core's own
// debugger drives the console, the mirror is not used at all: the core
// assembles the line itself and only reads the characters.
class ConsoleLineAssembler {
 public:
  // Maximum length of a command line. The core uses MAX_COMMAND_LENGTH
  // (src/vm/debugger.h).
  static constexpr std::size_t kMaxCommandLength = 256;

  // Feeds one input character. Returns true when the character was
  // consumed, false when it is not part of a line (for example the tail of
  // an escape sequence).
  bool feed(char c);

  // True when a line was completed and is waiting in `line()`.
  bool complete() const { return complete_; }
  const std::string& line() const { return line_; }

  // True when the last feed applied a command history key. The console
  // uses it to erase the old line and to write the restored one.
  bool history_applied() const { return history_applied_; }

  // Takes the finished line out of the assembler.
  std::string take_line();

  // The command history. The core keeps it in the DEBUGGER device
  // (src/vm/debugger.h); the mirror keeps it here when the console drives
  // the control plane.
  void push_history(const std::string& line);
  const std::vector<std::string>& history() const { return history_; }
  void set_history_pointer(std::size_t index) { history_pointer_ = index; }
  std::size_t history_pointer() const { return history_pointer_; }

 private:
  bool apply_history(int direction);

  std::string line_;
  std::vector<std::string> history_;
  std::size_t history_pointer_ = 0;
  bool complete_ = false;
  bool history_applied_ = false;
  // The pending tail of an escape sequence.
  std::string escape_tail_;
};

// Diagnostics of the console layer.
struct ConsoleMetrics {
  std::uint64_t bytes_written = 0;
  std::uint64_t bytes_read = 0;
  std::uint64_t writes = 0;
  std::uint64_t reads = 0;
  std::uint64_t short_writes = 0;
  std::uint64_t open_count = 0;
  std::uint64_t close_count = 0;
  std::uint64_t attribute_changes = 0;
  std::uint64_t cursor_moves = 0;
  std::uint64_t decoded_backspaces = 0;
  std::uint64_t decoded_escape_sequences = 0;
  std::uint64_t decoded_characters = 0;
  std::uint64_t dropped_bytes = 0;
  std::uint64_t close_requests = 0;
  std::uint64_t commands_submitted = 0;
  std::uint64_t command_errors = 0;
};

// Mac implementation of the core's osd_console.
//
// The method names and the semantics mirror the console section of the
// core's OSD (src/win32/osd.h), so the core's debugger (src/debugger.cpp)
// can drive this layer unchanged. The core passes `_TCHAR` buffers, which
// are byte strings on the Mac (the core declares `_TCHAR` as `char` when it
// is not built with UNICODE support, src/common.h), so the layer works with
// bytes and encodes wide characters to UTF-8 itself.
class MacConsole {
 public:
  explicit MacConsole(std::shared_ptr<IConsoleChannel> channel);
  ~MacConsole();
  MacConsole(const MacConsole&) = delete;
  MacConsole& operator=(const MacConsole&) = delete;

  // ---- OSD parity surface (src/win32/osd.h, "console" section) ----

  // Resets the reference count and the channel state. The core calls it
  // from OSD::initialize.
  void initialize_console();

  // Releases the console. The core calls it from OSD::release.
  void release_console();

  // Opens the console. The first call creates the window, further calls are
  // a reference count and do not open a second window.
  void open_console(int width, int height, const std::string& title);

  // Closes the console. The window is destroyed when the last reference is
  // dropped.
  void close_console();

  // Code page of the console. The core uses 932 to decide whether the half
  // width katakana range is printable in its dumps (src/debugger.cpp).
  std::uint32_t get_console_code_page() const;

  // Switches the code page. The core uses 437 for the printer output
  // (src/vm/bx1/printer.cpp).
  void set_console_code_page(std::uint32_t code_page);

  // Cursor position, in character cells from the top left corner.
  void get_console_cursor_position(int* x, int* y) const;

  // Moves the cursor.
  void set_console_cursor_position(int x, int y);

  // Selects the text attribute. The bits are console_attr::*.
  void set_console_text_attribute(std::uint16_t attribute);

  // Writes a byte string (the core's `_TCHAR` buffer).
  void write_console(const char* buffer, std::size_t length);

  // Writes a byte string (the core's `char` overload).
  void write_console_char(const char* buffer, std::size_t length);

  // Writes a wide character string. The layer encodes it to UTF-8, which is
  // what a Mac terminal expects.
  void write_console_wchar(const std::uint16_t* buffer, std::size_t length);

  // Reads the pending input. Returns the number of characters written into
  // `buffer`, never more than `length`. Never blocks.
  int read_console_input(char* buffer, std::size_t length);

  // True when the given legacy key code is held down. The core uses it for
  // the escape key (src/debugger.cpp).
  bool is_console_key_pressed(int key_code) const;

  // True when the user closed the console window.
  bool is_console_closed() const;

  // Asks the host to close the debugger console. The core calls it at the
  // end of the debugger session.
  void close_debugger_console();

  // ---- host side ----

  // Key state of the console window. The host feeds the events of the
  // console window here; the core's `is_console_key_pressed` is answered
  // from this state.
  void host_key_down(int key_code);
  void host_key_up(int key_code);

  // Focus state of the console window. The core's `is_console_key_pressed`
  // is only true while the console has the focus, which mirrors the Win32
  // behaviour (GetForegroundWindow == the console window).
  void set_focused(bool focused);
  bool focused() const { return focused_; }

  // Called by the host when the user closed the console window.
  void host_closed();

  // ---- control plane client ----

  // Attaches the control plane client. The console submits the finished
  // command lines to it and renders the answer. The console itself never
  // interprets a command.
  void set_command_client(IConsoleCommandClient* client);
  IConsoleCommandClient* command_client() const { return client_; }

  // One step of the console loop: reads the pending input, assembles the
  // command line, submits it to the control plane client and renders the
  // answer. Returns true when a command was submitted.
  //
  // The method never blocks and never waits for a key, so it can be called
  // from the main loop of the emulation without slowing it down.
  bool poll();

  // The number of command lines that were submitted to the control plane.
  std::uint64_t commands_submitted() const { return metrics_.commands_submitted; }

  // The command line that is currently being typed. Only the control plane
  // mode fills it; the core's own debugger assembles the line itself.
  const std::string& command_line() const { return assembler_.line(); }

  // ---- diagnostics ----

  const ConsoleMetrics& metrics() const { return metrics_; }
  std::vector<std::string> diagnostics() const;

 private:
  // Moves the bytes of the channel into the pending input queue. The queue
  // holds the characters in the shape the core expects: printable ASCII,
  // 0x08 for the backspace and the escape sequences of the cursor keys.
  void pump_channel();
  // Decodes the bytes of the channel into the pending input queue.
  void decode(const char* data, std::size_t length);
  void emit_attribute();
  void write_raw(const char* data, std::size_t length);
  void write_escaped(const std::string& sequence);
  void advance_cursor(const char* data, std::size_t length);

  std::shared_ptr<IConsoleChannel> channel_;
  IConsoleCommandClient* client_ = nullptr;
  ConsoleLineAssembler assembler_;
  int console_count_ = 0;
  bool initialized_ = false;
  bool focused_ = false;
  bool closed_ = false;
  bool close_requested_ = false;
  std::uint32_t code_page_ = static_cast<std::uint32_t>(ConsoleCodePage::kOem437);
  std::uint16_t attribute_ = 0;
  std::uint16_t emitted_attribute_ = 0;
  bool attribute_dirty_ = false;
  int cursor_x_ = 0;
  int cursor_y_ = 0;
  std::vector<char> pending_input_;
  std::vector<int> keys_down_;
  ConsoleMetrics metrics_{};
};

}  // namespace neo::mac
