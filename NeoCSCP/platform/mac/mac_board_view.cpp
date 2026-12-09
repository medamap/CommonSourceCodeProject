#include "mac_board_view.hpp"

#include "mac_events_board.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/dyld.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits.h>
#include <sstream>
#include <system_error>
#include <utility>

namespace neo::mac {
namespace {

constexpr const char* kVmScreenBufferAsset = "vm-screen-buffer";

Status status_err(Status::Code code, const std::string& detail) {
  return Status{code, detail};
}

bool read_text_file(const std::string& path, std::string* out) {
  if (out == nullptr) return false;
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return !in.bad();
}

bool is_regular_file_safe(const std::filesystem::path& p) {
  std::error_code ec;
  return std::filesystem::is_regular_file(p, ec);
}

bool try_board_root(const std::filesystem::path& root,
                    const std::string& variant,
                    const char* source_label,
                    MacBoardAssetPaths* out) {
  if (root.empty() || variant.empty() || out == nullptr) return false;
  const std::filesystem::path board_png =
      root / "src" / "res" / variant / "board.png";
  if (!is_regular_file_safe(board_png)) return false;

  const std::filesystem::path candidates[] = {
      root / "persistent_datas" / "neo" / "boards" / (variant + ".json"),
      root / "boards" / (variant + ".json"),
  };
  for (const auto& doc : candidates) {
    if (is_regular_file_safe(doc)) {
      out->document_path = doc.lexically_normal().string();
      out->asset_root = root.lexically_normal().string();
      out->source = source_label;
      return true;
    }
  }
  return false;
}

bool try_ancestors(std::filesystem::path start,
                   const std::string& variant,
                   const char* source_label,
                   MacBoardAssetPaths* out) {
  std::error_code ec;
  if (start.empty()) return false;
  start = std::filesystem::weakly_canonical(start, ec);
  if (ec || start.empty()) return false;
  std::filesystem::path cur = start;
  for (int depth = 0; depth < 9; ++depth) {
    if (try_board_root(cur, variant, source_label, out)) return true;
    const std::filesystem::path parent = cur.parent_path();
    if (parent.empty() || parent == cur) break;
    cur = parent;
  }
  return false;
}

std::filesystem::path bundle_resources_directory() {
  const CFBundleRef bundle = CFBundleGetMainBundle();
  if (bundle == nullptr) return {};
  const CFURLRef url = CFBundleCopyResourcesDirectoryURL(bundle);
  if (url == nullptr) return {};
  UInt8 path[PATH_MAX];
  const bool resolved =
      CFURLGetFileSystemRepresentation(url, true, path, sizeof(path));
  CFRelease(url);
  if (!resolved) return {};
  return std::filesystem::path(reinterpret_cast<const char*>(path));
}

std::filesystem::path executable_directory() {
  std::uint32_t size = 0;
  (void)_NSGetExecutablePath(nullptr, &size);
  if (size == 0 || size > 65536u) return {};
  std::vector<char> buffer(size, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
  return std::filesystem::path(buffer.data()).parent_path();
}

// Parses the trailing decimal index of a VM region layer id such as
// "vm_region00" -> 0, "vm_region08" -> 8. Falls back to `fallback_index`.
int parse_vm_region_index(const std::string& id, int fallback_index) {
  std::size_t pos = id.size();
  while (pos > 0 && std::isdigit(static_cast<unsigned char>(id[pos - 1])) != 0) {
    --pos;
  }
  if (pos == id.size()) return fallback_index;
  int value = 0;
  for (std::size_t i = pos; i < id.size(); ++i) {
    value = value * 10 + (id[i] - '0');
  }
  return value;
}

bool same_transform(const gui::BoardTransform& a, const gui::BoardTransform& b) {
  return a.xx == b.xx && a.xy == b.xy && a.yx == b.yx && a.yy == b.yy &&
         a.tx == b.tx && a.ty == b.ty && a.denominator == b.denominator &&
         a.viewport.x == b.viewport.x && a.viewport.y == b.viewport.y &&
         a.viewport.width == b.viewport.width &&
         a.viewport.height == b.viewport.height;
}

// Captures the composed static RGBA8 board canvas uploaded by
// neo::gui::build_board_view().
class BoardCanvasCaptureBackend final : public IRenderBackend {
 public:
  ProbeResult probe(const SurfaceMetrics&) const override {
    ProbeResult result;
    result.status = Status{};
    result.capabilities.bilinear = true;
    result.capabilities.alpha = true;
    result.capabilities.max_texture_width = 8192u;
    result.capabilities.max_texture_height = 8192u;
    return result;
  }

  Status open(ISurfacePort&, const SurfaceMetrics&, Generation) override {
    return Status{};
  }

  Result<TextureKey> upload(ImageView image) override {
    if (image.format != PixelFormat::Rgba8888 || image.width == 0 ||
        image.height == 0 || image.bytes.data == nullptr) {
      return {status_err(Status::InvalidArgument,
                         "board_view uploaded an invalid static canvas"),
              std::nullopt};
    }
    const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4u;
    if (image.stride_bytes < row_bytes ||
        image.bytes.size < static_cast<std::size_t>(image.height) * image.stride_bytes) {
      return {status_err(Status::InvalidArgument,
                         "board_view static canvas stride is shorter than width"),
              std::nullopt};
    }
    canvas.resize(row_bytes * image.height);
    for (std::uint32_t y = 0; y < image.height; ++y) {
      std::memcpy(canvas.data() + static_cast<std::size_t>(y) * row_bytes,
                  image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes,
                  row_bytes);
    }
    width = image.width;
    height = image.height;
    return {Status{}, TextureKey{++next_slot, 1u}};
  }

  Status release_texture(TextureKey) override { return Status{}; }

  Result<PresentToken> render(const FramePacket&) override {
    return {Status{}, PresentToken{}};
  }

  Status present(PresentToken) override { return Status{}; }
  bool completed(PresentToken) const override { return true; }
  Status close() override { return Status{}; }

  ByteBuffer canvas;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t next_slot = 0;
};

void blend_premultiplied_pixel(ByteBuffer* canvas,
                               std::uint32_t canvas_width,
                               std::int32_t x,
                               std::int32_t y,
                               const std::uint8_t* src) {
  const std::uint32_t alpha = src[3];
  if (alpha == 0u) return;
  const std::size_t idx =
      (static_cast<std::size_t>(y) * canvas_width + static_cast<std::size_t>(x)) * 4u;
  if (alpha == 255u) {
    (*canvas)[idx] = src[0];
    (*canvas)[idx + 1] = src[1];
    (*canvas)[idx + 2] = src[2];
    (*canvas)[idx + 3] = 255u;
    return;
  }
  const std::uint32_t inv = 255u - alpha;
  for (std::uint32_t c = 0; c < 3u; ++c) {
    const std::uint32_t d = (*canvas)[idx + c];
    (*canvas)[idx + c] = static_cast<std::uint8_t>(src[c] + (d * inv + 127u) / 255u);
  }
  (*canvas)[idx + 3] =
      static_cast<std::uint8_t>(alpha + ((*canvas)[idx + 3] * inv + 127u) / 255u);
}

}  // namespace

Result<MacBoardAssetPaths> resolve_mac_board_paths(const std::string& variant,
                                                   const std::string& home_folder) {
  if (variant.empty()) {
    return {status_err(Status::InvalidArgument, "board variant name is empty"),
            std::nullopt};
  }
  MacBoardAssetPaths found;

  // 1. Machine home folder override (only if both document and assets exist there).
  if (!home_folder.empty() &&
      try_board_root(std::filesystem::path(home_folder), variant, "home", &found)) {
    return {Status{}, std::move(found)};
  }

  // 2. Self-contained .app bundle Contents/Resources (TEM-0242 convention).
  const std::filesystem::path resources = bundle_resources_directory();
  if (!resources.empty() &&
      try_board_root(resources, variant, "bundle", &found)) {
    return {Status{}, std::move(found)};
  }

  // 3. Explicit environment override for bare binaries and tests.
  if (const char* env_root = std::getenv("NEOCSCP_BOARD_ROOT");
      env_root != nullptr && env_root[0] != '\0') {
    if (try_board_root(std::filesystem::path(env_root), variant, "env", &found)) {
      return {Status{}, std::move(found)};
    }
  }

  // 4. Current working directory and ancestors inside checkout.
  std::error_code ec;
  const std::filesystem::path cwd = std::filesystem::current_path(ec);
  if (!ec && try_ancestors(cwd, variant, "cwd", &found)) {
    return {Status{}, std::move(found)};
  }

  // 5. Running executable directory and ancestors inside checkout.
  const std::filesystem::path exe_dir = executable_directory();
  if (!exe_dir.empty() && try_ancestors(exe_dir, variant, "executable", &found)) {
    return {Status{}, std::move(found)};
  }

  return {status_err(Status::Unavailable,
                     "board document and assets not found for variant: " + variant),
          std::nullopt};
}

void MacBoardViewLayer::reset() {
  ready_ = false;
  variant_.clear();
  paths_ = {};
  vm_ = nullptr;
  document_ = {};
  static_canvas_rgba_.clear();
  diagnostics_.clear();
  static_drawn_layers_.clear();
  vm_layers_.clear();
  last_error_.clear();
  transform_ = {};
  has_transform_ = false;
  transform_generation_ = 0;
  composed_rgba_.clear();
  composed_vm_sequence_ = 0;
  composed_draw_ranges_ = -2;
  has_composed_frame_ = false;
}

Status MacBoardViewLayer::initialize(const std::string& variant,
                                     const std::string& home_folder,
                                     IMacVm* vm) {
  reset();
  variant_ = variant;
  auto resolved = resolve_mac_board_paths(variant, home_folder);
  if (!resolved.status.ok() || !resolved.value.has_value()) {
    last_error_ = resolved.status.detail.empty()
                      ? "board asset path resolution failed"
                      : resolved.status.detail;
    return resolved.status.ok() ? status_err(Status::Unavailable, last_error_)
                                : resolved.status;
  }
  return initialize_with_paths(*resolved.value, vm);
}

Status MacBoardViewLayer::initialize_with_paths(const MacBoardAssetPaths& paths,
                                                IMacVm* vm) {
  reset();
  paths_ = paths;
  vm_ = vm;

  std::string json_text;
  if (!read_text_file(paths.document_path, &json_text)) {
    last_error_ = "cannot read board document: " + paths.document_path;
    return status_err(Status::Unavailable, last_error_);
  }

  auto parsed = gui::parse_board_document(json_text);
  if (!parsed.status.ok() || !parsed.value.has_value()) {
    last_error_ = "failed to parse board document: " + parsed.status.detail;
    return parsed.status.ok() ? status_err(Status::InvalidArgument, last_error_)
                              : parsed.status;
  }
  document_ = std::move(*parsed.value);
  variant_ = document_.variant;

  // Build the static board (z=0 board PNG + z=1 button PNGs) through
  // neo::gui::build_board_view() so every asset is SHA-256 verified, PNG
  // CRC/limit checked, and composited by the authoritative board_view engine.
  gui::BoardViewRequest request;
  request.document = document_;
  request.asset_root = paths_.asset_root;
  request.document_path = paths_.document_path;
  request.surface.width_px = document_.canvas_width;
  request.surface.height_px = document_.canvas_height;
  request.surface.logical_scale = Rational{1u, 1u};
  request.surface.safe_rect_px = Rect{
      0, 0, static_cast<std::int32_t>(document_.canvas_width),
      static_cast<std::int32_t>(document_.canvas_height)};
  request.surface.orientation = Orientation::Portrait;
  request.surface.generation = 1u;
  request.compose_vm_regions = false;
  request.vm_regions = nullptr;

  BoardCanvasCaptureBackend capture;
  auto built = gui::build_board_view(request, capture);
  if (!built.status.ok() || !built.value.has_value()) {
    last_error_ = "build_board_view failed: " + built.status.detail;
    return built.status.ok() ? status_err(Status::Unavailable, last_error_)
                             : built.status;
  }

  diagnostics_ = built.value->diagnostics;
  static_drawn_layers_ = built.value->drawn_layers;
  if (!diagnostics_.empty()) {
    last_error_ = "board_view reported " + std::to_string(diagnostics_.size()) +
                  " diagnostic(s): " + diagnostics_.front().subject + " (" +
                  diagnostics_.front().detail + ")";
    return status_err(Status::InvalidArgument, last_error_);
  }

  if (capture.width != document_.canvas_width ||
      capture.height != document_.canvas_height ||
      capture.canvas.size() !=
          static_cast<std::size_t>(document_.canvas_width) *
              document_.canvas_height * 4u) {
    last_error_ = "board_view produced an unexpected static canvas size";
    return status_err(Status::InvalidArgument, last_error_);
  }

  static_canvas_rgba_ = std::move(capture.canvas);

  // Extract dynamic VM screen-buffer regions in z order.
  std::vector<gui::BoardLayer> sorted_layers = document_.layers;
  std::stable_sort(sorted_layers.begin(), sorted_layers.end(),
                   [](const gui::BoardLayer& a, const gui::BoardLayer& b) {
                     return a.z < b.z;
                   });
  int fallback_idx = 0;
  for (const gui::BoardLayer& layer : sorted_layers) {
    if (layer.asset_key != kVmScreenBufferAsset) continue;
    VmRegionLayer region;
    region.id = layer.id;
    region.region_index = parse_vm_region_index(layer.id, fallback_idx);
    region.source = layer.source;
    region.destination = layer.destination;
    region.pivot_x = layer.pivot_x;
    region.pivot_y = layer.pivot_y;
    region.z = layer.z;
    region.enabled = layer.enabled;
    vm_layers_.push_back(std::move(region));
    ++fallback_idx;
  }

  ready_ = true;
  return Status{};
}

Result<gui::BoardTransform> MacBoardViewLayer::update_transform(
    const SurfaceMetrics& surface,
    const Rect& available_rect) {
  if (!ready_) {
    return {status_err(Status::Unavailable, "board view is not initialized"),
            std::nullopt};
  }
  SurfaceMetrics board_surface = surface;
  board_surface.safe_rect_px = available_rect;
  // On macOS desktop the host window is already upright; Portrait in
  // board_view.cpp means 0-degree identity orientation (no 90-degree transpose).
  board_surface.orientation = Orientation::Portrait;

  auto computed = gui::compose_board_transform(
      board_surface, document_.canvas_width, document_.canvas_height);
  if (!computed.status.ok() || !computed.value.has_value()) {
    return computed;
  }
  if (!has_transform_ || !same_transform(transform_, *computed.value)) {
    transform_ = *computed.value;
    has_transform_ = true;
    ++transform_generation_;
  }
  return computed;
}

Sampling MacBoardViewLayer::select_board_sampling(const Rect& dest,
                                                  std::uint32_t source_width,
                                                  std::uint32_t source_height,
                                                  Sampling requested_sampling,
                                                  bool backend_supports_bilinear) {
  if (source_width == 0 || source_height == 0 || dest.width <= 0 || dest.height <= 0) {
    return Sampling::Nearest;
  }
  const std::int32_t sw = static_cast<std::int32_t>(source_width);
  const std::int32_t sh = static_cast<std::int32_t>(source_height);
  // Board-view policy: upscaling is always Nearest; Bilinear is permitted for
  // pure downscale on both axes only when backend and user allow it.
  if (dest.width > sw || dest.height > sh) return Sampling::Nearest;
  const bool down_x = dest.width < sw;
  const bool down_y = dest.height < sh;
  if (down_x != down_y) return Sampling::Nearest;
  if (!down_x) return Sampling::Nearest;
  if (!backend_supports_bilinear || requested_sampling != Sampling::Bilinear) {
    return Sampling::Nearest;
  }
  return Sampling::Bilinear;
}

std::unique_ptr<WsObject> MacBoardViewLayer::build_ws_object(
    IWsActionSink* sink) const {
  if (!ready_ || !has_transform_) return nullptr;
  return make_board_object(document_, transform_, sink);
}

Status MacBoardViewLayer::compose_canvas_rgba(const ByteBuffer& vm_rgba,
                                              std::uint32_t vm_width,
                                              std::uint32_t vm_height,
                                              int active_draw_ranges,
                                              ByteBuffer* out) const {
  if (!ready_) return status_err(Status::Unavailable, "board view is not initialized");
  if (out == nullptr) return status_err(Status::InvalidArgument, "output buffer is null");

  *out = static_canvas_rgba_;
  if (vm_rgba.empty() || vm_width == 0 || vm_height == 0) {
    return Status{};
  }
  const std::size_t expected_vm_bytes =
      static_cast<std::size_t>(vm_width) * vm_height * 4u;
  if (vm_rgba.size() < expected_vm_bytes) {
    return status_err(Status::InvalidArgument, "VM RGBA buffer is shorter than dimensions");
  }

  const std::uint32_t canvas_w = document_.canvas_width;
  const std::uint32_t canvas_h = document_.canvas_height;

  for (const VmRegionLayer& region : vm_layers_) {
    if (!region.enabled) continue;
    if (active_draw_ranges >= 0 && region.region_index >= active_draw_ranges) {
      continue;
    }
    if (region.destination.width <= 0 || region.destination.height <= 0 ||
        region.source.width <= 0 || region.source.height <= 0) {
      continue;
    }
    if (region.source.x < 0 || region.source.y < 0 ||
        static_cast<std::int64_t>(region.source.x) + region.source.width > vm_width ||
        static_cast<std::int64_t>(region.source.y) + region.source.height > vm_height) {
      continue;
    }

    const std::int32_t dst_x0 = region.destination.x + region.pivot_x;
    const std::int32_t dst_y0 = region.destination.y + region.pivot_y;
    const std::uint32_t target_w = static_cast<std::uint32_t>(region.destination.width);
    const std::uint32_t target_h = static_cast<std::uint32_t>(region.destination.height);
    const bool direct_copy = (region.source.width == region.destination.width &&
                              region.source.height == region.destination.height);

    for (std::uint32_t y = 0; y < target_h; ++y) {
      const std::int32_t cy = dst_y0 + static_cast<std::int32_t>(y);
      if (cy < 0 || cy >= static_cast<std::int32_t>(canvas_h)) continue;
      const std::uint32_t sy = direct_copy
                                   ? y
                                   : std::min<std::uint32_t>(
                                         static_cast<std::uint32_t>(
                                             (static_cast<std::uint64_t>(y) * 2u + 1u) *
                                             region.source.height / (target_h * 2u)),
                                         static_cast<std::uint32_t>(region.source.height - 1));
      const std::size_t src_row =
          static_cast<std::size_t>(region.source.y + static_cast<std::int32_t>(sy)) *
          vm_width;
      for (std::uint32_t x = 0; x < target_w; ++x) {
        const std::int32_t cx = dst_x0 + static_cast<std::int32_t>(x);
        if (cx < 0 || cx >= static_cast<std::int32_t>(canvas_w)) continue;
        const std::uint32_t sx = direct_copy
                                     ? x
                                     : std::min<std::uint32_t>(
                                           static_cast<std::uint32_t>(
                                               (static_cast<std::uint64_t>(x) * 2u + 1u) *
                                               region.source.width / (target_w * 2u)),
                                           static_cast<std::uint32_t>(region.source.width - 1));
        const std::size_t src_idx =
            (src_row + static_cast<std::size_t>(region.source.x +
                                                static_cast<std::int32_t>(sx))) *
            4u;
        blend_premultiplied_pixel(out, canvas_w, cx, cy, &vm_rgba[src_idx]);
      }
    }
  }
  return Status{};
}

Status MacBoardViewLayer::ensure_composed_frame() const {
  if (!ready_) return status_err(Status::Unavailable, "board view is not initialized");
  const std::uint64_t vm_seq = vm_ != nullptr ? vm_->frame_sequence() : 0u;
  const int draw_ranges = vm_ != nullptr ? vm_->board_active_draw_ranges() : -1;
  if (has_composed_frame_ && composed_vm_sequence_ == vm_seq &&
      composed_draw_ranges_ == draw_ranges) {
    return Status{};
  }

  ByteBuffer vm_rgba;
  std::uint32_t vm_w = 0;
  std::uint32_t vm_h = 0;
  if (vm_ != nullptr && vm_seq > 0u) {
    const auto geom = vm_->query_geometry();
    if (geom.status.ok() && geom.value.has_value() &&
        geom.value->screen_width > 0 && geom.value->screen_height > 0 &&
        vm_->native_format() == PixelFormat::Rgba8888) {
      vm_w = geom.value->screen_width;
      vm_h = geom.value->screen_height;
      const Status copied = vm_->copy_rows(0, static_cast<int>(vm_h), &vm_rgba);
      if (!copied.ok()) {
        vm_rgba.clear();
        vm_w = 0;
        vm_h = 0;
      }
    }
  }

  const Status composed =
      compose_canvas_rgba(vm_rgba, vm_w, vm_h, draw_ranges, &composed_rgba_);
  if (!composed.ok()) return composed;
  composed_vm_sequence_ = vm_seq;
  composed_draw_ranges_ = draw_ranges;
  has_composed_frame_ = true;
  return Status{};
}

std::uint64_t MacBoardViewLayer::state_fingerprint() const {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&h](std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  mix(ready_ ? 0xB0A2D001u : 0xB0A2D000u);
  mix(transform_generation_);
  if (vm_ != nullptr) {
    mix(static_cast<std::uint64_t>(vm_->board_active_draw_ranges() + 1024));
  }
  return h;
}

Result<ScreenGeometry> MacBoardViewLayer::query_geometry() const {
  if (!ready_) {
    return {status_err(Status::Unavailable, "board view is not initialized"),
            std::nullopt};
  }
  ScreenGeometry geometry;
  geometry.screen_width = document_.canvas_width;
  geometry.screen_height = document_.canvas_height;
  geometry.window_width = document_.canvas_width;
  geometry.window_height = document_.canvas_height;
  geometry.window_width_aspect = document_.canvas_width;
  geometry.window_height_aspect = document_.canvas_height;
  return {Status{}, geometry};
}

Status MacBoardViewLayer::copy_rows(int first_row, int row_count, ByteBuffer* out) const {
  if (out == nullptr) return status_err(Status::InvalidArgument, "row destination is null");
  if (first_row < 0 || row_count < 0) {
    return status_err(Status::InvalidArgument, "row range is negative");
  }
  const Status ok = ensure_composed_frame();
  if (!ok.ok()) return ok;
  const std::uint64_t last = static_cast<std::uint64_t>(first_row) + row_count;
  if (last > document_.canvas_height) {
    return status_err(Status::InvalidArgument, "row range exceeds board canvas height");
  }
  const std::size_t stride = static_cast<std::size_t>(document_.canvas_width) * 4u;
  const std::size_t begin = static_cast<std::size_t>(first_row) * stride;
  const std::size_t end = static_cast<std::size_t>(last) * stride;
  out->assign(composed_rgba_.begin() + static_cast<std::ptrdiff_t>(begin),
              composed_rgba_.begin() + static_cast<std::ptrdiff_t>(end));
  return Status{};
}

PixelFormat MacBoardViewLayer::native_format() const {
  return PixelFormat::Rgba8888;
}

Result<FramePacket> MacBoardViewLayer::frame() const {
  const Status ok = ensure_composed_frame();
  if (!ok.ok()) return {ok, std::nullopt};
  FramePacket packet;
  auto lease = std::make_shared<FrameLease>();
  lease->storage = std::make_shared<const ByteBuffer>(composed_rgba_);
  lease->format = PixelFormat::Rgba8888;
  lease->width = document_.canvas_width;
  lease->height = document_.canvas_height;
  lease->stride_bytes = document_.canvas_width * 4u;
  lease->pixel_aspect = Rational{document_.canvas_width, document_.canvas_height};
  lease->sequence = frame_sequence();
  packet.vm_frame = std::move(lease);
  return {Status{}, std::move(packet)};
}

std::uint64_t MacBoardViewLayer::layout_generation() const {
  return transform_generation_;
}

std::uint64_t MacBoardViewLayer::frame_sequence() const {
  const std::uint64_t base = vm_ != nullptr ? vm_->frame_sequence() : 0u;
  return base == 0u ? 1u : base;
}

}  // namespace neo::mac
