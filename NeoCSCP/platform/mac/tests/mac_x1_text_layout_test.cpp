#include "mac_x1_text_layout.hpp"

#include <cassert>
#include <cstdint>

int main() {
  std::uint8_t regs[18] = {};
  regs[1] = 80;
  regs[6] = 25;
  regs[9] = 0xE7;  // Only R9 bits 0..4 encode the maximum raster address.
  regs[12] = 0x04;
  regs[13] = 0x35;

  const auto eighty_column = neo::mac::derive_x1_text_layout(regs, 18u);
  assert(eighty_column.has_value());
  assert(eighty_column->raw_start_address == 0x0435u);
  assert(eighty_column->vram_start_offset == 0x0435u);
  assert(eighty_column->columns == 80u);
  assert(eighty_column->rows == 25u);
  assert(eighty_column->character_height == 8u);
  assert(eighty_column->visible_cells == 2000u);
  assert(neo::mac::x1_text_vram_cpu_address(*eighty_column, 0u) == 0x3435u);
  assert(neo::mac::x1_attribute_vram_cpu_address(*eighty_column, 0u) == 0x2435u);
  assert(neo::mac::x1_text_vram_offset(*eighty_column, 0u) == 0x0435u);
  assert(neo::mac::x1_text_vram_offset(*eighty_column, 1u) == 0x0436u);

  regs[1] = 40;
  const auto forty_column = neo::mac::derive_x1_text_layout(regs, 18u);
  assert(forty_column.has_value());
  assert(forty_column->columns == 40u);
  assert(forty_column->rows == 25u);
  assert(forty_column->visible_cells == 1000u);

  regs[12] = 0x07;
  regs[13] = 0xFE;
  const auto wrapping = neo::mac::derive_x1_text_layout(regs, 18u);
  assert(wrapping.has_value());
  assert(wrapping->raw_start_address == 0x07FEu);
  assert(wrapping->vram_start_offset == 0x07FEu);
  assert(neo::mac::x1_text_vram_cpu_address(*wrapping, 0u) == 0x37FEu);
  assert(neo::mac::x1_text_vram_cpu_address(*wrapping, 1u) == 0x37FFu);
  assert(neo::mac::x1_text_vram_cpu_address(*wrapping, 2u) == 0x3000u);
  assert(neo::mac::x1_attribute_vram_cpu_address(*wrapping, 3u) == 0x2001u);
  assert(neo::mac::x1_text_vram_offset(*wrapping, 0u) == 0x07FEu);
  assert(neo::mac::x1_text_vram_offset(*wrapping, 1u) == 0x07FFu);
  assert(neo::mac::x1_text_vram_offset(*wrapping, 2u) == 0x0000u);
  assert(neo::mac::x1_text_vram_offset(*wrapping, 3u) == 0x0001u);

  regs[12] = 0x3F;
  regs[13] = 0xFF;
  const auto high_bits_masked = neo::mac::derive_x1_text_layout(regs, 18u);
  assert(high_bits_masked.has_value());
  assert(high_bits_masked->raw_start_address == 0x3FFFu);
  assert(high_bits_masked->vram_start_offset == 0x07FFu);

  assert(!neo::mac::derive_x1_text_layout(nullptr, 18u).has_value());
  assert(!neo::mac::derive_x1_text_layout(regs, 13u).has_value());
  regs[1] = 0;
  assert(!neo::mac::derive_x1_text_layout(regs, 18u).has_value());
  regs[1] = 40;
  regs[6] = 0;
  assert(!neo::mac::derive_x1_text_layout(regs, 18u).has_value());
  return 0;
}
