#pragma once

#include "neo/render.hpp"

#include "osd_screen.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

class CoreGraphicsViewBinder;

// CoreGraphics presentation for the Mac platform.
//
// This is the fallback presentation path of the Mac draw chain
// (Metal -> CoreGraphics -> Direct, TEM-0082). It is used when the machine
// has no usable Metal device: the frame is composed on the CPU and handed to
// CoreGraphics (Quartz), which rasterizes it into the window.
//
// The surface never reads core memory and never depends on the core build
// flags. It only speaks the common surface port contract of
// NeoCSCP/include/neo/render.hpp.
//
// The window host is not owned here. The Mac window system attaches the
// surface to its view (cg_present_appkit.hpp); without a host the frames are
// still rasterized by CoreGraphics into the backing store of the surface, they
// are simply not shown.

// What really happened on the machine. Every counter is incremented only
// after CoreGraphics confirmed the step.
struct CoreGraphicsPresentStats {
  // Frames rasterized by CoreGraphics.
  std::uint64_t presented_frames = 0;
  // Frames CoreGraphics refused.
  std::uint64_t failed_frames = 0;
  // The presented size in pixels.
  std::uint32_t width = 0, height = 0;
  // The color space the frames are rasterized in.
  std::string color_space;
};

class CoreGraphicsSurface final : public ISurfacePort {
 public:
  ~CoreGraphicsSurface() override;
  CoreGraphicsSurface(const CoreGraphicsSurface&) = delete;
  CoreGraphicsSurface& operator=(const CoreGraphicsSurface&) = delete;

  // Creates the surface on the CoreGraphics of the machine.
  // `width` and `height` are the presented size in pixels. The call fails
  // when CoreGraphics cannot create the backing store or the size is not
  // positive.
  static std::unique_ptr<CoreGraphicsSurface> create(std::uint32_t width,
                                                     std::uint32_t height,
                                                     std::string* error);

  // The metrics of the surface the frames are presented on.
  Result<SurfaceMetrics> metrics() const override;

  // Presents one frame. The image is canonical premultiplied RGBA8 and it
  // must have the size of the surface.
  Status present_cpu(ImageView image) override;

  // Changes the presented size. The backing store is resized on the next
  // present.
  Status resize(std::uint32_t width, std::uint32_t height);

  // What the machine confirmed.
  const CoreGraphicsPresentStats& stats() const { return stats_; }

  // The image of the last presented frame as an opaque handle (a CGImageRef).
  // It is null until the first frame was presented.
  //
  // The type is opaque on purpose: this header carries no CoreGraphics type.
  // The AppKit view of the surface is the only user of it.
  void* presented_image_handle() const;

#if defined(NEO_CG_TEST_SEAM)
  // Reads back the pixels of the last presented frame from the backing store
  // of the surface. The backing store holds exactly the image that CoreGraphics
  // rasterized, so this is the machine readable proof of the presented
  // content.
  //
  // This is a test seam. The production build has no readback path at all.
  Result<std::vector<std::uint8_t>> read_back_last_present(
      std::uint32_t* width, std::uint32_t* height);
#endif

 private:
  CoreGraphicsSurface();

  friend class CoreGraphicsViewBinder;

  struct Impl;
  std::unique_ptr<Impl> impl_;
  CoreGraphicsPresentStats stats_{};
};

// The CoreGraphics presentation bundle: the surface and the backend that
// drives it.
//
// The backend is the CPU reference backend (Direct): the CoreGraphics path of
// the Mac chain composes the frame on the CPU and hands it to CoreGraphics.
// It is always compiled in; it is used only when the machine really has no
// usable Metal device.
struct CoreGraphicsPresent {
  std::unique_ptr<ISurfacePort> surface;
  std::unique_ptr<IRenderBackend> backend;
};

// Creates the bundle for a presented size in pixels. `error` receives a
// human readable reason on failure.
Result<CoreGraphicsPresent> create_core_graphics_present(std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::string* error);

// Connects the CoreGraphics presentation to the Mac screen layer.
//
// The configuration refers to the objects owned by `present`, so `present`
// must outlive the screen that uses the configuration. The frame source and
// the host window size stay the caller's.
Status configure_core_graphics_screen(const CoreGraphicsPresent& present,
                                      ScreenConfig* config);

} // namespace neo::mac
