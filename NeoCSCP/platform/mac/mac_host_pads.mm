#include "mac_host_pads.hpp"

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDUsageTables.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <set>
#include <sstream>
#include <utility>

namespace neo::mac {
namespace {
using Clock = std::chrono::steady_clock;

std::string property_string(IOHIDDeviceRef device, CFStringRef key) {
  CFTypeRef value = IOHIDDeviceGetProperty(device, key);
  if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return {};
  char bytes[256]{};
  return CFStringGetCString(static_cast<CFStringRef>(value), bytes, sizeof(bytes),
                            kCFStringEncodingUTF8) ? bytes : std::string{};
}
std::int64_t property_number(IOHIDDeviceRef device, CFStringRef key) {
  CFTypeRef value = IOHIDDeviceGetProperty(device, key);
  std::int64_t result = 0;
  if (value && CFGetTypeID(value) == CFNumberGetTypeID())
    CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &result);
  return result;
}
std::string stable_id(IOHIDDeviceRef device) {
  const auto serial = property_string(device, CFSTR(kIOHIDSerialNumberKey));
  const auto location = property_number(device, CFSTR(kIOHIDLocationIDKey));
  const auto vp = std::to_string(property_number(device, CFSTR(kIOHIDVendorIDKey))) + ":" +
                  std::to_string(property_number(device, CFSTR(kIOHIDProductIDKey))) + ":";
  std::string identity;
  // Some identical pads ship with the same serial string. A persistent
  // USB location distinguishes those devices without using enumeration order.
  if (location) identity = "port:" + std::to_string(location) + ":serial:" + serial;
  else if (!serial.empty()) identity = "serial:" + serial;
  else {
    std::uint64_t entry = 0;
    if (IORegistryEntryGetRegistryEntryID(IOHIDDeviceGetService(device), &entry) != KERN_SUCCESS)
      return {};  // no usable identity; do not alias it to a different device
    identity = "session:" + std::to_string(entry);
  }
  // Local identifier, not a device serial shown in the UI or mailbox.
  std::uint64_t hash = 14695981039346656037ULL;
  for (unsigned char ch : vp + identity) hash = (hash ^ ch) * 1099511628211ULL;
  std::ostringstream out;
  out << "hid-" << std::hex << std::setw(16) << std::setfill('0') << hash;
  return out.str();
}

std::int32_t axis(CFIndex value, CFIndex min, CFIndex max) {
  if (max <= min) return 0;
  const double f = (static_cast<double>(value) - min) / (static_cast<double>(max) - min);
  return static_cast<std::int32_t>(std::lround(std::clamp(f, 0., 1.) * 65535. - 32768.));
}
MacJoystickEvent read_pad(IOHIDDeviceRef device, CFArrayRef elements) {
  MacJoystickEvent event;
  event.connected = true;
  int hat = -1;
  for (CFIndex i = 0; i < CFArrayGetCount(elements); ++i) {
    IOHIDElementRef e = static_cast<IOHIDElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(elements,i)));
    const auto type = IOHIDElementGetType(e);
    if (type != kIOHIDElementTypeInput_Misc && type != kIOHIDElementTypeInput_Button &&
        type != kIOHIDElementTypeInput_Axis) continue;
    const auto page = IOHIDElementGetUsagePage(e);
    const auto use = IOHIDElementGetUsage(e);
    if (!((page == kHIDPage_GenericDesktop &&
           (use == kHIDUsage_GD_X || use == kHIDUsage_GD_Y || use == kHIDUsage_GD_Hatswitch)) ||
          (page == kHIDPage_Button && use >= 1 && use <= 4))) continue;
    IOHIDValueRef value = nullptr;
    if (IOHIDDeviceGetValue(device,e,&value) != kIOReturnSuccess || value == nullptr) continue;
    const auto raw = IOHIDValueGetIntegerValue(value);
    const auto lo = IOHIDElementGetLogicalMin(e);
    const auto hi = IOHIDElementGetLogicalMax(e);
    if (page == kHIDPage_Button) {
      if (raw) event.buttons |= 1u << (use-1);
    } else if (use == kHIDUsage_GD_X) event.axis_x = axis(raw,lo,hi);
    else if (use == kHIDUsage_GD_Y) event.axis_y = axis(raw,lo,hi);
    else if (raw >= lo && raw <= hi && hi-lo >= 3) {
      const CFIndex direction = (raw-lo) * (hi-lo == 3 ? 2 : 1);
      if (direction < 8) hat = static_cast<int>(direction);
    }
  }
  if (hat >= 0) {
    constexpr int x[]{0,1,1,1,0,-1,-1,-1}, y[]{-1,-1,0,1,1,1,0,-1};
    event.axis_x = x[hat] * 32767;
    event.axis_y = y[hat] * 32767;
  }
  return event;
}
std::vector<std::string> split(const std::string& raw, char delimiter) {
  std::vector<std::string> fields;
  if (raw.empty()) return fields;
  std::size_t before = 0;
  for (;;) {
    const auto pos = raw.find(delimiter,before);
    fields.push_back(raw.substr(before,pos == std::string::npos ? pos : pos-before));
    if (pos == std::string::npos) break;
    before = pos + 1;
  }
  return fields;
}
}

struct MacHostPads::Impl {
  struct Device {
    IOHIDDeviceRef ref;
    CFArrayRef elements;
    std::string id, name;
    Device(IOHIDDeviceRef d, CFArrayRef e, std::string ident, std::string label)
        : ref(d), elements(e), id(std::move(ident)), name(std::move(label)) { CFRetain(ref); }
    Device(Device&& other) noexcept
        : ref(std::exchange(other.ref,nullptr)), elements(std::exchange(other.elements,nullptr)),
          id(std::move(other.id)), name(std::move(other.name)) {}
    Device& operator=(Device&&) = delete;
    Device(const Device&) = delete;
    ~Device() { if (elements) CFRelease(elements); if (ref) CFRelease(ref); }
  };
  IOHIDManagerRef manager = nullptr;
  CFRunLoopRef loop = nullptr;
  bool attempted = false;
  bool fixture = false;
  Clock::time_point last_poll{}, last_scan{};
  std::vector<Device> devices;
  std::vector<MacHostPad> snapshot;

  void open() {
    attempted = true;
    manager = IOHIDManagerCreate(kCFAllocatorDefault,kIOHIDOptionsTypeNone);
    if (!manager) return;
    CFMutableArrayRef matches = CFArrayCreateMutable(kCFAllocatorDefault,0,&kCFTypeArrayCallBacks);
    for (const int usage : {kHIDUsage_GD_Joystick,kHIDUsage_GD_GamePad}) {
      const int page = kHIDPage_GenericDesktop;
      CFNumberRef page_num = CFNumberCreate(kCFAllocatorDefault,kCFNumberIntType,&page);
      CFNumberRef usage_num = CFNumberCreate(kCFAllocatorDefault,kCFNumberIntType,&usage);
      const void* keys[]{CFSTR(kIOHIDDeviceUsagePageKey),CFSTR(kIOHIDDeviceUsageKey)};
      const void* values[]{page_num,usage_num};
      CFDictionaryRef dictionary = CFDictionaryCreate(kCFAllocatorDefault, keys, values,2,
                                  &kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
      CFArrayAppendValue(matches,dictionary);
      CFRelease(dictionary); CFRelease(page_num); CFRelease(usage_num);
    }
    IOHIDManagerSetDeviceMatchingMultiple(manager,matches);
    CFRelease(matches);
    if (IOHIDManagerOpen(manager,kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
      CFRelease(manager);
      manager = nullptr;
      return;
    }
    loop = CFRunLoopGetCurrent();
    CFRetain(loop);
    IOHIDManagerScheduleWithRunLoop(manager,loop,kCFRunLoopDefaultMode);
  }
  void scan() {
    auto found = IOHIDManagerCopyDevices(manager);
    if (!found) { devices.clear(); return; }
    std::vector<const void*> items(CFSetGetCount(found));
    CFSetGetValues(found,items.data());
    std::vector<Device> next;
    for (auto ptr : items) {
      auto device = static_cast<IOHIDDeviceRef>(const_cast<void*>(ptr));
      const auto id = stable_id(device);
      if (id.empty()) continue;
      auto elements = IOHIDDeviceCopyMatchingElements(device,nullptr,kIOHIDOptionsTypeNone);
      if (!elements) continue;
      auto name = property_string(device,CFSTR(kIOHIDProductKey));
      next.emplace_back(device,elements,id,name.empty() ? "Gamepad" : name);
    }
    devices.swap(next);
    CFRelease(found);
  }
  ~Impl() {
    if (manager != nullptr) {
      IOHIDManagerUnscheduleFromRunLoop(manager,loop,kCFRunLoopDefaultMode);
      IOHIDManagerClose(manager,kIOHIDOptionsTypeNone);
      CFRelease(manager);
      CFRelease(loop);
    }
  }
};

MacHostPads::MacHostPads() : impl_(new Impl) {
  const char* fixture = std::getenv("NEOCSCP_TEST_HOST_PADS");
  impl_->fixture = fixture && std::string(fixture) == "1";
}
MacHostPads::~MacHostPads() = default;
bool MacHostPads::connected() const { return !impl_->snapshot.empty(); }
const std::vector<MacHostPad>& MacHostPads::pads() const { return impl_->snapshot; }

void MacHostPads::poll() {
  auto& s = *impl_;
  if (s.fixture) return;
  if (!s.attempted) s.open();
  if (!s.manager) return;
  const auto now = Clock::now();
  if (now-s.last_poll < std::chrono::milliseconds(12)) return;
  s.last_poll = now;
  if (now-s.last_scan >= std::chrono::milliseconds(150)) {
    s.scan();
    s.last_scan = now;
  }
  std::vector<MacHostPad> pads;
  for (const auto& d : s.devices)
    pads.push_back({d.id,d.name,read_pad(d.ref,d.elements)});
  std::sort(pads.begin(),pads.end(),[](const auto& a,const auto& b){return a.id<b.id;});
  // An ambiguous real identity should not send data to an arbitrary owner.
  std::set<std::string> duplicates;
  for (std::size_t i = 1; i < pads.size(); ++i)
    if (pads[i-1].id == pads[i].id) duplicates.insert(pads[i].id);
  pads.erase(std::remove_if(pads.begin(),pads.end(),[&](const auto& p){
    return duplicates.count(p.id) != 0;
  }),pads.end());
  s.snapshot = std::move(pads);
}

bool mac_host_pad_id_valid(const std::string& id) {
  return !id.empty() && id.size() <= 64 && id.find_first_not_of(
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos;
}
Status MacHostPads::set_fixture(const std::string& records) {
  if (!impl_->fixture) return {Status::Unsupported,"Host pad fixture is not enabled"};
  const auto rows = split(records,',');
  if (rows.size() > 16) return {Status::InvalidArgument,"Too many host pad fixtures"};
  std::vector<MacHostPad> result;
  std::set<std::string> seen;
  for (const auto& row : rows) {
    const auto fields = split(row,':');
    if (fields.size() != 4 || !mac_host_pad_id_valid(fields[0]) ||
        fields[0] == "auto" || fields[0] == "off" || !seen.insert(fields[0]).second)
      return {Status::InvalidArgument,"Expected unique id:x:y:buttons records"};
    MacJoystickEvent e;
    e.connected = true;
    try {
      const auto number = [&](std::size_t i,int low,int high) {
        std::size_t consumed = 0;
        const int val = std::stoi(fields[i],&consumed);
        if (consumed != fields[i].size() || val < low || val > high)
          throw std::out_of_range("fixture");
        return val;
      };
      e.axis_x = number(1,-32768,32767);
      e.axis_y = number(2,-32768,32767);
      e.buttons = static_cast<std::uint32_t>(number(3,0,15));
    } catch (const std::exception&) {
      return {Status::InvalidArgument,"Invalid host pad fixture axis or buttons"};
    }
    result.push_back({fields[0],fields[0],e});
  }
  std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.id<b.id;});
  impl_->snapshot = std::move(result);
  return {};
}

bool mac_pad_assignments_parse(const std::string& text, std::size_t ports,
                               std::vector<std::string>* out) {
  auto items = split(text,',');
  if (items.size() != ports) return false;
  std::set<std::string> used;
  for (const auto& item : items) {
    if (!mac_host_pad_id_valid(item)) return false;
    if (item != "off" && item != "auto" && !used.insert(item).second) return false;
  }
  *out = std::move(items);
  return true;
}
std::string mac_pad_assignments_text(const std::vector<std::string>& items) {
  std::string text;
  for (const auto& item : items) {
    if (!text.empty()) text += ',';
    text += item;
  }
  return text;
}
std::vector<std::string> mac_pad_resolve(const std::vector<std::string>& items,
                                         const std::vector<MacHostPad>& pads) {
  const auto present = [&](const auto& id) {
    return std::any_of(pads.begin(),pads.end(),[&](const auto& pad){return pad.id==id;});
  };
  std::vector<std::string> resolved(items.size());
  std::set<std::string> claimed;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto& id = items[i];
    if (id != "off" && id != "auto" && present(id) && claimed.insert(id).second)
      resolved[i] = id;
  }
  for (std::size_t i = 0; i < items.size(); ++i) if (items[i] == "auto") {
    for (const auto& pad : pads)
      if (claimed.insert(pad.id).second) { resolved[i] = pad.id; break; }
  }
  return resolved;
}

} // namespace neo::mac
