#import <Cocoa/Cocoa.h>

#include "cg_present.hpp"

#include "cg_present_appkit.hpp"

#include "render/direct.hpp"

#include <CoreGraphics/CoreGraphics.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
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
@end

@implementation NeoCoreGraphicsView

- (void)setSurface:(neo::mac::CoreGraphicsSurface*)surface {
  surface_ = surface;
  [self setNeedsDisplay:YES];
}

- (neo::mac::CoreGraphicsSurface*)surface { return surface_; }

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  if (surface_ == nullptr) return;
  CGImageRef image = (CGImageRef)surface_->presented_image_handle();
  if (image == nullptr) return;
  NSRect bounds = self.bounds;
  if (bounds.size.width <= 0 || bounds.size.height <= 0) return;
  CGContextRef context = [[NSGraphicsContext currentContext] CGContext];
  if (context == nullptr) return;
  // The image of CoreGraphics has its origin at the top left and the context
  // of the view draws it as it is: the rows of the image end up in the rows of
  // the view in the order of the canonical image contract. The orientation was
  // measured on this machine, the top row of the view is the first row of the
  // image.
  CGContextSaveGState(context);
  CGContextSetInterpolationQuality(context, kCGInterpolationNone);
  CGContextDrawImage(context, bounds, image);
  CGContextRestoreGState(context);
}

@end

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// The bitmap info of the backing store and of the presented images.
//
// kCGImageAlphaPremultipliedLast with kCGBitmapByteOrder32Big is the layout
// whose bytes in memory are R, G, B, A: the canonical premultiplied RGBA8
// order of the common render ABI. The other combinations were measured on
// this machine and none of them keeps that order.
constexpr CGBitmapInfo kPremultipliedRgba8 =
    static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);

// Releases the byte buffer of a data provider when CoreGraphics is done with
// the image.
void release_buffer(void* info, const void* data, std::size_t size) {
  (void)info;
  (void)size;
  std::free(const_cast<void*>(data));
}

} // namespace

struct CoreGraphicsSurface::Impl {
  CGColorSpaceRef color_space = nullptr;
  CGContextRef context = nullptr;
  void* backing = nullptr;
  std::size_t backing_size = 0;
  CGImageRef image = nullptr;
  std::uint32_t width = 0, height = 0;
  // The views that show the frames of this surface. The table holds them
  // weakly: the surface never keeps a view alive.
  NSHashTable<NSView*>* views = nil;

  ~Impl() {
    if (image != nullptr) CGImageRelease(image);
    if (context != nullptr) CGContextRelease(context);
    if (backing != nullptr) std::free(backing);
    if (color_space != nullptr) CGColorSpaceRelease(color_space);
  }

  bool open(std::uint32_t requested_width, std::uint32_t requested_height,
            std::string& error) {
    color_space = CGColorSpaceCreateDeviceRGB();
    if (color_space == nullptr) {
      error = "the device RGB color space could not be created";
      return false;
    }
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
    return true;
  }

  // Builds the image of one frame. The bytes are copied into a buffer that the
  // image owns, so the image stays valid after the caller's buffer is gone.
  CGImageRef build_image(const std::uint8_t* source, std::uint32_t stride,
                          std::uint32_t image_width, std::uint32_t image_height) {
    const std::size_t row_bytes = static_cast<std::size_t>(image_width) * 4;
    const std::size_t size = row_bytes * image_height;
    void* buffer = std::malloc(size);
    if (buffer == nullptr) return nullptr;
    auto* target = static_cast<std::uint8_t*>(buffer);
    for (std::uint32_t y = 0; y < image_height; ++y) {
      std::memcpy(target + static_cast<std::size_t>(y) * row_bytes,
                  source + static_cast<std::size_t>(y) * stride, row_bytes);
    }
    CGDataProviderRef provider =
        CGDataProviderCreateWithData(nullptr, buffer, size, &release_buffer);
    if (provider == nullptr) {
      std::free(buffer);
      return nullptr;
    }
    CGImageRef created = CGImageCreate(
        image_width, image_height, 8, 32, row_bytes, color_space,
        kPremultipliedRgba8, provider, nullptr, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    if (created == nullptr) std::free(buffer);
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
  // CoreGraphics composites with premultiplied alpha, so a frame that is not
  // premultiplied would not be presented as it is.
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto* row = image.bytes.data + static_cast<std::size_t>(y) * image.stride_bytes;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const auto* pixel = row + static_cast<std::size_t>(x) * 4;
      if (pixel[0] > pixel[3] || pixel[1] > pixel[3] || pixel[2] > pixel[3]) {
        ++stats_.failed_frames;
        return status(Status::InvalidArgument, "the presented image is not premultiplied");
      }
    }
  }

  CGImageRef created = impl_->build_image(image.bytes.data, image.stride_bytes,
                                           image.width, image.height);
  if (created == nullptr) {
    ++stats_.failed_frames;
    return status(Status::OutOfMemory, "the CoreGraphics image could not be created");
  }
  // The frame is rasterized into the backing store of the surface. The rows of
  // the image are the rows of the backing store: the bitmap context of
  // CoreGraphics has the same top down orientation as the canonical image
  // contract.
  CGContextClearRect(impl_->context, CGRectMake(0, 0, impl_->width, impl_->height));
  CGContextDrawImage(impl_->context,
                     CGRectMake(0, 0, impl_->width, impl_->height), created);
  if (impl_->image != nullptr) CGImageRelease(impl_->image);
  impl_->image = created;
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

#if defined(NEO_CG_TEST_SEAM)
Result<std::vector<std::uint8_t>> CoreGraphicsSurface::read_back_last_present(
    std::uint32_t* width, std::uint32_t* height) {
  if (impl_ == nullptr || impl_->backing == nullptr) {
    return Result<std::vector<std::uint8_t>>{
        status(Status::NoSurface, "no CoreGraphics surface is open"), std::nullopt};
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
#endif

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
  if (surface.impl_ != nullptr && surface.impl_->views != nil) {
    [surface.impl_->views addObject:host];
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
