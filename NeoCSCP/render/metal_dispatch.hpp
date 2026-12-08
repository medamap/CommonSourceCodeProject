#pragma once

#include "neo/render.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Internal dispatch interface of the Metal backend.
//
// This header is not a public ABI: it is included by NeoCSCP/render/metal.mm
// and by the headless verification harness under datastore/m4/TEM-0064/worker/.
// It carries no GPU or OS handle type; every handle is an opaque integer that
// only the dispatch implementation interprets.
namespace neo::metal::dispatch {

// Opaque texture handle owned by the dispatch implementation.
using TextureId = std::uint32_t;
inline constexpr TextureId kInvalidTexture = 0;

enum class FilterMode { Nearest, Bilinear };

// How the sampled texel becomes the fragment colour.
//  Texel    : the texel colour is used as it is (premultiplied image).
//  Coverage : the texel alpha is coverage; the premultiplied tint is scaled
//             by it with (value * coverage + 127) / 255 on every channel.
//  Solid    : the tint is used as it is (premultiplied fill colour).
enum class ShadeMode { Texel, Coverage, Solid };

// Absolute pixel rectangle. The origin is the top-left corner of the
// framebuffer, which is the orientation of the common image contract.
struct RectI {
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t width = 0;
  std::int32_t height = 0;
};

// One dispatched draw operation: a rectangle of the framebuffer filled from a
// rectangle of a texture.
struct DrawOp {
  RectI destination{};
  RectI source{};
  TextureId texture = kInvalidTexture;
  FilterMode filter = FilterMode::Nearest;
  ShadeMode shade = ShadeMode::Texel;
  // Premultiplied tint. Used by ShadeMode::Coverage and ShadeMode::Solid.
  PackedRgba8 tint{};
};

// The operations the backend needs from a Metal implementation.
//
// A dispatch implementation owns the GPU resources; the backend only decides
// what to draw and in which order. Implementations must honour the canonical
// sampling contract of the common render ABI:
//
//   nearest : the source texel index of destination texel d is
//            floor(((2*d + 1) * source_extent - 1) / (2 * destination_extent))
//            which is the pixel-centre mapping with the exact tie resolved
//            towards the lower source index,
//   bilinear: the usual tent filter over the two neighbouring texels with
//            clamped edges.
//
// Blending is premultiplied source-over on every channel.
class IMetalDispatch {
 public:
  virtual ~IMetalDispatch() = default;

  // Starts a frame of the given size. The framebuffer is cleared to fully
  // transparent black.
  virtual Status begin_frame(std::uint32_t width, std::uint32_t height) = 0;

  // Restricts drawing to a pixel rectangle.
  virtual Status set_clip(const RectI& rect) = 0;

  // Removes the clip restriction.
  virtual Status clear_clip() = 0;

  // Creates a texture and returns its handle.
  virtual Status create_texture(TextureId& id, std::uint32_t width,
                                std::uint32_t height) = 0;

  // Replaces the whole content of a texture. The bytes are canonical
  // premultiplied RGBA8, top-left, row-major.
  virtual Status upload_texture(TextureId id, const std::uint8_t* pixels,
                                std::size_t size, std::uint32_t stride_bytes) = 0;

  // Destroys a texture.
  virtual Status delete_texture(TextureId id) = 0;

  // Draws one operation.
  virtual Status draw(const DrawOp& op) = 0;

  // Reads the framebuffer back as canonical premultiplied RGBA8, top-left,
  // row-major.
  virtual Status read_frame(std::vector<std::uint8_t>& pixels,
                            std::uint32_t& width, std::uint32_t& height) = 0;

  // Completes GPU rendering without copying pixels back to CPU memory and
  // exposes an opaque handle to the rendered Metal texture. Software test
  // dispatches keep the default Unsupported result and use read_frame().
  virtual Status finish_frame_for_texture(void** mtl_texture_out,
                                          std::uint32_t& width,
                                          std::uint32_t& height) {
    (void)mtl_texture_out;
    (void)width;
    (void)height;
    return Status{Status::Unsupported,
                  "direct Metal texture presentation is not supported"};
  }
};

// Test seam. The product creates its dispatch through the real Metal runtime;
// a headless harness may install a software dispatch instead so that the
// dispatched operations can be verified without a GPU. No production code
// path installs a factory.
//
// The seam exists only when the translation unit is compiled with
// NEO_METAL_TEST_SEAM. A production build does not define it, so neither the
// declarations below nor their definitions exist in a production binary.
#if defined(NEO_METAL_TEST_SEAM)

// Creates a dispatch. `error` receives a human readable reason on failure.
using DispatchFactory =
    std::function<std::unique_ptr<IMetalDispatch>(std::string& error)>;

// Installs the dispatch factory of the test. The product never installs one.
void set_test_factory(DispatchFactory factory);

// The installed test factory, or an empty function when none is installed.
DispatchFactory test_factory();

#endif // NEO_METAL_TEST_SEAM

} // namespace neo::metal::dispatch
