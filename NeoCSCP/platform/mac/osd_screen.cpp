#include "osd_screen.hpp"

#include "render/pixel.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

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

bool layout_policy_is_uninitialized(const LayoutPolicy& p) {
  return p.digest.empty() && p.top_margin == 0 && p.bottom_margin == 0 &&
         p.vertical_system_icon == 0 && p.horizontal_system_icon == 0 &&
         p.vertical_media_icon == 0 && p.horizontal_media_icon == 0 &&
         p.seekbar.height == 0;
}

Result<ByteBuffer> canonicalize_vm_frame_rgba8(const FrameLease& lease) {
  if (!lease.storage) {
    return {status(Status::InvalidArgument, "the VM frame storage is absent"), std::nullopt};
  }
  const ImageView view{lease.format, lease.width, lease.height, lease.stride_bytes,
                       Bytes{lease.storage->data(), lease.storage->size()}};
  if (lease.format == PixelFormat::Rgb565LE || lease.format == PixelFormat::Rgb555LE) {
    return pixel::convert_little_endian(view);
  }
  if (lease.format == PixelFormat::LegacyArgb8888Value) {
    if (lease.storage->size() % sizeof(std::uint32_t) != 0 ||
        lease.stride_bytes % sizeof(std::uint32_t) != 0) {
      return {status(Status::InvalidArgument, "legacy VM frame is not aligned to uint32"),
              std::nullopt};
    }
    const std::size_t count = lease.storage->size() / sizeof(std::uint32_t);
    std::vector<std::uint32_t> values(count);
    std::memcpy(values.data(), lease.storage->data(), count * sizeof(std::uint32_t));
    return pixel::convert_legacy_argb8888_values(
        values.data(), count, lease.width, lease.height,
        lease.stride_bytes / static_cast<std::uint32_t>(sizeof(std::uint32_t)));
  }
  if (lease.format != PixelFormat::Rgba8888) {
    return {status(Status::UnsupportedFormat, "unsupported VM pixel format"), std::nullopt};
  }
  const std::size_t row_bytes = static_cast<std::size_t>(lease.width) * 4u;
  if (lease.stride_bytes < row_bytes ||
      lease.storage->size() < static_cast<std::size_t>(lease.height) * lease.stride_bytes) {
    return {status(Status::InvalidArgument, "malformed Rgba8888 VM frame"), std::nullopt};
  }
  ByteBuffer out(row_bytes * lease.height);
  for (std::uint32_t y = 0; y < lease.height; ++y) {
    std::memcpy(out.data() + static_cast<std::size_t>(y) * row_bytes,
                lease.storage->data() + static_cast<std::size_t>(y) * lease.stride_bytes,
                row_bytes);
  }
  return {ok(), std::move(out)};
}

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
  if (config_.apply_layout) {
    if (layout_policy_is_uninitialized(config_.layout_policy)) {
      config_.layout_policy = make_default_layout_policy();
    }
    const Status valid_policy = validate_layout_policy(config_.layout_policy);
    if (!valid_policy.ok()) {
      config_ = {};
      return valid_policy;
    }
    const auto valid_cv = parse_color_vision_mode(config_.filter_settings.color_vision);
    if (!valid_cv.status.ok()) {
      config_ = {};
      return valid_cv.status;
    }
  }
  layout_controller_ = MacLayoutController{};
  backend_capabilities_ = Capabilities{};
  effective_filters_ = FilterSelection{};
  last_layout_status_ = ok();

  if (config_.borrowed_metrics) {
    metrics_ = *config_.borrowed_metrics;
    generation_ = metrics_.generation;
    backend_open_ = true;
    (void)refresh_backend_capabilities();
  }
  dirty_ = true;
  has_last_visual_hash_ = false;
  last_visual_hash_ = 0;
  last_presented_generation_ = 0;
  idle_skipped_presents_ = 0;
  last_draw_timings_ = {};
  initialized_ = true;
  return ok();
}

Status MacScreen::release() {
  if (!initialized_) return ok();
  const Status closed = backend_open_ && !config_.borrowed_metrics ? config_.backend->close() : ok();
  backend_open_ = false;
  initialized_ = false;
  dirty_ = true;
  has_last_visual_hash_ = false;
  last_visual_hash_ = 0;
  last_presented_generation_ = 0;
  config_ = {};
  layout_controller_ = MacLayoutController{};
  backend_capabilities_ = Capabilities{};
  effective_filters_ = FilterSelection{};
  last_layout_status_ = ok();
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
  dirty_ = true;
  return adopt_core_screen_size(screen_width, screen_height, window_width, window_height,
                                window_width_aspect, window_height_aspect);
}

Status MacScreen::set_host_window_size(int window_width, int window_height, WindowMode mode) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  if (window_width == -1 && window_height == -1) {
    config_.mode = mode;
    dirty_ = true;
    return ok();
  }
  if (window_width <= 0 || window_height <= 0)
    return status(Status::InvalidArgument, "the host window size is not positive");
  config_.host_window_width = static_cast<std::uint32_t>(window_width);
  config_.host_window_height = static_cast<std::uint32_t>(window_height);
  config_.mode = mode;
  dirty_ = true;
  return ok();
}

Status MacScreen::set_host_window_points(std::uint32_t width_pt, std::uint32_t height_pt,
                                         std::uint32_t retina_scale, WindowMode mode) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  if (width_pt == 0 || height_pt == 0 || retina_scale == 0) {
    return status(Status::InvalidArgument, "window points and retina scale must be positive");
  }
  const std::uint64_t width_px = static_cast<std::uint64_t>(width_pt) * retina_scale;
  const std::uint64_t height_px = static_cast<std::uint64_t>(height_pt) * retina_scale;
  if (width_px > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()) ||
      height_px > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
    return status(Status::InvalidArgument, "surface dimensions overflow int32");
  }
  config_.surface_policy.retina_scale = retina_scale;
  config_.host_window_width = static_cast<std::uint32_t>(width_px);
  config_.host_window_height = static_cast<std::uint32_t>(height_px);
  config_.mode = mode;
  dirty_ = true;
  return ok();
}

Status MacScreen::set_layout_policy(const LayoutPolicy& policy) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  const Status valid = validate_layout_policy(policy);
  if (!valid.ok()) return valid;
  config_.layout_policy = policy;
  if (config_.layout_policy.digest.empty()) {
    config_.layout_policy.digest = layout_policy_digest(config_.layout_policy);
  }
  dirty_ = true;
  return ok();
}

Status MacScreen::set_surface_policy(const MacSurfacePolicy& policy) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  if (policy.retina_scale == 0) {
    return status(Status::InvalidArgument, "retina scale must be positive");
  }
  config_.surface_policy = policy;
  dirty_ = true;
  return ok();
}

Status MacScreen::set_filter_settings(const FilterSettings& settings) {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  const auto valid_cv = parse_color_vision_mode(settings.color_vision);
  if (!valid_cv.status.ok()) return valid_cv.status;
  config_.filter_settings = settings;
  if (backend_open_) {
    const auto negotiated = negotiate_mac_filters(config_.filter_settings, backend_capabilities_);
    if (!negotiated.status.ok()) return negotiated.status;
    if (negotiated.value.has_value()) effective_filters_ = *negotiated.value;
  }
  dirty_ = true;
  return ok();
}

void MacScreen::set_progress(bool visible, std::uint32_t percent) {
  if (config_.progress_visible != visible || config_.progress_percent != percent) {
    config_.progress_visible = visible;
    config_.progress_percent = percent;
    dirty_ = true;
  }
}

void MacScreen::set_icon_counts(std::uint32_t file_count, std::uint32_t system_count) {
  if (config_.file_icon_count != file_count || config_.system_icon_count != system_count) {
    config_.file_icon_count = file_count;
    config_.system_icon_count = system_count;
    dirty_ = true;
  }
}

void MacScreen::set_frame_composer(MacFrameComposer composer) {
  config_.frame_composer = std::move(composer);
  dirty_ = true;
}

Result<std::shared_ptr<const MacLayoutState>> MacScreen::update_layout() {
  if (!initialized_) {
    return {status(Status::InvalidArgument, "screen layer is not initialized"), std::nullopt};
  }
  if (geometry_.screen_width == 0 || geometry_.screen_height == 0) {
    const auto queried = config_.source->query_geometry();
    if (!queried.status.ok() || !queried.value.has_value()) {
      return {queried.status, std::nullopt};
    }
    const auto adopted = adopt_source_geometry(*queried.value);
    if (!adopted.ok()) return {adopted, std::nullopt};
  }
  std::uint32_t draw_width = 0, draw_height = 0;
  const auto sized = compute_draw_size(&draw_width, &draw_height);
  if (!sized.ok()) return {sized, std::nullopt};
  auto updated = layout_controller_.update_px(
      draw_width, draw_height, geometry_.screen_width, geometry_.screen_height,
      config_.layout_policy, config_.surface_policy,
      config_.file_icon_count, config_.system_icon_count);
  last_layout_status_ = updated.status;
  return updated;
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
  // When borrowed_metrics is active (switched render chain), the surface size
  // is owned by the host window/chain; stretch mode is applied to the VM quad
  // destination rect inside the surface rather than resizing the surface.
  if (config_.mode == WindowMode::Window || config_.borrowed_metrics.has_value()) {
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

Rect compute_stretched_vm_rect(const Rect& available,
                               std::uint32_t window_w, std::uint32_t window_h,
                               std::uint32_t aspect_w, std::uint32_t aspect_h,
                               FullscreenStretch mode) {
  if (available.width <= 0 || available.height <= 0) return available;
  const std::uint32_t avail_w = static_cast<std::uint32_t>(available.width);
  const std::uint32_t avail_h = static_cast<std::uint32_t>(available.height);
  if (window_w == 0 || window_h == 0) return available;
  if (aspect_w == 0) aspect_w = window_w;
  if (aspect_h == 0) aspect_h = window_h;

  std::uint32_t out_w = avail_w;
  std::uint32_t out_h = avail_h;
  switch (mode) {
    case FullscreenStretch::DotByDot: {
      const std::uint32_t pow_x = avail_w / window_w;
      const std::uint32_t pow_y = avail_h / window_h;
      if (pow_x >= 1 && pow_y >= 1) {
        const std::uint32_t pow = (pow_x < pow_y) ? pow_x : pow_y;
        out_w = window_w * pow;
        out_h = window_h * pow;
      } else {
        // Available area is smaller than 1x: fall back to aspect-preserving fit.
        out_w = (avail_h * window_w) / window_h;
        out_h = avail_h;
        if (out_w > avail_w) {
          out_w = avail_w;
          out_h = (avail_w * window_h) / window_w;
        }
      }
      break;
    }
    case FullscreenStretch::Stretch: {
      out_w = (avail_h * window_w) / window_h;
      out_h = avail_h;
      if (out_w > avail_w) {
        out_w = avail_w;
        out_h = (avail_w * window_h) / window_w;
      }
      break;
    }
    case FullscreenStretch::StretchAspect: {
      out_w = (avail_h * aspect_w) / aspect_h;
      out_h = avail_h;
      if (out_w > avail_w) {
        out_w = avail_w;
        out_h = (avail_w * aspect_h) / aspect_w;
      }
      break;
    }
    case FullscreenStretch::Fill: {
      out_w = avail_w;
      out_h = avail_h;
      break;
    }
  }
  if (out_w == 0) out_w = 1;
  if (out_h == 0) out_h = 1;
  const std::int32_t dx = static_cast<std::int32_t>((avail_w - out_w) / 2u);
  const std::int32_t dy = static_cast<std::int32_t>((avail_h - out_h) / 2u);
  return Rect{available.x + dx, available.y + dy,
              static_cast<std::int32_t>(out_w),
              static_cast<std::int32_t>(out_h)};
}

Status MacScreen::refresh_backend_capabilities() {
  if (config_.backend == nullptr) return status(Status::NoSurface, "no backend is configured");
  const ProbeResult probed = config_.backend->probe(metrics_);
  backend_capabilities_ = probed.capabilities;
  const auto negotiated = negotiate_mac_filters(config_.filter_settings, backend_capabilities_);
  if (!negotiated.status.ok()) return negotiated.status;
  if (negotiated.value.has_value()) {
    effective_filters_ = *negotiated.value;
  }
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
  if (config_.surface_resizer) {
    const auto resized = config_.surface_resizer(draw_width, draw_height);
    if (!resized.ok()) return resized;
  }
  ++generation_;
  metrics_ = SurfaceMetrics{};
  metrics_.width_px = draw_width;
  metrics_.height_px = draw_height;
  metrics_.logical_scale = config_.apply_layout
                               ? Rational{config_.surface_policy.retina_scale, 1u}
                               : Rational{draw_width, geometry_.screen_width};
  metrics_.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(draw_width), static_cast<std::int32_t>(draw_height)};
  metrics_.orientation = config_.orientation;
  metrics_.generation = generation_;
  const auto opened = config_.backend->open(*config_.surface, metrics_, generation_);
  if (!opened.ok()) return opened;
  backend_open_ = true;
  return refresh_backend_capabilities();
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

Status MacScreen::draw_screen_with_layout(const FrameLease& lease,
                                          const std::shared_ptr<const MacLayoutState>& layout) {
  if (!layout) return status(Status::InvalidArgument, "missing layout snapshot");
  const auto negotiated = negotiate_mac_filters(config_.filter_settings, backend_capabilities_);
  if (!negotiated.status.ok() || !negotiated.value.has_value()) {
    return negotiated.status;
  }
  effective_filters_ = *negotiated.value;

  const auto cv_parsed = parse_color_vision_mode(effective_filters_.effective.color_vision);
  if (!cv_parsed.status.ok() || !cv_parsed.value.has_value()) {
    return cv_parsed.status;
  }
  const MacColorVisionMode cv_mode = *cv_parsed.value;

  // Color-vision application point for the VM framebuffer.
  ByteBuffer transformed_rgba;
  ImageView vm_upload_view{};
  if (cv_mode == MacColorVisionMode::C) {
    vm_upload_view = ImageView{lease.format, lease.width, lease.height, lease.stride_bytes,
                               Bytes{lease.storage->data(), lease.storage->size()}};
  } else {
    auto canonical = canonicalize_vm_frame_rgba8(lease);
    if (!canonical.status.ok() || !canonical.value.has_value()) {
      return canonical.status;
    }
    transformed_rgba = std::move(*canonical.value);
    const Status applied = apply_color_vision_rgba8(
        transformed_rgba.data(), lease.width, lease.height, lease.width * 4u, cv_mode);
    if (!applied.ok()) return applied;
    vm_upload_view = ImageView{PixelFormat::Rgba8888, lease.width, lease.height,
                               lease.width * 4u,
                               Bytes{transformed_rgba.data(), transformed_rgba.size()}};
  }

  const std::uint64_t t_upload0 = now_ns();
  const auto uploaded = config_.backend->upload(vm_upload_view);
  const std::uint64_t t_upload1 = now_ns();
  last_draw_timings_.upload_us = (t_upload1 - t_upload0) / 1000u;
  if (!uploaded.status.ok() || !uploaded.value.has_value()) {
    return uploaded.status.ok() ? status(Status::Unavailable, "VM texture upload returned no key")
                                : uploaded.status;
  }
  const TextureKey vm_texture = *uploaded.value;

  auto release_vm_texture = [&]() {
    (void)config_.backend->release_texture(vm_texture);
  };

  const std::uint64_t t_comp0 = now_ns();
  auto draw_list = std::make_shared<DrawList>();
  draw_list->layout_generation = metrics_.generation;

  if (config_.frame_composer) {
    auto composed = config_.frame_composer(
        metrics_.generation, metrics_, vm_texture, lease.width, lease.height,
        effective_filters_.effective.sampling, cv_mode,
        effective_filters_.effective.ui_color_vision);
    if (!composed.status.ok()) {
      release_vm_texture();
      return composed.status;
    }
    if (composed.value.has_value() && *composed.value) {
      draw_list->commands = (*composed.value)->commands;
    }
  } else {
    // z=1: VM screen quad at TEM-0033 vm_screen_rect with negotiated Nearest/Bilinear sampling.
    DrawCommand vm_cmd;
    vm_cmd.kind = DrawKind::Image;
    if (config_.fullscreen_stretch == FullscreenStretch::Stretch) {
      vm_cmd.destination = layout->vm_screen_rect;
    } else {
      const Rect available{
          layout->safe_rect_px.x,
          layout->safe_rect_px.y + static_cast<std::int32_t>(layout->top_offset_system),
          layout->safe_rect_px.width,
          std::max<std::int32_t>(
              1, layout->safe_rect_px.height -
                     static_cast<std::int32_t>(layout->top_offset_system) -
                     static_cast<std::int32_t>(layout->bottom_offset_system))};
      vm_cmd.destination = compute_stretched_vm_rect(
          available, geometry_.window_width, geometry_.window_height,
          geometry_.window_width_aspect, geometry_.window_height_aspect,
          config_.fullscreen_stretch);
    }
    last_vm_screen_rect_ = vm_cmd.destination;
    vm_cmd.source = Rect{0, 0, static_cast<std::int32_t>(lease.width),
                         static_cast<std::int32_t>(lease.height)};
    vm_cmd.texture = vm_texture;
    vm_cmd.sampling = effective_filters_.effective.sampling;
    draw_list->commands.push_back(std::move(vm_cmd));

    // z=2: Progress bar (TEM-0033 §3.3 / §7), only drawn when active (e.g. USE_TAPE).
    if (config_.progress_visible && layout->progress_bar_rect.width > 0 &&
        layout->progress_bar_rect.height > 0) {
      const Rect fill_rect =
          compute_progress_fill_rect(layout->progress_bar_rect, config_.progress_percent);
      if (fill_rect.width > 0 && fill_rect.height > 0) {
        PackedRgba8 bar_color{0x00FF00FFu};  // RGB(0, 255, 0) per TEM-0033 §3.3.
        if (effective_filters_.effective.ui_color_vision && cv_mode != MacColorVisionMode::C) {
          bar_color = apply_color_vision_packed(bar_color, cv_mode);
        }
        DrawCommand pb_cmd;
        pb_cmd.kind = DrawKind::FillRect;
        pb_cmd.destination = fill_rect;
        pb_cmd.sampling = Sampling::Nearest;
        pb_cmd.premultiplied_rgba = bar_color;
        draw_list->commands.push_back(std::move(pb_cmd));
      }
    }

    // z=3 & z=4: Icon band placements clipped to viewport (TEM-0033 §5.8 / §6.3).
    if (config_.draw_layout_placeholders && !layout->icons.empty()) {
      DrawCommand push_clip;
      push_clip.kind = DrawKind::PushClip;
      push_clip.destination = layout->viewport_rect;
      draw_list->commands.push_back(push_clip);

      // §6.5 default icon color RGB 0.3 gray (77/255, premultiplied alpha=255).
      PackedRgba8 icon_color{0x4D4D4DFFu};
      if (effective_filters_.effective.ui_color_vision && cv_mode != MacColorVisionMode::C) {
        icon_color = apply_color_vision_packed(icon_color, cv_mode);
      }
      for (const MacIconPlacement& icon : layout->icons) {
        if (!icon.visible_in_viewport) continue;
        DrawCommand icon_cmd;
        icon_cmd.kind = DrawKind::FillRect;
        icon_cmd.destination = icon.clipped_rect;
        icon_cmd.sampling = Sampling::Nearest;
        icon_cmd.premultiplied_rgba = icon_color;
        draw_list->commands.push_back(std::move(icon_cmd));
      }

      DrawCommand pop_clip;
      pop_clip.kind = DrawKind::PopClip;
      draw_list->commands.push_back(pop_clip);
    }
  }

  // z=5: Software GUI menu overlay (TEM-0087 / TEM-0088) drawn above layout.
  if (config_.gui_provider) {
    auto gui = config_.gui_provider(metrics_.generation);
    if (!gui.status.ok()) {
      release_vm_texture();
      return gui.status;
    }
    if (gui.value.has_value() && *gui.value) {
      for (const DrawCommand& cmd : (*gui.value)->commands) {
        draw_list->commands.push_back(cmd);
      }
    }
  }

  const std::uint64_t t_comp1 = now_ns();
  last_draw_timings_.compose_us = (t_comp1 - t_comp0) / 1000u;

  FramePacket packet;
  packet.vm_frame = nullptr;  // VM quad is explicitly placed in draw_list at vm_screen_rect.
  packet.gui = draw_list;
  packet.metrics = metrics_;
  packet.effective_filters = std::make_shared<const FilterSettings>(effective_filters_.effective);

  const std::uint64_t t_render0 = now_ns();
  const auto token = config_.backend->render(packet);
  const std::uint64_t t_render1 = now_ns();
  last_draw_timings_.render_us = (t_render1 - t_render0) / 1000u;
  if (!token.status.ok()) {
    release_vm_texture();
    return token.status;
  }
  const std::uint64_t t_present0 = now_ns();
  const auto presented = config_.backend->present(*token.value);
  const std::uint64_t t_present1 = now_ns();
  last_draw_timings_.present_us = (t_present1 - t_present0) / 1000u;
  release_vm_texture();
  if (!presented.ok()) return presented;
  ++presented_frames_;
  return ok();
}

Status MacScreen::draw_screen() {
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  const std::uint64_t t_total0 = now_ns();
  last_draw_timings_ = {};
  const auto queried = config_.source->query_geometry();
  if (!queried.status.ok() || !queried.value.has_value()) return queried.status;
  const auto adopted = adopt_source_geometry(*queried.value);
  if (!adopted.ok()) return adopted;

  std::uint32_t draw_width = 0, draw_height = 0;
  const auto sized = compute_draw_size(&draw_width, &draw_height);
  if (!sized.ok()) return sized;

  if (config_.apply_layout) {
    // §8.1: recalculate layout every frame; §5.9: retain previous snapshot on rejection.
    auto updated = layout_controller_.update_px(
        draw_width, draw_height, geometry_.screen_width, geometry_.screen_height,
        config_.layout_policy, config_.surface_policy,
        config_.file_icon_count, config_.system_icon_count);
    last_layout_status_ = updated.status;
    std::shared_ptr<const MacLayoutState> active_layout;
    if (updated.status.ok() && updated.value.has_value()) {
      active_layout = *updated.value;
      const bool surface_changed = !backend_open_ || metrics_.width_px != draw_width ||
                                   metrics_.height_px != draw_height;
      if (surface_changed) {
        if (config_.borrowed_metrics) {
          return status(Status::InvalidArgument, "the screen size differs from the switched surface");
        }
        const auto opened = reopen_backend();
        if (!opened.ok()) return opened;
      }
      metrics_.orientation = active_layout->orientation;
      metrics_.safe_rect_px = active_layout->safe_rect_px;
      metrics_.logical_scale = Rational{active_layout->retina_scale, 1u};
    } else if (layout_controller_.current() && backend_open_) {
      // §5.9 / §8.1: rejected resize keeps drawing the previous valid snapshot.
      active_layout = layout_controller_.current();
    } else {
      return updated.status;
    }

    std::shared_ptr<const ByteBuffer> storage;
    FrameLease lease;
    const std::uint64_t t_copy0 = now_ns();
    const auto built = build_frame(&storage, &lease);
    const std::uint64_t t_copy1 = now_ns();
    last_draw_timings_.copy_us = (t_copy1 - t_copy0) / 1000u;
    if (!built.ok()) return built;
    const Status st = draw_screen_with_layout(lease, active_layout);
    last_draw_timings_.total_us = (now_ns() - t_total0) / 1000u;
    return st;
  }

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
  const std::uint64_t t_copy0 = now_ns();
  const auto built = build_frame(&storage, &lease);
  const std::uint64_t t_copy1 = now_ns();
  last_draw_timings_.copy_us = (t_copy1 - t_copy0) / 1000u;
  if (!built.ok()) return built;

  FramePacket packet;
  packet.vm_frame = std::make_shared<const FrameLease>(lease);
  packet.metrics = metrics_;
  // The GUI of the port is drawn over the frame of the VM: the menu of the
  // emulator is a drawing object of the software window system, not a native
  // control of the window.  The provider is called here, after the backend is
  // open, so the textures of the GUI can be uploaded.
  if (config_.gui_provider) {
    const std::uint64_t t_comp0 = now_ns();
    auto gui = config_.gui_provider(metrics_.generation);
    last_draw_timings_.compose_us = (now_ns() - t_comp0) / 1000u;
    if (!gui.status.ok()) return gui.status;
    if (gui.value.has_value()) packet.gui = *gui.value;
  }
  const std::uint64_t t_render0 = now_ns();
  const auto token = config_.backend->render(packet);
  last_draw_timings_.render_us = (now_ns() - t_render0) / 1000u;
  if (!token.status.ok()) return token.status;
  const std::uint64_t t_present0 = now_ns();
  const auto presented = config_.backend->present(*token.value);
  last_draw_timings_.present_us = (now_ns() - t_present0) / 1000u;
  if (!presented.ok()) return presented;
  ++presented_frames_;
  last_draw_timings_.total_us = (now_ns() - t_total0) / 1000u;
  return ok();
}

Status MacScreen::draw_screen_if_dirty(bool* presented_out) {
  if (presented_out != nullptr) *presented_out = false;
  if (!initialized_) return status(Status::InvalidArgument, "screen layer is not initialized");
  const bool has_hash_fn = static_cast<bool>(config_.visual_state_hash);
  const std::uint64_t current_hash = has_hash_fn ? config_.visual_state_hash() : 0u;

  if (!dirty_ && presented_frames_ > 0 && backend_open_ && has_hash_fn &&
      has_last_visual_hash_ && current_hash == last_visual_hash_ &&
      metrics_.generation == last_presented_generation_) {
    const auto queried = config_.source->query_geometry();
    if (queried.status.ok() && queried.value.has_value() &&
        queried.value->screen_width == geometry_.screen_width &&
        queried.value->screen_height == geometry_.screen_height) {
      ++idle_skipped_presents_;
      return ok();
    }
  }

  const Status drawn = draw_screen();
  if (!drawn.ok()) return drawn;
  dirty_ = false;
  last_presented_generation_ = metrics_.generation;
  if (has_hash_fn) {
    last_visual_hash_ = config_.visual_state_hash();
    has_last_visual_hash_ = true;
  }
  if (presented_out != nullptr) *presented_out = true;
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
  if (config_.mode == WindowMode::Window ||
      config_.fullscreen_stretch == FullscreenStretch::Fill) {
    config_.host_window_width = metrics.width_px;
    config_.host_window_height = metrics.height_px;
  }
  metrics_ = metrics;
  generation_ = metrics.generation;
  backend_open_ = true;
  dirty_ = true;
  has_last_visual_hash_ = false;
  (void)refresh_backend_capabilities();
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

void MacScreen::release_gui_texture(TextureKey key) {
  if (backend_open_ && config_.backend != nullptr && key.slot != 0)
    (void)config_.backend->release_texture(key);
}

void MacScreen::detach_render_path(const IRenderBackend* backend) {
  if (config_.borrowed_metrics && config_.backend == backend) release();
}

} // namespace neo::mac
