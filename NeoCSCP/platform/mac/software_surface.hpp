#pragma once

#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace neo::mac {

// The software surface of the Mac chain.
//
// The Direct candidate of the Mac chain is a pixel generator, not a
// presentation means: the frames are composed on the CPU and copied into the
// buffer of this surface. The buffer is the last resort of the chain, it
// works on every machine, but the frames are not shown in a window.
//
// The surface never reads core memory and never depends on the core build
// flags. It only speaks the common surface port contract of
// NeoCSCP/include/neo/render.hpp.
class SoftwareSurface final : public ISurfacePort {
 public:
  ~SoftwareSurface() override;
  SoftwareSurface(const SoftwareSurface&) = delete;
  SoftwareSurface& operator=(const SoftwareSurface&) = delete;

  // Creates the surface for a presented size in pixels. The call fails when
  // the size is not positive.
  static std::unique_ptr<SoftwareSurface> create(std::uint32_t width,
                                                 std::uint32_t height,
                                                 std::string* error);

  // The metrics of the surface the frames are presented on.
  Result<SurfaceMetrics> metrics() const override;

  // Presents one frame. The image is canonical premultiplied RGBA8 and it
  // must have the size of the surface.
  Status present_cpu(ImageView image) override;

  // Changes the presented size of the software buffer.
  Status resize(std::uint32_t width, std::uint32_t height);

  // Number of frames that were copied into the buffer.
  std::uint64_t presented_frames() const { return presented_frames_; }

#if defined(NEO_CG_TEST_SEAM)
  // The pixels of the last presented frame. The buffer holds exactly the
  // image that was copied, so this is the machine readable proof of the
  // presented content.
  //
  // This is a test seam. The production build has no readback path at all.
  const std::vector<std::uint8_t>& pixels() const { return pixels_; }
#endif

 private:
  SoftwareSurface();

  std::uint32_t width_ = 0, height_ = 0;
  std::vector<std::uint8_t> pixels_;
  std::uint64_t presented_frames_ = 0;
};

} // namespace neo::mac
