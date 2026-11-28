#include "metal.hpp"

#include "metal_dispatch.hpp"
#include "pixel.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The consumer build must pass -fobjc-arc. Under manual retain/release the
// Metal objects of this backend would be owned by nobody, so the guard is
// enforced at compile time instead of being a convention.
#if !__has_feature(objc_arc)
#error "NeoCSCP/render/metal.mm requires ARC: build the consumer with -fobjc-arc"
#endif

namespace neo::metal {
namespace {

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

// Canonicalisation of an uploaded image. The rules are the ones of the common
// pixel contract (neo/render.hpp and pixel.hpp): the result is always
// premultiplied RGBA8, top-left, row-major.
Result<ByteBuffer> canonical(ImageView image) {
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
    catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "legacy image staging allocation failed"), std::nullopt}; }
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
  const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4;
  ByteBuffer out;
  try { out.resize(row_bytes * image.height); }
  catch (...) { return Result<ByteBuffer>{status(Status::OutOfMemory, "image allocation failed"), std::nullopt}; }
  // An Rgba8888 upload is accepted whatever its alpha representation. A pixel
  // whose colour channels are already covered by its alpha is premultiplied
  // and is kept as it is. A pixel whose colour channels exceed its alpha
  // carries straight alpha and is premultiplied exactly once with the
  // accepted pixel library, so that the canonical result is premultiplied
  // RGBA8 in both cases and no pixel is premultiplied twice.
  std::uint8_t* out_data = out.data();
  bool has_straight = false;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const std::uint8_t* row = image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes;
    std::uint8_t* dst_row = out_data + static_cast<std::size_t>(y) * row_bytes;
    std::memcpy(dst_row, row, row_bytes);
    if (!has_straight) {
      for (std::uint32_t x = 0; x < image.width; ++x) {
        std::uint32_t px = 0;
        std::memcpy(&px, row + static_cast<std::size_t>(x) * 4, 4);
        if ((px & 0xFF000000u) != 0xFF000000u) {
          const std::uint8_t* p = row + static_cast<std::size_t>(x) * 4;
          const std::uint8_t a = p[3];
          if (p[0] > a || p[1] > a || p[2] > a) {
            has_straight = true;
            break;
          }
        }
      }
    }
  }
  if (has_straight) {
    std::vector<pixel::Rgba8> straight;
    std::vector<std::size_t> straight_offsets;
    for (std::size_t off = 0; off < out.size(); off += 4) {
      const std::uint8_t a = out_data[off + 3];
      if (a != 0xFFu && (out_data[off] > a || out_data[off + 1] > a || out_data[off + 2] > a)) {
        straight.push_back(pixel::Rgba8{out_data[off], out_data[off + 1], out_data[off + 2], a});
        straight_offsets.push_back(off);
      }
    }
    const auto premultiplied = pixel::premultiply_rgba(straight.data(), straight.size());
    if (!premultiplied.ok()) {
      return Result<ByteBuffer>{status(Status::InvalidArgument, "the Rgba8888 image could not be premultiplied"), std::nullopt};
    }
    for (std::size_t i = 0; i < straight.size(); ++i) {
      const std::size_t off = straight_offsets[i];
      const pixel::Rgba8& value = straight[i];
      out_data[off] = value.red;
      out_data[off + 1] = value.green;
      out_data[off + 2] = value.blue;
      out_data[off + 3] = value.alpha;
    }
  }
  return Result<ByteBuffer>{ok(), std::move(out)};
}

// ---------------------------------------------------------------------------
// Metal device
// ---------------------------------------------------------------------------

// The Metal runtime is available through the Metal framework, which is linked
// into the process image. There is no build option that selects Metal: the
// code is always compiled in and the device is looked up at runtime when the
// backend is probed or opened.
//
// The device is created with MTLCreateSystemDefaultDevice(). When that call
// returns nil there is no Metal device, and the backend reports that fact
// rather than substituting another drawing path.
class MetalRuntime {
 public:
  MetalRuntime() = default;
  MetalRuntime(const MetalRuntime&) = delete;
  MetalRuntime& operator=(const MetalRuntime&) = delete;

  ~MetalRuntime() { reset(); }

  bool open(std::string& error) {
    if (device_ != nil) return true;
    @autoreleasepool {
      id<MTLDevice> device = MTLCreateSystemDefaultDevice();
      if (device == nil) {
        error = "MTLCreateSystemDefaultDevice() returned nil: no Metal device is available in this process";
        return false;
      }
      device_ = device;
      name_ = [[device name] UTF8String] != nullptr ? [[device name] UTF8String] : "";
    }
    return true;
  }

  id<MTLDevice> device() const { return device_; }
  const std::string& name() const { return name_; }

  void reset() { device_ = nil; name_.clear(); }

 private:
  id<MTLDevice> device_ = nil;
  std::string name_;
};

// The Metal Shading Language source of the backend. It is kept as a plain C
// string so that the C++ preprocessor of this translation unit never sees it.
//
// The shader samples the atlas and applies one of the three shade modes of
// the common render ABI. The coverage mode scales the premultiplied tint by
// the atlas alpha with the canonical integer rule (value * coverage + 127) / 255
// on every channel; the atlas RGB never contributes.
const char* const kShaderSource =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "\n"
    "struct VertexOut {\n"
    "  float4 position [[position]];\n"
    "  float2 uv;\n"
    "};\n"
    "\n"
    "vertex VertexOut metal_vertex(uint vertex_id [[vertex_id]],\n"
    "                                constant float4 *vertices [[buffer(0)]]) {\n"
    "  VertexOut out;\n"
    "  const uint corner = vertex_id & 3u;\n"
    "  out.position = vertices[corner * 2u];\n"
    "  out.uv = vertices[corner * 2u + 1u].xy;\n"
    "  return out;\n"
    "}\n"
    "\n"
    "fragment float4 metal_fragment(VertexOut in [[stage_in]],\n"
    "                                texture2d<float> atlas [[texture(0)]],\n"
    "                                sampler atlas_sampler [[sampler(0)]],\n"
    "                                constant float4 &tint [[buffer(1)]],\n"
    "                                constant int &shade [[buffer(2)]]) {\n"
    "  const float4 texel = atlas.sample(atlas_sampler, in.uv);\n"
    "  if (shade == 0) {\n"
    "    return texel;\n"
    "  }\n"
    "  if (shade == 1) {\n"
    "    // Coverage: the atlas alpha is the coverage, the atlas RGB is ignored.\n"
    "    // The canonical rule is (value * coverage + 127) / 255 on every channel.\n"
    "    const float coverage = texel.a;\n"
    "    return float4(floor(tint.rgb * coverage * 255.0 + 0.5) / 255.0,\n"
    "                  floor(tint.a * coverage * 255.0 + 0.5) / 255.0);\n"
    "  }\n"
    "  return tint;\n"
    "}\n";

// The capabilities the backend requires from a Metal device. They are
// confirmed, not assumed: each one is checked against the real device and a
// failure is a missing capability.
struct DeviceCapabilities {
  bool command_queue = false;
  bool render_target = false;
  bool shader_library = false;
  bool sampler = false;
  std::uint32_t max_texture_width = 0;
  std::uint32_t max_texture_height = 0;
};

// Confirms the capabilities of a real device. Every check is executed; the
// result is only "all confirmed" when each one really passed.
bool confirm_capabilities(id<MTLDevice> device, DeviceCapabilities& out,
                          std::string& error) {
  if (device == nil) {
    error = "no Metal device";
    return false;
  }
  @autoreleasepool {
    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (queue == nil) {
      error = "the Metal device did not create a command queue";
      return false;
    }
    out.command_queue = true;

    // A render target in the canonical RGBA8Unorm format must be creatable.
    MTLTextureDescriptor* descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:4
                                                          height:4
                                                       mipmapped:NO];
    descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    descriptor.storageMode = MTLStorageModeManaged;
    id<MTLTexture> target = [device newTextureWithDescriptor:descriptor];
    if (target == nil) {
      error = "the Metal device did not create an RGBA8Unorm render target";
      return false;
    }
    out.render_target = true;

    // The shader library must compile from the backend's own source.
    NSError* ns_error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:
        [NSString stringWithUTF8String:kShaderSource] options:nil error:&ns_error];
    if (library == nil) {
      error = "the Metal shader library did not compile";
      if (ns_error != nil) {
        const char* description = [[ns_error localizedDescription] UTF8String];
        if (description != nullptr) {
          error += ": ";
          error += description;
        }
      }
      return false;
    }
    out.shader_library = true;

    MTLSamplerDescriptor* sampler_descriptor = [[MTLSamplerDescriptor alloc] init];
    sampler_descriptor.minFilter = MTLSamplerMinMagFilterNearest;
    sampler_descriptor.magFilter = MTLSamplerMinMagFilterNearest;
    id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:sampler_descriptor];
    if (sampler == nil) {
      error = "the Metal device did not create a sampler state";
      return false;
    }
    // The bilinear capability is only claimed when the device really creates
    // a linear sampler state.
    MTLSamplerDescriptor* linear_descriptor = [[MTLSamplerDescriptor alloc] init];
    linear_descriptor.minFilter = MTLSamplerMinMagFilterLinear;
    linear_descriptor.magFilter = MTLSamplerMinMagFilterLinear;
    id<MTLSamplerState> linear_sampler =
        [device newSamplerStateWithDescriptor:linear_descriptor];
    if (linear_sampler == nil) {
      error = "the Metal device did not create the bilinear sampler state";
      return false;
    }
    out.sampler = true;

    // The device texture limit of every Metal 2 capable device is at least
    // 8192 by 8192. The value is a guarantee of the Metal family, not a
    // measurement of this machine.
    out.max_texture_width = 8192;
    out.max_texture_height = 8192;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Metal dispatch
// ---------------------------------------------------------------------------


// The Metal dispatch. It owns the device, the command queue, the shader
// pipeline and the offscreen render target, and it never falls back to
// another drawing path.
class MetalDispatch final : public dispatch::IMetalDispatch {
 public:
  // The atlas textures of this dispatch. The name does not shadow MTLTexture.
  struct AtlasTexture {
    id<MTLTexture> texture = nil;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };

  ~MetalDispatch() override { release(); }

  // Creates the dispatch on a real Metal device. Every step is confirmed; on
  // failure the reason is written to `error` and no dispatch is returned.
  static std::unique_ptr<dispatch::IMetalDispatch> create(std::string& error) {
    MetalRuntime runtime;
    if (!runtime.open(error)) return nullptr;

    DeviceCapabilities capabilities;
    if (!confirm_capabilities(runtime.device(), capabilities, error)) return nullptr;

    auto dispatch = std::unique_ptr<MetalDispatch>(new MetalDispatch());
    if (!dispatch->initialise(runtime.device(), error)) return nullptr;
    return dispatch;
  }

  Status begin_frame(std::uint32_t width, std::uint32_t height) override {
    if (width == 0 || height == 0) {
      return status(Status::InvalidArgument, "frame size is zero");
    }
    if (width != width_ || height != height_) {
      auto s = create_target(width, height);
      if (!s.ok()) return s;
      width_ = width;
      height_ = height;
    }
    @autoreleasepool {
      id<MTLCommandBuffer> commands = [queue_ commandBuffer];
      if (commands == nil) {
        return status(Status::DeviceLost, "the Metal device did not create a command buffer");
      }
      MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
      pass.colorAttachments[0].texture = target_;
      pass.colorAttachments[0].loadAction = MTLLoadActionClear;
      pass.colorAttachments[0].storeAction = MTLStoreActionStore;
      pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
      id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
      if (encoder == nil) {
        return status(Status::DeviceLost, "the Metal device did not create a render encoder");
      }
      // The clip stack is applied by the Metal scissor rectangle. A frame
      // starts with the whole target unclipped, so that a draw which is
      // issued before the first clip is not discarded by a stale scissor
      // rectangle left over from an earlier frame.
      scissor_ = MTLScissorRect{0, 0, width_, height_};
      [encoder setScissorRect:scissor_];
      encoder_ = encoder;
      commands_ = commands;
    }
    return ok();
  }

  Status set_clip(const dispatch::RectI& rect) override {
    const std::int32_t width = rect.width > 0 ? rect.width : 0;
    const std::int32_t height = rect.height > 0 ? rect.height : 0;
    std::int32_t x = rect.x;
    std::int32_t y = rect.y;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (width == 0 || height == 0) {
      scissor_ = MTLScissorRect{0, 0, 0, 0};
    } else {
      scissor_ = MTLScissorRect{static_cast<std::uint32_t>(x),
                                static_cast<std::uint32_t>(y),
                                static_cast<std::uint32_t>(width),
                                static_cast<std::uint32_t>(height)};
    }
    clip_active_ = true;
    if (encoder_ != nil) [encoder_ setScissorRect:scissor_];
    return ok();
  }

  Status clear_clip() override {
    scissor_ = MTLScissorRect{0, 0, static_cast<std::uint32_t>(width_),
                               static_cast<std::uint32_t>(height_)};
    clip_active_ = false;
    if (encoder_ != nil) [encoder_ setScissorRect:scissor_];
    return ok();
  }

  Status create_texture(dispatch::TextureId& texture_id, std::uint32_t width,
                        std::uint32_t height) override {
    if (width == 0 || height == 0) {
      return status(Status::InvalidArgument, "texture size is zero");
    }
    for (auto it = free_textures_.begin(); it != free_textures_.end(); ++it) {
      if (it->width == width && it->height == height && it->texture != nil) {
        const dispatch::TextureId handle = next_texture_++;
        textures_.emplace(handle, std::move(*it));
        free_textures_.erase(it);
        texture_id = handle;
        return ok();
      }
    }
    @autoreleasepool {
      MTLTextureDescriptor* descriptor =
          [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                             width:width
                                                            height:height
                                                         mipmapped:NO];
      descriptor.usage = MTLTextureUsageShaderRead;
      descriptor.storageMode = MTLStorageModeManaged;
      id<MTLTexture> created = [device_ newTextureWithDescriptor:descriptor];
      if (created == nil) {
        return status(Status::DeviceLost, "the Metal device did not create a texture");
      }
      const dispatch::TextureId handle = next_texture_++;
      textures_.emplace(handle, AtlasTexture{created, width, height});
      texture_id = handle;
    }
    return ok();
  }

  Status upload_texture(dispatch::TextureId id, const std::uint8_t* pixels,
                        std::size_t size, std::uint32_t stride_bytes) override {
    if (id == dispatch::kInvalidTexture) {
      return status(Status::InvalidArgument, "the texture handle is invalid");
    }
    if (pixels == nullptr) return status(Status::InvalidArgument, "the texture pixels are absent");
    auto found = textures_.find(id);
    if (found == textures_.end()) {
      return status(Status::InvalidArgument, "unknown texture handle");
    }
    const AtlasTexture& atlas = found->second;
    const std::size_t row_bytes = static_cast<std::size_t>(atlas.width) * 4;
    if (stride_bytes < row_bytes ||
        static_cast<std::size_t>(atlas.height) * stride_bytes > size) {
      return status(Status::InvalidArgument, "the texture upload is truncated");
    }
    @autoreleasepool {
      // The bytes are canonical premultiplied RGBA8, top-left, row-major, so
      // they can be copied into the texture directly in a single region call.
      [atlas.texture replaceRegion:MTLRegionMake2D(0, 0, atlas.width, atlas.height)
                       mipmapLevel:0
                         withBytes:pixels
                       bytesPerRow:stride_bytes];
    }
    return ok();
  }

  Status delete_texture(dispatch::TextureId id) override {
    if (id == dispatch::kInvalidTexture) return ok();
    auto found = textures_.find(id);
    if (found != textures_.end()) {
      if (free_textures_.size() < 4 && found->second.texture != nil) {
        free_textures_.push_back(std::move(found->second));
      }
      textures_.erase(found);
    }
    return ok();
  }

  Status draw(const dispatch::DrawOp& op) override {
    if (op.destination.width <= 0 || op.destination.height <= 0) {
      return status(Status::InvalidArgument, "the draw rectangle is empty");
    }
    if (op.shade != dispatch::ShadeMode::Solid) {
      if (op.texture == dispatch::kInvalidTexture ||
          textures_.find(op.texture) == textures_.end()) {
        return status(Status::InvalidArgument, "the draw refers to an unknown texture");
      }
    }
    if (width_ == 0 || height_ == 0) {
      return status(Status::NoSurface, "no frame has been started");
    }
    if (encoder_ == nil) {
      return status(Status::NoSurface, "no frame has been started");
    }

    @autoreleasepool {
      const bool solid = op.shade == dispatch::ShadeMode::Solid;
      id<MTLTexture> sampled = solid ? white_texture_ : textures_.at(op.texture).texture;
      if (sampled == nil) {
        return status(Status::InvalidArgument, "the draw refers to an unknown texture");
      }

      const float left = static_cast<float>(op.destination.x);
      const float top = static_cast<float>(op.destination.y);
      const float right = static_cast<float>(op.destination.x + op.destination.width);
      const float bottom = static_cast<float>(op.destination.y + op.destination.height);
      const float clip_left = left * 2.0f / static_cast<float>(width_) - 1.0f;
      const float clip_right = right * 2.0f / static_cast<float>(width_) - 1.0f;
      const float clip_top = 1.0f - top * 2.0f / static_cast<float>(height_);
      const float clip_bottom = 1.0f - bottom * 2.0f / static_cast<float>(height_);

      // The texture coordinates are chosen so that the sampled source texel
      // is the canonical nearest mapping
      //   floor(((2*d + 1) * source_extent - 1) / (2 * destination_extent))
      // which is the pixel-centre mapping with the exact tie resolved towards
      // the lower source index.
      //
      // The Metal nearest filter selects the texel floor(u * texture_width),
      // so the coordinates are built in source texel units and then
      // normalized over the texture. In source texel units the destination
      // texel d has to land on
      //   source.x + (d + 0.5) * source_extent / destination_extent
      //            - 0.5 / destination_extent
      // which is exactly the integer rule above, because the floor of that
      // value is the canonical source index. A linear ramp reaches that value
      // at every destination texel when its ends are
      //   source.x - 1 / (2 * destination_extent)
      //   source.x + source_extent - 1 / (2 * destination_extent)
      // The half destination texel shift is what resolves an exact tie
      // towards the lower source index.
      const float texture_width = static_cast<float>([sampled width]);
      const float texture_height = static_cast<float>([sampled height]);
      // Bilinear sampling uses the ordinary texel centre coordinate instead.
      const bool nearest = op.filter == dispatch::FilterMode::Nearest;
      const float destination_extent_x = static_cast<float>(op.destination.width);
      const float destination_extent_y = static_cast<float>(op.destination.height);
      // The shift is half a destination texel for the nearest filter and half
      // a source texel for the bilinear filter.
      const float shift_x = nearest ? 0.5f / destination_extent_x : 0.5f;
      const float shift_y = nearest ? 0.5f / destination_extent_y : 0.5f;
      const float u0 = (static_cast<float>(op.source.x) - shift_x) / texture_width;
      const float u1 = (static_cast<float>(op.source.x + op.source.width) - shift_x) / texture_width;
      const float v0 = (static_cast<float>(op.source.y) - shift_y) / texture_height;
      const float v1 = (static_cast<float>(op.source.y + op.source.height) - shift_y) / texture_height;

      // Eight floats per corner: the clip space position and the texture
      // coordinate. The vertex shader reads the position from the first
      // float4 and the texture coordinate from the second.
      const float vertices[32] = {
          clip_left, clip_top, 0.0f, 1.0f, u0, v0, 0.0f, 0.0f,
          clip_right, clip_top, 0.0f, 1.0f, u1, v0, 0.0f, 0.0f,
          clip_left, clip_bottom, 0.0f, 1.0f, u0, v1, 0.0f, 0.0f,
          clip_right, clip_bottom, 0.0f, 1.0f, u1, v1, 0.0f, 0.0f
      };

      const float tint[4] = {
          static_cast<float>(op.tint.red()) / 255.0f,
          static_cast<float>(op.tint.green()) / 255.0f,
          static_cast<float>(op.tint.blue()) / 255.0f,
          static_cast<float>(op.tint.alpha()) / 255.0f
      };
      const std::int32_t shade = op.shade == dispatch::ShadeMode::Texel
                                     ? 0
                                     : (op.shade == dispatch::ShadeMode::Coverage ? 1 : 2);

      [encoder_ setRenderPipelineState:pipeline_];
      [encoder_ setVertexBytes:vertices length:sizeof(vertices) atIndex:0];
      [encoder_ setFragmentTexture:sampled atIndex:0];
      [encoder_ setFragmentSamplerState:op.filter == dispatch::FilterMode::Bilinear
                                            ? linear_sampler_
                                            : sampler_
                                   atIndex:0];
      // The fragment shader reads the tint from buffer(1) and the shade mode
      // from buffer(2), so the encoder must bind them at those indices.
      [encoder_ setFragmentBytes:tint length:sizeof(tint) atIndex:1];
      [encoder_ setFragmentBytes:&shade length:sizeof(shade) atIndex:2];
      [encoder_ drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
    return ok();
  }

  Status read_frame(std::vector<std::uint8_t>& pixels, std::uint32_t& width,
                    std::uint32_t& height) override {
    if (width_ == 0 || height_ == 0) {
      return status(Status::NoSurface, "no frame has been started");
    }
    if (encoder_ != nil) {
      [encoder_ endEncoding];
      encoder_ = nil;
      [commands_ commit];
      [commands_ waitUntilCompleted];
      commands_status_ = commands_.status;
      commands_ = nil;
      if (commands_status_ != MTLCommandBufferStatusCompleted) {
        return status(Status::DeviceLost, "the Metal command buffer did not complete");
      }
    }
    @autoreleasepool {
      const std::size_t row_bytes = static_cast<std::size_t>(width_) * 4;
      std::vector<std::uint8_t> raw(row_bytes * height_);
      [target_ getBytes:raw.data()
             bytesPerRow:row_bytes
              fromRegion:MTLRegionMake2D(0, 0, width_, height_)
             mipmapLevel:0];
      // Metal's framebuffer origin is the top-left corner, which is the
      // orientation of the common image contract, so no row flip is needed.
      pixels = std::move(raw);
    }
    width = width_;
    height = height_;
    return ok();
  }

  Status finish_frame_for_texture(void** mtl_texture_out, std::uint32_t& width,
                                  std::uint32_t& height) override {
    if (mtl_texture_out == nullptr) {
      return status(Status::InvalidArgument, "texture output pointer is null");
    }
    if (width_ == 0 || height_ == 0 || target_ == nil) {
      return status(Status::NoSurface, "no frame has been started");
    }
    if (encoder_ != nil) {
      [encoder_ endEncoding];
      encoder_ = nil;
      [commands_ commit];
      [commands_ waitUntilCompleted];
      commands_status_ = commands_.status;
      commands_ = nil;
      if (commands_status_ != MTLCommandBufferStatusCompleted) {
        return status(Status::DeviceLost, "the Metal command buffer did not complete");
      }
    }
    *mtl_texture_out = (__bridge void*)target_;
    width = width_;
    height = height_;
    return ok();
  }

 private:
  bool initialise(id<MTLDevice> device, std::string& error) {
    @autoreleasepool {
      device_ = device;
      queue_ = [device newCommandQueue];
      if (queue_ == nil) {
        error = "the Metal device did not create a command queue";
        return false;
      }
      [queue_ setLabel:@"neo.metal"];

      NSError* ns_error = nil;
      id<MTLLibrary> library = [device newLibraryWithSource:
          [NSString stringWithUTF8String:kShaderSource] options:nil error:&ns_error];
      if (library == nil) {
        error = "the Metal shader library did not compile";
        if (ns_error != nil) {
          const char* description = [[ns_error localizedDescription] UTF8String];
          if (description != nullptr) {
            error += ": ";
            error += description;
          }
        }
        return false;
      }

      id<MTLFunction> vertex_function = [library newFunctionWithName:@"metal_vertex"];
      id<MTLFunction> fragment_function = [library newFunctionWithName:@"metal_fragment"];
      if (vertex_function == nil || fragment_function == nil) {
        error = "the Metal shader library does not export the expected functions";
        return false;
      }

      MTLRenderPipelineDescriptor* pipeline_descriptor =
          [[MTLRenderPipelineDescriptor alloc] init];
      pipeline_descriptor.vertexFunction = vertex_function;
      pipeline_descriptor.fragmentFunction = fragment_function;
      pipeline_descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
      pipeline_descriptor.colorAttachments[0].blendingEnabled = YES;
      pipeline_descriptor.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
      pipeline_descriptor.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
      pipeline_descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      pipeline_descriptor.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      pipeline_descriptor.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
      pipeline_descriptor.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
      pipeline_ = [device newRenderPipelineStateWithDescriptor:pipeline_descriptor error:&ns_error];
      if (pipeline_ == nil) {
        error = "the Metal render pipeline did not compile";
        if (ns_error != nil) {
          const char* description = [[ns_error localizedDescription] UTF8String];
          if (description != nullptr) {
            error += ": ";
            error += description;
          }
        }
        return false;
      }

      MTLSamplerDescriptor* sampler_descriptor = [[MTLSamplerDescriptor alloc] init];
      sampler_descriptor.minFilter = MTLSamplerMinMagFilterNearest;
      sampler_descriptor.magFilter = MTLSamplerMinMagFilterNearest;
      sampler_descriptor.mipFilter = MTLSamplerMipFilterNearest;
      sampler_descriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
      sampler_descriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
      sampler_ = [device newSamplerStateWithDescriptor:sampler_descriptor];
      if (sampler_ == nil) {
        error = "the Metal device did not create a sampler state";
        return false;
      }

      // A second sampler state for the bilinear filter, so that a bilinear
      // draw is sampled by the hardware with a linear filter and not by the
      // nearest filter.
      MTLSamplerDescriptor* linear_descriptor = [[MTLSamplerDescriptor alloc] init];
      linear_descriptor.minFilter = MTLSamplerMinMagFilterLinear;
      linear_descriptor.magFilter = MTLSamplerMinMagFilterLinear;
      linear_descriptor.mipFilter = MTLSamplerMipFilterNearest;
      linear_descriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
      linear_descriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
      linear_sampler_ = [device newSamplerStateWithDescriptor:linear_descriptor];
      if (linear_sampler_ == nil) {
        error = "the Metal device did not create the bilinear sampler state";
        return false;
      }

      // A one by one opaque white texture for the solid fill path.
      MTLTextureDescriptor* white_descriptor =
          [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                             width:1
                                                            height:1
                                                         mipmapped:NO];
      white_descriptor.usage = MTLTextureUsageShaderRead;
      white_descriptor.storageMode = MTLStorageModeManaged;
      white_texture_ = [device newTextureWithDescriptor:white_descriptor];
      if (white_texture_ == nil) {
        error = "the Metal device did not create the white texture";
        return false;
      }
      const std::uint8_t white[4] = {255, 255, 255, 255};
      [white_texture_ replaceRegion:MTLRegionMake2D(0, 0, 1, 1)
                        mipmapLevel:0
                          withBytes:white
                        bytesPerRow:4];
    }
    return true;
  }

  Status create_target(std::uint32_t width, std::uint32_t height) {
    @autoreleasepool {
      MTLTextureDescriptor* descriptor =
          [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                             width:width
                                                            height:height
                                                         mipmapped:NO];
      descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      descriptor.storageMode = MTLStorageModeManaged;
      id<MTLTexture> target = [device_ newTextureWithDescriptor:descriptor];
      if (target == nil) {
        return status(Status::DeviceLost, "the Metal device did not create the render target");
      }
      target_ = target;
    }
    return ok();
  }

  void release() {
    @autoreleasepool {
      // An open render encoder has to be ended before it is released, and a
      // command buffer that was committed has to be drained, otherwise the
      // Metal runtime aborts the process.
      if (encoder_ != nil) {
        [encoder_ endEncoding];
        encoder_ = nil;
      }
      if (commands_ != nil) {
        if ([commands_ status] == MTLCommandBufferStatusNotEnqueued) {
          [commands_ commit];
        }
        [commands_ waitUntilCompleted];
        commands_status_ = [commands_ status];
        commands_ = nil;
      }
      pipeline_ = nil;
      sampler_ = nil;
      linear_sampler_ = nil;
      white_texture_ = nil;
      target_ = nil;
      textures_.clear();
      free_textures_.clear();
      device_ = nil;
      queue_ = nil;
    }
  }

  id<MTLDevice> device_ = nil;
  id<MTLCommandQueue> queue_ = nil;
  id<MTLRenderPipelineState> pipeline_ = nil;
  id<MTLSamplerState> sampler_ = nil;
  id<MTLSamplerState> linear_sampler_ = nil;
  id<MTLTexture> white_texture_ = nil;
  id<MTLTexture> target_ = nil;
  id<MTLRenderCommandEncoder> encoder_ = nil;
  id<MTLCommandBuffer> commands_ = nil;
  MTLCommandBufferStatus commands_status_ = MTLCommandBufferStatusNotEnqueued;
  MTLScissorRect scissor_{0, 0, 0, 0};
  bool clip_active_ = false;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  dispatch::TextureId next_texture_ = 1;
  std::unordered_map<dispatch::TextureId, AtlasTexture> textures_;
  std::vector<AtlasTexture> free_textures_;
};

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------

class Backend final : public IRenderBackend {
 public:
  ~Backend() override { close(); }

  ProbeResult probe(const SurfaceMetrics& metrics) const override {
    const auto report = probe_report(metrics);
    ProbeResult result;
    result.capabilities = report.capabilities;
    std::string reason;
    const auto state = backend::classify_probe(report, backend::RequiredCapabilities{}, reason);
    result.reason = reason;
    switch (state) {
      case backend::BackendProbeState::Ready:
        result.status = ok();
        break;
      case backend::BackendProbeState::DeviceLost:
        result.status = status(Status::DeviceLost, "the Metal device was lost");
        break;
      case backend::BackendProbeState::UnsupportedSurface:
        result.status = status(Status::Unsupported, "the surface cannot be driven by Metal");
        break;
      case backend::BackendProbeState::MissingCapability:
        result.status = status(Status::Unsupported, "the Metal device lacks a required capability");
        break;
      case backend::BackendProbeState::CompiledOut:
        result.status = status(Status::Unsupported, "Metal is not compiled into this build");
        break;
      case backend::BackendProbeState::Unavailable:
      default:
        result.status = status(Status::NoRenderableBackend, "no Metal device is available");
        break;
    }
    return result;
  }

  Status open(ISurfacePort& surface, const SurfaceMetrics& metrics,
              Generation generation) override {
    if (open_) return status(Status::InvalidArgument, "backend is already open");
    if (metrics.width_px == 0 || metrics.height_px == 0) {
      return status(Status::InvalidArgument, "surface dimensions are zero");
    }
    if (generation == 0) {
      return status(Status::InvalidArgument, "the backend generation must be non-zero");
    }
    if (has_opened_ && generation <= last_open_generation_) {
      return status(Status::StaleGeneration, "the backend generation did not advance");
    }
    std::string error;
    auto dispatch = make_dispatch(error);
    if (!dispatch) {
      // There is no silent CPU or Direct fallback here. The chain base moves
      // to the next candidate instead.
      return status(Status::NoRenderableBackend, "no Metal device is available");
    }
    surface_ = &surface;
    metrics_ = metrics;
    generation_ = generation;
    last_open_generation_ = generation;
    has_opened_ = true;
    open_ = true;
    next_slot_ = 1;
    next_sequence_ = 1;
    textures_.clear();
    pending_.clear();
    completed_.clear();
    dispatch_ = std::move(dispatch);
    return ok();
  }

  Result<TextureKey> upload(ImageView image) override {
    if (!open_ || !dispatch_) {
      return Result<TextureKey>{status(Status::NoSurface, "the backend is not open"), std::nullopt};
    }
    auto converted = canonical(image);
    if (!converted.status.ok()) return Result<TextureKey>{converted.status, std::nullopt};
    dispatch::TextureId id = dispatch::kInvalidTexture;
    auto created = dispatch_->create_texture(id, image.width, image.height);
    if (!created.ok()) return Result<TextureKey>{created, std::nullopt};
    auto uploaded = dispatch_->upload_texture(id, (*converted.value).data(),
                                              (*converted.value).size(),
                                              image.width * 4);
    if (!uploaded.ok()) {
      dispatch_->delete_texture(id);
      return Result<TextureKey>{uploaded, std::nullopt};
    }
    const auto slot = next_slot_++;
    textures_.emplace(slot, Texture{id, image.width, image.height});
    return Result<TextureKey>{ok(), TextureKey{slot, generation_}};
  }

  Status release_texture(TextureKey key) override {
    if (!open_ || !dispatch_) return status(Status::NoSurface, "the backend is not open");
    if (key.generation != generation_) {
      return status(Status::StaleGeneration, "the texture generation is stale");
    }
    auto found = textures_.find(key.slot);
    if (found == textures_.end()) {
      return status(Status::InvalidArgument, "unknown texture key");
    }
    dispatch_->delete_texture(found->second.id);
    textures_.erase(found);
    return ok();
  }

  Result<PresentToken> render(const FramePacket& packet) override {
    if (!open_ || surface_ == nullptr || !dispatch_) {
      return Result<PresentToken>{status(Status::NoSurface, "no surface is open"), std::nullopt};
    }
    const std::size_t pixels =
        static_cast<std::size_t>(metrics_.width_px) * metrics_.height_px;
    if (pixels > std::numeric_limits<std::size_t>::max() / 4) {
      return Result<PresentToken>{status(Status::OutOfMemory, "surface size overflow"), std::nullopt};
    }
    if (packet.metrics.width_px != metrics_.width_px ||
        packet.metrics.height_px != metrics_.height_px ||
        packet.metrics.generation != metrics_.generation) {
      return Result<PresentToken>{status(Status::StaleGeneration, "the frame metrics do not match the open surface"), std::nullopt};
    }
    auto started = dispatch_->begin_frame(metrics_.width_px, metrics_.height_px);
    if (!started.ok()) return Result<PresentToken>{started, std::nullopt};

    if (packet.vm_frame) {
      auto frame = frame_bytes(*packet.vm_frame);
      if (!frame.status.ok()) return Result<PresentToken>{frame.status, std::nullopt};
      dispatch::TextureId id = dispatch::kInvalidTexture;
      auto created = dispatch_->create_texture(id, packet.vm_frame->width,
                                               packet.vm_frame->height);
      if (!created.ok()) return Result<PresentToken>{created, std::nullopt};
      auto uploaded = dispatch_->upload_texture(id, (*frame.value).data(),
                                                (*frame.value).size(),
                                                packet.vm_frame->width * 4);
      if (!uploaded.ok()) {
        dispatch_->delete_texture(id);
        return Result<PresentToken>{uploaded, std::nullopt};
      }
      dispatch::DrawOp op;
      op.destination = dispatch::RectI{0, 0, static_cast<std::int32_t>(metrics_.width_px),
                                       static_cast<std::int32_t>(metrics_.height_px)};
      op.source = dispatch::RectI{0, 0, static_cast<std::int32_t>(packet.vm_frame->width),
                                  static_cast<std::int32_t>(packet.vm_frame->height)};
      op.texture = id;
      op.filter = dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Texel;
      auto drawn = dispatch_->draw(op);
      dispatch_->delete_texture(id);
      if (!drawn.ok()) return Result<PresentToken>{drawn, std::nullopt};
    }

    if (packet.gui) {
      if (packet.gui->layout_generation != metrics_.generation) {
        return Result<PresentToken>{status(Status::StaleGeneration, "the draw list generation is stale"), std::nullopt};
      }
      std::vector<Clip> clips;
      clips.push_back(Clip{0, 0, metrics_.width_px, metrics_.height_px});
      auto applied = dispatch_->set_clip(dispatch::RectI{
          0, 0, static_cast<std::int32_t>(metrics_.width_px),
          static_cast<std::int32_t>(metrics_.height_px)});
      if (!applied.ok()) return Result<PresentToken>{applied, std::nullopt};
      for (const auto& command : packet.gui->commands) {
        auto s = draw(command, clips);
        if (!s.ok()) return Result<PresentToken>{s, std::nullopt};
      }
      if (clips.size() != 1) {
        return Result<PresentToken>{status(Status::InvalidArgument, "the clip stack is unbalanced"), std::nullopt};
      }
    }

    if (dynamic_cast<IMetalTextureSurface*>(surface_) != nullptr) {
      void* texture_handle = nullptr;
      std::uint32_t tex_width = 0, tex_height = 0;
      auto finished =
          dispatch_->finish_frame_for_texture(&texture_handle, tex_width, tex_height);
      if (finished.ok() && texture_handle != nullptr) {
        if (tex_width != metrics_.width_px || tex_height != metrics_.height_px) {
          return Result<PresentToken>{
              status(Status::InvalidArgument, "the rendered texture size does not match the surface"),
              std::nullopt};
        }
        const PresentToken token{next_sequence_++, generation_};
        pending_.emplace(token.sequence,
                         PendingFrame{ByteBuffer{}, texture_handle, tex_width, tex_height, true});
        return Result<PresentToken>{ok(), token};
      }
      if (finished.code != Status::Unsupported) {
        return Result<PresentToken>{finished, std::nullopt};
      }
    }

    std::vector<std::uint8_t> pixels_out;
    std::uint32_t read_width = 0, read_height = 0;
    auto read = dispatch_->read_frame(pixels_out, read_width, read_height);
    if (!read.ok()) return Result<PresentToken>{read, std::nullopt};
    if (read_width != metrics_.width_px || read_height != metrics_.height_px) {
      return Result<PresentToken>{status(Status::InvalidArgument, "the readback size does not match the surface"), std::nullopt};
    }
    const PresentToken token{next_sequence_++, generation_};
    pending_.emplace(token.sequence,
                     PendingFrame{std::move(pixels_out), nullptr, read_width, read_height, false});
    return Result<PresentToken>{ok(), token};
  }

  Status present(PresentToken token) override {
    if (!open_ || surface_ == nullptr) return status(Status::NoSurface, "no surface is open");
    if (token.backend_generation != generation_) {
      return status(Status::StaleGeneration, "the present token is stale");
    }
    auto found = pending_.find(token.sequence);
    if (found == pending_.end()) {
      return status(Status::InvalidArgument, "unknown or already presented token");
    }
    Status result;
    if (found->second.direct_texture) {
      auto* direct_surface = dynamic_cast<IMetalTextureSurface*>(surface_);
      if (direct_surface == nullptr) {
        return status(Status::NoSurface, "surface does not support direct Metal presentation");
      }
      result = direct_surface->present_metal_texture(
          found->second.mtl_texture, found->second.width, found->second.height);
    } else {
      ImageView view{PixelFormat::Rgba8888, metrics_.width_px, metrics_.height_px,
                     metrics_.width_px * 4,
                     Bytes{found->second.pixels.data(), found->second.pixels.size()}};
      result = surface_->present_cpu(view);
    }
    if (!result.ok()) return result;
    pending_.erase(found);
    completed_.insert(token.sequence);
    return ok();
  }

  bool completed(PresentToken token) const override {
    return open_ && token.backend_generation == generation_ &&
           completed_.count(token.sequence) != 0;
  }

  Status close() override {
    if (!open_) return ok();
    open_ = false;
    surface_ = nullptr;
    if (dispatch_) {
      for (const auto& entry : textures_) {
        dispatch_->delete_texture(entry.second.id);
      }
    }
    textures_.clear();
    pending_.clear();
    completed_.clear();
    dispatch_.reset();
    if (generation_ != std::numeric_limits<Generation>::max()) ++generation_;
    return ok();
  }

 private:
  struct Texture {
    dispatch::TextureId id = dispatch::kInvalidTexture;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };

  static std::unique_ptr<dispatch::IMetalDispatch> make_dispatch(std::string& error) {
#if defined(NEO_METAL_TEST_SEAM)
    // The test seam is compiled out of a production build, so the product
    // path below is the only path of a production binary.
    auto factory = dispatch::test_factory();
    if (factory) {
      auto created = factory(error);
      if (!created) error = "the installed dispatch factory failed";
      return created;
    }
#endif
    // The product path always uses the real Metal device. There is no CPU or
    // Direct substitute here.
    return MetalDispatch::create(error);
  }

  Result<ByteBuffer> frame_bytes(const FrameLease& frame) const {
    if (!frame.storage) {
      return Result<ByteBuffer>{status(Status::InvalidArgument, "the frame storage is absent"), std::nullopt};
    }
    return canonical(ImageView{frame.format, frame.width, frame.height, frame.stride_bytes,
                               Bytes{frame.storage->data(), frame.storage->size()}});
  }

  Status texture(TextureKey key, const Texture** result) const {
    if (key.generation != generation_) {
      return status(Status::StaleGeneration, "the texture generation is stale");
    }
    auto it = textures_.find(key.slot);
    if (it == textures_.end()) {
      return status(Status::InvalidArgument, "unknown or released texture");
    }
    *result = &it->second;
    return ok();
  }

  Status draw(const DrawCommand& c, std::vector<Clip>& clips) {
    if (c.kind == DrawKind::PushClip) {
      if (!positive_rect(c.destination)) {
        return status(Status::InvalidArgument, "invalid clip rectangle");
      }
      clips.push_back(intersect(clips.back(), c.destination));
      return apply_clip(clips.back());
    }
    if (c.kind == DrawKind::PopClip) {
      if (clips.size() <= 1) return status(Status::InvalidArgument, "clip stack underflow");
      clips.pop_back();
      return apply_clip(clips.back());
    }
    if (clips.empty()) return status(Status::InvalidArgument, "the clip stack is empty");
    if (c.kind == DrawKind::GlyphRun) {
      for (const auto& glyph : c.glyphs) {
        if (!glyph.premultiplied_rgba.is_premultiplied() || !source_rect(glyph.source) ||
            !positive_rect(glyph.destination)) {
          return status(Status::InvalidArgument, "invalid glyph");
        }
        const Texture* t = nullptr;
        auto s = texture(glyph.atlas, &t);
        if (!s.ok()) return s;
        if (static_cast<std::int64_t>(glyph.source.x) + glyph.source.width > t->width ||
            static_cast<std::int64_t>(glyph.source.y) + glyph.source.height > t->height) {
          return status(Status::InvalidArgument, "the glyph source exceeds the atlas");
        }
        dispatch::DrawOp op;
        op.destination = to_rect(glyph.destination);
        op.source = to_rect(glyph.source);
        op.texture = t->id;
        op.filter = dispatch::FilterMode::Nearest;
        op.shade = dispatch::ShadeMode::Coverage;
        op.tint = glyph.premultiplied_rgba;
        auto drawn = dispatch_->draw(op);
        if (!drawn.ok()) return drawn;
      }
      return ok();
    }
    if (!positive_rect(c.destination)) {
      return status(Status::InvalidArgument, "invalid destination rectangle");
    }
    if (c.kind == DrawKind::FillRect) {
      if (!c.premultiplied_rgba.is_premultiplied()) {
        return status(Status::InvalidArgument, "the fill colour is not premultiplied");
      }
      dispatch::DrawOp op;
      op.destination = to_rect(c.destination);
      op.filter = dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Solid;
      op.tint = c.premultiplied_rgba;
      return dispatch_->draw(op);
    }
    if (c.kind == DrawKind::Image) {
      if (!source_rect(c.source)) {
        return status(Status::InvalidArgument, "invalid source rectangle");
      }
      const Texture* t = nullptr;
      auto s = texture(c.texture, &t);
      if (!s.ok()) return s;
      if (static_cast<std::int64_t>(c.source.x) + c.source.width > t->width ||
          static_cast<std::int64_t>(c.source.y) + c.source.height > t->height) {
        return status(Status::InvalidArgument, "the source rectangle exceeds the texture");
      }
      dispatch::DrawOp op;
      op.destination = to_rect(c.destination);
      op.source = to_rect(c.source);
      op.texture = t->id;
      op.filter = c.sampling == Sampling::Bilinear ? dispatch::FilterMode::Bilinear
                                                   : dispatch::FilterMode::Nearest;
      op.shade = dispatch::ShadeMode::Texel;
      return dispatch_->draw(op);
    }
    return status(Status::Unsupported, "unknown draw kind");
  }

  Status apply_clip(const Clip& clip) {
    const auto left = std::max<std::int64_t>(clip.left, 0);
    const auto top = std::max<std::int64_t>(clip.top, 0);
    const auto right = std::min<std::int64_t>(clip.right, metrics_.width_px);
    const auto bottom = std::min<std::int64_t>(clip.bottom, metrics_.height_px);
    if (right <= left || bottom <= top) {
      return dispatch_->set_clip(dispatch::RectI{0, 0, 0, 0});
    }
    return dispatch_->set_clip(dispatch::RectI{static_cast<std::int32_t>(left),
                                               static_cast<std::int32_t>(top),
                                               static_cast<std::int32_t>(right - left),
                                               static_cast<std::int32_t>(bottom - top)});
  }

  static dispatch::RectI to_rect(const Rect& r) {
    return dispatch::RectI{r.x, r.y, r.width, r.height};
  }

  struct PendingFrame {
    ByteBuffer pixels;
    void* mtl_texture = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool direct_texture = false;
  };

  ISurfacePort* surface_ = nullptr;
  SurfaceMetrics metrics_{};
  Generation generation_ = 0;
  Generation last_open_generation_ = 0;
  bool has_opened_ = false;
  bool open_ = false;
  std::uint64_t next_slot_ = 1, next_sequence_ = 1;
  std::unique_ptr<dispatch::IMetalDispatch> dispatch_;
  std::unordered_map<std::uint64_t, Texture> textures_;
  std::unordered_map<std::uint64_t, PendingFrame> pending_;
  std::unordered_set<std::uint64_t> completed_;
};

} // namespace

std::unique_ptr<IRenderBackend> make_backend() { return std::make_unique<Backend>(); }

backend::BackendProbeReport probe_report(const SurfaceMetrics& metrics) {
  backend::BackendProbeReport report;
  // The backend is always compiled in. There is no build option that selects
  // or deselects Metal.
  report.compiled_in = true;

  const bool sane = metrics.width_px != 0 && metrics.height_px != 0;
  report.surface_supported = sane;

  MetalRuntime runtime;
  std::string error;
  if (!runtime.open(error)) {
    // No device: the candidate is unavailable. It is never reported as ready.
    report.runtime_api_available = false;
    report.detail = error;
    return report;
  }

  DeviceCapabilities capabilities;
  if (!confirm_capabilities(runtime.device(), capabilities, error)) {
    report.runtime_api_available = false;
    report.missing_capabilities.emplace_back(error);
    report.detail = error;
    return report;
  }

  report.runtime_api_available = true;

  // The capabilities below are the guarantees of the confirmed Metal device.
  report.capabilities.alpha = true;
  report.capabilities.per_pixel_mask = true;
  report.capabilities.bilinear = true;
  report.capabilities.shader_effects = true;
  report.capabilities.max_texture_width = capabilities.max_texture_width;
  report.capabilities.max_texture_height = capabilities.max_texture_height;

  if (!sane) {
    report.detail = "the surface dimensions are zero";
    return report;
  }
  report.detail = "a real Metal device (" + runtime.name() +
                  ") is present and its required capabilities were confirmed";
  return report;
}

backend::BackendProbeReport ProbeProvider::probe(BackendId id,
                                                  const SurfaceMetrics& metrics) const {
  if (id != BackendId::Metal) {
    backend::BackendProbeReport report;
    report.compiled_in = false;
    report.detail = "this provider only answers for BackendId::Metal";
    return report;
  }
  return probe_report(metrics);
}

namespace dispatch {

#if defined(NEO_METAL_TEST_SEAM)

namespace {
DispatchFactory& factory_slot() {
  static DispatchFactory factory;
  return factory;
}
} // namespace

void set_test_factory(DispatchFactory factory) { factory_slot() = std::move(factory); }

DispatchFactory test_factory() { return factory_slot(); }

#endif // NEO_METAL_TEST_SEAM

} // namespace dispatch

} // namespace neo::metal
