#include "osd_midi_coremidi.hpp"

#if defined(__APPLE__)

#include <CoreMIDI/CoreMIDI.h>

#include <cstring>

namespace neo::mac {
namespace {

constexpr OSStatus kMidiOk = 0;

Status status_from_osstatus(OSStatus code, const char* detail) {
  neo::Status s;
  if (code == kMidiOk) {
    s.code = neo::Status::Ok;
    s.detail = detail;
    return s;
  }
  s.code = neo::Status::DeviceLost;
  s.detail = detail;
  s.detail += " (OSStatus ";
  s.detail += std::to_string(static_cast<long>(code));
  s.detail += ")";
  return s;
}

// Reads a string property of a MIDI object. An object without the property
// gives an empty string, which is not an error.
std::string string_property(MIDIObjectRef object, CFStringRef key) {
  CFStringRef value = nullptr;
  if (MIDIObjectGetStringProperty(object, key, &value) != kMidiOk) return std::string();
  if (value == nullptr) return std::string();
  std::string result;
  const char* utf8 = CFStringGetCStringPtr(value, kCFStringEncodingUTF8);
  if (utf8 != nullptr) {
    result = utf8;
  } else {
    const CFIndex length = CFStringGetLength(value);
    const CFIndex size = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    std::vector<char> buffer(static_cast<std::size_t>(size), 0);
    if (CFStringGetCString(value, buffer.data(), size, kCFStringEncodingUTF8)) {
      result = buffer.data();
    }
  }
  CFRelease(value);
  return result;
}

// CoreMIDI backed output device.
//
// The device owns a MIDI client and an output port. The client is created
// when the device is opened, because CoreMIDI wants the client to be created
// on the thread that runs the run loop (the main thread of the host).
class CoreMidiOutputDevice final : public IMidiOutputDevice {
 public:
  explicit CoreMidiOutputDevice(std::size_t index) : index_(index) {}
  ~CoreMidiOutputDevice() override { close(); }

  Status open() override {
    if (client_ != 0) return status_from_osstatus(kMidiOk, "already open");

    const ItemCount destinations = MIDIGetNumberOfDestinations();
    if (destinations == 0) {
      neo::Status s;
      s.code = neo::Status::Unavailable;
      s.detail = "no CoreMIDI destination";
      return s;
    }
    if (index_ >= static_cast<std::size_t>(destinations)) {
      neo::Status s;
      s.code = neo::Status::InvalidArgument;
      s.detail = "CoreMIDI destination index is out of range";
      return s;
    }

    const OSStatus client_code =
        MIDIClientCreateWithBlock(CFSTR("NeoCSCP MIDI"), &client_, nullptr);
    if (client_code != kMidiOk)
      return status_from_osstatus(client_code, "MIDIClientCreateWithBlock failed");

    const OSStatus port_code = MIDIOutputPortCreate(client_, CFSTR("NeoCSCP MIDI Out"), &port_);
    if (port_code != kMidiOk) {
      close();
      return status_from_osstatus(port_code, "MIDIOutputPortCreateWithBlock failed");
    }

    const MIDIEndpointRef destination = MIDIGetDestination(static_cast<ItemCount>(index_));
    const OSStatus connect_code = MIDIPortConnectSource(port_, destination, nullptr);
    if (connect_code != kMidiOk) {
      close();
      return status_from_osstatus(connect_code, "MIDIPortConnectSource failed");
    }

    connected_destination_ = destination;
    open_ = true;
    return status_from_osstatus(kMidiOk, "opened");
  }

  void close() override {
    if (connected_destination_ != 0) {
      MIDIPortDisconnectSource(port_, connected_destination_);
      connected_destination_ = 0;
    }
    if (port_ != 0) {
      MIDIPortDispose(port_);
      port_ = 0;
    }
    if (client_ != 0) {
      MIDIClientDispose(client_);
      client_ = 0;
    }
    open_ = false;
  }

  bool is_open() const override { return open_; }

  Status send(const std::uint8_t* data, std::size_t size) override {
    if (!open_ || client_ == 0) {
      neo::Status s;
      s.code = neo::Status::Unavailable;
      s.detail = "CoreMIDI output is not open";
      return s;
    }
    if (data == nullptr || size == 0) {
      neo::Status s;
      s.code = neo::Status::InvalidArgument;
      s.detail = "no midi bytes";
      return s;
    }

    MIDIPacketList packet_list;
    MIDIPacket* packet = MIDIPacketListInit(&packet_list);
    packet = MIDIPacketListAdd(&packet_list, sizeof(packet_list), packet, 0, size, data);
    if (packet == nullptr) {
      neo::Status s;
      s.code = neo::Status::OutOfMemory;
      s.detail = "MIDIPacketListAdd failed";
      return s;
    }

    const OSStatus code = MIDISend(port_, connected_destination_, &packet_list);
    if (code != kMidiOk) return status_from_osstatus(code, "MIDISend failed");
    return status_from_osstatus(kMidiOk, "sent");
  }

 private:
  std::size_t index_ = 0;
  MIDIClientRef client_ = 0;
  MIDIPortRef port_ = 0;
  MIDIEndpointRef connected_destination_ = 0;
  bool open_ = false;
};

} // namespace

Status list_coremidi_destinations(std::vector<CoreMidiDestination>& out) {
  out.clear();
  const ItemCount destinations = MIDIGetNumberOfDestinations();
  for (ItemCount i = 0; i < destinations; ++i) {
    const MIDIEndpointRef destination = MIDIGetDestination(i);
    CoreMidiDestination entry;
    entry.name = string_property(destination, kMIDIPropertyDisplayName);
    entry.manufacturer = string_property(destination, kMIDIPropertyManufacturer);
    entry.unique_id = string_property(destination, kMIDIPropertyUniqueID);
    out.push_back(entry);
  }
  if (out.empty()) {
    neo::Status s;
    s.code = neo::Status::Unavailable;
    s.detail = "no CoreMIDI destination";
    return s;
  }
  neo::Status s;
  s.code = neo::Status::Ok;
  s.detail = "listed";
  return s;
}

std::unique_ptr<IMidiOutputDevice> create_coremidi_output(std::size_t index) {
  return std::unique_ptr<IMidiOutputDevice>(new CoreMidiOutputDevice(index));
}

} // namespace neo::mac

#else

namespace neo::mac {

Status list_coremidi_destinations(std::vector<CoreMidiDestination>& out) {
  out.clear();
  neo::Status s;
  s.code = neo::Status::Unavailable;
  s.detail = "CoreMIDI is only available on macOS";
  return s;
}

std::unique_ptr<IMidiOutputDevice> create_coremidi_output(std::size_t index) {
  (void)index;
  return nullptr;
}

} // namespace neo::mac

#endif
