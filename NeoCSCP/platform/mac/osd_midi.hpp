#pragma once

#include "neo/types.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace neo::mac {

// Classification of a MIDI status byte.
//
// The classes are the ones the core's MIDI thread distinguishes
// (src/win32/osd_midi.cpp, src/Android/osd_midi.cpp): the channel voice
// messages, the system exclusive message, the system common messages and the
// system real time messages. Everything else is undefined and is dropped by
// the core, one byte at a time.
enum class MidiStatusClass {
  ChannelVoice,     // 0x80 .. 0xef
  SystemExclusive,  // 0xf0
  SystemCommon,     // 0xf1 .. 0xf6
  SystemRealTime,   // 0xf8 .. 0xff
  Undefined,        // 0xf4, 0xf5 and everything that is not a status byte
};

// Classifies a status byte. The bytes 0xf4 and 0xf5 are undefined, every
// other byte that is not a status byte (0x00 .. 0x7f) is undefined as well,
// which is what the core does with them.
MidiStatusClass classify_midi_status(std::uint8_t status);

// Length in bytes of the message that starts with `status`.
//
// The system exclusive message is the exception: its length is only known
// when the end byte 0xf7 arrives, so the function returns 0 for it. The
// undefined status bytes return 0 as well, because the core drops them
// instead of waiting for more bytes.
std::size_t midi_message_length(std::uint8_t status);

// The output device of the Mac MIDI layer.
//
// The layer never talks to CoreMIDI itself, it only hands complete messages
// to this interface. That keeps the message framing (which is the contract
// with the frozen core) testable without a device.
class IMidiOutputDevice {
 public:
  virtual ~IMidiOutputDevice() = default;

  // Opens the device. Returns neo::Status::Unavailable when there is no
  // device to talk to; the layer must report that honestly and must never
  // pretend that a message was played.
  virtual Status open() = 0;

  // Releases the device. The layer calls close() on release().
  virtual void close() = 0;

  // True while the device is open.
  virtual bool is_open() const = 0;

  // Sends one complete message. `data` holds `size` bytes of one MIDI
  // message (a channel voice message, a system common message, a system real
  // time message or a whole system exclusive message).
  virtual Status send(const std::uint8_t* data, std::size_t size) = 0;
};

// The input device of the Mac MIDI layer.
//
// The core reads the input with OSD::recv_from_midi, which never blocks. The
// device therefore hands over the bytes that arrived since the last poll.
class IMidiInputDevice {
 public:
  virtual ~IMidiInputDevice() = default;

  virtual Status open() = 0;
  virtual void close() = 0;
  virtual bool is_open() const = 0;

  // Appends the bytes that arrived since the last call to `out`. The call
  // never blocks and never waits for a byte.
  virtual Status poll(std::vector<std::uint8_t>& out) = 0;
};

// An input device that is fed by the host.
//
// The Win32 build has no MIDI input at all and the Android build receives the
// input from the Java side (JNI in src/Android/osd_midi.cpp). The Mac layer
// keeps the same seam: the host pushes the received bytes into this queue and
// the layer picks them up in its next step.
class MidiInputQueue final : public IMidiInputDevice {
 public:
  Status open() override;
  void close() override;
  bool is_open() const override;
  Status poll(std::vector<std::uint8_t>& out) override;

  // Appends one received byte. Bytes that do not fit into the queue are
  // counted as dropped.
  void push(std::uint8_t byte);

  // Bytes that were pushed but could not be stored.
  std::uint64_t dropped_bytes() const { return dropped_bytes_; }

  // Capacity of the queue in bytes.
  void set_capacity(std::size_t capacity);

 private:
  std::vector<std::uint8_t> queue_;
  std::size_t capacity_ = 1024;
  std::size_t read_pos_ = 0;
  std::uint64_t dropped_bytes_ = 0;
  bool open_ = false;
};

// Configuration of the Mac MIDI layer.
struct MidiConfig {
  // The output device. May be null when the machine has no MIDI output; the
  // layer then reports that honestly instead of failing silently.
  IMidiOutputDevice* output = nullptr;
  // The input device. May be null when the host has no MIDI input.
  IMidiInputDevice* input = nullptr;
  // Capacity of the send and the receive FIFO in bytes. The core uses
  // FIFO(1024) for both (src/win32/osd_midi.cpp).
  std::size_t buffer_capacity = 1024;
};

// Counters of the MIDI path.
struct MidiMetrics {
  std::uint64_t bytes_enqueued = 0;          // bytes accepted by the send FIFO
  std::uint64_t bytes_dropped = 0;           // bytes lost because the send FIFO was full
  std::uint64_t bytes_unavailable = 0;       // bytes dropped because there is no device
  std::uint64_t bytes_sent = 0;              // bytes handed to the output device
  std::uint64_t messages_sent = 0;           // complete messages handed to the device
  std::uint64_t send_failures = 0;           // messages the device refused
  std::uint64_t invalid_bytes_dropped = 0;   // bytes that are not a valid status byte
  std::uint64_t bytes_received = 0;          // bytes received from the input device
  std::uint64_t bytes_received_dropped = 0;  // bytes lost because the receive FIFO was full
  std::uint64_t steps = 0;                   // steps of the MIDI pump
  std::uint32_t pending_bytes = 0;           // bytes waiting in the send FIFO
};

// Mac implementation of the core's osd_midi.
//
// Model (port of src/win32/osd_midi.cpp and src/Android/osd_midi.cpp):
//
//   core thread                        Mac layer                     device
//   ------------                        ---------                     ------
//   send_to_midi(byte)  --enqueue-->  send FIFO  --frame-->  IMidiOutputDevice
//   recv_from_midi(byte)  <--dequeue--  receive FIFO  <--poll--  IMidiInputDevice
//
// * The core writes raw bytes into the send FIFO. The layer frames them into
//   complete MIDI messages with exactly the rules of the Win32 and the
//   Android build: three bytes for the channel voice messages, two bytes for
//   the program change and the channel pressure, one byte for the system real
//   time messages, and a system exclusive message that ends at the byte 0xf7.
// * A message that is not complete yet stays in the FIFO; the layer never
//   guesses the rest of it.
// * An undefined status byte is dropped one byte at a time, which is the
//   behaviour of both reference builds.
// * The Win32 build and the Android build run the framing in their own
//   thread. The Mac layer has no thread: the host calls step() from the main
//   loop, like the console layer (osd_console) and the sound layer
//   (osd_sound) do. The step never blocks and never sleeps.
// * When there is no output device the layer reports
//   neo::Status::Unavailable. It never reports a success that did not happen:
//   the bytes of the core are counted as unavailable and dropped.
class MacMidi {
 public:
  MacMidi() = default;
  ~MacMidi();
  MacMidi(const MacMidi&) = delete;
  MacMidi& operator=(const MacMidi&) = delete;

  // Opens the devices and allocates the FIFOs.
  //
  // The status is neo::Status::Ok when the output device is open. When the
  // machine has no MIDI output the status is neo::Status::Unavailable and
  // the layer stays alive without an output: the emulator keeps running and
  // the missing device is visible in the status and in the metrics.
  Status initialize(const MidiConfig& config);

  // Closes the devices and frees the FIFOs.
  Status release();

  // True between initialize() and release().
  bool initialized() const { return initialized_; }

  // True while the output device is open.
  bool output_available() const;

  // True while the input device is open.
  bool input_available() const;

  // The status of the layer. It is the status of the output path: the input
  // path has its own status, because a missing input is normal on the Mac.
  const Status& status() const { return status_; }

  // The status of the input path.
  const Status& input_status() const { return input_status_; }

  // Tries to open the output device again. The host calls it when the user
  // connects a MIDI device after the start up.
  Status retry_output();

  // Core entry point: OSD::send_to_midi.
  void send_to_midi(std::uint8_t data);

  // Core entry point: OSD::recv_from_midi. Returns false when no byte is
  // waiting; it never blocks.
  bool recv_from_midi(std::uint8_t* data);

  // One step of the MIDI pump: it frames the pending bytes, hands the
  // complete messages to the output device and moves the received bytes into
  // the receive FIFO. It never blocks and never sleeps.
  Status step();

  // Counters of the MIDI path.
  MidiMetrics metrics() const;

 private:
  // Byte FIFO with the semantics of the core's FIFO class (src/fifo.cpp):
  // a write into a full FIFO is dropped, a read of an empty FIFO returns
  // zero.
  class ByteFifo {
   public:
    void configure(std::size_t capacity);
    bool write(std::uint8_t byte);
    std::uint8_t read();
    std::uint8_t peek(std::size_t index) const;
    std::size_t count() const { return count_; }
    bool empty() const { return count_ == 0; }
    bool full() const { return count_ == buffer_.size(); }
    void clear();

   private:
    std::vector<std::uint8_t> buffer_;
    std::size_t count_ = 0;
    std::size_t read_pos_ = 0;
    std::size_t write_pos_ = 0;
  };

  // Takes the bytes of the send FIFO and turns them into complete messages.
  // Returns the number of messages that were handed to the device.
  std::uint64_t pump_output();

  MidiConfig config_{};
  ByteFifo send_fifo_;
  ByteFifo recv_fifo_;
  Status status_{};
  Status input_status_{};
  MidiMetrics metrics_{};
  bool initialized_ = false;
};

} // namespace neo::mac
