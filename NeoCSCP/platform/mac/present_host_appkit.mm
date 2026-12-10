#import <Cocoa/Cocoa.h>

#include "present_host_appkit.hpp"

#include "cg_present.hpp"
#include "cg_present_appkit.hpp"
#include "metal_present.hpp"
#include "metal_present_appkit.hpp"
#include "software_surface.hpp"

#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

// The consumer build must pass -fobjc-arc: the views of the presentation are
// Objective-C objects, so without ARC they would not be owned by the host.
#if !__has_feature(objc_arc)
#error "NeoCSCP/platform/mac/present_host_appkit.mm requires ARC: build the consumer with -fobjc-arc"
#endif

@class NeoSoftwareView;
class NeoSoftwareViewHolder;

namespace neo::mac {
namespace {

Status status(Status::Code code, const char* detail) { return Status{code, detail}; }

// The pixel size of a view in the pixels of the display.
bool view_pixel_size(NSView* view, std::uint32_t* width, std::uint32_t* height) {
  if (view == nil) return false;
  NSScreen* screen = view.window != nil ? view.window.screen : [NSScreen mainScreen];
  const CGFloat scale = screen != nil ? screen.backingScaleFactor : 1.0;
  const NSRect bounds = view.bounds;
  const auto w = static_cast<std::uint32_t>(bounds.size.width * scale);
  const auto h = static_cast<std::uint32_t>(bounds.size.height * scale);
  if (width != nullptr) *width = w;
  if (height != nullptr) *height = h;
  return w != 0 && h != 0;
}

// Releases the data of the image of a software frame.
void release_frame_data(void* info, const void*, std::size_t) {
  NSData* holder = (__bridge_transfer NSData*)info;
  (void)holder;
}

// Builds the image of the last presented frame of a software surface.
//
// The pixels of the surface are canonical premultiplied RGBA8 in top-down
// rows, so they are copied once into the buffer of the image: the image
// outlives the frame it was built from.
CGImageRef build_software_image(const SoftwareSurface& surface) {
  const std::uint8_t* pixels = surface.presented_pixels();
  const std::size_t bytes = surface.presented_bytes();
  if (pixels == nullptr || bytes == 0) return nullptr;
  const auto metrics = surface.metrics();
  if (!metrics.status.ok() || !metrics.value.has_value()) return nullptr;
  const std::uint32_t width = metrics.value->width_px;
  const std::uint32_t height = metrics.value->height_px;
  const std::size_t row_bytes = static_cast<std::size_t>(width) * 4;
  if (row_bytes == 0 || height == 0 || row_bytes * height > bytes) return nullptr;

  NSData* copy = [NSData dataWithBytes:pixels length:row_bytes * height];
  if (copy == nil) return nullptr;
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  if (space == nullptr) return nullptr;
  CFTypeRef holder = CFBridgingRetain(copy);
  CGDataProviderRef provider = CGDataProviderCreateWithData(
      (void*)holder, copy.bytes, row_bytes * height, &release_frame_data);
  if (provider == nullptr) {
    CFRelease(holder);
    CGColorSpaceRelease(space);
    return nullptr;
  }
  CGImageRef image = CGImageCreate(
      width, height, 8, 32, row_bytes, space,
      static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big),
      provider, nullptr, false, kCGRenderingIntentDefault);
  CGDataProviderRelease(provider);
  CGColorSpaceRelease(space);
  return image;
}

}  // namespace
}  // namespace neo::mac

// The AppKit view that shows the frames of a software surface.
//
// The view draws the last presented frame of the software buffer of the
// surface. It holds the surface weakly: the surface owns the frames, not the
// other way round.
//
// The class is at the global scope because Objective-C declarations may not
// appear inside a C++ namespace.
@interface NeoSoftwareView : NSView {
  neo::mac::SoftwareSurface* surface_;
  std::uint64_t listener_id_;
  std::uint64_t detach_listener_id_;
  std::shared_ptr<NeoSoftwareViewHolder> holder_;
}
- (void)setSurface:(neo::mac::SoftwareSurface*)surface;
- (neo::mac::SoftwareSurface*)surface;
// Detaches the view from its surface: the surface is going away and the view
// must not read it any more.
- (void)detachSurface;
@end

// The holder of a weak reference to the software view.
//
// The listener of the surface owns the holder, not the view: the holder keeps
// the view weakly, so a listener that outlives its view does not call a dead
// object.
class NeoSoftwareViewHolder {
 public:
  explicit NeoSoftwareViewHolder(NeoSoftwareView* view) : view_(view) {}

  void notify() {
    NeoSoftwareView* view = view_;
    if (view == nil) return;
    if ([NSThread isMainThread]) {
      [view setNeedsDisplay:YES];
    } else {
      dispatch_async(dispatch_get_main_queue(), ^{
        [view setNeedsDisplay:YES];
      });
    }
  }

  void detach() {
    NeoSoftwareView* view = view_;
    if (view == nil) return;
    [view detachSurface];
  }

 private:
  __weak NeoSoftwareView* view_;
};

@implementation NeoSoftwareView

- (instancetype)initWithFrame:(NSRect)frameRect {
  self = [super initWithFrame:frameRect];
  if (self != nil) {
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    listener_id_ = 0;
    detach_listener_id_ = 0;
  }
  return self;
}

- (BOOL)wantsUpdateLayer {
  return YES;
}

- (void)updateLayer {
  CALayer* layer = self.layer;
  if (layer == nil || surface_ == nullptr) return;
  CGImageRef image = neo::mac::build_software_image(*surface_);
  if (image == nullptr) return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  layer.contents = (__bridge id)image;
  layer.magnificationFilter = kCAFilterNearest;
  layer.minificationFilter = kCAFilterNearest;
  layer.contentsGravity = kCAGravityResize;
  [CATransaction commit];
  CGImageRelease(image);
}

- (void)setSurface:(neo::mac::SoftwareSurface*)surface {
  if (surface_ == surface) return;
  if (listener_id_ != 0 && surface_ != nullptr) {
    surface_->remove_presented_listener(listener_id_);
    listener_id_ = 0;
  }
  if (detach_listener_id_ != 0 && surface_ != nullptr) {
    surface_->remove_detach_listener(detach_listener_id_);
    detach_listener_id_ = 0;
  }
  holder_.reset();
  surface_ = surface;
  self.wantsLayer = YES;
  self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
  if (surface_ != nullptr) {
    // The view is told that a new frame arrived: it redraws itself.
    holder_ = std::make_shared<NeoSoftwareViewHolder>(self);
    std::shared_ptr<NeoSoftwareViewHolder> holder = holder_;
    listener_id_ = surface_->add_presented_listener([holder]() { holder->notify(); });
    // The surface tells the view that it is gone: the view detaches itself.
    detach_listener_id_ = surface_->add_detach_listener([holder]() { holder->detach(); });
  }
  [self setNeedsDisplay:YES];
}

- (neo::mac::SoftwareSurface*)surface { return surface_; }

- (void)detachSurface {
  surface_ = nullptr;
  listener_id_ = 0;
  detach_listener_id_ = 0;
}

@end

namespace neo::mac {

Result<NSView*> create_mac_present_view(ISurfacePort& surface, NSRect frame) {
  if (dynamic_cast<MetalSurface*>(&surface) != nullptr) {
    NSView* view = [[NSView alloc] initWithFrame:frame];
    return {Status{}, view};
  }
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(&surface)) {
    NSView* view = CoreGraphicsViewBinder::create_view(*quartz, frame);
    if (view == nil) {
      return {Status{Status::NoSurface, "the CoreGraphics view could not be created"},
              std::nullopt};
    }
    return {Status{}, view};
  }
  if (auto* software = dynamic_cast<SoftwareSurface*>(&surface)) {
    // The software surface presents its frames in the software buffer of the
    // port: the view of the surface draws that buffer in the window.
    NSView* view = [[NeoSoftwareView alloc] initWithFrame:frame];
    if (view == nil) {
      return {Status{Status::NoSurface, "the software view could not be created"}, std::nullopt};
    }
    [(NeoSoftwareView*)view setSurface:software];
    return {Status{}, view};
  }
  return {Status{Status::NoSurface, "the surface of the chain is unknown"},
          std::nullopt};
}

Status attach_mac_present_view(ISurfacePort& surface, NSView* view) {
  if (view == nil) {
    return status(Status::InvalidArgument, "the view of the surface is missing");
  }
  if (auto* metal = dynamic_cast<MetalSurface*>(&surface)) {
    return MetalViewBinder::attach(*metal, view);
  }
  if (auto* quartz = dynamic_cast<CoreGraphicsSurface*>(&surface)) {
    return CoreGraphicsViewBinder::attach(*quartz, view);
  }
  if (auto* software = dynamic_cast<SoftwareSurface*>(&surface)) {
    if (![view isKindOfClass:[NeoSoftwareView class]]) {
      return status(Status::InvalidArgument,
                    "the view is not a software view; create it with "
                    "create_mac_present_view");
    }
    // The surface is presented in the pixels of the display, so it is resized
    // to the pixel size of the view: the frame is drawn one to one.
    std::uint32_t width = 0, height = 0;
    if (!view_pixel_size(view, &width, &height)) {
      return status(Status::InvalidArgument, "the view has no size");
    }
    // TEM-0230: Only resize when the surface pixel dimensions actually differ
    // from the view's pixel size; an unconditional same-size resize clears
    // SoftwareSurface's last presented frame (such as the warm-up frame
    // presented during a runtime Draw Method switch before view rebinding).
    const auto current = software->metrics();
    const bool needs_resize =
        !current.status.ok() || !current.value.has_value() ||
        current.value->width_px != width || current.value->height_px != height;
    if (needs_resize) {
      const auto resized = software->resize(width, height);
      if (!resized.ok()) return resized;
    }
    [(NeoSoftwareView*)view setSurface:software];
    [view setNeedsDisplay:YES];
    return Status{};
  }
  return Status{};
}

Status rebind_mac_present_view(NSWindow* window, ISurfacePort& surface, NSView** view_out) {
  if (window == nil) {
    return status(Status::InvalidArgument, "the window of the presentation is missing");
  }
  NSView* previous = window.contentView;
  NSRect frame = previous != nil ? previous.frame : window.contentLayoutRect;
  auto view = create_mac_present_view(surface, frame);
  if (!view.status.ok()) return view.status;
  if (!view.value.has_value() || *view.value == nil) {
    return status(Status::NoSurface, "the view of the surface could not be created");
  }
  // The view is put into the window before the surface is bound to it: the
  // surface is resized to the pixel size of the window of the view.
  [window setContentView:*view.value];
  const Status attached = attach_mac_present_view(surface, *view.value);
  if (!attached.ok()) return attached;
  if (view_out != nullptr) *view_out = *view.value;
  return Status{};
}

}  // namespace neo::mac
