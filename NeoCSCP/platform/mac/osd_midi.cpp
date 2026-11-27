#include "osd_midi.hpp"

#include <algorithm>

namespace neo::mac {
namespace {

Status make_status(neo::Status::Code code, const char* detail) {
  neo::Status s;
  s.code = code;
  s.detail = detail;
  return s;
}

} // namespace

MidiStatusClass classify_midi_status(std::uint8_t status) {
  if ((status & 0xf0u) == 0xf0u) {
    if (status == 0xf0u) return MidiStatusClass::SystemExclusive;
    if (status == 0xf4u || status == 0xf5u) return MidiStatusClass::Undefined;
    if (status == 0xf1u || status == 0xf2u || status == 0xf3u || status == 0xf6u)
      return MidiStatusClass::SystemCommon;
    return MidiStatusClass::SystemRealTime;
  }
  if ((status & 0x80u) == 0x00u) return MidiStatusClass::Undefined;
  switch (status & 0xf0u) {
    case 0x80u:
    case 0x90u:
    case 0xa0u:
    case 0xb0u:
    case 0xc0u:
    case 0xd0u:
    case 0xe0u:
      return MidiStatusClass::ChannelVoice;
    default:
      return MidiStatusClass::Undefined;
  }
}

std::size_t midi_message_length(std::uint8_t status) {
  switch (status & 0xf0u) {
    case 0x80u:
    case 0x90u:
    case 0xa0u:
    case 0xb0u:
    case 0xe0u:
      return 3;
    case 0xc0u:
    case 0xd0u:
      return 2;
    default:
      break;
  }
  switch (status) {
    case 0xf0u:
      // The length of a system exclusive message is only known when the end
      // byte 0xf7 arrives.
      return 0;
    case 0xf1u:
    case 0xf3u:
      return 2;
    case 0xf2u:
      return 3;
    case 0xf6u:
    case 0xf8u:
    case 0xfau:
    case 0xfbu:
    case 0xfcu:
    case 0xfeu:
    case 0xffu:
      return 1;
    default:
      // Undefined status bytes are dropped by the core.
      return 0;
  }
}

Status MidiInputQueue::open() {
  open_ = true;
  return make_status(neo::Status::Ok, "opened");
}

void MidiInputQueue::close() {
  open_ = false;
  queue_.clear();
  read_pos_ = 0;
}

bool MidiInputQueue::is_open() const { return open_; }

Status MidiInputQueue::poll(std::vector<std::uint8_t>& out) {
  if (!open_) return make_status(neo::Status::InvalidArgument, "input queue is not open");
  while (read_pos_ < queue_.size()) out.push_back(queue_[read_pos_++]);
  queue_.clear();
  read_pos_ = 0;
  return make_status(neo::Status::Ok, "polled");
}

void MidiInputQueue::push(std::uint8_t byte) {
  if (queue_.size() - read_pos_ >= capacity_) {
    ++dropped_bytes_;
    return;
  }
  queue_.push_back(byte);
}

void MidiInputQueue::set_capacity(std::size_t capacity) {
  capacity_ = capacity == 0 ? 1 : capacity;
}

void MacMidi::ByteFifo::configure(std::size_t capacity) {
  buffer_.assign(capacity == 0 ? 1 : capacity, 0);
  count_ = 0;
  read_pos_ = 0;
  write_pos_ = 0;
}

bool MacMidi::ByteFifo::write(std::uint8_t byte) {
  if (full()) return false;
  buffer_[write_pos_++] = byte;
  if (write_pos_ >= buffer_.size()) write_pos_ = 0;
  ++count_;
  return true;
}

std::uint8_t MacMidi::ByteFifo::read() {
  if (count_ == 0) return 0;
  const std::uint8_t value = buffer_[read_pos_++];
  if (read_pos_ >= buffer_.size()) read_pos_ = 0;
  --count_;
  return value;
}

std::uint8_t MacMidi::ByteFifo::peek(std::size_t index) const {
  if (index >= count_) return 0;
  std::size_t pos = read_pos_ + index;
  if (pos >= buffer_.size()) pos -= buffer_.size();
  return buffer_[pos];
}

void MacMidi::ByteFifo::clear() {
  count_ = 0;
  read_pos_ = 0;
  write_pos_ = 0;
}

MacMidi::~MacMidi() {
  if (initialized_) release();
}

Status MacMidi::initialize(const MidiConfig& config) {
  if (initialized_) return make_status(neo::Status::InvalidArgument, "already initialized");
  if (config.buffer_capacity == 0)
    return make_status(neo::Status::InvalidArgument, "buffer capacity is zero");

  config_ = config;
  send_fifo_.configure(config.buffer_capacity);
  recv_fifo_.configure(config.buffer_capacity);
  metrics_ = MidiMetrics{};
  status_ = make_status(neo::Status::Ok, "initialized");
  initialized_ = true;

  if (config_.input != nullptr) {
    const Status opened = config_.input->open();
    // The input is optional: a machine without a MIDI input is normal, so
    // the input keeps its own status and does not hide the output status.
    input_status_ = opened;
  } else {
    input_status_ = make_status(neo::Status::Unavailable, "no midi input device");
  }

  if (config_.output != nullptr) {
    const Status opened = config_.output->open();
    if (!opened.ok()) {
      // No output device. The layer says so instead of pretending that the
      // messages were played.
      status_ = opened;
      return status_;
    }
  } else {
    status_ = make_status(neo::Status::Unavailable, "no midi output device");
  }
  return status_;
}

Status MacMidi::release() {
  if (!initialized_) return make_status(neo::Status::Ok, "not initialized");
  if (config_.output != nullptr) config_.output->close();
  if (config_.input != nullptr) config_.input->close();
  send_fifo_.clear();
  recv_fifo_.clear();
  initialized_ = false;
  status_ = make_status(neo::Status::Ok, "released");
  return status_;
}

bool MacMidi::output_available() const {
  return initialized_ && config_.output != nullptr && config_.output->is_open();
}

bool MacMidi::input_available() const {
  return initialized_ && config_.input != nullptr && config_.input->is_open();
}

Status MacMidi::retry_output() {
  if (!initialized_) return make_status(neo::Status::InvalidArgument, "not initialized");
  if (config_.output == nullptr) {
    status_ = make_status(neo::Status::Unavailable, "no midi output device");
    return status_;
  }
  if (config_.output->is_open()) {
    status_ = make_status(neo::Status::Ok, "midi output is open");
    return status_;
  }
  const Status opened = config_.output->open();
  if (!opened.ok()) status_ = opened;
  else status_ = make_status(neo::Status::Ok, "midi output is open");
  return status_;
}

void MacMidi::send_to_midi(std::uint8_t data) {
  if (!initialized_) {
    ++metrics_.bytes_dropped;
    return;
  }
  if (!send_fifo_.write(data)) {
    // The core's FIFO drops the byte when it is full (src/fifo.cpp).
    ++metrics_.bytes_dropped;
    return;
  }
  ++metrics_.bytes_enqueued;
}

bool MacMidi::recv_from_midi(std::uint8_t* data) {
  if (!initialized_ || data == nullptr) return false;
  if (recv_fifo_.empty()) return false;
  *data = recv_fifo_.read();
  return true;
}

std::uint64_t MacMidi::pump_output() {
  std::uint64_t sent = 0;
  std::uint8_t buffer[128];

  while (true) {
    if (send_fifo_.empty()) break;

    const std::uint8_t status = send_fifo_.peek(0);
    const MidiStatusClass status_class = classify_midi_status(status);
    std::size_t length = midi_message_length(status);

    if (status_class == MidiStatusClass::Undefined) {
      // The core drops an undefined byte one at a time and waits for the
      // next message (src/win32/osd_midi.cpp).
      send_fifo_.read();
      ++metrics_.invalid_bytes_dropped;
      break;
    }

    if (status == 0xf0u) {
      // A system exclusive message ends at the byte 0xf7.
      length = 0;
      for (std::size_t i = 1; i < send_fifo_.count(); ++i) {
        if (send_fifo_.peek(i) == 0xf7u) {
          length = i + 1;
          break;
        }
      }
      if (length == 0) break;  // the end byte has not arrived yet
    }

    if (length == 0) break;
    if (send_fifo_.count() < length) break;  // the message is not complete yet
    if (length > sizeof(buffer)) {
      // A system exclusive message longer than the buffer cannot happen
      // (the core limits it), but the layer never overruns it.
      for (std::size_t i = 0; i < length; ++i) send_fifo_.read();
      ++metrics_.invalid_bytes_dropped;
      break;
    }

    for (std::size_t i = 0; i < length; ++i) buffer[i] = send_fifo_.read();

    const Status result = config_.output->send(buffer, length);
    if (!result.ok()) {
      // The device refused the message. It is counted and dropped; the layer
      // never reports a message as played that the device did not take.
      ++metrics_.send_failures;
      status_ = result;
      break;
    }
    ++sent;
    ++metrics_.messages_sent;
    metrics_.bytes_sent += length;
  }
  return sent;
}

Status MacMidi::step() {
  if (!initialized_) return make_status(neo::Status::InvalidArgument, "not initialized");
  ++metrics_.steps;

  if (output_available()) {
    pump_output();
  } else {
    // There is no device. The bytes of the core are dropped and counted, so
    // the FIFO does not fill up and the loss is visible.
    const std::size_t pending = send_fifo_.count();
    if (pending > 0) {
      metrics_.bytes_unavailable += pending;
      send_fifo_.clear();
    }
  }

  if (input_available()) {
    std::vector<std::uint8_t> received;
    const Status polled = config_.input->poll(received);
    if (!polled.ok()) {
      input_status_ = polled;
    } else {
      for (const std::uint8_t byte : received) {
        if (recv_fifo_.write(byte)) {
          ++metrics_.bytes_received;
        } else {
          ++metrics_.bytes_received_dropped;
        }
      }
    }
  }

  metrics_.pending_bytes = static_cast<std::uint32_t>(send_fifo_.count());
  return status_;
}

MidiMetrics MacMidi::metrics() const {
  MidiMetrics result = metrics_;
  result.pending_bytes = static_cast<std::uint32_t>(send_fifo_.count());
  return result;
}

} // namespace neo::mac
