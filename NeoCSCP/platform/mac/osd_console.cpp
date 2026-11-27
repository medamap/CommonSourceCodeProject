// Mac concretization of the core's osd_console.
//
// See osd_console.hpp for the design notes and for the position of the
// console in the M5 control plane (the console is a client window, the
// debugger execution core belongs to the control plane).

#include "osd_console.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace neo::mac {
namespace {

// The legacy key codes the core uses for the cursor keys
// (src/win32/osd.h: VK_LEFT 0x25, VK_UP 0x26, VK_RIGHT 0x27, VK_DOWN 0x28)
// are not needed here: the console passes the escape sequences of the
// terminal through unchanged, and the Win32 build writes exactly the same
// three bytes (ESC [ D, ESC [ A, ESC [ C, ESC [ B) for the arrow keys. The
// core's debugger reads ESC [ A and ESC [ B for the command history
// (src/debugger.cpp).

// Encodes a code point as UTF-8. Surrogates are replaced, which cannot
// happen with the byte strings the core writes.
void append_utf8(std::string* out, std::uint32_t code_point) {
  if (code_point >= 0xD800 && code_point <= 0xDFFF) {
    code_point = 0xFFFD;
  }
  if (code_point < 0x80) {
    out->push_back(static_cast<char>(code_point));
  } else if (code_point < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else if (code_point < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  }
}

// Decodes one UTF-16 code unit. Returns the code point and advances the
// index. A high surrogate is combined with the following low surrogate.
std::uint32_t decode_utf16(const std::uint16_t* buffer, std::size_t length, std::size_t* index) {
  std::uint32_t unit = buffer[*index];
  ++(*index);
  if (unit >= 0xD800 && unit <= 0xDBFF && *index < length) {
    std::uint32_t low = buffer[*index];
    if (low >= 0xDC00 && low <= 0xDFFF) {
      ++(*index);
      return 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
    }
  }
  return unit;
}

// The ANSI foreground colour of an attribute. The core's bits are
// OSD_CONSOLE_BLUE 1, OSD_CONSOLE_GREEN 2, OSD_CONSOLE_RED 4.
int ansi_color(std::uint16_t attribute) {
  int color = 0;
  if (attribute & console_attr::kRed) {
    color |= 1;
  }
  if (attribute & console_attr::kGreen) {
    color |= 2;
  }
  if (attribute & console_attr::kBlue) {
    color |= 4;
  }
  return color;
}

}  // namespace

// ---------------------------------------------------------------------------
// ConsoleLineAssembler
// ---------------------------------------------------------------------------

bool ConsoleLineAssembler::feed(char c) {
  if (complete_) {
    return false;
  }
  history_applied_ = false;
  if (!escape_tail_.empty()) {
    escape_tail_.push_back(c);
    // ESC [ A and ESC [ B are the history keys of the core's debugger
    // (src/debugger.cpp). The core skips the three characters of the
    // sequence, so the mirror does the same.
    if (escape_tail_ == "\033[A") {
      escape_tail_.clear();
      return apply_history(+1);
    }
    if (escape_tail_ == "\033[B") {
      escape_tail_.clear();
      return apply_history(-1);
    }
    if (escape_tail_.size() >= 3) {
      escape_tail_.clear();
      return true;
    }
    return true;
  }
  if (c == 0x1b) {
    escape_tail_.clear();
    escape_tail_.push_back(c);
    return true;
  }
  if (c == 0x08) {
    // The backspace deletes the last character. The core echoes the
    // "\b \b" triple itself (src/debugger.cpp), the mirror only tracks the
    // line, the console layer echoes.
    if (!line_.empty()) {
      line_.pop_back();
    }
    return true;
  }
  if (c == 0x0d || c == 0x0a) {
    if (!line_.empty()) {
      complete_ = true;
    }
    return true;
  }
  if (c >= 0x20 && c <= 0x7e) {
    // The core ignores a space in the first position (src/debugger.cpp).
    if (c == 0x20 && line_.empty()) {
      return true;
    }
    if (line_.size() < kMaxCommandLength) {
      line_.push_back(c);
    }
    return true;
  }
  return false;
}

std::string ConsoleLineAssembler::take_line() {
  std::string line = line_;
  line_.clear();
  complete_ = false;
  escape_tail_.clear();
  return line;
}

void ConsoleLineAssembler::push_history(const std::string& line) {
  if (line.empty()) {
    return;
  }
  if (!history_.empty() && history_.back() == line) {
    return;
  }
  history_.push_back(line);
  if (history_.size() > 64) {
    history_.erase(history_.begin());
  }
  history_pointer_ = 0;
}

bool ConsoleLineAssembler::apply_history(int direction) {
  history_applied_ = true;
  if (history_.empty()) {
    return true;
  }
  if (direction > 0) {
    if (history_pointer_ + 1 < history_.size()) {
      ++history_pointer_;
    }
  } else {
    if (history_pointer_ > 0) {
      --history_pointer_;
    }
  }
  const std::size_t index = history_.size() - 1 - history_pointer_;
  if (index < history_.size()) {
    line_ = history_[index];
  }
  return true;
}

MacConsole::MacConsole(std::shared_ptr<IConsoleChannel> channel)
    : channel_(std::move(channel)) {}

MacConsole::~MacConsole() { release_console(); }

void MacConsole::initialize_console() {
  console_count_ = 0;
  initialized_ = true;
  closed_ = false;
  close_requested_ = false;
  focused_ = false;
  attribute_ = 0;
  emitted_attribute_ = 0;
  attribute_dirty_ = false;
  cursor_x_ = 0;
  cursor_y_ = 0;
  code_page_ = static_cast<std::uint32_t>(ConsoleCodePage::kOem437);
  pending_input_.clear();
  keys_down_.clear();
  metrics_ = ConsoleMetrics{};
}

void MacConsole::release_console() {
  while (console_count_ > 0) {
    close_console();
  }
  initialized_ = false;
}

void MacConsole::open_console(int width, int height, const std::string& title) {
  if (!initialized_) {
    initialize_console();
  }
  if (console_count_++ == 0) {
    // The first reference creates the window. A further reference is only a
    // count: the Mac port must not window the console twice.
    closed_ = false;
    close_requested_ = false;
    attribute_ = 0;
    emitted_attribute_ = 0;
    attribute_dirty_ = false;
    cursor_x_ = 0;
    cursor_y_ = 0;
    pending_input_.clear();
    ConsoleGeometry geometry;
    geometry.columns = width > 0 ? width : 120;
    geometry.rows = height > 0 ? height : 30;
    if (channel_) {
      const Status status = channel_->open(geometry, title);
      if (!status.ok()) {
        closed_ = true;
      }
    } else {
      closed_ = true;
    }
    ++metrics_.open_count;
  }
}

void MacConsole::close_console() {
  if (console_count_ > 0 && --console_count_ == 0) {
    if (channel_) {
      channel_->close();
    }
    pending_input_.clear();
    ++metrics_.close_count;
  }
}

std::uint32_t MacConsole::get_console_code_page() const { return code_page_; }

void MacConsole::set_console_code_page(std::uint32_t code_page) {
  // The core only distinguishes 437 from 932 (src/debugger.cpp and
  // src/vm/bx1/printer.cpp). Every other value is kept as it is, so a
  // caller can still ask for a code page the core does not use.
  code_page_ = code_page;
}

void MacConsole::get_console_cursor_position(int* x, int* y) const {
  if (x) {
    *x = cursor_x_;
  }
  if (y) {
    *y = cursor_y_;
  }
}

void MacConsole::set_console_cursor_position(int x, int y) {
  cursor_x_ = x < 0 ? 0 : x;
  cursor_y_ = y < 0 ? 0 : y;
  ++metrics_.cursor_moves;
  char sequence[32];
  const int length = std::snprintf(sequence, sizeof(sequence), "\033[%d;%dH", cursor_y_ + 1, cursor_x_ + 1);
  if (length > 0) {
    write_raw(sequence, static_cast<std::size_t>(length));
  }
}

void MacConsole::set_console_text_attribute(std::uint16_t attribute) {
  attribute_ = attribute;
  attribute_dirty_ = true;
  ++metrics_.attribute_changes;
}

void MacConsole::emit_attribute() {
  if (!attribute_dirty_) {
    return;
  }
  attribute_dirty_ = false;
  emitted_attribute_ = attribute_;
  std::string sequence = "\033[0m";
  const int color = ansi_color(attribute_);
  if (color != 0) {
    sequence += "\033[3";
    sequence += static_cast<char>('0' + color);
    sequence += "m";
  }
  if (attribute_ & console_attr::kIntensity) {
    sequence += "\033[1m";
  }
  write_raw(sequence.data(), sequence.size());
}

void MacConsole::write_escaped(const std::string& sequence) { write_raw(sequence.data(), sequence.size()); }

void MacConsole::write_raw(const char* data, std::size_t length) {
  if (!channel_ || length == 0) {
    return;
  }
  std::size_t written = 0;
  const Status status = channel_->write(data, length, &written);
  if (!status.ok()) {
    return;
  }
  metrics_.writes += 1;
  metrics_.bytes_written += written;
  if (written < length) {
    ++metrics_.short_writes;
  }
}

void MacConsole::advance_cursor(const char* data, std::size_t length) {
  for (std::size_t i = 0; i < length; ++i) {
    const char c = data[i];
    if (c == '\n') {
      // The Windows console turns a line feed into a carriage return plus a
      // line feed in text mode, and the core relies on that (it writes
      // "\n" only). The Mac terminal is configured the same way (ONLCR).
      cursor_x_ = 0;
      ++cursor_y_;
    } else if (c == '\r') {
      cursor_x_ = 0;
    } else if (c == '\b') {
      if (cursor_x_ > 0) {
        --cursor_x_;
      }
    } else if (c == '\t') {
      cursor_x_ = (cursor_x_ + 8) & ~7;
    } else {
      ++cursor_x_;
    }
  }
}

void MacConsole::write_console(const char* buffer, std::size_t length) {
  if (!buffer || length == 0) {
    return;
  }
  emit_attribute();
  write_raw(buffer, length);
  advance_cursor(buffer, length);
}

void MacConsole::write_console_char(const char* buffer, std::size_t length) {
  write_console(buffer, length);
}

void MacConsole::write_console_wchar(const std::uint16_t* buffer, std::size_t length) {
  if (!buffer || length == 0) {
    return;
  }
  std::string encoded;
  encoded.reserve(length);
  std::size_t index = 0;
  while (index < length) {
    append_utf8(&encoded, decode_utf16(buffer, length, &index));
  }
  write_console(encoded.data(), encoded.size());
}

void MacConsole::pump_channel() {
  if (!channel_ || closed_) {
    return;
  }
  char buffer[256];
  for (;;) {
    std::size_t read = 0;
    const Status status = channel_->read(buffer, sizeof(buffer), &read);
    if (!status.ok()) {
      return;
    }
    if (read == 0) {
      return;
    }
    ++metrics_.reads;
    metrics_.bytes_read += read;
    decode(buffer, read);
    if (read < sizeof(buffer)) {
      return;
    }
  }
}

void MacConsole::decode(const char* data, std::size_t length) {
  std::size_t i = 0;
  while (i < length) {
    const unsigned char c = static_cast<unsigned char>(data[i]);
    if (c == 0x1b) {
      // An escape sequence. The terminal sends the cursor keys as
      // ESC [ <letter>. The core's debugger reads ESC [ A and ESC [ B for
      // the command history (src/debugger.cpp), and the Win32 build writes
      // exactly these three bytes for the arrow keys, so the sequence is
      // passed through unchanged.
      if (i + 1 < length && data[i + 1] == '[') {
        std::size_t j = i + 2;
        while (j < length && !(data[j] >= '@' && data[j] <= '~')) {
          ++j;
        }
        if (j < length) {
          ++j;
        }
        pending_input_.insert(pending_input_.end(), data + i, data + j);
        ++metrics_.decoded_escape_sequences;
        i = j;
        continue;
      }
      // An incomplete sequence: keep it for the next read.
      pending_input_.insert(pending_input_.end(), data + i, data + length);
      i = length;
      continue;
    }
    if (c == 0x7f) {
      // The terminal sends DEL for the backspace key, the core expects the
      // Win32 backspace code 0x08 (src/debugger.cpp).
      pending_input_.push_back(static_cast<char>(0x08));
      ++metrics_.decoded_backspaces;
      ++i;
      continue;
    }
    if (c == 0x0d) {
      // The core treats 0x0d and 0x0a as the enter key. The terminal sends
      // the carriage return, which is kept as it is.
      pending_input_.push_back(static_cast<char>(c));
      ++i;
      continue;
    }
    pending_input_.push_back(static_cast<char>(c));
    ++metrics_.decoded_characters;
    ++i;
  }
}

int MacConsole::read_console_input(char* buffer, std::size_t length) {
  if (!buffer || length == 0) {
    return 0;
  }
  if (channel_ && channel_->is_closed()) {
    closed_ = true;
  }
  if (!closed_) {
    pump_channel();
  }
  const std::size_t count = std::min(length, pending_input_.size());
  if (count == 0) {
    return 0;
  }
  std::memcpy(buffer, pending_input_.data(), count);
  pending_input_.erase(pending_input_.begin(), pending_input_.begin() + static_cast<std::ptrdiff_t>(count));
  return static_cast<int>(count);
}

bool MacConsole::is_console_key_pressed(int key_code) const {
  // The Win32 build only answers while the console window has the focus
  // (GetForegroundWindow == the console window). The same rule holds here.
  if (!focused_ || closed_) {
    return false;
  }
  return std::find(keys_down_.begin(), keys_down_.end(), key_code) != keys_down_.end();
}

bool MacConsole::is_console_closed() const {
  if (closed_) {
    return true;
  }
  if (channel_ && channel_->is_closed()) {
    return true;
  }
  return close_requested_;
}

void MacConsole::close_debugger_console() {
  close_requested_ = true;
  ++metrics_.close_requests;
  if (console_count_ > 0) {
    close_console();
  }
}

void MacConsole::host_key_down(int key_code) {
  if (std::find(keys_down_.begin(), keys_down_.end(), key_code) == keys_down_.end()) {
    keys_down_.push_back(key_code);
  }
}

void MacConsole::host_key_up(int key_code) {
  keys_down_.erase(std::remove(keys_down_.begin(), keys_down_.end(), key_code), keys_down_.end());
}

void MacConsole::set_focused(bool focused) { focused_ = focused; }

void MacConsole::host_closed() { closed_ = true; }

void MacConsole::set_command_client(IConsoleCommandClient* client) { client_ = client; }

bool MacConsole::poll() {
  if (!client_) {
    return false;
  }
  if (channel_ && channel_->is_closed()) {
    closed_ = true;
  }
  if (closed_) {
    return false;
  }
  pump_channel();
  if (pending_input_.empty()) {
    return false;
  }
  // Take the pending characters and feed them into the assembler. The echo
  // follows the core's debugger (src/debugger.cpp): a printable character
  // is echoed as it is, the backspace is echoed as "\b \b", a completed
  // line is closed with a line feed.
  std::vector<char> input;
  input.swap(pending_input_);
  bool submitted = false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const char c = input[i];
    if (c == 0x1b) {
      // The escape sequence is consumed as a whole.
      std::string sequence;
      sequence.push_back(c);
      std::size_t j = i + 1;
      while (j < input.size() && sequence.size() < 3) {
        sequence.push_back(input[j]);
        ++j;
      }
      const std::size_t before = assembler_.line().size();
      assembler_.feed(sequence[0]);
      for (std::size_t k = 1; k < sequence.size(); ++k) {
        assembler_.feed(sequence[k]);
      }
      if (assembler_.history_applied()) {
        // The history key replaced the line: erase the old line and write
        // the new one.
        for (std::size_t k = 0; k < before; ++k) {
          write_console("\b \b", 3);
        }
        write_console(assembler_.line().data(), assembler_.line().size());
      }
      i = j - 1;
      continue;
    }
    const bool consumed = assembler_.feed(c);
    if (!consumed) {
      continue;
    }
    if (c == 0x08) {
      write_console("\b \b", 3);
      continue;
    }
    if (c == 0x0d || c == 0x0a) {
      if (!assembler_.complete()) {
        continue;
      }
      const std::string line = assembler_.take_line();
      assembler_.push_history(line);
      write_console("\n", 1);
      std::string response;
      const Status status = client_->submit(line, &response);
      if (status.ok()) {
        ++metrics_.commands_submitted;
        if (!response.empty()) {
          write_console(response.data(), response.size());
        }
      } else {
        ++metrics_.command_errors;
      }
      submitted = true;
      continue;
    }
    if (c >= 0x20 && c <= 0x7e) {
      write_console(&c, 1);
    }
  }
  return submitted;
}

std::vector<std::string> MacConsole::diagnostics() const {
  std::vector<std::string> lines;
  lines.push_back("console.count=" + std::to_string(console_count_));
  lines.push_back("console.open_count=" + std::to_string(metrics_.open_count));
  lines.push_back("console.close_count=" + std::to_string(metrics_.close_count));
  lines.push_back("console.bytes_written=" + std::to_string(metrics_.bytes_written));
  lines.push_back("console.bytes_read=" + std::to_string(metrics_.bytes_read));
  lines.push_back("console.writes=" + std::to_string(metrics_.writes));
  lines.push_back("console.reads=" + std::to_string(metrics_.reads));
  lines.push_back("console.short_writes=" + std::to_string(metrics_.short_writes));
  lines.push_back("console.attribute_changes=" + std::to_string(metrics_.attribute_changes));
  lines.push_back("console.cursor_moves=" + std::to_string(metrics_.cursor_moves));
  lines.push_back("console.decoded_characters=" + std::to_string(metrics_.decoded_characters));
  lines.push_back("console.decoded_backspaces=" + std::to_string(metrics_.decoded_backspaces));
  lines.push_back("console.decoded_escape_sequences=" + std::to_string(metrics_.decoded_escape_sequences));
  lines.push_back("console.dropped_bytes=" + std::to_string(metrics_.dropped_bytes));
  lines.push_back("console.close_requests=" + std::to_string(metrics_.close_requests));
  lines.push_back("console.code_page=" + std::to_string(code_page_));
  lines.push_back("console.attribute=" + std::to_string(attribute_));
  lines.push_back("console.emitted_attribute=" + std::to_string(emitted_attribute_));
  lines.push_back("console.cursor=" + std::to_string(cursor_x_) + "," + std::to_string(cursor_y_));
  lines.push_back("console.focused=" + std::to_string(focused_ ? 1 : 0));
  lines.push_back("console.closed=" + std::to_string(is_console_closed() ? 1 : 0));
  lines.push_back("console.pending_input=" + std::to_string(pending_input_.size()));
  lines.push_back("console.keys_down=" + std::to_string(keys_down_.size()));
  return lines;
}

}  // namespace neo::mac
