#include "direct.hpp"

#include "pixel.hpp"

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace neo::direct {
namespace {

using Rgba = pixel::Rgba8;

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }
Status ok() { return Status{}; }

bool positive_rect(const Rect& r) {
  if (r.width <= 0 || r.height <= 0) return false;
  const auto right = static_cast<std::int64_t>(r.x) + r.width;
  const auto bottom = static_cast<std::int64_t>(r.y) + r.height;
  return right <= std::numeric_limits<std::int32_t>::max() + 1LL &&
         bottom <= std::numeric_limits<std::int32_t>::max() + 1LL;
}

bool source_rect(const Rect& r) { return positive_rect(r) && r.x >= 0 && r.y >= 0; }

struct Clip {
  std::int64_t left = 0, top = 0, right = 0, bottom = 0;
};

Clip intersect(Clip a, const Rect& r) {
  a.left = std::max(a.left, static_cast<std::int64_t>(r.x));
  a.top = std::max(a.top, static_cast<std::int64_t>(r.y));
  a.right = std::min(a.right, static_cast<std::int64_t>(r.x) + r.width);
  a.bottom = std::min(a.bottom, static_cast<std::int64_t>(r.y) + r.height);
  return a;
}

bool valid_image_shape(std::uint32_t width, std::uint32_t height,
                       std::uint32_t stride, std::size_t bytes,
                       std::size_t bpp) {
  if (width == 0 || height == 0 || stride < width * bpp ||
      (bpp != 1 && stride % bpp != 0)) return false;
  const std::size_t last = static_cast<std::size_t>(height - 1) * stride;
  const std::size_t row = static_cast<std::size_t>(width) * bpp;
  return last <= bytes && row <= bytes - last;
}

Result<ByteBuffer> canonical(ImageView image, bool* all_opaque_out = nullptr) {
  if (all_opaque_out != nullptr) *all_opaque_out = false;
  if (image.format == PixelFormat::Rgb565LE || image.format == PixelFormat::Rgb555LE) {
    return pixel::convert_little_endian(image);
  }
  if (image.format == PixelFormat::LegacyArgb8888Value) {
    if (image.bytes.data == nullptr || image.bytes.size % sizeof(std::uint32_t) != 0 ||
        image.stride_bytes % sizeof(std::uint32_t) != 0) {
      return Result<ByteBuffer>{status(Status::InvalidArgument, "legacy image is not a numeric value array"), std::nullopt};
    }
    const std::size_t value_count = image.bytes.size / sizeof(std::uint32_t);
    std::vector<std::uint32_t> values;
    try { values.resize(value_count); }
    catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "legacy value staging allocation failed"), std::nullopt}; }
    for (std::size_t i = 0; i < value_count; ++i) {
      std::memcpy(&values[i], image.bytes.data + i * sizeof(std::uint32_t), sizeof(std::uint32_t));
    }
    return pixel::convert_legacy_argb8888_values(values.data(), value_count,
                                                  image.width, image.height,
                                                  image.stride_bytes / sizeof(std::uint32_t));
  }
  if (image.format != PixelFormat::Rgba8888) {
    return Result<ByteBuffer>{status(Status::UnsupportedFormat, "unsupported or malformed image"), std::nullopt};
  }
  if (!valid_image_shape(image.width, image.height, image.stride_bytes,
                         image.bytes.size, 4)) {
    return Result<ByteBuffer>{status(Status::InvalidArgument, "malformed Rgba8888 image"), std::nullopt};
  }
  const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4u;
  ByteBuffer out;
  try { out.resize(row_bytes * image.height); }
  catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "image allocation failed"), std::nullopt}; }
  bool all_opaque = true;
  std::uint8_t* out_data = out.data();
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto* row = image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      std::uint32_t px = 0;
      std::memcpy(&px, row + static_cast<std::size_t>(x) * 4u, 4);
      if ((px & 0xFF000000u) != 0xFF000000u) {
        all_opaque = false;
        const auto* p = row + static_cast<std::size_t>(x) * 4u;
        const std::uint8_t a = p[3];
        if (p[0] > a || p[1] > a || p[2] > a) {
          return Result<ByteBuffer>{status(Status::InvalidArgument, "Rgba8888 is not premultiplied"), std::nullopt};
        }
      }
    }
    std::memcpy(out_data + static_cast<std::size_t>(y) * row_bytes, row, row_bytes);
  }
  if (all_opaque_out != nullptr) *all_opaque_out = all_opaque;
  return Result<ByteBuffer>{ok(), std::move(out)};
}

Rgba at(const ByteBuffer& image, std::uint32_t width, std::uint32_t x, std::uint32_t y) {
  const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4;
  return Rgba{image[i], image[i + 1], image[i + 2], image[i + 3]};
}

bool premultiplied(PackedRgba8 c) { return c.is_premultiplied(); }
Rgba unpack(PackedRgba8 c) { return Rgba{c.red(), c.green(), c.blue(), c.alpha()}; }

class Backend final : public IRenderBackend {
 public:
  ProbeResult probe(const SurfaceMetrics& metrics) const override {
    ProbeResult result;
    if (metrics.width_px == 0 || metrics.height_px == 0) {
      result.status = status(Status::InvalidArgument, "surface dimensions are zero");
      result.reason = "invalid surface";
      return result;
    }
    result.status = ok();
    result.capabilities.alpha = true;
    result.capabilities.per_pixel_mask = true;
    result.capabilities.bilinear = false;
    result.capabilities.max_texture_width = std::numeric_limits<std::uint32_t>::max();
    result.capabilities.max_texture_height = std::numeric_limits<std::uint32_t>::max();
    result.reason = "CPU reference backend";
    return result;
  }

  Status open(ISurfacePort& surface, const SurfaceMetrics& metrics, Generation generation) override {
    if (open_) return status(Status::InvalidArgument, "backend is already open");
    if (metrics.width_px == 0 || metrics.height_px == 0) return status(Status::InvalidArgument, "surface dimensions are zero");
    if (generation == 0) return status(Status::InvalidArgument, "backend generation must be non-zero");
    if (has_opened_ && generation <= last_open_generation_) return status(Status::StaleGeneration, "backend generation did not advance");
    surface_ = &surface;
    metrics_ = metrics;
    generation_ = generation;
    last_open_generation_ = generation;
    has_opened_ = true;
    open_ = true;
    next_slot_ = 1;
    textures_.clear();
    pending_.clear();
    completed_.clear();
    spare_framebuffer_.clear();
    next_sequence_ = 1;
    return ok();
  }

  Result<TextureKey> upload(ImageView image) override {
    if (!open_) return Result<TextureKey>{status(Status::NoSurface, "backend is not open"), std::nullopt};
    bool all_opaque = false;
    auto converted = canonical(image, &all_opaque);
    if (!converted.status.ok()) return Result<TextureKey>{converted.status, std::nullopt};
    Texture texture{image.width, image.height, std::move(*converted.value), all_opaque};
    const auto slot = next_slot_++;
    textures_.emplace(slot, std::move(texture));
    return Result<TextureKey>{ok(), TextureKey{slot, generation_}};
  }

  Status release_texture(TextureKey key) override {
    if (!open_) return status(Status::NoSurface, "backend is not open");
    if (key.generation != generation_) return status(Status::StaleGeneration, "texture generation is stale");
    if (textures_.erase(key.slot) == 0) return status(Status::InvalidArgument, "unknown texture key");
    return ok();
  }

  Result<PresentToken> render(const FramePacket& packet) override {
    if (!open_ || surface_ == nullptr) return Result<PresentToken>{status(Status::NoSurface, "no surface is open"), std::nullopt};
    const std::size_t pixels = static_cast<std::size_t>(metrics_.width_px) * metrics_.height_px;
    if (metrics_.width_px != 0 && pixels > std::numeric_limits<std::size_t>::max() / 4) {
      return Result<PresentToken>{status(Status::OutOfMemory, "surface size overflow"), std::nullopt};
    }
    const std::size_t byte_size = pixels * 4u;
    ByteBuffer output = std::move(spare_framebuffer_);
    try {
      if (output.size() == byte_size) {
        std::memset(output.data(), 0, byte_size);
      } else {
        output.assign(byte_size, 0);
      }
    } catch (...) {
      return Result<PresentToken>{status(Status::OutOfMemory, "surface allocation failed"), std::nullopt};
    }
    if (packet.metrics.width_px != metrics_.width_px || packet.metrics.height_px != metrics_.height_px ||
        packet.metrics.generation != metrics_.generation) {
      return Result<PresentToken>{status(Status::StaleGeneration, "frame metrics do not match open surface"), std::nullopt};
    }
    if (packet.vm_frame) {
      auto frame = frame_bytes(*packet.vm_frame);
      if (!frame.status.ok()) return Result<PresentToken>{frame.status, std::nullopt};
      for (std::uint32_t y = 0; y < metrics_.height_px; ++y) for (std::uint32_t x = 0; x < metrics_.width_px; ++x) {
        std::uint32_t sx = 0, sy = 0;
        if (!center_sample(x, packet.vm_frame->width, metrics_.width_px, sx) ||
            !center_sample(y, packet.vm_frame->height, metrics_.height_px, sy)) {
          return Result<PresentToken>{status(Status::InvalidArgument, "frame scaling arithmetic overflow"), std::nullopt};
        }
        const auto c = at(*frame.value, packet.vm_frame->width, sx, sy);
        const std::size_t i = (static_cast<std::size_t>(y) * metrics_.width_px + x) * 4;
        output[i] = c.red;
        output[i + 1] = c.green;
        output[i + 2] = c.blue;
        output[i + 3] = c.alpha;
      }
    }
    if (packet.gui) {
      if (packet.gui->layout_generation != metrics_.generation) return Result<PresentToken>{status(Status::StaleGeneration, "draw list generation is stale"), std::nullopt};
      std::vector<Clip> clips;
      clips.push_back(Clip{0, 0, metrics_.width_px, metrics_.height_px});
      for (const auto& command : packet.gui->commands) {
        auto s = draw(command, clips, output);
        if (!s.ok()) return Result<PresentToken>{s, std::nullopt};
      }
      if (clips.size() != 1) return Result<PresentToken>{status(Status::InvalidArgument, "clip stack is unbalanced"), std::nullopt};
    }
    const PresentToken token{next_sequence_++, generation_};
    pending_.emplace(token.sequence, std::move(output));
    return Result<PresentToken>{ok(), token};
  }

  Status present(PresentToken token) override {
    if (!open_ || surface_ == nullptr) return status(Status::NoSurface, "no surface is open");
    if (token.backend_generation != generation_) return status(Status::StaleGeneration, "present token is stale");
    auto found = pending_.find(token.sequence);
    if (found == pending_.end()) return status(Status::InvalidArgument, "unknown or already presented token");
    ImageView view{PixelFormat::Rgba8888, metrics_.width_px, metrics_.height_px, metrics_.width_px * 4,
                   Bytes{found->second.data(), found->second.size()}};
    const auto result = surface_->present_cpu(view);
    if (!result.ok()) return result;
    spare_framebuffer_ = std::move(found->second);
    pending_.erase(found);
    completed_.insert(token.sequence);
    return ok();
  }

  bool completed(PresentToken token) const override {
    return open_ && token.backend_generation == generation_ && completed_.count(token.sequence) != 0;
  }

  Status close() override {
    if (!open_) return ok();
    open_ = false;
    surface_ = nullptr;
    textures_.clear();
    pending_.clear();
    completed_.clear();
    spare_framebuffer_.clear();
    if (generation_ != std::numeric_limits<Generation>::max()) ++generation_;
    return ok();
  }

 private:
  struct Texture { std::uint32_t width, height; ByteBuffer bytes; bool all_opaque = false; };

  Result<ByteBuffer> frame_bytes(const FrameLease& frame) const {
    if (!frame.storage) return Result<ByteBuffer>{status(Status::InvalidArgument, "frame storage is absent"), std::nullopt};
    return canonical(ImageView{frame.format, frame.width, frame.height, frame.stride_bytes,
                               Bytes{frame.storage->data(), frame.storage->size()}});
  }

  Status texture(TextureKey key, const Texture** result) const {
    if (key.generation != generation_) return status(Status::StaleGeneration, "texture generation is stale");
    auto it = textures_.find(key.slot);
    if (it == textures_.end()) return status(Status::InvalidArgument, "unknown or released texture");
    *result = &it->second;
    return ok();
  }

  static bool center_sample(std::uint64_t destination_index, std::uint64_t source_extent,
                            std::uint64_t destination_extent, std::uint32_t& result) {
    if (source_extent == 0 || destination_extent == 0 || destination_index >= destination_extent) return false;
    const std::uint64_t twice_index = destination_index * 2U + 1U;
    if (source_extent > std::numeric_limits<std::uint64_t>::max() / twice_index) return false;
    const std::uint64_t numerator = twice_index * source_extent;
    const std::uint64_t denominator = destination_extent * 2U;
    // Pixel-center exact ties choose the lower source index.
    const std::uint64_t mapped = (numerator - 1U) / denominator;
    if (mapped >= source_extent || mapped > std::numeric_limits<std::uint32_t>::max()) return false;
    result = static_cast<std::uint32_t>(mapped);
    return true;
  }

  Status draw(const DrawCommand& c, std::vector<Clip>& clips, ByteBuffer& output) const {
    if (c.kind == DrawKind::PushClip) {
      if (!positive_rect(c.destination)) return status(Status::InvalidArgument, "invalid clip rectangle");
      clips.push_back(intersect(clips.back(), c.destination));
      return ok();
    }
    if (c.kind == DrawKind::PopClip) {
      if (clips.size() <= 1) return status(Status::InvalidArgument, "clip stack underflow");
      clips.pop_back();
      return ok();
    }
    if (clips.empty()) return status(Status::InvalidArgument, "clip stack is empty");
    if (c.kind == DrawKind::GlyphRun) {
      for (const auto& glyph : c.glyphs) {
        if (!premultiplied(glyph.premultiplied_rgba) || !source_rect(glyph.source) || !positive_rect(glyph.destination)) return status(Status::InvalidArgument, "invalid glyph");
        const Texture* t = nullptr;
        auto s = texture(glyph.atlas, &t);
        if (!s.ok()) return s;
        if (static_cast<std::int64_t>(glyph.source.x) + glyph.source.width > t->width || static_cast<std::int64_t>(glyph.source.y) + glyph.source.height > t->height) return status(Status::InvalidArgument, "glyph source exceeds atlas");
        auto result = blit(*t, glyph.destination, glyph.source, clips.back(), glyph.premultiplied_rgba, true, output);
        if (!result.ok()) return result;
      }
      return ok();
    }
    if (!positive_rect(c.destination)) return status(Status::InvalidArgument, "invalid destination rectangle");
    if (c.kind == DrawKind::FillRect) {
      if (!premultiplied(c.premultiplied_rgba)) return status(Status::InvalidArgument, "fill color is not premultiplied");
      fill(c.destination, clips.back(), unpack(c.premultiplied_rgba), output);
      return ok();
    }
    if (c.kind == DrawKind::Image) {
      if (c.sampling != Sampling::Nearest) return status(Status::Unsupported, "only nearest sampling is supported");
      if (!source_rect(c.source)) return status(Status::InvalidArgument, "invalid source rectangle");
      const Texture* t = nullptr;
      auto s = texture(c.texture, &t);
      if (!s.ok()) return s;
      if (static_cast<std::int64_t>(c.source.x) + c.source.width > t->width || static_cast<std::int64_t>(c.source.y) + c.source.height > t->height) return status(Status::InvalidArgument, "source rectangle exceeds texture");
      return blit(*t, c.destination, c.source, clips.back(), PackedRgba8{0}, false, output);
    }
    return status(Status::Unsupported, "unknown draw kind");
  }

  void blend_at(std::uint32_t x, std::uint32_t y, Rgba source, ByteBuffer& output) const {
    const std::size_t i = (static_cast<std::size_t>(y) * metrics_.width_px + x) * 4;
    const Rgba dest{output[i], output[i + 1], output[i + 2], output[i + 3]};
    const auto result = pixel::source_over(source, dest);
    output[i] = result.red; output[i + 1] = result.green; output[i + 2] = result.blue; output[i + 3] = result.alpha;
  }

  void fill(const Rect& r, Clip clip, Rgba color, ByteBuffer& output) const {
    clip = intersect(clip, r);
    const auto left = std::max<std::int64_t>(clip.left, 0), top = std::max<std::int64_t>(clip.top, 0);
    const auto right = std::min<std::int64_t>(clip.right, metrics_.width_px), bottom = std::min<std::int64_t>(clip.bottom, metrics_.height_px);
    if (left >= right || top >= bottom) return;
    std::uint8_t* out_data = output.data();
    const std::size_t stride = static_cast<std::size_t>(metrics_.width_px) * 4u;
    if (color.alpha == 255u) {
      std::uint32_t packed = 0;
      const std::uint8_t px[4] = {color.red, color.green, color.blue, color.alpha};
      std::memcpy(&packed, px, 4);
      const std::size_t count = static_cast<std::size_t>(right - left);
      for (std::int64_t y = top; y < bottom; ++y) {
        auto* row = reinterpret_cast<std::uint32_t*>(
            out_data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(left) * 4u);
        for (std::size_t i = 0; i < count; ++i) {
          row[i] = packed;
        }
      }
      return;
    }
    if (color.alpha == 0u) return;
    for (std::int64_t y = top; y < bottom; ++y) {
      for (std::int64_t x = left; x < right; ++x) {
        blend_at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), color, output);
      }
    }
  }

  Status blit(const Texture& t, const Rect& dest, const Rect& source, Clip clip, PackedRgba8 tint, bool glyph, ByteBuffer& output) const {
    clip = intersect(clip, dest);
    const auto left = std::max<std::int64_t>(clip.left, 0), top = std::max<std::int64_t>(clip.top, 0);
    const auto right = std::min<std::int64_t>(clip.right, metrics_.width_px), bottom = std::min<std::int64_t>(clip.bottom, metrics_.height_px);
    if (left >= right || top >= bottom) return ok();

    const std::size_t row_count = static_cast<std::size_t>(right - left);
    const std::uint8_t* tex_data = t.bytes.data();
    const std::size_t tex_stride = static_cast<std::size_t>(t.width) * 4u;
    std::uint8_t* out_data = output.data();
    const std::size_t out_stride = static_cast<std::size_t>(metrics_.width_px) * 4u;

    // Fast path for opaque 1:1 blits (e.g., full-window wallpaper or unscaled images).
    if (!glyph && t.all_opaque &&
        source.width == dest.width && source.height == dest.height) {
      const std::size_t src_x_off =
          static_cast<std::size_t>(source.x + (left - dest.x)) * 4u;
      const std::size_t copy_bytes = row_count * 4u;
      for (std::int64_t y = top; y < bottom; ++y) {
        const std::size_t sy = static_cast<std::size_t>(source.y + (y - dest.y));
        const std::uint8_t* src_row = tex_data + sy * tex_stride + src_x_off;
        std::uint8_t* dst_row =
            out_data + static_cast<std::size_t>(y) * out_stride + static_cast<std::size_t>(left) * 4u;
        std::memcpy(dst_row, src_row, copy_bytes);
      }
      return ok();
    }

    std::vector<std::uint32_t> sx_map(row_count);
    for (std::size_t i = 0; i < row_count; ++i) {
      const auto dx = static_cast<std::uint64_t>(left + static_cast<std::int64_t>(i) - dest.x);
      std::uint32_t sx = 0;
      if (!center_sample(dx, static_cast<std::uint64_t>(source.width),
                         static_cast<std::uint64_t>(dest.width), sx)) {
        return status(Status::InvalidArgument, "texture sampling arithmetic overflow");
      }
      sx_map[i] = static_cast<std::uint32_t>(source.x) + sx;
    }

    const Rgba tint_rgba = glyph ? unpack(tint) : Rgba{};

    for (std::int64_t y = top; y < bottom; ++y) {
      const auto dy = static_cast<std::uint64_t>(y - dest.y);
      std::uint32_t sy = 0;
      if (!center_sample(dy, static_cast<std::uint64_t>(source.height),
                         static_cast<std::uint64_t>(dest.height), sy)) {
        return status(Status::InvalidArgument, "texture sampling arithmetic overflow");
      }
      sy = static_cast<std::uint32_t>(source.y) + sy;
      const std::uint8_t* src_row = tex_data + static_cast<std::size_t>(sy) * tex_stride;
      std::uint8_t* dst_row =
          out_data + static_cast<std::size_t>(y) * out_stride + static_cast<std::size_t>(left) * 4u;

      if (!glyph) {
        if (t.all_opaque) {
          const auto* src32 = reinterpret_cast<const std::uint32_t*>(src_row);
          auto* dst32 = reinterpret_cast<std::uint32_t*>(dst_row);
          const std::uint32_t* map = sx_map.data();
          for (std::size_t i = 0; i < row_count; ++i) {
            dst32[i] = src32[map[i]];
          }
        } else {
          for (std::size_t i = 0; i < row_count; ++i) {
            const std::uint8_t* sp = src_row + static_cast<std::size_t>(sx_map[i]) * 4u;
            const std::uint8_t sa = sp[3];
            std::uint8_t* dp = dst_row + i * 4u;
            if (sa == 255u) {
              std::memcpy(dp, sp, 4);
            } else if (sa != 0u) {
              const auto result = pixel::source_over(
                  Rgba{sp[0], sp[1], sp[2], sa},
                  Rgba{dp[0], dp[1], dp[2], dp[3]});
              dp[0] = result.red;
              dp[1] = result.green;
              dp[2] = result.blue;
              dp[3] = result.alpha;
            }
          }
        }
      } else {
        for (std::size_t i = 0; i < row_count; ++i) {
          const std::uint32_t coverage = src_row[static_cast<std::size_t>(sx_map[i]) * 4u + 3u];
          if (coverage == 0u) continue;
          const auto multiply = [coverage](std::uint8_t v) {
            return static_cast<std::uint8_t>((static_cast<std::uint32_t>(v) * coverage + 127U) / 255U);
          };
          const Rgba src_px{multiply(tint_rgba.red), multiply(tint_rgba.green),
                            multiply(tint_rgba.blue), multiply(tint_rgba.alpha)};
          std::uint8_t* dp = dst_row + i * 4u;
          if (src_px.alpha == 255u) {
            dp[0] = src_px.red;
            dp[1] = src_px.green;
            dp[2] = src_px.blue;
            dp[3] = 255u;
          } else if (src_px.alpha != 0u) {
            const auto result = pixel::source_over(src_px, Rgba{dp[0], dp[1], dp[2], dp[3]});
            dp[0] = result.red;
            dp[1] = result.green;
            dp[2] = result.blue;
            dp[3] = result.alpha;
          }
        }
      }
    }
    return ok();
  }

  ISurfacePort* surface_ = nullptr;
  SurfaceMetrics metrics_{};
  Generation generation_ = 0;
  Generation last_open_generation_ = 0;
  bool has_opened_ = false;
  bool open_ = false;
  std::uint64_t next_slot_ = 1, next_sequence_ = 1;
  std::unordered_map<std::uint64_t, Texture> textures_;
  std::unordered_map<std::uint64_t, ByteBuffer> pending_;
  std::unordered_set<std::uint64_t> completed_;
  ByteBuffer spare_framebuffer_;
};

} // namespace

std::unique_ptr<IRenderBackend> make_backend() { return std::make_unique<Backend>(); }

} // namespace neo::direct
