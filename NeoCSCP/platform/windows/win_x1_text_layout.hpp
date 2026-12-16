#pragma once

// X1 text VRAM layout helper of the Windows port (TEM-0420 slice 3).
//
// A direct port of `NeoCSCP/platform/mac/mac_x1_text_layout.hpp`
// (namespace `neo::mac` -> `neo::win`). The logic is platform-independent:
// it derives the live X1 text rectangle from HD46505 R1, R6, R9, R12 and R13
// with no baked display geometry. X1's 2 KiB text/attribute planes wrap
// at 0x7ff.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace neo::win {

constexpr std::uint16_t kX1TextVramCpuBase = 0x3000u;
constexpr std::uint16_t kX1AttributeVramCpuBase = 0x2000u;
constexpr std::uint32_t kX1TextVramBytes = 0x0800u;
constexpr std::uint32_t kX1TextVramMask = kX1TextVramBytes - 1u;

struct X1TextLayout {
  std::uint16_t raw_start_address = 0;
  std::uint16_t vram_start_offset = 0;
  std::uint16_t columns = 0;
  std::uint16_t rows = 0;
  std::uint16_t character_height = 0;
  std::uint32_t visible_cells = 0;
};

// Derive the live X1 text rectangle from HD46505 R1, R6, R9, R12 and R13.
// The caller supplies the current register snapshot; no display geometry is
// baked into this helper. X1's 2 KiB text/attribute planes wrap at 0x7ff.
inline std::optional<X1TextLayout> derive_x1_text_layout(
    const std::uint8_t* crtc_registers,
    std::size_t register_count) {
  if (crtc_registers == nullptr || register_count < 14u) {
    return std::nullopt;
  }

  const std::uint16_t columns = crtc_registers[1];
  const std::uint16_t rows = static_cast<std::uint16_t>(crtc_registers[6] & 0x7Fu);
  const std::uint16_t character_height =
      static_cast<std::uint16_t>((crtc_registers[9] & 0x1Fu) + 1u);
  const std::uint16_t raw_start_address = static_cast<std::uint16_t>(
      (static_cast<std::uint16_t>(crtc_registers[12] & 0x3Fu) << 8u) |
      crtc_registers[13]);
  if (columns == 0u || rows == 0u) {
    return std::nullopt;
  }

  X1TextLayout layout;
  layout.raw_start_address = raw_start_address;
  layout.vram_start_offset = static_cast<std::uint16_t>(raw_start_address & kX1TextVramMask);
  layout.columns = columns;
  layout.rows = rows;
  layout.character_height = character_height;
  layout.visible_cells = static_cast<std::uint32_t>(columns) * rows;
  return layout;
}

inline std::uint16_t x1_text_vram_offset(const X1TextLayout& layout,
                                         std::uint64_t logical_offset) {
  return static_cast<std::uint16_t>(
      (static_cast<std::uint64_t>(layout.vram_start_offset) + logical_offset) &
      kX1TextVramMask);
}

inline std::uint16_t x1_text_vram_cpu_address(const X1TextLayout& layout,
                                              std::uint64_t logical_offset) {
  const std::uint32_t offset = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(layout.vram_start_offset) + logical_offset) &
      kX1TextVramMask);
  return static_cast<std::uint16_t>(kX1TextVramCpuBase + offset);
}

inline std::uint16_t x1_attribute_vram_cpu_address(const X1TextLayout& layout,
                                                    std::uint64_t logical_offset) {
  const std::uint32_t offset = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(layout.vram_start_offset) + logical_offset) &
      kX1TextVramMask);
  return static_cast<std::uint16_t>(kX1AttributeVramCpuBase + offset);
}

}  // namespace neo::win
