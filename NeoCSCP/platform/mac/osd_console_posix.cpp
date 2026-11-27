// POSIX transports of the Mac console.
//
// See osd_console_posix.hpp for the description of the two transports and
// osd_console.hpp for the console semantics.

#include "osd_console_posix.hpp"

#include <cerrno>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>

namespace neo::mac {
namespace {

// Puts a terminal into raw mode and returns the previous state. The
// console needs the raw mode: the debugger reads every key press as it
// happens and echoes the command line itself (src/debugger.cpp), so the
// terminal must not wait for a newline and must not echo.
//
// ONLCR is kept on: the Windows console turns a line feed into a carriage
// return plus a line feed, and the core writes "\n" only, so the Mac
// terminal must do the same to keep the columns aligned.
bool enter_raw_mode(int fd, std::string* saved) {
  struct termios current;
  if (tcgetattr(fd, &current) != 0) {
    return false;
  }
  saved->assign(reinterpret_cast<const char*>(&current), sizeof(current));
  struct termios raw = current;
  cfmakeraw(&raw);
  raw.c_oflag |= ONLCR;
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (tcsetattr(fd, TCSANOW, &raw) != 0) {
    return false;
  }
  return true;
}

void leave_raw_mode(int fd, const std::string& saved) {
  if (saved.empty()) {
    return;
  }
  const struct termios* previous = reinterpret_cast<const struct termios*>(saved.data());
  tcsetattr(fd, TCSANOW, previous);
}

// Reads what is available on the descriptor, without waiting.
Status read_available(int fd, char* data, std::size_t capacity, std::size_t* read) {
  struct pollfd entry;
  entry.fd = fd;
  entry.events = POLLIN;
  entry.revents = 0;
  const int ready = poll(&entry, 1, 0);
  if (ready < 0) {
    if (errno == EINTR) {
      *read = 0;
      return Status{Status::Ok, ""};
    }
    return Status{Status::Unsupported, std::string("poll failed: ") + std::strerror(errno)};
  }
  if (ready == 0 || (entry.revents & POLLIN) == 0) {
    *read = 0;
    return Status{Status::Ok, ""};
  }
  const ssize_t count = ::read(fd, data, capacity);
  if (count < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      *read = 0;
      return Status{Status::Ok, ""};
    }
    return Status{Status::Unsupported, std::string("read failed: ") + std::strerror(errno)};
  }
  *read = static_cast<std::size_t>(count);
  return Status{Status::Ok, ""};
}

Status write_all(int fd, const char* data, std::size_t length, std::size_t* written) {
  std::size_t total = 0;
  while (total < length) {
    const ssize_t count = ::write(fd, data + total, length - total);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      *written = total;
      return Status{Status::Unsupported, std::string("write failed: ") + std::strerror(errno)};
    }
    total += static_cast<std::size_t>(count);
  }
  *written = total;
  return Status{Status::Ok, ""};
}

std::string title_sequence(const std::string& title) {
  std::string sequence = "\033]0;";
  sequence += title;
  sequence += "\007";
  return sequence;
}

}  // namespace

TerminalConsoleChannel::TerminalConsoleChannel() = default;

TerminalConsoleChannel::~TerminalConsoleChannel() { close(); }

void TerminalConsoleChannel::use_descriptors(int input_fd, int output_fd) {
  input_fd_ = input_fd;
  output_fd_ = output_fd;
  owns_descriptors_ = false;
}

Status TerminalConsoleChannel::open(const ConsoleGeometry& geometry, const std::string& title) {
  (void)geometry;
  if (open_) {
    return Status{Status::Ok, ""};
  }
  const int input_fd = input_fd_ >= 0 ? input_fd_ : STDIN_FILENO;
  const int output_fd = output_fd_ >= 0 ? output_fd_ : STDOUT_FILENO;

  // The input must not block the caller: the channel polls it.
  const int flags = fcntl(input_fd, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(input_fd, F_SETFL, flags | O_NONBLOCK);
  }
  if (!enter_raw_mode(input_fd, &saved_input_)) {
    saved_input_.clear();
  } else {
    raw_mode_ = true;
  }
  input_fd_ = input_fd;
  output_fd_ = output_fd;
  open_ = true;
  closed_ = false;
  if (!title.empty()) {
    const std::string sequence = title_sequence(title);
    std::size_t written = 0;
    write_all(output_fd, sequence.data(), sequence.size(), &written);
  }
  return Status{Status::Ok, ""};
}

void TerminalConsoleChannel::close() {
  if (!open_) {
    return;
  }
  if (raw_mode_) {
    leave_raw_mode(input_fd_, saved_input_);
    raw_mode_ = false;
    saved_input_.clear();
  }
  if (owns_descriptors_) {
    if (input_fd_ >= 0) {
      ::close(input_fd_);
    }
    if (output_fd_ >= 0) {
      ::close(output_fd_);
    }
  }
  input_fd_ = -1;
  output_fd_ = -1;
  open_ = false;
  closed_ = true;
}

Status TerminalConsoleChannel::write(const char* data, std::size_t length, std::size_t* written) {
  if (!open_) {
    *written = 0;
    return Status{Status::Unsupported, "console terminal is not open"};
  }
  return write_all(output_fd_, data, length, written);
}

Status TerminalConsoleChannel::read(char* data, std::size_t capacity, std::size_t* read_bytes) {
  if (!open_) {
    *read_bytes = 0;
    return Status{Status::Unsupported, "console terminal is not open"};
  }
  return read_available(input_fd_, data, capacity, read_bytes);
}

PtyConsoleChannel::PtyConsoleChannel() = default;

PtyConsoleChannel::~PtyConsoleChannel() { close(); }

Status PtyConsoleChannel::open(const ConsoleGeometry& geometry, const std::string& title) {
  (void)geometry;
  if (open_) {
    return Status{Status::Ok, ""};
  }
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0) {
    return Status{Status::Unsupported, std::string("posix_openpt failed: ") + std::strerror(errno)};
  }
  if (grantpt(master) != 0 || unlockpt(master) != 0) {
    ::close(master);
    return Status{Status::Unsupported, std::string("grantpt failed: ") + std::strerror(errno)};
  }
  const char* name = ptsname(master);
  if (name == nullptr) {
    ::close(master);
    return Status{Status::Unsupported, std::string("ptsname failed: ") + std::strerror(errno)};
  }
  slave_path_ = name;
  const int slave = ::open(slave_path_.c_str(), O_RDWR | O_NOCTTY);
  if (slave < 0) {
    ::close(master);
    slave_path_.clear();
    return Status{Status::Unsupported, std::string("open of pty slave failed: ") + std::strerror(errno)};
  }
  const int flags = fcntl(master, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(master, F_SETFL, flags | O_NONBLOCK);
  }
  if (enter_raw_mode(slave, &saved_slave_)) {
    saved_slave_.clear();
  }
  master_fd_ = master;
  slave_fd_ = slave;
  open_ = true;
  closed_ = false;
  if (!title.empty()) {
    // The title goes to the master, so it reaches the window the host
    // attaches to the slave side.
    const std::string sequence = title_sequence(title);
    std::size_t written = 0;
    write_all(master_fd_, sequence.data(), sequence.size(), &written);
  }
  return Status{Status::Ok, ""};
}

void PtyConsoleChannel::close() {
  if (!open_) {
    return;
  }
  if (slave_fd_ >= 0) {
    ::close(slave_fd_);
    slave_fd_ = -1;
  }
  if (master_fd_ >= 0) {
    ::close(master_fd_);
    master_fd_ = -1;
  }
  saved_slave_.clear();
  slave_path_.clear();
  open_ = false;
  closed_ = true;
}

Status PtyConsoleChannel::write(const char* data, std::size_t length, std::size_t* written) {
  if (!open_) {
    *written = 0;
    return Status{Status::Unsupported, "console pty is not open"};
  }
  return write_all(master_fd_, data, length, written);
}

Status PtyConsoleChannel::read(char* data, std::size_t capacity, std::size_t* read_bytes) {
  if (!open_) {
    *read_bytes = 0;
    return Status{Status::Unsupported, "console pty is not open"};
  }
  return read_available(master_fd_, data, capacity, read_bytes);
}

}  // namespace neo::mac
