#include "software_surface.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

int main() {
  using namespace neo;
  using neo::mac::SoftwareSurface;
  auto surface = SoftwareSurface::create(2, 2, nullptr);
  assert(surface);
  std::uint32_t width = 0, height = 0;
  assert(!surface->read_back_last_present(&width, &height).status.ok());
  // Source rows include padding; readback must be tightly packed RGBA8.
  const std::vector<std::uint8_t> source = {
      1, 2, 3, 255, 4, 5, 6, 255, 99, 99, 99, 99,
      7, 8, 9, 255, 10, 11, 12, 255, 99, 99, 99, 99};
  ImageView image{PixelFormat::Rgba8888, 2, 2, 12, Bytes{source.data(), source.size()}};
  assert(surface->present_cpu(image).ok());
  auto readback = surface->read_back_last_present(&width, &height);
  const std::vector<std::uint8_t> expected = {
      1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 10, 11, 12, 255};
  assert(readback.status.ok() && readback.value.has_value());
  assert(width == 2 && height == 2 && *readback.value == expected);
  assert(surface->resize(1, 1).ok());
  assert(!surface->read_back_last_present(&width, &height).status.ok());
  std::cout << "PASS: software presented-frame readback\n";
}
