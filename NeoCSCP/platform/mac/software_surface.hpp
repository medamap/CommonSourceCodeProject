#pragma once

#include "neo/render.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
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

  // Copies the last presented canonical RGBA8 frame; fails before first present or after resize.
  Result<std::vector<std::uint8_t>> read_back_last_present(
      std::uint32_t* width, std::uint32_t* height) const {
    if (presented_frames_ == 0 || pixels_.empty()) {
      return Result<std::vector<std::uint8_t>>{
          Status{Status::NoSurface, "no current frame has been presented"}, std::nullopt};
    }
    try {
      auto copy = pixels_;
      if (width != nullptr) *width = width_;
      if (height != nullptr) *height = height_;
      return Result<std::vector<std::uint8_t>>{Status{}, std::move(copy)};
    } catch (...) {
      return Result<std::vector<std::uint8_t>>{
          Status{Status::OutOfMemory, "the readback image could not be allocated"}, std::nullopt};
    }
  }
  // Number of frames that were copied into the buffer.
  std::uint64_t presented_frames() const { return presented_frames_; }

#if defined(NEO_CG_TEST_SEAM)
  // The pixels of the last presented frame. The buffer holds exactly the
  // image that was copied, so this is the machine readable proof of the
  // presented content.
  //
  // Retained for existing tests; production readback uses read_back_last_present().
  const std::vector<std::uint8_t>& pixels() const { return pixels_; }
#endif

 private:
  SoftwareSurface();

  std::uint32_t width_ = 0, height_ = 0;
  std::vector<std::uint8_t> pixels_;
  std::uint64_t presented_frames_ = 0;
};

} // namespace neo::mac
