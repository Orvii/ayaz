#pragma once

#include <cstdint>

namespace mocktail::graphics {

// Gen7.5 PCI families: the middle nibble identifies GT1/GT2/GT3 and the
// low nibble identifies the platform variant. Do not match a whole PCI range.
inline constexpr bool IsHaswellIntelPciId(std::uint32_t vendor,
                                         std::uint32_t device) {
  if (vendor != 0x8086 || (device & 0xf0) > 0x20) return false;
  switch (device >> 8) {
    case 0x04: case 0x0a: case 0x0c: case 0x0d: break;
    default: return false;
  }
  switch (device & 0xf) {
    case 2: case 6: case 0xa: case 0xb: case 0xe: return true;
    default: return false;
  }
}

}  // namespace mocktail::graphics
