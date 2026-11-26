#include "osd_screen.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }
Status ok() { return Status{}; }

std::uint64_t now_ns() {
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(since).count());
}

// Bytes per pixel of a VM pixel encoding. The legacy ARGB value format is an
// array of numbers, but its storage size is still four bytes per pixel.
std::uint32_t bytes_per_pixel(PixelFormat format) {
  if (format == PixelFormat::Rgb565LE || format == PixelFormat::Rgb555LE) return 2;
  if (format == PixelFormat::LegacyArgb8888Value || format == PixelFormat::Rgba8888) return 4;
  return 0;
}

bool supported_format(PixelFormat format) { return bytes_per_pixel(format) != 0; }

} // namespace

MacScreen::~MacScreen() { release(); }

Status MacScreen::initialize(const ScreenConfig& config) {
  if (initialized_) return status(Status::InvalidArgument, "screen layer is already initialized");
  if (config.source == nullptr) return status(Status::InvalidArgument, "the frame source is missing");
  if (config.backend == nullptr) return status(Status::InvalidArgument, "the render backend is missing");
  if (config.surface == nullptr) return status(Status::InvalidArgument, "the surface port is missing");
  if (config.host_window_width == 0 || config.host_window_height == 0)
    return status(Status::InvalidArgument, "the host window size is zero");
  config_ = config;
  if (config_.borrowed_metrics) {
    metrics_ = *config_.borrowed_metrics;
    generation_ = metrics_.generation;
    backend_open_ = true;
  }
  initialized_ = true;
  return ok();
}

Status MacScreen::release() {
  if (!initialized_) return ok();
  const Status closed = backend_open_ && !config_.borrowed_metrics ? config_.backend->close() : ok();
  backend_open_ = false;
  initialized_ = false;
  config_ = {};
  return closed;
}

Status MacScreen::adopt_core_screen_size(int screen_width, int screen_height, int window_width,
                                         int window_height, int window_width_aspect, int window_height_aspect) {
  if (screen_width < 0 || screen_height < 0)
    return status(Status::InvalidArgument, "the screen size is negative");
  // -1 is the core's "keep the current value" sentinel for the window sizes.
  if (window_width < -1 || window_height < -1 || window_width_aspect < -1 || window_height_aspect < -1)
    return status(Status::InvalidArgument, "the window size is negative");
  if (screen_width == 0 || screen_height == 0)
    return status(Status::InvalidArgument, "the screen size is zero");
  if (geometry_.screen_width != static_cast<std::uint32_t>(screen_width) ||
      geometry_.screen_height != static_cast<std::uint32_t>(screen_height)) {
    geometry_.screen_width = static_cast<std::uint32_t>(screen_width);
    geometry_.screen_height = static_cast<std::uint32_t>(screen_height);
    if (window_width == -1) window_width = screen_width;
    if (window_height == -1) window_height = screen_height;
    if (window_width_aspect == -1) window_width_aspect = window_width;
    if (window_height_aspect == -1) window_height_aspect = window_height;
    geometry_.window_width = static_cast<std::uint32_t>(window_width);
    geometry_.window_height = static_cast<std::uint32_t>(window_height);
    geometry_.window_width_aspect = static_cast<std::uint32_t>(window_width_aspect);
    geometry_.window_height_aspect = static_cast<std::uint32_t>(window_height_aspect);
  }
  return ok();
}

Status MacScreen::set_vm_screen_size(int screen_width, int screen_height, int window_width,
                                      int window_height, int window_width_aspect, int window_height_aspect) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  return adopt_core_screen_size(screen_width, screen_height, window_width, window_height,
                                window_width_aspect, window_height_aspect);
}

Status MacScreen::set_host_window_size(int window_width, int window_height, WindowMode mode) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  if (window_width == -1 && window_height == -1) {
    config_.mode = mode;
    return ok();
  }
  if (window_width <= 0 || window_height <= 0)
    return status(Status::InvalidArgument, "the host window size is not positive");
  config_.host_window_width = static_cast<std::uint32_t>(window_width);
  config_.host_window_height = static_cast<std::uint32_t>(window_height);
  config_.mode = mode;
  return ok();
}

Status MacScreen::adopt_source_geometry(const ScreenGeometry& source) {
  if (source.screen_width == 0 || source.screen_height == 0)
    return status(Status::InvalidArgument, "the VM framebuffer has no size");
  const bool size_changed = geometry_.screen_width != source.screen_width ||
                             geometry_.screen_height != source.screen_height;
  geometry_.screen_width = source.screen_width;
  geometry_.screen_height = source.screen_height;
  if (size_changed) {
    geometry_.window_width = source.window_width != 0 ? source.window_width : source.screen_width;
    geometry_.window_height = source.window_height != 0 ? source.window_height : source.screen_height;
    geometry_.window_width_aspect = source.window_width_aspect != 0 ? source.window_width_aspect : geometry_.window_width;
    geometry_.window_height_aspect = source.window_height_aspect != 0 ? source.window_height_aspect : geometry_.window_height;
  }
  return ok();
}

Status MacScreen::compute_draw_size(std::uint32_t* width, std::uint32_t* height) const {
  if (config_.mode == WindowMode::Window) {
    *width = config_.host_window_width;
    *height = config_.host_window_height;
  } else {
    const std::uint32_t tmp_width = geometry_.window_width;
    const std::uint32_t tmp_height = geometry_.window_height;
    const std::uint32_t tmp_width_aspect = geometry_.window_width_aspect;
    const std::uint32_t tmp_height_aspect = geometry_.window_height_aspect;
    if (tmp_width == 0 || tmp_height == 0)
      return status(Status::InvalidArgument, "the window size is zero");
    switch (config_.fullscreen_stretch) {
      case FullscreenStretch::DotByDot: {
        const std::uint32_t pow_x = config_.host_window_width / tmp_width;
        const std::uint32_t pow_y = config_.host_window_height / tmp_height;
        std::uint32_t pow = 1;
        if (pow_y >= pow_x && pow_x > 1) pow = pow_x;
        else if (pow_x >= pow_y && pow_y > 1) pow = pow_y;
        *width = tmp_width * pow;
        *height = tmp_height * pow;
        break;
      }
      case FullscreenStretch::Stretch: {
        *width = (config_.host_window_height * tmp_width) / tmp_height;
        *height = config_.host_window_height;
        if (*width > config_.host_window_width) {
          *width = config_.host_window_width;
          *height = (config_.host_window_width * tmp_height) / tmp_width;
        }
        break;
      }
      case FullscreenStretch::StretchAspect: {
        *width = (config_.host_window_height * tmp_width_aspect) / tmp_height_aspect;
        *height = config_.host_window_height;
        if (*width > config_.host_window_width) {
          *width = config_.host_window_width;
          *height = (config_.host_window_width * tmp_height_aspect) / tmp_width_aspect;
        }
        break;
      }
      case FullscreenStretch::Fill: {
        *width = config_.host_window_width;
        *height = config_.host_window_height;
        break;
      }
    }
  }
  if (*width == 0 || *height == 0) return status(Status::InvalidArgument, "the presented size is zero");
  return ok();
}

Status MacScreen::reopen_backend() {
  std::uint32_t draw_width = 0, draw_height = 0;
  const auto sized = compute_draw_size(&draw_width, &draw_height);
  if (!sized.ok()) return sized;
  if (backend_open_) {
    const auto closed = config_.backend->close();
    if (!closed.ok()) return closed;
    backend_open_ = false;
  }
  ++generation_;
  metrics_ = SurfaceMetrics{};
  metrics_.width_px = draw_width;
  metrics_.height_px = draw_height;
  metrics_.logical_scale = Rational{draw_width, geometry_.screen_width};
  metrics_.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(draw_width), static_cast<std::int32_t>(draw_height)};
  metrics_.orientation = config_.orientation;
  metrics_.generation = generation_;
  const auto opened = config_.backend->open(*config_.surface, metrics_, generation_);
  if (!opened.ok()) return opened;
  backend_open_ = true;
  return ok();
}

Status MacScreen::build_frame(std::shared_ptr<const ByteBuffer>* storage, FrameLease* lease) {
  const auto format = config_.source->native_format();
  if (!supported_format(format)) return status(Status::UnsupportedFormat, "the VM pixel format is not supported");
  const std::uint32_t stride = geometry_.screen_width * bytes_per_pixel(format);
  if (stride == 0) return status(Status::InvalidArgument, "the framebuffer stride is zero");
  ByteBuffer rows;
  const auto copied = config_.source->copy_rows(0, static_cast<int>(geometry_.screen_height), &rows);
  if (!copied.ok()) return copied;
  const std::size_t required = static_cast<std::size_t>(stride) * geometry_.screen_height;
  if (rows.size() < required) return status(Status::InvalidArgument, "the copied frame is shorter than the framebuffer");
  auto buffer = std::make_shared<ByteBuffer>(std::move(rows));
  lease->storage = buffer;
  lease->format = format;
  lease->width = geometry_.screen_width;
  lease->height = geometry_.screen_height;
  lease->stride_bytes = stride;
  lease->pixel_aspect = Rational{geometry_.window_width_aspect, geometry_.window_height_aspect};
  lease->sequence = ++sequence_;
  lease->emulation_timestamp_ns = now_ns();
  *storage = buffer;
  return ok();
}

Status MacScreen::draw_screen() {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  const auto queried = config_.source->query_geometry();
  if (!queried.status.ok() || !queried.value.has_value()) return queried.status;
  const auto adopted = adopt_source_geometry(*queried.value);
  if (!adopted.ok()) return adopted;

  std::uint32_t draw_width = 0, draw_height = 0;
  const auto sized = compute_draw_size(&draw_width, &draw_height);
  if (!sized.ok()) return sized;
  const bool surface_changed = !backend_open_ || metrics_.width_px != draw_width ||
                               metrics_.height_px != draw_height;
  if (surface_changed) {
    if (config_.borrowed_metrics) {
      return status(Status::InvalidArgument, "the screen size differs from the switched surface");
    }
    const auto opened = reopen_backend();
    if (!opened.ok()) return opened;
  }

  std::shared_ptr<const ByteBuffer> storage;
  FrameLease lease;
  const auto built = build_frame(&storage, &lease);
  if (!built.ok()) return built;

  FramePacket packet;
  packet.vm_frame = std::make_shared<const FrameLease>(lease);
  packet.metrics = metrics_;
  // The GUI of the port is drawn over the frame of the VM: the menu of the
  // emulator is a drawing object of the software window system, not a native
  // control of the window.  The provider is called here, after the backend is
  // open, so the textures of the GUI can be uploaded.
  if (config_.gui_provider) {
    auto gui = config_.gui_provider(metrics_.generation);
    if (!gui.status.ok()) return gui.status;
    if (gui.value.has_value()) packet.gui = *gui.value;
  }
  const auto token = config_.backend->render(packet);
  if (!token.status.ok()) return token.status;
  const auto presented = config_.backend->present(*token.value);
  if (!presented.ok()) return presented;
  ++presented_frames_;
  return ok();
}

Result<SurfaceMetrics> MacScreen::metrics() const {
  if (!backend_open_) return Result<SurfaceMetrics>{status(Status::NoSurface, "no surface is open"), std::nullopt};
  return Result<SurfaceMetrics>{ok(), metrics_};
}

Status MacScreen::draw_size(std::uint32_t* width, std::uint32_t* height) const {
  if (width == nullptr || height == nullptr) {
    return status(Status::InvalidArgument, "the size output is missing");
  }
  return compute_draw_size(width, height);
}

Status MacScreen::adopt_render_path(IRenderBackend* backend, ISurfacePort* surface,
                                     const SurfaceMetrics& metrics) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  if (backend == nullptr || surface == nullptr) {
    return status(Status::InvalidArgument, "the render path is incomplete");
  }
  if (metrics.width_px == 0 || metrics.height_px == 0) {
    return status(Status::InvalidArgument, "the metrics of the render path are empty");
  }
  // The backend of the path is already open on the surface of the path, so it
  // is not opened again here. The owner closes previously adopted paths.
  if (backend_open_ && !config_.borrowed_metrics && config_.backend != backend) {
    const auto closed = config_.backend->close();
    backend_open_ = false;
    if (!closed.ok()) return closed;
  }
  config_.backend = backend;
  config_.surface = surface;
  config_.borrowed_metrics = metrics;
  metrics_ = metrics;
  generation_ = metrics.generation;
  backend_open_ = true;
  return ok();
}

Result<TextureKey> MacScreen::upload_texture(const ImageView& image) {
  if (!initialized_) {
    return Result<TextureKey>{status(Status::InvalidArgument, "screen layer is not initialized"),
                               std::nullopt};
  }
  if (!backend_open_ || config_.backend == nullptr) {
    return Result<TextureKey>{status(Status::NoSurface, "no backend is open"), std::nullopt};
  }
  return config_.backend->upload(image);
}

void MacScreen::detach_render_path(const IRenderBackend* backend) {
  if (config_.borrowed_metrics && config_.backend == backend) release();
}

} // namespace neo::mac
