#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#include "cg_present.hpp"

#include "cg_present_appkit.hpp"

#include "render/direct.hpp"

#include <CoreGraphics/CoreGraphics.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// The consumer build must pass -fobjc-arc: the CoreGraphics objects of the
// presentation are Objective-C objects, so without ARC they would not be
// owned by the surface.
#if !__has_feature(objc_arc)
#error "NeoCSCP/platform/mac/cg_present.mm requires ARC: build the consumer with -fobjc-arc"
#endif

// The AppKit view that shows the frames of a CoreGraphics surface.
//
// The view draws the image of the last presented frame in its own graphics
// context. It holds the surface weakly: the surface owns the frames, not the
// other way round.
//
// The class is at the global scope because Objective-C declarations may not
// appear inside a C++ namespace.
@interface NeoCoreGraphicsView : NSView {
  neo::mac::CoreGraphicsSurface* surface_;
}
- (void)setSurface:(neo::mac::CoreGraphicsSurface*)surface;
- (neo::mac::CoreGraphicsSurface*)surface;
// Detaches the view from its surface: the surface is going away and the
// view must not read it any more.
- (void)detachSurface;
@end

@implementation NeoCoreGraphicsView

- (instancetype)initWithFrame:(NSRect)frameRect {
  self = [super initWithFrame:frameRect];
  if (self != nil) {
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
  }
  return self;
}

- (BOOL)wantsUpdateLayer {
  return YES;
}

- (void)updateLayer {
  CALayer* layer = self.layer;
  if (layer == nil || surface_ == nullptr) return;
  CGImageRef image = (CGImageRef)surface_->presented_image_handle();
  if (image == nullptr) return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  layer.contents = (__bridge id)image;
  layer.magnificationFilter = kCAFilterNearest;
  layer.minificationFilter = kCAFilterNearest;
  layer.contentsGravity = kCAGravityResize;
  [CATransaction commit];
}

- (void)setSurface:(neo::mac::CoreGraphicsSurface*)surface {
  surface_ = surface;
  self.wantsLayer = YES;
  self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
  [self setNeedsDisplay:YES];
}

- (neo::mac::CoreGraphicsSurface*)surface { return surface_; }

- (void)detachSurface {
  surface_ = nullptr;
}

@end

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// The bitmap info of the backing store (canonical premultiplied RGBA8).
constexpr CGBitmapInfo kPremultipliedRgba8 =
    static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);

// Native macOS WindowServer / CoreAnimation bitmap layouts (little-endian BGRA8
// / BGRX8). Using native byte order and the display color space avoids
// CoreAnimation's expensive software CMS + pixel-format conversion on commit.
constexpr CGBitmapInfo kNativePremultipliedBgra8 =
    static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
constexpr CGBitmapInfo kNativeOpaqueBgrx8 =
    static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);

// Thread-safe pool of frame buffers backing CGImageRef data providers.
// Recycling large Retina frame buffers avoids repeated vm_allocate / page-fault
// / vm_deallocate cycles on every presented frame while remaining safe if
// CoreAnimation releases an image after the surface is destroyed.
struct FrameBufferPool {
  std::mutex mu;
  std::vector<std::pair<void*, std::size_t>> free_list;

  ~FrameBufferPool() {
    for (auto& entry : free_list) {
      std::free(entry.first);
    }
  }

  void* acquire(std::size_t size) {
    {
      std::lock_guard<std::mutex> lock(mu);
      for (auto it = free_list.begin(); it != free_list.end(); ++it) {
        if (it->second == size) {
          void* ptr = it->first;
          free_list.erase(it);
          return ptr;
        }
      }
    }
    return std::malloc(size);
  }

  void recycle(void* ptr, std::size_t size) {
    if (ptr == nullptr) return;
    std::lock_guard<std::mutex> lock(mu);
    if (free_list.size() < 4) {
      free_list.emplace_back(ptr, size);
      return;
    }
    std::free(ptr);
  }
};

// Returns the byte buffer of a data provider to the pool when CoreGraphics is
// done with the image.
void release_pooled_buffer(void* info, const void* data, std::size_t size) {
  auto* pool_ref = static_cast<std::shared_ptr<FrameBufferPool>*>(info);
  if (pool_ref != nullptr && *pool_ref != nullptr) {
    (*pool_ref)->recycle(const_cast<void*>(data), size);
  } else {
    std::free(const_cast<void*>(data));
  }
  delete pool_ref;
}

} // namespace

struct CoreGraphicsSurface::Impl {
  CGColorSpaceRef color_space = nullptr;
  CGColorSpaceRef display_color_space = nullptr;
  CGContextRef context = nullptr;
  void* backing = nullptr;
  std::size_t backing_size = 0;
  CGImageRef image = nullptr;
  std::uint32_t width = 0, height = 0;
  bool has_presented_frame = false;
  std::shared_ptr<FrameBufferPool> buffer_pool = std::make_shared<FrameBufferPool>();
  // The views that show the frames of this surface. The table holds them
  // weakly: the surface never keeps a view alive.
  NSHashTable<NSView*>* views = nil;

  ~Impl() {
    // The views of the surface are detached before the surface dies: a view
    // that outlives its surface (the switch of the draw method replaces the
    // surface while the window still shows the old view) must not read the
    // dead surface any more.
    if (views != nil) {
      for (NSView* view in views) {
        if ([view isKindOfClass:[NeoCoreGraphicsView class]]) {
          [(NeoCoreGraphicsView*)view detachSurface];
        }
      }
    }
    if (image != nullptr) CGImageRelease(image);
    if (context != nullptr) CGContextRelease(context);
    if (backing != nullptr) std::free(backing);
    if (display_color_space != nullptr) CGColorSpaceRelease(display_color_space);
    if (color_space != nullptr) CGColorSpaceRelease(color_space);
  }

  void refresh_display_color_space(NSView* view) {
    CGColorSpaceRef target = nullptr;
    if (view != nil && view.window != nil) {
      if (view.window.colorSpace != nil) {
        target = view.window.colorSpace.CGColorSpace;
      } else if (view.window.screen != nil && view.window.screen.colorSpace != nil) {
        target = view.window.screen.colorSpace.CGColorSpace;
      }
    }
    if (target == nullptr) {
      NSScreen* main_screen = [NSScreen mainScreen];
      if (main_screen != nil && main_screen.colorSpace != nil) {
        target = main_screen.colorSpace.CGColorSpace;
      }
    }
    CGColorSpaceRef retained = nullptr;
    if (target != nullptr) {
      retained = CGColorSpaceRetain(target);
    } else {
      retained = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    }
    if (retained != nullptr) {
      if (display_color_space != nullptr) CGColorSpaceRelease(display_color_space);
      display_color_space = retained;
    }
  }

  bool open(std::uint32_t requested_width, std::uint32_t requested_height,
            std::string& error) {
    color_space = CGColorSpaceCreateDeviceRGB();
    if (color_space == nullptr) {
      error = "the device RGB color space could not be created";
      return false;
    }
    refresh_display_color_space(nil);
    views = [NSHashTable weakObjectsHashTable];
    if (!resize(requested_width, requested_height)) {
      error = "the CoreGraphics backing store could not be created";
      return false;
    }
    return true;
  }

  bool resize(std::uint32_t requested_width, std::uint32_t requested_height) {
    if (requested_width == 0 || requested_height == 0) return false;
    const std::size_t bytes = static_cast<std::size_t>(requested_width) *
                              static_cast<std::size_t>(requested_height) * 4;
    void* buffer = std::calloc(1, bytes);
    if (buffer == nullptr) return false;
    CGContextRef new_context =
        CGBitmapContextCreate(buffer, requested_width, requested_height, 8,
                              static_cast<std::size_t>(requested_width) * 4,
                              color_space, kPremultipliedRgba8);
    if (new_context == nullptr) {
      std::free(buffer);
      return false;
    }
    if (context != nullptr) CGContextRelease(context);
    if (backing != nullptr) std::free(backing);
    context = new_context;
    backing = buffer;
    backing_size = bytes;
    width = requested_width;
    height = requested_height;
    has_presented_frame = false;
    return true;
  }

  // Validates premultiplied RGBA8 and converts into native BGRA8/BGRX8 in a
  // pooled buffer owned by the returned CGImageRef in a single pass.
  CGImageRef build_validated_image(const std::uint8_t* source, std::uint32_t stride,
                                   std::uint32_t image_width, std::uint32_t image_height,
                                   bool* not_premultiplied) {
    if (not_premultiplied != nullptr) *not_premultiplied = false;
    const std::size_t row_bytes = static_cast<std::size_t>(image_width) * 4;
    const std::size_t size = row_bytes * image_height;
    void* buffer = buffer_pool->acquire(size);
    if (buffer == nullptr) return nullptr;
    auto* target = static_cast<std::uint8_t*>(buffer);
    bool all_opaque = true;
    for (std::uint32_t y = 0; y < image_height; ++y) {
      const auto* row = source + static_cast<std::size_t>(y) * stride;
      auto* dst32 = reinterpret_cast<std::uint32_t*>(target + static_cast<std::size_t>(y) * row_bytes);
      for (std::uint32_t x = 0; x < image_width; ++x) {
        std::uint32_t px = 0;
        std::memcpy(&px, row + static_cast<std::size_t>(x) * 4, 4);
        if ((px & 0xFF000000u) != 0xFF000000u) {
          all_opaque = false;
          const auto* pixel = row + static_cast<std::size_t>(x) * 4;
          const std::uint8_t a = pixel[3];
          if (pixel[0] > a || pixel[1] > a || pixel[2] > a) {
            buffer_pool->recycle(buffer, size);
            if (not_premultiplied != nullptr) *not_premultiplied = true;
            return nullptr;
          }
        }
        // Little-endian RGBA (bytes R,G,B,A) -> native BGRA (bytes B,G,R,A).
        dst32[x] = (px & 0xFF00FF00u) | ((px & 0x00FF0000u) >> 16) | ((px & 0x000000FFu) << 16);
      }
    }
    auto* pool_ref = new std::shared_ptr<FrameBufferPool>(buffer_pool);
    CGDataProviderRef provider =
        CGDataProviderCreateWithData(pool_ref, buffer, size, &release_pooled_buffer);
    if (provider == nullptr) {
      delete pool_ref;
      buffer_pool->recycle(buffer, size);
      return nullptr;
    }
    CGColorSpaceRef cs = display_color_space != nullptr ? display_color_space : color_space;
    const CGBitmapInfo bitmap_info =
        all_opaque ? kNativeOpaqueBgrx8 : kNativePremultipliedBgra8;
    CGImageRef created = CGImageCreate(
        image_width, image_height, 8, 32, row_bytes, cs,
        bitmap_info, provider, nullptr, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    return created;
  }
};

CoreGraphicsSurface::CoreGraphicsSurface() : impl_(new Impl()) {}

CoreGraphicsSurface::~CoreGraphicsSurface() = default;

std::unique_ptr<CoreGraphicsSurface> CoreGraphicsSurface::create(
    std::uint32_t width, std::uint32_t height, std::string* error) {
  if (width == 0 || height == 0) {
    if (error != nullptr) *error = "the presented size is not positive";
    return nullptr;
  }
  std::unique_ptr<CoreGraphicsSurface> surface(new CoreGraphicsSurface());
  std::string reason;
  if (!surface->impl_->open(width, height, reason)) {
    if (error != nullptr) *error = reason;
    return nullptr;
  }
  surface->stats_.width = width;
  surface->stats_.height = height;
  surface->stats_.color_space = "deviceRGB";
  return surface;
}

Result<SurfaceMetrics> CoreGraphicsSurface::metrics() const {
  if (impl_ == nullptr || impl_->context == nullptr) {
    return Result<SurfaceMetrics>{status(Status::NoSurface, "no CoreGraphics surface is open"),
                                  std::nullopt};
  }
  SurfaceMetrics metrics;
  metrics.width_px = impl_->width;
  metrics.height_px = impl_->height;
  metrics.logical_scale = Rational{impl_->width, impl_->width == 0 ? 1 : impl_->width};
  metrics.safe_rect_px = Rect{0, 0, static_cast<std::int32_t>(impl_->width),
                               static_cast<std::int32_t>(impl_->height)};
  return Result<SurfaceMetrics>{Status{}, metrics};
}

Status CoreGraphicsSurface::present_cpu(ImageView image) {
  if (impl_ == nullptr || impl_->context == nullptr) {
    return status(Status::NoSurface, "no CoreGraphics surface is open");
  }
  if (image.format != PixelFormat::Rgba8888) {
    return status(Status::UnsupportedFormat, "the presented image is not RGBA8");
  }
  if (image.width != impl_->width || image.height != impl_->height) {
    return status(Status::InvalidArgument, "the presented image does not match the surface size");
  }
  const std::size_t row_bytes = static_cast<std::size_t>(image.width) * 4;
  if (image.stride_bytes < row_bytes) {
    return status(Status::InvalidArgument, "the image stride is shorter than one row");
  }
  if (image.bytes.data == nullptr ||
      image.bytes.size < static_cast<std::size_t>(image.height) * image.stride_bytes) {
    return status(Status::InvalidArgument, "the image bytes are shorter than the image");
  }
  // The canonical contract of the common render ABI is premultiplied RGBA8.
  // CoreGraphics composites with premultiplied alpha, so validate and copy
  // into a pooled CGImage buffer in a single pass.
  bool not_premultiplied = false;
  CGImageRef created = impl_->build_validated_image(
      image.bytes.data, image.stride_bytes, image.width, image.height, &not_premultiplied);
  if (not_premultiplied) {
    ++stats_.failed_frames;
    return status(Status::InvalidArgument, "the presented image is not premultiplied");
  }
  if (created == nullptr) {
    ++stats_.failed_frames;
    return status(Status::OutOfMemory, "the CoreGraphics image could not be created");
  }
  // Keep the backing store synchronized with the presented frame for requested readback. Because kPremultipliedRgba8 matches canonical top-down RGBA8 byte
  // layout, a direct row copy matches CGContextClearRect + CGContextDrawImage
  // bit-for-bit without redundant CoreGraphics software rasterization.
  if (impl_->backing != nullptr) {
    auto* dst = static_cast<std::uint8_t*>(impl_->backing);
    if (image.stride_bytes == row_bytes) {
      std::memcpy(dst, image.bytes.data, row_bytes * image.height);
    } else {
      for (std::uint32_t y = 0; y < image.height; ++y) {
        std::memcpy(dst + static_cast<std::size_t>(y) * row_bytes,
                    image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes,
                    row_bytes);
      }
    }
  }
  if (impl_->image != nullptr) CGImageRelease(impl_->image);
  impl_->image = created;
  impl_->has_presented_frame = true;
  ++stats_.presented_frames;

  // The views that show the frames are told that there is something new.
  for (NSView* view in impl_->views) {
    [view setNeedsDisplay:YES];
  }
  return Status{};
}

Status CoreGraphicsSurface::resize(std::uint32_t width, std::uint32_t height) {
  if (impl_ == nullptr) return status(Status::NoSurface, "no CoreGraphics surface is open");
  if (!impl_->resize(width, height)) {
    return status(Status::OutOfMemory, "the CoreGraphics backing store could not be created");
  }
  stats_.width = width;
  stats_.height = height;
  return Status{};
}

void* CoreGraphicsSurface::presented_image_handle() const {
  if (impl_ == nullptr) return nullptr;
  return static_cast<void*>(impl_->image);
}

Result<std::vector<std::uint8_t>> CoreGraphicsSurface::read_back_last_present(
    std::uint32_t* width, std::uint32_t* height) {
  if (impl_ == nullptr || impl_->backing == nullptr) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::NoSurface, "no CoreGraphics surface is open"), std::nullopt};
  }
  if (!impl_->has_presented_frame) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::NoSurface, "no current frame has been presented"), std::nullopt};
  }
  std::vector<std::uint8_t> pixels;
  try {
    pixels.assign(static_cast<const std::uint8_t*>(impl_->backing),
                   static_cast<const std::uint8_t*>(impl_->backing) + impl_->backing_size);
  } catch (...) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::OutOfMemory, "the readback image could not be allocated"), std::nullopt};
  }
  if (width != nullptr) *width = impl_->width;
  if (height != nullptr) *height = impl_->height;
  return Result<std::vector<std::uint8_t>>{Status{}, std::move(pixels)};
}

Result<CoreGraphicsPresent> create_core_graphics_present(std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::string* error) {
  if (width == 0 || height == 0) {
    if (error != nullptr) *error = "the presented size is not positive";
    return Result<CoreGraphicsPresent>{
        status(Status::InvalidArgument, "the presented size is not positive"), std::nullopt};
  }
  auto surface = CoreGraphicsSurface::create(width, height, error);
  if (!surface) {
    return Result<CoreGraphicsPresent>{
        status(Status::Unavailable, "CoreGraphics cannot present on this machine"), std::nullopt};
  }
  CoreGraphicsPresent present;
  present.surface = std::move(surface);
  // The CoreGraphics path of the Mac chain composes the frame on the CPU and
  // hands the canonical image to CoreGraphics.
  present.backend = direct::make_backend();
  if (!present.backend) {
    return Result<CoreGraphicsPresent>{
        status(Status::NoRenderableBackend, "the CPU backend could not be created"), std::nullopt};
  }
  return Result<CoreGraphicsPresent>{Status{}, std::move(present)};
}

Status configure_core_graphics_screen(const CoreGraphicsPresent& present,
                                      ScreenConfig* config) {
  if (config == nullptr) return status(Status::InvalidArgument, "the screen configuration is missing");
  if (!present.surface || !present.backend) {
    return status(Status::InvalidArgument, "the CoreGraphics presentation is incomplete");
  }
  config->backend = present.backend.get();
  config->surface = present.surface.get();
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(present.surface.get())) {
    config->surface_resizer = [quartz](std::uint32_t w, std::uint32_t h) {
      return quartz->resize(w, h);
    };
  }
  return Status{};
}

Status CoreGraphicsViewBinder::attach(CoreGraphicsSurface& surface, NSView* view) {
  if (view == nil) return status(Status::InvalidArgument, "the view is missing");
  if (![view isKindOfClass:[NeoCoreGraphicsView class]]) {
    return status(Status::InvalidArgument,
                  "the view is not a CoreGraphics view; create it with "
                  "CoreGraphicsViewBinder::create_view");
  }
  NeoCoreGraphicsView* host = (NeoCoreGraphicsView*)view;
  // The surface is presented in the pixels of the display, so it is resized
  // to the pixel size of the view. The image is then drawn one to one into
  // the view: the frame is not scaled and not interpolated.
  NSScreen* screen = view.window != nil ? view.window.screen : [NSScreen mainScreen];
  const CGFloat scale = screen != nil ? screen.backingScaleFactor : 1.0;
  const NSRect bounds = view.bounds;
  const auto width = static_cast<std::uint32_t>(bounds.size.width * scale);
  const auto height = static_cast<std::uint32_t>(bounds.size.height * scale);
  if (width == 0 || height == 0) {
    return status(Status::InvalidArgument, "the view has no size");
  }
  const auto resized = surface.resize(width, height);
  if (!resized.ok()) return resized;
  host.surface = &surface;
  if (surface.impl_ != nullptr) {
    surface.impl_->refresh_display_color_space(host);
    if (surface.impl_->views != nil) {
      [surface.impl_->views addObject:host];
    }
  }
  [host setNeedsDisplay:YES];
  return Status{};
}

NSView* CoreGraphicsViewBinder::create_view(CoreGraphicsSurface& surface, NSRect frame) {
  NeoCoreGraphicsView* view = [[NeoCoreGraphicsView alloc] initWithFrame:frame];
  view.surface = &surface;
  if (surface.impl_ != nullptr && surface.impl_->views != nil) {
    [surface.impl_->views addObject:view];
  }
  // The surface is presented in the pixels of the display: it is resized to
  // the pixel size of the new view, so that the frames are drawn one to one.
  NSScreen* screen = view.window != nil ? view.window.screen : [NSScreen mainScreen];
  const CGFloat scale = screen != nil ? screen.backingScaleFactor : 1.0;
  const auto width = static_cast<std::uint32_t>(frame.size.width * scale);
  const auto height = static_cast<std::uint32_t>(frame.size.height * scale);
  if (width != 0 && height != 0) {
    surface.resize(width, height);
  }
  return view;
}

} // namespace neo::mac
