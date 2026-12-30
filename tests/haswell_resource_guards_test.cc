#include <gtest/gtest.h>
#include <limits>

#include "../src/graphics/etc2_checked_sizes.h"
#include "../src/graphics/etc2_staging_write_run.h"
#include "../src/graphics/etc2_gpu_decode_session.h"

namespace {
using namespace mocktail::graphics;
using namespace mocktail::graphics::detail;

TEST(HaswellResourceGuards, OverflowNeverProducesUsableSize) {
  VkDeviceSize size = 17;
  EXPECT_FALSE(AddSize(std::numeric_limits<VkDeviceSize>::max(), 1, &size));
  EXPECT_EQ(size, 17);
  EXPECT_FALSE(MulSize(std::numeric_limits<VkDeviceSize>::max(), 2, &size));
  EXPECT_EQ(size, 17);
}

TEST(HaswellResourceGuards, CompressedSpanCountsOnlyLastTouchedBytes) {
  VkDeviceSize row = 0, layer = 0, span = 0;
  ASSERT_TRUE(CompressedSourceLayout(5, 5, 2, 12, 12, 8,
                                    &row, &layer, &span));
  EXPECT_EQ(row, 24);
  EXPECT_EQ(layer, 72);
  EXPECT_EQ(span, 112);
  EXPECT_FALSE(CompressedSourceLayout(5, 5, 1, 4, 0, 8,
                                     &row, &layer, &span));
  EXPECT_FALSE(CompressedSourceLayout(5, 0, 1, 0, 0, 8,
                                     &row, &layer, &span));
}

TEST(HaswellResourceGuards, HostSpanHonorsDepthAndPaddedRows) {
  VkDeviceSize span = 0;
  ASSERT_TRUE(HostImageCopySpan({5, 5, 2}, 2, 12, 12, 4, 8, &span));
  EXPECT_EQ(span, 256);
  EXPECT_FALSE(HostImageCopySpan({0, 5, 2}, 2, 12, 12, 4, 8, &span));
  EXPECT_FALSE(HostImageCopySpan({5, 5, 2}, 2, 4, 12, 4, 8, &span));
}

TEST(HaswellResourceGuards, ReplayedTargetsAreTrackedUntilBatchEnds) {
  Etc2StagingWriteRun run;
  int first = 0, second = 0;
  run.Add(nullptr);
  EXPECT_FALSE(run.Contains(nullptr));
  run.Add(&first);
  EXPECT_TRUE(run.Contains(&first));
  EXPECT_FALSE(run.Contains(&second));
  run.Add(&second);
  EXPECT_TRUE(run.Contains(&second));
  run.Clear();
  EXPECT_FALSE(run.Contains(&first));
  EXPECT_FALSE(run.Contains(&second));
}

TEST(HaswellResourceGuards, DecoderFailureSurvivesLogicalDeviceRecreation) {
  Etc2GpuDecodeSession session;
  auto first = reinterpret_cast<VkPhysicalDevice>(uintptr_t{1});
  auto second = reinterpret_cast<VkPhysicalDevice>(uintptr_t{2});
  EXPECT_TRUE(session.MayTry(first));
  session.RecordDeviceLoss(first);
  EXPECT_FALSE(session.MayTry(first));
  EXPECT_TRUE(session.MayTry(second));
  session.RecordFailedSelfTest(first);
  EXPECT_EQ(session.Reason(first), Etc2GpuDecodeSession::BlockReason::kDeviceLost);
  session.RecordFailedSelfTest(second);
  EXPECT_FALSE(session.MayTry(second));
}
}  // namespace
