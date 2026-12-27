#include "../src/graphics/etc2_checked_sizes.h"
#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {
TEST(Etc2CheckedSizesTest, PackedAndPaddedSourceSpans) {
  VkDeviceSize row = 0, layer = 0, span = 0;
  ASSERT_TRUE(CompressedSourceLayout(8, 8, 2, 16, 12, 8,
                                     &row, &layer, &span));
  EXPECT_EQ(row, 32u);
  EXPECT_EQ(layer, 96u);
  EXPECT_EQ(span, 144u);
  ASSERT_TRUE(CompressedSourceLayout(5, 3, 1, 0, 0, 16,
                                     &row, &layer, &span));
  EXPECT_EQ(span, 32u);
}
TEST(Etc2CheckedSizesTest, RejectsInvalidPitchAndOverflow) {
  VkDeviceSize row = 0, layer = 0, span = 0;
  const auto max = std::numeric_limits<uint32_t>::max();
  EXPECT_FALSE(CompressedSourceLayout(8, 8, 1, 4, 8, 8,
                                      &row, &layer, &span));
  EXPECT_FALSE(CompressedSourceLayout(4, 4, 2, max, max, 16,
                                      &row, &layer, &span));
  EXPECT_FALSE(CompressedSourceLayout(4, 4, max, max, 32, 16,
                                      &row, &layer, &span));
  EXPECT_FALSE(AddSize(std::numeric_limits<VkDeviceSize>::max(), 1, &span));
}
TEST(Etc2CheckedSizesTest, ReadbackHostFootprintIncludesPitchLayersAndDepth) {
  VkDeviceSize span = 0;
  ASSERT_TRUE(HostImageCopySpan({4, 4, 1}, 1, 0, 0, 1, 4, &span));
  EXPECT_EQ(span, 64u);
  ASSERT_TRUE(HostImageCopySpan({4, 4, 1}, 1, 0, 0, 4, 8, &span));
  EXPECT_EQ(span, 8u);
  ASSERT_TRUE(HostImageCopySpan({4, 4, 1}, 2, 8, 8, 1, 4, &span));
  EXPECT_EQ(span, 368u);
  ASSERT_TRUE(HostImageCopySpan({4, 4, 2}, 1, 8, 8, 1, 4, &span));
  EXPECT_EQ(span, 368u);
  const auto max = std::numeric_limits<uint32_t>::max();
  EXPECT_FALSE(HostImageCopySpan({max, max, max}, max, 0, 0, 1, 4, &span));
  EXPECT_FALSE(HostImageCopySpan({4, 4, 1}, 1, 3, 0, 1, 4, &span));
}

TEST(Etc2CheckedSizesTest, RejectsOverflowingUploadByteCounts) {
  VkDeviceSize compressed = 0, decoded = 0;
  const auto max = std::numeric_limits<uint32_t>::max();
  EXPECT_FALSE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgba8, {max, max, 1}, 1,
                                   &compressed, &decoded));
  EXPECT_FALSE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgba8, {65536, 65536, 1},
                                   max, &compressed, &decoded));
  ASSERT_TRUE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgba8, {5, 3, 1}, 2,
                                  &compressed, &decoded));
  EXPECT_EQ(compressed, 64u);
  EXPECT_EQ(decoded, 120u);
}
}  // namespace
}  // namespace mocktail::graphics::detail
