#pragma once

#include "neo/render.hpp"

#include "osd_screen.hpp"
#include "render/metal.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neo::mac {

class MetalViewBinder;

// Metal presentation for the Mac platform.
//
// The M4 Metal backend (NeoCSCP/render/metal.mm) renders the frame on the
// real Metal device of the machine and hands the finished image to the
// surface port as a CPU image. This file is the Mac presentation of that
// image: it owns a CAMetalLayer, uploads every presented frame to the GPU
// and presents it on the real Metal device.
//
// The surface never reads core memory and never depends on the core build
// flags. It only speaks the common surface port contract of
// NeoCSCP/include/neo/render.hpp.
//
// The window host is not owned here. The Mac window system attaches the
// layer to its view (metal_present_appkit.hpp); without a host the layer
// still presents on the device, it is simply not visible.

// What really happened on the device. Every counter is incremented only
// after the device confirmed the step.
struct MetalPresentStats {
  // Frames uploaded to the GPU.
  std::uint64_t uploads = 0;
  // Drawables acquired from the layer and presented.
  std::uint64_t presented_frames = 0;
  // Drawable acquisitions that the layer refused.
  std::uint64_t failed_drawables = 0;
  // Name of the Metal device the frames went to.
  std::string device_name;
};

class MetalSurface final : public ISurfacePort, public metal::IMetalTextureSurface {
 public:
  ~MetalSurface() override;
  MetalSurface(const MetalSurface&) = delete;
  MetalSurface& operator=(const MetalSurface&) = delete;

  // Creates the surface on the default Metal device of the machine.
  // `width` and `height` are the presented size in pixels. The call fails
  // when the machine has no Metal device or when the size is not positive.
  static std::unique_ptr<MetalSurface> create(std::uint32_t width,
                                               std::uint32_t height,
                                               std::string* error);

  // The metrics of the layer the frames are presented on.
  Result<SurfaceMetrics> metrics() const override;

  // Presents one frame. The image is canonical premultiplied RGBA8 and it
  // must have the size of the surface.
  Status present_cpu(ImageView image) override;

  // Presents a rendered Metal texture directly on the GPU without reading
  // pixels back to CPU memory.
  Status present_metal_texture(void* mtl_texture, std::uint32_t width,
                               std::uint32_t height) override;

  // Changes the presented size. The layer is resized on the next present.
  Status resize(std::uint32_t width, std::uint32_t height);

  // What the device confirmed.
  const MetalPresentStats& stats() const { return stats_; }

#if defined(NEO_METAL_TEST_SEAM)
  // Reads back the pixels of the last presented frame from the GPU mirror
  // of the layer. The mirror holds exactly the image that was presented, so
  // this is the machine readable proof of the presented content.
  //
  // This is a test seam. The production build has no readback path at all.
  Result<std::vector<std::uint8_t>> read_back_last_present(
      std::uint32_t* width, std::uint32_t* height);
#endif

 private:
  MetalSurface();

  friend class MetalViewBinder;

  struct Impl;
  std::unique_ptr<Impl> impl_;
  MetalPresentStats stats_{};
};

// The Metal presentation bundle: the surface and the backend that drives it.
//
// The backend is the M4 Metal backend. It is always compiled in; it is used
// only when the machine really has a Metal device.
struct MetalPresent {
  std::unique_ptr<ISurfacePort> surface;
  std::unique_ptr<IRenderBackend> backend;
};

// Creates the bundle for a presented size in pixels. `error` receives a
// human readable reason on failure.
Result<MetalPresent> create_metal_present(std::uint32_t width,
                                          std::uint32_t height,
                                          std::string* error);

// Connects the Metal presentation to the Mac screen layer.
//
// The configuration refers to the objects owned by `present`, so `present`
// must outlive the screen that uses the configuration. The frame source and
// the host window size stay the caller's.
Status configure_metal_screen(const MetalPresent& present, ScreenConfig* config);

} // namespace neo::mac
