#include "metal_present.hpp"

#include "metal_present_appkit.hpp"

#include "render/metal.hpp"

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// The consumer build must pass -fobjc-arc: the CAMetalLayer of the
// presentation is an autoreleased object, so without ARC it would not be
// owned by the surface.
#if !__has_feature(objc_arc)
#error "NeoCSCP/platform/mac/metal_present.mm requires ARC: build the consumer with -fobjc-arc"
#endif

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// The shader of the presentation pass. It draws the uploaded frame over the
// whole target with a nearest sampler, so the presented pixels are exactly
// the uploaded bytes.
//
// The texture coordinate origin of Metal is the top-left corner, the same
// orientation as the canonical image contract of the common render ABI.
const char* const kPresentShaderSource =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "\n"
    "struct PresentVertexOut {\n"
    "  float4 position [[position]];\n"
    "  float2 uv;\n"
    "};\n"
    "\n"
    "vertex PresentVertexOut present_vertex(uint vertex_id [[vertex_id]]) {\n"
    "  const float2 positions[4] = {\n"
    "    float2(-1.0f, -1.0f), float2(1.0f, -1.0f),\n"
    "    float2(-1.0f, 1.0f), float2(1.0f, 1.0f)};\n"
    "  const float2 uvs[4] = {\n"
    "    float2(0.0f, 1.0f), float2(1.0f, 1.0f),\n"
    "    float2(0.0f, 0.0f), float2(1.0f, 0.0f)};\n"
    "  PresentVertexOut out;\n"
    "  out.position = float4(positions[vertex_id], 0.0f, 1.0f);\n"
    "  out.uv = uvs[vertex_id];\n"
    "  return out;\n"
    "}\n"
    "\n"
    "fragment float4 present_fragment(PresentVertexOut in [[stage_in]],\n"
    "                                 texture2d<float> frame [[texture(0)]],\n"
    "                                 sampler frame_sampler [[sampler(0)]]) {\n"
    "  return frame.sample(frame_sampler, in.uv);\n"
    "}\n";

// The bytes per row of a texture replacement must be a multiple of this
// value on every Metal device. The upload buffer is padded to it.
constexpr std::size_t kRowAlignment = 256;

std::size_t aligned_stride(std::size_t bytes_per_row) {
  return ((bytes_per_row + kRowAlignment - 1) / kRowAlignment) * kRowAlignment;
}

} // namespace

struct MetalSurface::Impl {
  __strong id<MTLDevice> device = nil;
  __strong id<MTLCommandQueue> queue = nil;
  __strong id<MTLRenderPipelineState> mirror_pipeline = nil;
  __strong id<MTLRenderPipelineState> drawable_pipeline = nil;
  __strong id<MTLSamplerState> sampler = nil;
  __strong id<MTLTexture> frame_texture = nil;
  __strong id<MTLTexture> mirror_texture = nil;
  __strong CAMetalLayer* layer = nil;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool has_presented_frame = false;
  std::vector<std::uint8_t> staging;

  bool open(std::uint32_t requested_width, std::uint32_t requested_height,
            std::string& error) {
    device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
      error = "MTLCreateSystemDefaultDevice() returned nil: this machine has no Metal device";
      return false;
    }
    queue = [device newCommandQueue];
    if (queue == nil) {
      error = "the Metal command queue could not be created";
      return false;
    }
    NSError* ns_error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:@(kPresentShaderSource)
                                                 options:nil
                                                   error:&ns_error];
    if (library == nil) {
      error = "the presentation shader could not be compiled: " +
              std::string(ns_error != nil ? [[ns_error localizedDescription] UTF8String]
                                          : "unknown error");
      return false;
    }
    id<MTLFunction> vertex_function = [library newFunctionWithName:@"present_vertex"];
    id<MTLFunction> fragment_function = [library newFunctionWithName:@"present_fragment"];
    if (vertex_function == nil || fragment_function == nil) {
      error = "the presentation shader functions are missing";
      return false;
    }
    // The output parameter must be __strong: the member it fills keeps the
    // pipeline alive under ARC, so the reference must carry strong ownership
    // as well.
    auto make_pipeline = [&](MTLPixelFormat format, __strong id<MTLRenderPipelineState>& out) {
      MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
      descriptor.vertexFunction = vertex_function;
      descriptor.fragmentFunction = fragment_function;
      descriptor.colorAttachments[0].pixelFormat = format;
      descriptor.colorAttachments[0].blendingEnabled = NO;
      NSError* pipeline_error = nil;
      out = [device newRenderPipelineStateWithDescriptor:descriptor error:&pipeline_error];
      return out != nil;
    };
    if (!make_pipeline(MTLPixelFormatRGBA8Unorm, mirror_pipeline) ||
        !make_pipeline(MTLPixelFormatBGRA8Unorm, drawable_pipeline)) {
      error = "the presentation render pipeline could not be created";
      return false;
    }
    MTLSamplerDescriptor* sampler_descriptor = [MTLSamplerDescriptor new];
    sampler_descriptor.minFilter = MTLSamplerMinMagFilterNearest;
    sampler_descriptor.magFilter = MTLSamplerMinMagFilterNearest;
    sampler_descriptor.mipFilter = MTLSamplerMipFilterNearest;
    sampler_descriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sampler_descriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
    sampler = [device newSamplerStateWithDescriptor:sampler_descriptor];
    if (sampler == nil) {
      error = "the presentation sampler could not be created";
      return false;
    }
    layer = [CAMetalLayer layer];
    layer.device = device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.allowsNextDrawableTimeout = YES;
    if (!resize(requested_width, requested_height)) {
      error = "the presentation textures could not be created";
      return false;
    }
    return true;
  }

  bool resize(std::uint32_t requested_width, std::uint32_t requested_height) {
    if (requested_width == 0 || requested_height == 0) return false;
    width = requested_width;
    height = requested_height;
    layer.drawableSize = CGSizeMake(static_cast<double>(width),
                                    static_cast<double>(height));
    MTLTextureDescriptor* frame_descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                             width:width
                                                            height:height
                                                       mipmapped:NO];
    frame_descriptor.usage = MTLTextureUsageShaderRead;
    frame_descriptor.storageMode = MTLStorageModeShared;
    frame_texture = [device newTextureWithDescriptor:frame_descriptor];
    has_presented_frame = false;
    MTLTextureDescriptor* mirror_descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                             width:width
                                                            height:height
                                                       mipmapped:NO];
    mirror_descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    mirror_descriptor.storageMode = MTLStorageModePrivate;
    mirror_texture = [device newTextureWithDescriptor:mirror_descriptor];
    return frame_texture != nil && mirror_texture != nil;
  }

  // Draws the given texture over the whole target.
  void draw_quad(id<MTLRenderCommandEncoder> encoder,
                 id<MTLRenderPipelineState> pipeline,
                 id<MTLTexture> source_texture) {
    [encoder setRenderPipelineState:pipeline];
    [encoder setFragmentTexture:source_texture atIndex:0];
    [encoder setFragmentSamplerState:sampler atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
  }

  // Uploads the image into the frame texture. The rows are copied into a
  // padded buffer, because the bytes per row of a texture replacement must
  // be a multiple of the row alignment.
  bool upload(ImageView image, std::string& error) {
    const std::size_t bytes_per_row = static_cast<std::size_t>(image.width) * 4;
    if (image.stride_bytes < bytes_per_row) {
      error = "the image stride is shorter than one row";
      return false;
    }
    const std::size_t needed = static_cast<std::size_t>(image.height) * image.stride_bytes;
    if (image.bytes.data == nullptr || image.bytes.size < needed) {
      error = "the image bytes are shorter than the image";
      return false;
    }
    const std::size_t padded = aligned_stride(bytes_per_row);
    if (padded == image.stride_bytes) {
      [frame_texture replaceRegion:MTLRegionMake2D(0, 0, image.width, image.height)
                       mipmapLevel:0
                         withBytes:image.bytes.data
                       bytesPerRow:padded];
      return true;
    }
    const std::size_t total = padded * static_cast<std::size_t>(image.height);
    if (staging.size() != total) {
      try {
        staging.resize(total);
      } catch (...) {
        error = "the upload staging buffer could not be allocated";
        return false;
      }
    }
    std::uint8_t* dst = staging.data();
    for (std::uint32_t y = 0; y < image.height; ++y) {
      std::memcpy(dst + static_cast<std::size_t>(y) * padded,
                  image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes,
                  bytes_per_row);
    }
    [frame_texture replaceRegion:MTLRegionMake2D(0, 0, image.width, image.height)
                     mipmapLevel:0
                       withBytes:dst
                     bytesPerRow:padded];
    return true;
  }
};

MetalSurface::MetalSurface() : impl_(new Impl()) {}

MetalSurface::~MetalSurface() = default;

std::unique_ptr<MetalSurface> MetalSurface::create(std::uint32_t width,
                                                    std::uint32_t height,
                                                    std::string* error) {
  if (width == 0 || height == 0) {
    if (error != nullptr) *error = "the presented size is not positive";
    return nullptr;
  }
  std::unique_ptr<MetalSurface> surface(new MetalSurface());
  std::string reason;
  if (!surface->impl_->open(width, height, reason)) {
    if (error != nullptr) *error = reason;
    return nullptr;
  }
  surface->stats_.device_name = [[surface->impl_->device name] UTF8String] != nullptr
                                    ? [[surface->impl_->device name] UTF8String]
                                    : "";
  return surface;
}

Result<SurfaceMetrics> MetalSurface::metrics() const {
  if (impl_ == nullptr || impl_->layer == nil) {
    return Result<SurfaceMetrics>{status(Status::NoSurface, "no Metal layer is open"), std::nullopt};
  }
  SurfaceMetrics metrics;
  metrics.width_px = impl_->width;
  metrics.height_px = impl_->height;
  metrics.logical_scale = Rational{impl_->width, impl_->width == 0 ? 1 : impl_->width};
  metrics.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(impl_->width),
                               static_cast<std::int32_t>(impl_->height)};
  return Result<SurfaceMetrics>{Status{}, metrics};
}

Status MetalSurface::present_cpu(ImageView image) {
  if (impl_ == nullptr || impl_->layer == nil) {
    return status(Status::NoSurface, "no Metal layer is open");
  }
  if (image.format != PixelFormat::Rgba8888) {
    return status(Status::UnsupportedFormat, "the presented image is not RGBA8");
  }
  if (image.width != impl_->width || image.height != impl_->height) {
    return status(Status::InvalidArgument, "the presented image does not match the surface size");
  }
  std::string error;
  if (!impl_->upload(image, error)) {
    return status(Status::InvalidArgument, error.c_str());
  }
  ++stats_.uploads;
  return present_metal_texture((__bridge void*)impl_->frame_texture,
                               impl_->width, impl_->height);
}

Status MetalSurface::present_metal_texture(void* mtl_texture,
                                           std::uint32_t width,
                                           std::uint32_t height) {
  if (impl_ == nullptr || impl_->layer == nil) {
    return status(Status::NoSurface, "no Metal layer is open");
  }
  if (mtl_texture == nullptr) {
    return status(Status::InvalidArgument, "the Metal texture handle is null");
  }
  if (width != impl_->width || height != impl_->height) {
    return status(Status::InvalidArgument, "the presented texture does not match the surface size");
  }
  id<MTLTexture> source_texture = (__bridge id<MTLTexture>)mtl_texture;
  if (source_texture == nil ||
      [source_texture width] != impl_->width ||
      [source_texture height] != impl_->height) {
    return status(Status::InvalidArgument, "the Metal texture dimensions do not match the surface");
  }

  @autoreleasepool {
    id<CAMetalDrawable> drawable = [impl_->layer nextDrawable];
    if (drawable == nil) {
      ++stats_.failed_drawables;
      return status(Status::NoSurface, "the Metal layer refused to give a drawable");
    }

    id<MTLCommandBuffer> buffer = [impl_->queue commandBuffer];
    if (buffer == nil) {
      return status(Status::DeviceLost, "the Metal command buffer could not be created");
    }

    // Capture the same pixels for explicit observer readback. This extra GPU
    // pass is required because the drawable is ephemeral and may be recycled.
    MTLRenderPassDescriptor* mirror_pass = [MTLRenderPassDescriptor renderPassDescriptor];
    mirror_pass.colorAttachments[0].texture = impl_->mirror_texture;
    // The fullscreen quad overwrites the whole attachment, so skip a redundant clear.
    mirror_pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    mirror_pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> mirror_encoder =
        [buffer renderCommandEncoderWithDescriptor:mirror_pass];
    impl_->draw_quad(mirror_encoder, impl_->mirror_pipeline, source_texture);
    [mirror_encoder endEncoding];

    MTLRenderPassDescriptor* drawable_pass = [MTLRenderPassDescriptor renderPassDescriptor];
    drawable_pass.colorAttachments[0].texture = [drawable texture];
    drawable_pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    drawable_pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    drawable_pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
    id<MTLRenderCommandEncoder> drawable_encoder =
        [buffer renderCommandEncoderWithDescriptor:drawable_pass];
    impl_->draw_quad(drawable_encoder, impl_->drawable_pipeline, source_texture);
    [drawable_encoder endEncoding];

    [buffer presentDrawable:drawable];
    [buffer commit];
    [buffer waitUntilCompleted];
    if (buffer.error != nil) {
      return status(Status::DeviceLost, "the Metal command buffer failed");
    }
    impl_->has_presented_frame = true;
    ++stats_.presented_frames;
  }
  return Status{};
}

Status MetalSurface::resize(std::uint32_t width, std::uint32_t height) {
  if (impl_ == nullptr) return status(Status::NoSurface, "no Metal layer is open");
  if (width == 0 || height == 0) {
    return status(Status::InvalidArgument, "the presented size is not positive");
  }
  if (!impl_->resize(width, height)) {
    return status(Status::OutOfMemory, "the presentation textures could not be created");
  }
  return Status{};
}

Result<std::vector<std::uint8_t>> MetalSurface::read_back_last_present(
    std::uint32_t* width, std::uint32_t* height) {
  if (impl_ == nullptr || impl_->mirror_texture == nil) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::NoSurface, "no Metal layer is open"), std::nullopt};
  }
  if (!impl_->has_presented_frame) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::NoSurface, "no current frame has been presented"), std::nullopt};
  }
  const std::size_t bytes_per_row = static_cast<std::size_t>(impl_->width) * 4;
  const std::size_t padded = aligned_stride(bytes_per_row);
  id<MTLBuffer> readback = [impl_->device newBufferWithLength:padded * impl_->height
                                                       options:MTLResourceStorageModeShared];
  if (readback == nil) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::OutOfMemory, "the readback buffer could not be created"), std::nullopt};
  }
  id<MTLCommandBuffer> buffer = [impl_->queue commandBuffer];
  if (buffer == nil) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::DeviceLost, "the Metal command buffer could not be created"), std::nullopt};
  }
  id<MTLBlitCommandEncoder> blit = [buffer blitCommandEncoder];
    [blit copyFromTexture:impl_->mirror_texture
                sourceSlice:0
                sourceLevel:0
           sourceOrigin:MTLOriginMake(0, 0, 0)
             sourceSize:MTLSizeMake(impl_->width, impl_->height, 1)
                  toBuffer:readback
         destinationOffset:0
    destinationBytesPerRow:padded
destinationBytesPerImage:padded * impl_->height
                   options:MTLBlitOptionNone];
  [blit endEncoding];
  [buffer commit];
  [buffer waitUntilCompleted];
  if (buffer.error != nil) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::DeviceLost, "the Metal readback command buffer failed"), std::nullopt};
  }
  std::vector<std::uint8_t> pixels;
  try {
    pixels.resize(bytes_per_row * impl_->height);
  } catch (...) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::OutOfMemory, "the readback image could not be allocated"), std::nullopt};
  }
  const auto* source = static_cast<const std::uint8_t*>(readback.contents);
  for (std::uint32_t y = 0; y < impl_->height; ++y) {
    std::memcpy(pixels.data() + static_cast<std::size_t>(y) * bytes_per_row,
                source + static_cast<std::size_t>(y) * padded, bytes_per_row);
  }
  if (width != nullptr) *width = impl_->width;
  if (height != nullptr) *height = impl_->height;
  return Result<std::vector<std::uint8_t>>{Status{}, std::move(pixels)};
}

Result<MetalPresent> create_metal_present(std::uint32_t width, std::uint32_t height,
                                          std::string* error) {
  if (width == 0 || height == 0) {
    if (error != nullptr) *error = "the presented size is not positive";
    return Result<MetalPresent>{status(Status::InvalidArgument, "the presented size is not positive"),
                                std::nullopt};
  }
  auto surface = MetalSurface::create(width, height, error);
  if (!surface) {
    return Result<MetalPresent>{status(Status::Unavailable, "no Metal device is present"),
                                std::nullopt};
  }
  MetalPresent present;
  present.surface = std::move(surface);
  present.backend = metal::make_backend();
  if (!present.backend) {
    return Result<MetalPresent>{status(Status::NoRenderableBackend, "the Metal backend could not be created"),
                                std::nullopt};
  }
  return Result<MetalPresent>{Status{}, std::move(present)};
}

Status MetalViewBinder::attach(MetalSurface& surface, NSView* view) {
  if (view == nil) return status(Status::InvalidArgument, "the view is missing");
  if (surface.impl_ == nullptr || surface.impl_->layer == nil) {
    return status(Status::NoSurface, "no Metal layer is open");
  }
  const CGFloat scale = view.window != nil ? view.window.backingScaleFactor : 1.0;
  const NSRect bounds = view.bounds;
  const auto width = static_cast<std::uint32_t>(bounds.size.width * scale);
  const auto height = static_cast<std::uint32_t>(bounds.size.height * scale);
  if (width == 0 || height == 0) {
    return status(Status::InvalidArgument, "the view has no size");
  }
  const auto resized = surface.resize(width, height);
  if (!resized.ok()) return resized;
  view.layer = surface.impl_->layer;
  surface.impl_->layer.contentsScale = scale;
  surface.impl_->layer.drawableSize =
      CGSizeMake(bounds.size.width * scale, bounds.size.height * scale);
  view.needsLayout = YES;
  return Status{};
}

Status configure_metal_screen(const MetalPresent& present, ScreenConfig* config) {
  if (config == nullptr) return status(Status::InvalidArgument, "the screen configuration is missing");
  if (!present.surface || !present.backend) {
    return status(Status::InvalidArgument, "the Metal presentation is incomplete");
  }
  config->backend = present.backend.get();
  config->surface = present.surface.get();
  if (auto* metal = dynamic_cast<MetalSurface*>(present.surface.get())) {
    config->surface_resizer = [metal](std::uint32_t w, std::uint32_t h) {
      return metal->resize(w, h);
    };
  }
  return Status{};
}

} // namespace neo::mac
