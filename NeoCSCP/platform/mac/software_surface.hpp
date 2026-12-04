#pragma once

#include "neo/render.hpp"

#include <cstdint>
#include <functional>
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
// works on every machine.
//
// The frames of the buffer are shown in the window by the software view of
// the AppKit binding (present_host_appkit.mm): the view draws the last
// presented frame of the buffer, so the Direct candidate presents in the
// window like the other candidates of the chain.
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

  // The pixels of the last presented frame (canonical premultiplied RGBA8,
  // top-down rows, four bytes per pixel).
  //
  // The buffer is empty until the first frame was presented, and it is
  // resized (and cleared) when the surface is resized. The AppKit view of the
  // surface is the only user of it: it draws these pixels in the window.
  const std::uint8_t* presented_pixels() const { return pixels_.data(); }
  std::size_t presented_bytes() const { return pixels_.size(); }

  // The listeners that are told that a frame was presented.
  //
  // The AppKit view of the surface registers one of them: it redraws itself
  // when a new frame arrived. The listener is called on the thread that
  // presents the frame.
  using PresentedListener = std::function<void()>;
  std::uint64_t add_presented_listener(PresentedListener listener);
  void remove_presented_listener(std::uint64_t id);

  // The listeners that are told that the surface is going away.
  //
  // The AppKit view of the surface registers one of them: it detaches itself
  // from the surface, so it does not read a surface that is dead. The
  // listeners are called in the destructor of the surface.
  using DetachListener = std::function<void()>;
  std::uint64_t add_detach_listener(DetachListener listener);
  void remove_detach_listener(std::uint64_t id);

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
  std::uint64_t next_listener_id_ = 1;
  std::vector<std::pair<std::uint64_t, PresentedListener>> listeners_;
  std::vector<std::pair<std::uint64_t, DetachListener>> detach_listeners_;
};

} // namespace neo::mac
