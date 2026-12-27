#include "../src/graphics/etc2_gpu_decode_session.h"

#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {

TEST(Etc2GpuDecodeSessionTest, BlocksOnlyAffectedDeviceForCurrentSession) {
  const auto affected = reinterpret_cast<VkPhysicalDevice>(0x100);
  const auto other = reinterpret_cast<VkPhysicalDevice>(0x200);
  using Reason = Etc2GpuDecodeSession::BlockReason;
  for (const auto reason : {Reason::kFailedSelfTest, Reason::kDeviceLost}) {
    SCOPED_TRACE(static_cast<int>(reason));
    Etc2GpuDecodeSession session;
    EXPECT_TRUE(session.MayTry(affected));
    if (reason == Reason::kFailedSelfTest) session.RecordFailedSelfTest(affected);
    else session.RecordDeviceLoss(affected);
    EXPECT_FALSE(session.MayTry(affected));
    session.RecordFailedSelfTest(affected);
    session.RecordDeviceLoss(affected);
    EXPECT_EQ(session.Reason(affected), reason);
    EXPECT_TRUE(session.MayTry(other));
    Etc2GpuDecodeSession fresh;
    EXPECT_TRUE(fresh.MayTry(affected));
  }
}

}  // namespace
}  // namespace mocktail::graphics
