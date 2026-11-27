#include "mac_vm_x1.hpp"

#include "mac_core_bridge.hpp"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#include "vm/device.h"
#pragma clang diagnostic pop

#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <utility>

namespace neo::mac {
namespace {

// The name of the environment variable that holds the home directory of the
// core. The core builds the path of the ROM files of the machine from it.
constexpr const char* kRomHomeVariable = "NEO_CSCP_X1_ROM_HOME";

// Core EMU::save_state header version (src/emu.cpp:3078) and end sentinel.
constexpr std::uint32_t kCoreStateVersion = 3u;
constexpr std::int32_t kCoreStateEndSentinel = -1;

Status invalid(const char* detail) { return Status{Status::InvalidArgument, detail}; }

Status validate_core_state_envelope(const std::string& file_path) {
  FILEIO fio;
  if (!fio.Fopen(file_path.c_str(), FILEIO_READ_BINARY)) {
    return Status{Status::Unavailable, "failed to open state file for validation"};
  }
  const long length = fio.FileLength();
  if (length < 8) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "state file is shorter than 8 bytes"};
  }
  const std::uint32_t version = fio.FgetUint32();
  if (version != kCoreStateVersion) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "state file version mismatch"};
  }
  if (fio.Fseek(-4, FILEIO_SEEK_END) != 0) {
    fio.Fclose();
    return Status{Status::InvalidArgument, "failed to seek state file trailer"};
  }
  const std::int32_t sentinel = fio.FgetInt32_LE();
  fio.Fclose();
  if (sentinel != kCoreStateEndSentinel) {
    return Status{Status::InvalidArgument, "state file end-of-state sentinel mismatch"};
  }
  return Status{};
}

} // namespace

struct MacX1Vm::Impl {
  std::unique_ptr<EMU> emu;
  OSD* osd = nullptr;
  ByteBuffer snapshot{};
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t sequence = 0;
  std::uint64_t steps = 0;
  std::string device{};
};

MacX1Vm::MacX1Vm() : impl_(new Impl()) {}

MacX1Vm::~MacX1Vm() = default;

Result<std::unique_ptr<IMacVm>> MacX1Vm::create(const MacX1VmOptions& options) {
  std::string home = options.rom_home;
  if (home.empty()) {
    const char* environment = std::getenv(kRomHomeVariable);
    if (environment != nullptr && environment[0] != '\0') home = environment;
    else home = ".";
  }
  if (home.back() != '/') home.push_back('/');

  // The core looks for the ROM files of the machine below the home directory
  // of the port.
  cpp_homedir = home;
  my_procname.clear();

  initialize_config();

  std::unique_ptr<MacX1Vm> vm(new MacX1Vm());
  vm->impl_->emu.reset(new EMU());
  vm->impl_->osd = vm->impl_->emu->get_osd();
  if (vm->impl_->osd == nullptr) {
    return Result<std::unique_ptr<IMacVm>>{
        Status{Status::Unsupported, "the core VM has no OSD to draw into"},
        std::nullopt};
  }
  vm->impl_->device = vm->impl_->emu->get_vm()->device_name();
  vm->impl_->width = static_cast<std::uint32_t>(vm->impl_->osd->screen_width());
  vm->impl_->height = static_cast<std::uint32_t>(vm->impl_->osd->screen_height());
  vm->impl_->snapshot.assign(
      static_cast<std::size_t>(vm->impl_->width) * vm->impl_->height * 4, 0);
  return Result<std::unique_ptr<IMacVm>>{Status{},
                                          std::unique_ptr<IMacVm>(vm.release())};
}

Status MacX1Vm::refresh_snapshot() {
  if (impl_->osd == nullptr) {
    return invalid("the core X1 VM has no OSD");
  }
  const std::uint32_t width = static_cast<std::uint32_t>(impl_->osd->screen_width());
  const std::uint32_t height = static_cast<std::uint32_t>(impl_->osd->screen_height());
  const scrntype_t* source = impl_->osd->screen_buffer();
  if (width == 0 || height == 0 || source == nullptr) {
    return Status{Status::Unsupported, "the core VM has no framebuffer yet"};
  }

  // The snapshot is the frame of the core in the pixel format of the render
  // abstraction: the channels are packed as 0xRRGGBBAA.
  impl_->snapshot.resize(static_cast<std::size_t>(width) * height * 4);
  for (std::size_t index = 0; index < static_cast<std::size_t>(width) * height; ++index) {
    const std::uint32_t pixel = source[index];
    impl_->snapshot[index * 4 + 0] = static_cast<std::uint8_t>((pixel >> 16) & 0xff);
    impl_->snapshot[index * 4 + 1] = static_cast<std::uint8_t>((pixel >> 8) & 0xff);
    impl_->snapshot[index * 4 + 2] = static_cast<std::uint8_t>(pixel & 0xff);
    impl_->snapshot[index * 4 + 3] = 0xff;
  }
  impl_->width = width;
  impl_->height = height;
  ++impl_->sequence;
  return Status{};
}

Status MacX1Vm::step() {
  if (impl_->emu == nullptr || impl_->osd == nullptr) {
    return invalid("the core X1 VM is not built");
  }

  // The core is driven by one frame, then the frame is drawn into the
  // framebuffer of the OSD of the port.
  impl_->emu->run();
  impl_->emu->draw_screen();

  const Status snapped = refresh_snapshot();
  if (!snapped.ok()) return snapped;
  ++impl_->steps;
  return Status{};
}

std::string MacX1Vm::state_config_name() const { return std::string(CONFIG_NAME); }

std::string MacX1Vm::default_state_file_path(int slot) const {
  if (impl_->emu == nullptr || slot < 0) return std::string();
#ifdef USE_STATE
  const _TCHAR* path = impl_->emu->state_file_path(slot);
  return path != nullptr ? std::string(path) : std::string();
#else
  (void)slot;
  return std::string();
#endif
}

Status MacX1Vm::save_state_to_file(const std::string& file_path) {
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  if (file_path.empty()) return invalid("the state file path is empty");
#ifdef USE_STATE
  impl_->emu->save_state(file_path.c_str());
  struct stat st {};
  if (::stat(file_path.c_str(), &st) != 0 || st.st_size < 8) {
    return Status{Status::Unavailable, "core EMU::save_state did not produce a valid state file"};
  }
  return validate_core_state_envelope(file_path);
#else
  return Status{Status::Unsupported, "the core VM was built without USE_STATE"};
#endif
}

Status MacX1Vm::load_state_from_file(const std::string& file_path) {
  if (impl_->emu == nullptr) return invalid("the core X1 VM is not built");
  if (file_path.empty()) return invalid("the state file path is empty");
#ifdef USE_STATE
  if (!FILEIO::IsFileExisting(file_path.c_str())) {
    return Status{Status::Unavailable, "the state file does not exist"};
  }
  const Status envelope = validate_core_state_envelope(file_path);
  if (!envelope.ok()) return envelope;

  // Ensure non-serialized transient display parameters in core devices (such as
  // DISPLAY::vt_ofs, which is initialized on the first event_frame() rather than
  // in DISPLAY::reset()) are populated before load_state + draw_screen on a
  // freshly constructed VM that has not stepped yet.
  if (impl_->steps == 0) {
    impl_->emu->run();
  }

  impl_->emu->load_state(file_path.c_str());
  impl_->osd = impl_->emu->get_osd();
  if (impl_->emu->get_vm() != nullptr) {
    impl_->device = impl_->emu->get_vm()->device_name();
  }

  // Re-rasterize all display scanlines from the restored VRAM/CRTC state
  // without advancing CPU clocks (using core's debugger-redraw path).
  const bool prev_waiting = impl_->emu->now_waiting_in_debugger;
  impl_->emu->now_waiting_in_debugger = true;
  impl_->emu->draw_screen();
  impl_->emu->now_waiting_in_debugger = prev_waiting;
  return refresh_snapshot();
#else
  return Status{Status::Unsupported, "the core VM was built without USE_STATE"};
#endif
}

std::uint32_t MacX1Vm::main_cpu_pc() const {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return 0;
  DEVICE* cpu = impl_->emu->get_vm()->get_cpu(0);
  return cpu != nullptr ? cpu->get_pc() : 0;
}

std::uint32_t MacX1Vm::event_clock() const {
  if (impl_->emu == nullptr || impl_->emu->get_vm() == nullptr) return 0;
  DEVICE* cpu = impl_->emu->get_vm()->get_cpu(0);
  return cpu != nullptr ? cpu->get_current_clock() : 0;
}

Result<ScreenGeometry> MacX1Vm::query_geometry() const {
  if (impl_->osd == nullptr) {
    return Result<ScreenGeometry>{
        Status{Status::Unsupported, "the core VM has no OSD to draw into"},
        std::nullopt};
  }
  const std::uint32_t width = static_cast<std::uint32_t>(impl_->osd->screen_width());
  const std::uint32_t height = static_cast<std::uint32_t>(impl_->osd->screen_height());
  if (width == 0 || height == 0) {
    return Result<ScreenGeometry>{
        Status{Status::Unsupported, "the core VM has no framebuffer yet"},
        std::nullopt};
  }
  ScreenGeometry geometry;
  geometry.screen_width = width;
  geometry.screen_height = height;
  geometry.window_width = static_cast<std::uint32_t>(impl_->osd->get_vm_window_width());
  geometry.window_height = static_cast<std::uint32_t>(impl_->osd->get_vm_window_height());
  geometry.window_width_aspect =
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_width_aspect());
  geometry.window_height_aspect =
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_height_aspect());
  return Result<ScreenGeometry>{Status{}, geometry};
}

Status MacX1Vm::copy_rows(int first_row, int row_count, ByteBuffer* out) const {
  if (out == nullptr) return invalid("the row destination is missing");
  if (first_row < 0 || row_count < 0) return invalid("the row range is negative");
  if (impl_->width == 0 || impl_->height == 0) {
    return Status{Status::Unsupported, "the core VM has not produced a frame yet"};
  }
  const std::uint64_t last = static_cast<std::uint64_t>(first_row) + row_count;
  if (last > impl_->height) return invalid("the row range is outside of the frame");
  const std::size_t stride = static_cast<std::size_t>(impl_->width) * 4;
  const std::size_t begin = static_cast<std::size_t>(first_row) * stride;
  const std::size_t end = static_cast<std::size_t>(last) * stride;
  out->assign(impl_->snapshot.begin() + begin, impl_->snapshot.begin() + end);
  return Status{};
}

PixelFormat MacX1Vm::native_format() const { return PixelFormat::Rgba8888; }

Result<FramePacket> MacX1Vm::frame() const {
  if (impl_->width == 0 || impl_->height == 0) {
    return Result<FramePacket>{
        Status{Status::Unsupported, "the core VM has not produced a frame yet"},
        std::nullopt};
  }
  FramePacket packet;
  auto lease = std::make_shared<FrameLease>();
  lease->storage = std::make_shared<const ByteBuffer>(impl_->snapshot);
  lease->format = PixelFormat::Rgba8888;
  lease->width = impl_->width;
  lease->height = impl_->height;
  lease->stride_bytes = impl_->width * 4;
  lease->pixel_aspect = Rational{
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_width_aspect()),
      static_cast<std::uint32_t>(impl_->osd->get_vm_window_height_aspect())};
  lease->sequence = impl_->sequence;
  packet.vm_frame = lease;
  return Result<FramePacket>{Status{}, packet};
}

std::uint64_t MacX1Vm::layout_generation() const { return 0; }

std::uint64_t MacX1Vm::frame_sequence() const { return impl_->sequence; }

std::uint32_t MacX1Vm::frame_interval() const {
  if (impl_->emu == nullptr) return 0;
  const int interval = impl_->emu->get_frame_interval();
  return interval > 0 ? static_cast<std::uint32_t>(interval) : 0;
}

std::uint32_t MacX1Vm::frame_rate() const {
  if (impl_->emu == nullptr) return 0;
  const double rate = impl_->emu->get_frame_rate();
  return rate > 0.0 ? static_cast<std::uint32_t>(rate) : 0;
}

std::uint64_t MacX1Vm::step_count() const { return impl_->steps; }

const std::string& MacX1Vm::device_name() const { return impl_->device; }

namespace {

MacX1VmOptions& registered_options() {
  static MacX1VmOptions options;
  return options;
}

bool& registered() {
  static bool value = false;
  return value;
}

} // namespace

void register_mac_vm_x1_backend(const MacX1VmOptions& options) {
  registered_options() = options;
  register_mac_vm_factory([options]() { return MacX1Vm::create(options); });
  registered() = true;
}

void clear_mac_vm_x1_backend() {
  if (!registered()) return;
  clear_mac_vm_factory();
  registered() = false;
}

namespace {

// The backend registers itself when the module is loaded, so the shell of the
// Mac version finds the core VM through the registry without knowing the
// machine.
struct Registrar {
  Registrar() { register_mac_vm_x1_backend(); }
};

const Registrar g_registrar;

} // namespace

} // namespace neo::mac
