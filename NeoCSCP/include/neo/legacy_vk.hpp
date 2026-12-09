#pragma once

// Canonical legacy virtual key code vocabulary shared between the M4 input
// abstraction layer (NeoCSCP/include/neo/input.hpp) and platform core
// boundaries.  Single source of truth so platform preludes and input tables
// stay aligned with the abstraction vocabulary without ad-hoc compatibility
// macros.

#include <array>
#include <cstdint>

namespace neo::legacy_vk {

constexpr int kPause = 0x13;
constexpr int kKana = 0x15;
constexpr int kKanji = 0x19;
constexpr int kInsert = 0x2D;
constexpr int kLWin = 0x5B;
constexpr int kRWin = 0x5C;
constexpr int kSeparator = 0x6C;
constexpr int kF18 = 0x81;
constexpr int kF19 = 0x82;
constexpr int kF20 = 0x83;
constexpr int kNumLock = 0x90;

// Identity-initialized 256-entry legacy keycode remap table (abstraction-layer
// counterpart to Win32 OSD::keycode_conv[]).  External config loading (such as
// keycode.cfg) is intentionally deferred pending boss decision.
struct LegacyKeyRemapTable {
  std::array<std::uint8_t, 256> entries{};

  constexpr LegacyKeyRemapTable() {
    for (int i = 0; i < 256; ++i) {
      entries[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    }
  }

  constexpr int map(int code) const {
    if (code < 0 || code >= 256) return code;
    return static_cast<int>(entries[static_cast<std::size_t>(code)]);
  }
};

}  // namespace neo::legacy_vk
