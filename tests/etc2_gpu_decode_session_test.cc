#include "../src/graphics/etc2_gpu_decode_session.h"

#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {

TEST(Etc2GpuDecodeSessionTest, FailureSurvivesLogicalDeviceRecreation) {
  Etc2GpuDecodeSession session;
  const auto physical = reinterpret_cast<VkPhysicalDevice>(0x100);
  EXPECT_TRUE(session.MayTry(physical));
  session.RecordFailedSelfTest(physical);
  EXPECT_FALSE(session.MayTry(physical));
  session.RecordFailedSelfTest(physical);
  EXPECT_FALSE(session.MayTry(physical));
}

TEST(Etc2GpuDecodeSessionTest, OtherPhysicalDeviceAndNewSessionRemainEligible) {
  Etc2GpuDecodeSession session;
  const auto first = reinterpret_cast<VkPhysicalDevice>(0x100);
  const auto second = reinterpret_cast<VkPhysicalDevice>(0x200);
  session.RecordFailedSelfTest(first);
  EXPECT_TRUE(session.MayTry(second));
  Etc2GpuDecodeSession new_session;
  EXPECT_TRUE(new_session.MayTry(first));
}

}  // namespace
}  // namespace mocktail::graphics
