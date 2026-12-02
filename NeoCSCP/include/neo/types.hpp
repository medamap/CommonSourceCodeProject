#pragma once
#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>
namespace neo {
using Generation = std::uint64_t;
struct Status {
  // The first five values are TEM-0028's accepted source contract. Append-only
  // extension preserves source compatibility; enum ordinals are runtime-only.
  enum Code { Ok, InvalidArgument, Unsupported, StaleGeneration, Backpressure,
    OutOfMemory, NoSurface, DeviceLost, UnsupportedFormat, Cancelled,
    NoRenderableBackend, UnsupportedComposition, UnsupportedOrientation,
    // Append-only extension (TEM-0078): the requested device is not present
    // on this machine. It is not an error of the caller, so it is separate
    // from DeviceLost, which means that a device that was there is gone.
    Unavailable } code = Ok;
  std::string detail;
  bool ok() const { return code == Ok; }
};
template<class T> struct Result { Status status; std::optional<T> value; };
struct Bytes { const std::uint8_t* data = nullptr; std::size_t size = 0; };
using ByteBuffer = std::vector<std::uint8_t>;
struct MachineKey { std::string platform, variant, configuration; };
struct Rect { std::int32_t x = 0, y = 0, width = 0, height = 0; };
struct Rational { std::uint32_t numerator = 0, denominator = 1; };
struct CommandKey { std::string value; };
} // namespace neo
