#include "../src/graphics/etc2_gpu_decode_session.h"

#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {

TEST(Etc2GpuDecodeLossTest, LossBlocksOnlyAffectedPhysicalDevice) {
  Etc2GpuDecodeSession session;
  const auto affected = reinterpret_cast<VkPhysicalDevice>(0x100);
  const auto other = reinterpret_cast<VkPhysicalDevice>(0x200);
  session.RecordDeviceLoss(affected);
  EXPECT_FALSE(session.MayTry(affected));
  EXPECT_EQ(session.Reason(affected),
            Etc2GpuDecodeSession::BlockReason::kDeviceLost);
  EXPECT_TRUE(session.MayTry(other));
  Etc2GpuDecodeSession fresh;
  EXPECT_TRUE(fresh.MayTry(affected));
}

TEST(Etc2GpuDecodeLossTest, PreservesFirstFailureReason) {
  Etc2GpuDecodeSession session;
  const auto physical = reinterpret_cast<VkPhysicalDevice>(0x100);
  session.RecordFailedSelfTest(physical);
  session.RecordDeviceLoss(physical);
  EXPECT_EQ(session.Reason(physical),
            Etc2GpuDecodeSession::BlockReason::kFailedSelfTest);
}

}  // namespace
}  // namespace mocktail::graphics
