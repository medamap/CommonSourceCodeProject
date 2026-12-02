#pragma once

// POSIX transports of the Mac console (NeoCSCP/platform/mac/osd_console.hpp).
//
// The console of the Mac port is a window. The layer above it
// (MacConsole) only knows bytes, so the window itself is a transport. Two
// transports are provided:
//
//   * TerminalConsoleChannel: the console is the terminal the emulator runs
//     in. The channel switches the terminal into raw mode, so a key press
//     reaches the debugger immediately instead of waiting for the line
//     discipline, and it restores the previous terminal state on close.
//
//   * PtyConsoleChannel: the console is a separate window. The channel
//     creates a pseudo terminal, keeps the master side and hands the slave
//     path to the host, which can attach a terminal window to it (this is
//     how the "one window" rule of the console is kept: the host attaches a
//     window to the slave, the layer only owns the master).
//
// Both transports obey the interface contract of the console: the read never
// blocks and never waits for a key.

#include "osd_console.hpp"

#include <string>

namespace neo::mac {

// Console window that is the terminal of the emulator process.
class TerminalConsoleChannel final : public IConsoleChannel {
 public:
  TerminalConsoleChannel();
  ~TerminalConsoleChannel() override;
  TerminalConsoleChannel(const TerminalConsoleChannel&) = delete;
  TerminalConsoleChannel& operator=(const TerminalConsoleChannel&) = delete;

  // Uses the given file descriptors instead of stdin and stdout. Negative
  // values mean "use the standard descriptor".
  void use_descriptors(int input_fd, int output_fd);

  Status open(const ConsoleGeometry& geometry, const std::string& title) override;
  void close() override;
  bool is_open() const override { return open_; }
  Status write(const char* data, std::size_t length, std::size_t* written) override;
  Status read(char* data, std::size_t capacity, std::size_t* read) override;
  bool is_closed() const override { return closed_; }

 private:
  int input_fd_ = -1;
  int output_fd_ = -1;
  bool owns_descriptors_ = false;
  bool open_ = false;
  bool closed_ = false;
  bool raw_mode_ = false;
  std::string saved_input_;
  std::string saved_output_;
};

// Console window that is a pseudo terminal the host attaches a window to.
class PtyConsoleChannel final : public IConsoleChannel {
 public:
  PtyConsoleChannel();
  ~PtyConsoleChannel() override;
  PtyConsoleChannel(const PtyConsoleChannel&) = delete;
  PtyConsoleChannel& operator=(const PtyConsoleChannel&) = delete;

  Status open(const ConsoleGeometry& geometry, const std::string& title) override;
  void close() override;
  bool is_open() const override { return open_; }
  Status write(const char* data, std::size_t length, std::size_t* written) override;
  Status read(char* data, std::size_t capacity, std::size_t* read) override;
  bool is_closed() const override { return closed_; }

  // Path of the slave side, for a host that attaches a window to it. Empty
  // while the channel is closed.
  const std::string& slave_path() const { return slave_path_; }

 private:
  int master_fd_ = -1;
  int slave_fd_ = -1;
  bool open_ = false;
  bool closed_ = false;
  std::string slave_path_;
  std::string saved_slave_;
};

}  // namespace neo::mac
