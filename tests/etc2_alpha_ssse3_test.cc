#include "mocktail/graphics/etc2_decoder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace mocktail::graphics {
namespace {

TEST(Etc2AlphaPaletteTest, ExhaustsBaseMultiplierAndTableAtOddEdges) {
  // Every base byte, multiplier and modifier table. Each block exercises all
  // eight selectors twice, with a rotating column-major selector order.
  constexpr int modifiers[16][8] = {
      {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12},
      {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
      {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10},
      {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
      {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9},
      {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9},
      {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9},
      {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};
  constexpr unsigned width = 1023;
  constexpr unsigned height = 1021;
  constexpr unsigned blocks = 256;
  std::vector<std::uint8_t> source(blocks * blocks * 16);
  std::vector<std::uint8_t> alpha(width * height);
  for (unsigned i = 0; i < blocks * blocks; ++i) {
    auto* block = source.data() + i * 16;
    const unsigned base = i >> 8;
    const unsigned multiplier = (i >> 4) & 15;
    const unsigned table = i & 15;
    block[0] = static_cast<std::uint8_t>(base);
    block[1] = static_cast<std::uint8_t>((multiplier << 4) | table);
    std::uint64_t selectors = 0;
    for (unsigned x = 0; x < 4; ++x) {
      for (unsigned y = 0; y < 4; ++y) {
        const unsigned selector = (x * 4 + y + base + table) & 7;
        selectors = (selectors << 3) | selector;
        const unsigned px = (i % blocks) * 4 + x;
        const unsigned py = (i / blocks) * 4 + y;
        if (px < width && py < height) {
          const int value = static_cast<int>(base) +
                            modifiers[table][selector] * static_cast<int>(multiplier);
          alpha[py * width + px] = static_cast<std::uint8_t>(
              std::clamp(value, 0, 255));
        }
      }
    }
    for (unsigned byte = 0; byte < 6; ++byte)
      block[2 + byte] = static_cast<std::uint8_t>(selectors >> (40 - byte * 8));
    // A valid ETC2 individual-mode RGB block. Alpha is independent of RGB.
    block[8] = block[9] = block[10] = 0x88;
  }
  std::vector<std::uint8_t> serial(width * height * 4);
  std::vector<std::uint8_t> parallel(serial.size());
  ASSERT_TRUE(DecodeEtcImage(EtcFormat::kEtc2Rgba8, source.data(), source.size(),
                             width, height, serial.data(), serial.size()));
  EtcDecodeJob job{EtcFormat::kEtc2Rgba8, source.data(), source.size(),
                   width, height, parallel.data(), parallel.size()};
  DecodeEtcJobs(&job, 1, 2);
  ASSERT_TRUE(job.ok);
  EXPECT_EQ(parallel, serial);
  for (unsigned i = 0; i < alpha.size(); ++i)
    ASSERT_EQ(serial[i * 4 + 3], alpha[i]) << "texel " << i;
}

}  // namespace
}  // namespace mocktail::graphics
