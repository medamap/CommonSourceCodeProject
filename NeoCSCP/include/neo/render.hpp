#pragma once

#include "types.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace neo {

enum class BackendId { Metal, CoreGraphicsQuartz, GLES31, GLES20, Vulkan,
  DirectX, OpenGL, Direct };
enum class PixelFormat { Rgb565LE, Rgb555LE, LegacyArgb8888Value, Rgba8888 };
enum class Sampling { Nearest, Bilinear };
enum class Orientation { Portrait, LandscapeLeft, LandscapeRight, PortraitInverted };

struct ImageView {
  PixelFormat format;
  std::uint32_t width = 0, height = 0, stride_bytes = 0;
  Bytes bytes;
};

struct FrameLease {
  std::shared_ptr<const ByteBuffer> storage;
  PixelFormat format;
  std::uint32_t width = 0, height = 0, stride_bytes = 0;
  Rational pixel_aspect;
  std::uint64_t sequence = 0, emulation_timestamp_ns = 0;
};

struct SurfaceMetrics {
  std::uint32_t width_px = 0, height_px = 0;
  Rational logical_scale;
  Rect safe_rect_px;
  Orientation orientation = Orientation::Portrait;
  Generation generation = 0;
};

struct Capabilities {
  bool shader_effects = false, bilinear = false, alpha = false, per_pixel_mask = false;
  std::uint32_t max_texture_width = 0, max_texture_height = 0;
};
struct ProbeResult { Status status; Capabilities capabilities; std::string reason; };
struct TextureKey { std::uint64_t slot = 0; Generation generation = 0; };

// Numeric contract: 0xRRGGBBAA. This is distinct from image byte order: callers
// must extract channels by shifts/masks, never reinterpret or memcpy uint32_t
// memory as image bytes. R/G/B are premultiplied and each is <= A.
struct PackedRgba8 {
  std::uint32_t value = 0;
  constexpr PackedRgba8() = default;
  constexpr explicit PackedRgba8(std::uint32_t packed) : value(packed) {}
  constexpr std::uint8_t red() const { return static_cast<std::uint8_t>(value >> 24); }
  constexpr std::uint8_t green() const { return static_cast<std::uint8_t>(value >> 16); }
  constexpr std::uint8_t blue() const { return static_cast<std::uint8_t>(value >> 8); }
  constexpr std::uint8_t alpha() const { return static_cast<std::uint8_t>(value); }
  constexpr bool is_premultiplied() const {
    return red() <= alpha() && green() <= alpha() && blue() <= alpha();
  }
};

struct Glyph { TextureKey atlas; Rect source, destination; PackedRgba8 premultiplied_rgba; };
enum class DrawKind { FillRect, Image, GlyphRun, PushClip, PopClip };
struct DrawCommand {
  DrawKind kind;
  Rect destination, source;
  TextureKey texture;
  Sampling sampling = Sampling::Nearest;
  PackedRgba8 premultiplied_rgba;
  std::vector<Glyph> glyphs;
};
struct DrawList { Generation layout_generation = 0; std::vector<DrawCommand> commands; };

struct CompositionPlan;
struct FilterSettings;
struct VideoFrameLease;
struct NamedFrameLease { std::string key; std::shared_ptr<const FrameLease> frame; };
struct FramePacket {
  std::shared_ptr<const FrameLease> vm_frame;
  std::shared_ptr<const DrawList> gui;
  SurfaceMetrics metrics;
  std::vector<NamedFrameLease> composition_sources;
  std::shared_ptr<const VideoFrameLease> video_frame;
  std::shared_ptr<const CompositionPlan> composition;
  std::shared_ptr<const FilterSettings> effective_filters;
};
struct PresentToken { std::uint64_t sequence = 0; Generation backend_generation = 0; };

class ISurfacePort {
 public:
  virtual ~ISurfacePort() = default;
  virtual Result<SurfaceMetrics> metrics() const = 0;
  virtual Status present_cpu(ImageView) = 0;
};

class IRenderBackend {
 public:
  virtual ~IRenderBackend() = default;
  virtual ProbeResult probe(const SurfaceMetrics&) const = 0;
  virtual Status open(ISurfacePort&, const SurfaceMetrics&, Generation) = 0;
  virtual Result<TextureKey> upload(ImageView) = 0;
  virtual Status release_texture(TextureKey) = 0;
  virtual Result<PresentToken> render(const FramePacket&) = 0;
  virtual Status present(PresentToken) = 0;
  virtual bool completed(PresentToken) const = 0;
  virtual Status close() = 0;
};

struct BackendRequest { bool automatic = false; std::optional<BackendId> preferred; };
struct BackendSelection { BackendRequest requested; BackendId effective; std::vector<std::string> fallback_reasons; };
struct FilterSettings { std::string effect, color_vision, parameters_digest; Sampling sampling = Sampling::Nearest; bool ui_color_vision = false; };
struct FilterSelection { FilterSettings requested, effective; std::vector<std::string> reasons; };

class IBackendFactory {
 public:
  virtual ~IBackendFactory() = default;
  virtual Result<std::unique_ptr<IRenderBackend>> create(BackendId, ISurfacePort&) = 0;
};
class IBackendController {
 public:
  virtual ~IBackendController() = default;
  virtual Status request_switch(const BackendRequest&) = 0;
  virtual Result<BackendSelection> poll_switch() = 0;
  virtual Result<FilterSelection> negotiate_filters(const FilterSettings&) const = 0;
};

} // namespace neo
